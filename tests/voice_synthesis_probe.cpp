// Measures the bundled voice through the same worker as the application.
#include "VoiceSynthesis.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

namespace {
using Clock = std::chrono::steady_clock;

void WriteWav(const std::string& path, const std::string& pcm) {
  std::ofstream file(path, std::ios::binary);
  const uint32_t data = static_cast<uint32_t>(pcm.size()), riff = 36 + data, fmt = 16, rate = 24000, byteRate = 48000;
  const uint16_t format = 1, channels = 1, align = 2, bits = 16;
  file.write("RIFF", 4).write(reinterpret_cast<const char*>(&riff), 4).write("WAVEfmt ", 8);
  file.write(reinterpret_cast<const char*>(&fmt), 4).write(reinterpret_cast<const char*>(&format), 2);
  file.write(reinterpret_cast<const char*>(&channels), 2).write(reinterpret_cast<const char*>(&rate), 4);
  file.write(reinterpret_cast<const char*>(&byteRate), 4).write(reinterpret_cast<const char*>(&align), 2);
  file.write(reinterpret_cast<const char*>(&bits), 2).write("data", 4).write(reinterpret_cast<const char*>(&data), 4);
  file.write(pcm.data(), static_cast<std::streamsize>(pcm.size()));
  if (!file) throw std::runtime_error("cannot write " + path);
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 2 && argc != 3) {
    std::cerr << "usage: voice_synthesis_probe <model dir> [wav output dir]\n";
    return 2;
  }
  std::string error;
  if (!Voice::LocalSynthesisAvailable(argv[1], error)) {
    std::cerr << error << '\n';
    return 1;
  }
  if (argc == 3) std::filesystem::create_directories(argv[2]);
  const std::vector<std::string> sentences = {
    "好的，音量已经调到30了。", "现在你有1250点经验，可以给智力升两级。", "读书任务已经加入队列，大概还要25分钟。",
    "我在B站帮你搜了千问教程，第一个视频播放量最高。", "嗯，让我想想。", "好呀。",
    "Python和JavaScript都可以，看你更熟悉哪个。", "晚安，明天见！"};
  auto synthesizer = Voice::MakeLocalSynthesizer(argv[1],
      [](const std::string& line) { std::fprintf(stderr, "%s\n", line.c_str()); });
  double audioTotal = 0, timeTotal = 0;
  for (size_t i = 0; i < sentences.size(); ++i) {
    const auto start = Clock::now();
    synthesizer->Speak(i + 1, sentences[i]);
    std::string pcm;
    double first = -1;
    for (bool done = false; !done;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      for (auto& output : synthesizer->Poll()) {
        if (!output.error.empty()) { std::cerr << output.error << '\n'; return 1; }
        if (!output.pcm.empty() && first < 0) first = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        pcm += output.pcm;
        done = output.done;
      }
    }
    if (pcm.empty()) { std::cerr << "No audio for sentence " << i + 1 << '\n'; return 1; }
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count(), audio = pcm.size() / 2 / 24000.0;
    std::printf("%zu first_audio_ms=%.0f total_ms=%.0f audio_s=%.2f rtf=%.2f%s\n", i + 1, first, seconds * 1000, audio,
                seconds / audio, i == 0 ? " (includes load)" : "");
    if (i > 0) { audioTotal += audio; timeTotal += seconds; }
    if (argc == 3) WriteWav(std::string(argv[2]) + "/" + std::to_string(i + 1) + ".wav", pcm);
  }
  std::printf("rtf after the first sentence=%.2f\n", timeTotal / audioTotal);
}
