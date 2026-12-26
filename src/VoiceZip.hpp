#pragma once

#include "VoiceOnnx.hpp"

#include <functional>
#include <random>
#include <unordered_map>

namespace Voice {
// The bundled reference and pre-tokenized pypinyin dictionary use the same
// vocabulary as the text encoder. The client never needs the original WAV.
struct BalancedVoice {
  using Tokens = std::vector<int64_t>;
  Tokens prompt;
  std::vector<float> features;
  float guidance = 0;
  std::unordered_map<std::string, Tokens> lexicon;
  size_t longestWord = 0;

  bool Load(const std::string& directory);
  std::vector<Tokens> Encode(std::string text) const;
};

class ZipVoice {
 public:
  bool Load(const std::string& directory, std::string& error);
  bool Speak(const std::string& text, const std::function<bool()>& cancelled,
             const std::function<void(const std::vector<float>&)>& emit);

 private:
  BalancedVoice voice_;
  std::unique_ptr<OnnxModel> encoder_, decoder_, vocoder_;
  std::mt19937 random_{std::random_device{}()};
};
}  // namespace Voice
