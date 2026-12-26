#include "VoiceZip.hpp"
#include "VoiceCommon.hpp"
#include "VoiceSynthesis.hpp"
#include "VoiceText.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

namespace Voice {
namespace {
constexpr int64_t Bands = 100;
constexpr int64_t Hop = 256;
constexpr int Steps = 8;
constexpr int64_t Period = 10, Exclamation = 4, Question = 13;
// Bound attention memory and time to the first playable audio even when
// SpokenNumbers expands one long number or a reply contains no punctuation.
constexpr size_t MaxPhones = 40;
constexpr const char* Encoder = "text_encoder_int8.onnx";
constexpr const char* Decoder = "decoder.onnx";
constexpr const char* Vocoder = "vocos.onnx";
constexpr const char* Profile = "voice.json";

bool Valid(const BalancedVoice::Tokens& ids) {
  return !ids.empty() && std::all_of(ids.begin(), ids.end(), [](int64_t id) { return id >= 0 && id < 360; });
}
}  // namespace

bool LocalSynthesisAvailable(const std::string& directory, std::string& error) {
  for (auto name : {Encoder, Decoder, Vocoder, Profile}) {
    std::error_code ec;
    if (!std::filesystem::file_size(std::filesystem::u8path(directory) / name, ec) || ec) {
      error = "缺少内置轴伊语音模型，请重新安装 JPet";
      return false;
    }
  }
  return LoadOnnxRuntime(error);
}

bool BalancedVoice::Load(const std::string& directory) {
  try {
    std::ifstream file(std::filesystem::u8path(directory) / Profile, std::ios::binary);
    const auto config = nlohmann::json::parse(file);
    if (config.at("format") != "jpet-zipvoice-balanced/1") return false;
    guidance = config.at("guidance").get<float>();
    prompt = config.at("tokens").get<Tokens>();
    const auto bytes = DecodeBase64(config.at("features").get<std::string>());
    if (!Valid(prompt) || prompt.size() != 27 || bytes.size() != 316 * Bands * sizeof(float) || guidance != 5)
      return false;
    features.resize(bytes.size() / sizeof(float));
    std::memcpy(features.data(), bytes.data(), bytes.size());
    if (!std::all_of(features.begin(), features.end(), [](float x) { return std::isfinite(x); })) return false;
    const auto& words = config.at("lexicon");
    if (!words.is_object() || words.empty()) return false;
    lexicon.reserve(words.size());
    for (auto it = words.begin(); it != words.end(); ++it) {
      auto ids = it.value().get<Tokens>();
      if (it.key().empty() || it.key().size() > 64 || !Valid(ids) || ids.size() >= MaxPhones) return false;
      longestWord = std::max(longestWord, it.key().size());
      lexicon.emplace(it.key(), std::move(ids));
    }
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

std::vector<BalancedVoice::Tokens> BalancedVoice::Encode(std::string text) const {
  text = SpokenNumbers(text);
  for (char& c : text) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  std::vector<Tokens> result;
  Tokens chunk;
  auto flush = [&] {
    if (chunk.empty()) return;
    // A comma at a split point ends this utterance; don't synthesize ",.".
    if (chunk.back() > Question) chunk.push_back(Period);
    else if (chunk.back() != Exclamation && chunk.back() != Question) chunk.back() = Period;
    result.push_back(std::move(chunk));
    chunk.clear();
  };
  for (size_t pos = 0; pos < text.size();) {
    // Keys are complete UTF-8 strings, so a match never splits a character.
    size_t length = std::min(longestWord, text.size() - pos);
    auto word = lexicon.end();
    while (length > 0) {
      word = lexicon.find(text.substr(pos, length));
      if (word != lexicon.end()) break;
      --length;
    }
    if (!length) { ++pos; continue; }  // Ignore spaces, emoji and unsupported symbols.
    pos += length;
    const auto& ids = word->second;
    const bool punctuation = ids.front() <= Question;
    if (!punctuation && chunk.size() + ids.size() >= MaxPhones) flush();
    if (punctuation && chunk.empty()) continue;
    chunk.insert(chunk.end(), ids.begin(), ids.end());
    if (punctuation && chunk.size() >= 12) flush();
  }
  flush();
  return result;
}

bool ZipVoice::Load(const std::string& directory, std::string& error) {
  if (!voice_.Load(directory)) {
    error = "内置轴伊音色文件损坏，请重新安装 JPet";
    return false;
  }
  const int threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 6u));
  encoder_ = OnnxModel::Load(directory + "/" + Encoder, error, 2);
  if (encoder_) decoder_ = OnnxModel::Load(directory + "/" + Decoder, error, threads);
  if (decoder_) vocoder_ = OnnxModel::Load(directory + "/" + Vocoder, error, 2);
  return vocoder_ != nullptr;
}

bool ZipVoice::Speak(const std::string& text, const std::function<bool()>& cancelled,
                     const std::function<void(const std::vector<float>&)>& emit) {
  const auto promptLength = static_cast<int64_t>(voice_.prompt.size());
  const auto promptFrames = static_cast<int64_t>(voice_.features.size() / Bands);
  std::normal_distribution<float> normal;
  std::string error;
  for (const auto& tokens : voice_.Encode(text)) {
    if (cancelled()) return true;
    const auto length = static_cast<int64_t>(tokens.size());
    // ZipVoice's speed scales the total duration including the prompt. Reserve
    // at least 90 frames for a short answer without stretching the reference.
    const double estimate = double(promptFrames) * length / promptLength;
    const float speed = float((promptFrames + estimate) / (promptFrames + std::max(estimate, 90.0)));
    std::vector<std::vector<float>> outputs;
    if (!encoder_->Run({{"tokens", {1, length}, nullptr, tokens.data()},
                        {"prompt_tokens", {1, promptLength}, nullptr, voice_.prompt.data()},
                        {"prompt_features_len", {}, nullptr, &promptFrames},
                        {"speed", {}, &speed}}, outputs, error) || outputs.size() != 1) return false;
    const auto condition = std::move(outputs[0]);
    const auto frames = static_cast<int64_t>(condition.size() / Bands);
    if (frames <= promptFrames + 1 || frames > 1024 || condition.size() % Bands) return false;
    std::vector<float> speech(condition.size()), x(condition.size());
    std::copy(voice_.features.begin(), voice_.features.end(), speech.begin());
    for (auto& sample : x) sample = normal(random_);
    // Distilled Euler flow with time shift 0.5, as in zipvoice_joi.py.
    const auto timeAt = [](int step) { return float(step) / (2 * Steps - step); };
    for (int step = 0; step < Steps; ++step) {
      if (cancelled()) return true;
      const float t = timeAt(step), dt = timeAt(step + 1) - t;
      if (!decoder_->Run({{"t", {}, &t}, {"x", {1, frames, Bands}, x.data()},
                          {"text_condition", {1, frames, Bands}, condition.data()},
                          {"speech_condition", {1, frames, Bands}, speech.data()},
                          {"guidance_scale", {}, &voice_.guidance}}, outputs, error) ||
          outputs.size() != 1 || outputs[0].size() != x.size()) return false;
      for (size_t i = 0; i < x.size(); ++i) x[i] += dt * outputs[0][i];
    }
    if (cancelled()) return true;
    // Never play the reference frames. Vocos consumes unscaled [1, bands, time].
    const auto reply = frames - promptFrames;
    std::vector<float> mel(reply * Bands);
    for (int64_t i = 0; i < reply; ++i)
      for (int64_t b = 0; b < Bands; ++b)
        mel[b * reply + i] = 10 * x[(promptFrames + i) * Bands + b];
    if (!vocoder_->Run({{"mel", {1, Bands, reply}, mel.data()}}, outputs, error) ||
        outputs.size() != 1 || outputs[0].size() != static_cast<size_t>((reply - 1) * Hop)) return false;
    auto& audio = outputs[0];
    float peak = 0;
    for (float sample : audio) {
      if (!std::isfinite(sample)) return false;
      peak = std::max(peak, std::abs(sample));
    }
    if (peak < 1e-7f) return false;
    for (float& sample : audio) sample *= 0.85f / peak;
    if (!cancelled()) emit(audio);
  }
  return true;
}
}  // namespace Voice
