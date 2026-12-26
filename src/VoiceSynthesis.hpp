#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Voice {
// Speaks reply sentences one at a time; audio arrives as 24 kHz mono s16le PCM.
class Synthesizer {
 public:
  struct Output {
    uint64_t id;
    std::string pcm;
    bool done = false;   // The sentence's last output.
    std::string error;   // Set on the last output when synthesis failed.
  };
  virtual ~Synthesizer() = default;
  virtual void Speak(uint64_t id, const std::string& text) = 0;
  // Stops the current sentence and drops queued ones; none of their output arrives.
  virtual void Cancel() = 0;
  virtual std::vector<Output> Poll() = 0;
};

// The bundled ZipVoice + Vocos sessions load on the synthesis worker.
std::unique_ptr<Synthesizer> MakeLocalSynthesizer(std::string directory,
                                                  std::function<void(const std::string&)> log);
bool LocalSynthesisAvailable(const std::string& directory, std::string& error);

// Drops the silence the model leaves before and after a sentence while keeping
// pauses inside it. Input is float PCM, output s16le.
class SpeechTrimmer {
 public:
  std::string Push(const float* samples, size_t count);
  std::string Finish();

 private:
  std::vector<float> pending_;  // Quiet samples not yet known to precede speech.
  bool voiced_ = false;
};
}  // namespace Voice
