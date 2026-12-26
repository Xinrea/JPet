#include "VoiceSpeech.hpp"
#include "VoiceDynamicLibrary.hpp"
#include "VoiceOnnx.hpp"

#include <sherpa-onnx/c-api/c-api.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace Voice {
namespace {
// Keep tuning here; the tokenized vocabulary ships in resources/models/sensevoice-hotwords.txt.
constexpr float kHotwordsScore = 12.0f;
constexpr int kBeamWidth = 8;

// Function table resolved from the shared library; the header only provides types.
struct Sherpa {
  decltype(&SherpaOnnxCreateOfflineRecognizer) createRecognizer = nullptr;
  decltype(&SherpaOnnxDestroyOfflineRecognizer) destroyRecognizer = nullptr;
  decltype(&SherpaOnnxCreateOfflineStream) createStream = nullptr;
  decltype(&SherpaOnnxDestroyOfflineStream) destroyStream = nullptr;
  decltype(&SherpaOnnxAcceptWaveformOffline) acceptWaveform = nullptr;
  decltype(&SherpaOnnxDecodeOfflineStream) decode = nullptr;
  decltype(&SherpaOnnxGetOfflineStreamResult) result = nullptr;
  decltype(&SherpaOnnxDestroyOfflineRecognizerResult) destroyResult = nullptr;
  bool available = false;
  std::string error;
};

const Sherpa& LoadSherpa() {
  static Sherpa sherpa;
  static bool loaded = [] {
    if (!LoadOnnxRuntime(sherpa.error)) return false;
    const Detail::DynamicLibrary library(SherpaOnnxLibrary());
    // Stock sherpa exits on an unsupported decoding method. Check the patched
    // capability before creating any recognizer, including with an env override.
    using HotwordsVersion = int32_t (*)();
    const auto hotwordsVersion = reinterpret_cast<HotwordsVersion>(library.Symbol("SherpaOnnxJpetSenseVoiceHotwordsVersion"));
    if (!hotwordsVersion || hotwordsVersion() != 1) {
      sherpa.error = "本地语音识别组件不支持热词解码，请重新安装 JPet";
      return false;
    }
    if (!library.Bind(sherpa.createRecognizer, "SherpaOnnxCreateOfflineRecognizer") ||
        !library.Bind(sherpa.destroyRecognizer, "SherpaOnnxDestroyOfflineRecognizer") ||
        !library.Bind(sherpa.createStream, "SherpaOnnxCreateOfflineStream") ||
        !library.Bind(sherpa.destroyStream, "SherpaOnnxDestroyOfflineStream") ||
        !library.Bind(sherpa.acceptWaveform, "SherpaOnnxAcceptWaveformOffline") ||
        !library.Bind(sherpa.decode, "SherpaOnnxDecodeOfflineStream") ||
        !library.Bind(sherpa.result, "SherpaOnnxGetOfflineStreamResult") ||
        !library.Bind(sherpa.destroyResult, "SherpaOnnxDestroyOfflineRecognizerResult")) {
      sherpa.error = "无法加载本地语音识别组件 sherpa-onnx，请重新安装 JPet";
      return false;
    }
    sherpa.available = true;
    return true;
  }();
  (void)loaded;
  return sherpa;
}
}  // namespace

std::string SherpaOnnxLibrary() {
  if (const char* path = std::getenv("JPET_SHERPA_ONNX_PATH"); path && *path) return path;
  auto directory = OnnxRuntimeLibrary();
  directory.erase(directory.find_last_of("/\\") + 1);
#ifdef _WIN32
  return directory + "sherpa-onnx-c-api.dll";
#else
  return directory + "libsherpa-onnx-c-api.dylib";
#endif
}

struct LocalRecognizer::Impl {
  const Sherpa* sherpa = nullptr;
  const SherpaOnnxOfflineRecognizer* recognizer = nullptr;
  ~Impl() { if (recognizer) sherpa->destroyRecognizer(recognizer); }
};

LocalRecognizer::LocalRecognizer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
LocalRecognizer::~LocalRecognizer() = default;

std::unique_ptr<LocalRecognizer> LocalRecognizer::Load(const std::string& directory, const std::string& hotwordsFile,
                                                       std::string& error) {
  error.clear();
  const auto& sherpa = LoadSherpa();
  if (!sherpa.available) { error = sherpa.error; return nullptr; }
  // A missing resource is an installation error, not a reason to silently disable hotwords.
  std::ifstream hotwords(std::filesystem::u8path(hotwordsFile));
  hotwords >> std::ws;
  if (!hotwords || hotwords.peek() == std::ifstream::traits_type::eof()) {
    error = "无法读取本地语音热词表，请重新安装 JPet";
    return nullptr;
  }
  const auto model = directory + "/model.int8.onnx", tokens = directory + "/tokens.txt";
  SherpaOnnxOfflineRecognizerConfig config;
  std::memset(&config, 0, sizeof(config));
  config.feat_config.sample_rate = 16000;
  config.feat_config.feature_dim = 80;
  config.model_config.sense_voice.model = model.c_str();
  config.model_config.sense_voice.language = "auto";  // Mandarin, Cantonese, English, Japanese, Korean.
  config.model_config.sense_voice.use_itn = 1;        // Punctuation and digits.
  config.model_config.tokens = tokens.c_str();
  config.model_config.num_threads = 2;
  config.model_config.provider = "cpu";
  config.decoding_method = "jpet_ctc_beam_search";
  config.max_active_paths = kBeamWidth;
  config.hotwords_file = hotwordsFile.c_str();
  config.hotwords_score = kHotwordsScore;
  auto impl = std::make_unique<Impl>();
  impl->sherpa = &sherpa;
  impl->recognizer = sherpa.createRecognizer(&config);
  if (!impl->recognizer) { error = "无法加载本地语音识别模型或热词表，请检查安装及模型文件"; return nullptr; }
  return std::unique_ptr<LocalRecognizer>(new LocalRecognizer(std::move(impl)));
}

std::string LocalRecognizer::Transcribe(const std::string& pcm) {
  const auto& sherpa = *impl_->sherpa;
  std::vector<float> samples(pcm.size() / 2);
  for (size_t i = 0; i < samples.size(); ++i) {
    int16_t sample;
    std::memcpy(&sample, pcm.data() + 2 * i, sizeof(sample));
    samples[i] = sample / 32768.0f;
  }
  const auto* stream = sherpa.createStream(impl_->recognizer);
  if (!stream) return {};
  sherpa.acceptWaveform(stream, 16000, samples.data(), static_cast<int32_t>(samples.size()));
  sherpa.decode(impl_->recognizer, stream);
  std::string text;
  if (const auto* result = sherpa.result(stream)) {
    if (result->text) text = result->text;
    sherpa.destroyResult(result);
  }
  sherpa.destroyStream(stream);
  return text;
}
}  // namespace Voice
