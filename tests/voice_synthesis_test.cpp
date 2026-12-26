#include "VoiceSynthesis.hpp"
#include "VoiceZip.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
void Check(bool condition, const char* description) {
  if (!condition) throw std::runtime_error(description);
}

std::vector<float> Tone(double seconds, float amplitude) {
  std::vector<float> samples(static_cast<size_t>(seconds * 24000));
  for (size_t i = 0; i < samples.size(); ++i) samples[i] = amplitude * float(std::sin(2 * 3.14159265 * 220 * i / 24000));
  return samples;
}

size_t Samples(const std::string& pcm) { return pcm.size() / 2; }

void Trimmer() {
  const auto silence = Tone(0.8, 0.005f), speech = Tone(0.5, 0.3f), pause = Tone(0.3, 0.0f);
  Voice::SpeechTrimmer trimmer;
  Check(trimmer.Push(silence.data(), silence.size()).empty(), "leading silence is held back");
  const auto first = trimmer.Push(speech.data(), speech.size());
  Check(Samples(first) >= 12000 + 2400 - 240 && Samples(first) <= 12000 + 2400,
        "speech starts with about 100 ms of the silence before it");
  Check(trimmer.Push(pause.data(), pause.size()).empty(), "a pause waits to see whether speech follows");
  const auto second = trimmer.Push(speech.data(), speech.size());
  Check(Samples(second) >= 7200 + 12000 - 240, "a pause inside the sentence is kept");
  Check(trimmer.Push(silence.data(), silence.size()).empty(), "trailing silence is held back");
  Check(Samples(trimmer.Finish()) == 4800, "200 ms of trailing silence is kept");

  // Chunks of any size, as the model streams them.
  Voice::SpeechTrimmer chunked;
  size_t total = 0;
  for (const auto* part : {&silence, &speech, &silence})
    for (size_t at = 0; at < part->size(); at += 1000)
      total += Samples(chunked.Push(part->data() + at, std::min<size_t>(1000, part->size() - at)));
  total += Samples(chunked.Finish());
  Check(total >= 12000 + 2400 + 4800 - 240 && total <= 12000 + 2400 + 4800, "chunked output trims the same way");
  Check(Samples(chunked.Finish()) == 0, "finish resets the trimmer");

  Voice::SpeechTrimmer quiet;
  quiet.Push(silence.data(), silence.size());
  Check(quiet.Finish().empty(), "a sentence that never becomes audible plays nothing");
}

void Frontend(const std::string& directory) {
  Voice::BalancedVoice voice;
  Check(voice.Load(directory), "load bundled Mandarin profile");
  using Chunks = std::vector<Voice::BalancedVoice::Tokens>;
  Check(voice.Encode("你好，轴伊！") == Chunks{{276, 220, 218, 181, 8, 355, 293, 353, 219, 4}},
        "tokens match the Python voice, including tone change and punctuation");
  Check(voice.Encode("银行") == Chunks{{353, 250, 218, 175, 10}}, "phrase reading overrides single characters");
  Check(voice.Encode("调到")[0][0] == voice.Encode("调整")[0][0], "settings use the tiao reading");
  Check(voice.Encode("音量已经调到，") == voice.Encode("音量已经调到。"), "one ending per segment");
  Check(voice.Encode("30%") == voice.Encode("百分之三十"), "normalize numbers before pronunciation");
  Check(voice.Encode("B站") == voice.Encode("比站"), "read Latin abbreviations");
  Check(voice.Encode("…！😊").empty(), "ignore non-speech");
  const auto chunks = voice.Encode(std::string(100, 'a'));
  Check(chunks.size() > 1, "split long input");
  for (const auto& chunk : chunks) Check(chunk.size() <= 40, "bound the model input");
}

void Synthesis(const std::string& directory) {
  for (const auto* notice : {"NOTICE.txt", "pypinyin-LICENSE.txt"})
    Check(std::filesystem::file_size(std::filesystem::u8path(directory) / notice) > 0, "include model notices");
  std::string error;
  Check(!Voice::LocalSynthesisAvailable(directory + ".missing", error) && !error.empty(), "report missing assets");
  if (!Voice::LocalSynthesisAvailable(directory, error)) throw std::runtime_error(error);
  auto synth = Voice::MakeLocalSynthesizer(directory, {});
  synth->Speak(1, "取消。");
  synth->Cancel();
  synth->Speak(2, "好呀。");
  size_t samples = 0;
  using namespace std::chrono;
  const auto deadline = steady_clock::now() + seconds(60);
  while (steady_clock::now() < deadline) {
    for (const auto& out : synth->Poll()) {
      Check(out.id == 2, "cancelled jobs must not produce audio or completion");
      if (!out.error.empty()) throw std::runtime_error(out.error);
      samples += Samples(out.pcm);
      if (out.done) {
        Check(samples > 2400 && samples <= 90 * 256, "one short voiced reply, without reference audio");
        return;
      }
    }
    std::this_thread::sleep_for(milliseconds(10));
  }
  throw std::runtime_error("synthesis timed out");
}
}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc != 2) throw std::runtime_error("usage: voice_synthesis_test <model dir>");
    Trimmer();
    Frontend(argv[1]);
    Synthesis(argv[1]);
    std::cout << "PASS bundled voice synthesis\n";
  } catch (const std::exception& error) {
    std::cerr << "FAIL " << error.what() << '\n';
    return 1;
  }
}
