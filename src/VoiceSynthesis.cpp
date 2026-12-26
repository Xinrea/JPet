#include "VoiceSynthesis.hpp"
#include "VoiceZip.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <iterator>
#include <mutex>
#include <thread>

namespace Voice {
namespace {
using Clock = std::chrono::steady_clock;
constexpr size_t SampleRate = 24000;
constexpr float VoicedPeak = 0.02f;
constexpr size_t TrimFrame = SampleRate / 100;  // 10 ms.
constexpr size_t LeadIn = SampleRate / 10;      // Kept before the first voiced frame.
constexpr size_t Tail = SampleRate / 5;         // Kept after the last one.

long long Milliseconds(Clock::time_point from, Clock::time_point to) {
  return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(to - from).count());
}

std::string ToPcm(const float* samples, size_t count) {
  std::string pcm(count * 2, '\0');
  for (size_t i = 0; i < count; ++i) {
    const auto value = static_cast<int16_t>(std::lround(std::clamp(samples[i], -1.0f, 1.0f) * 32767.0f));
    std::memcpy(&pcm[2 * i], &value, sizeof(value));
  }
  return pcm;
}

class LocalSynthesizer final : public Synthesizer {
 public:
  LocalSynthesizer(std::string directory, std::function<void(const std::string&)> log)
      : directory_(std::move(directory)), log_(std::move(log)), worker_([this] { Run(); }) {}
  ~LocalSynthesizer() override {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
      ++generation_;
    }
    wake_.notify_all();
    worker_.join();
  }
  void Speak(uint64_t id, const std::string& text) override {
    { std::lock_guard<std::mutex> lock(mutex_); jobs_.push_back({id, text}); }
    wake_.notify_all();
  }
  void Cancel() override {
    std::lock_guard<std::mutex> lock(mutex_);
    ++generation_;
    jobs_.clear();
    outputs_.clear();
  }
  std::vector<Output> Poll() override {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Output> outputs(std::make_move_iterator(outputs_.begin()), std::make_move_iterator(outputs_.end()));
    outputs_.clear();
    return outputs;
  }

 private:
  struct Job { uint64_t id; std::string text; };

  void Log(const std::string& line) { if (log_) log_("[Voice] " + line); }

  void Emit(uint64_t generation, Output output) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (generation == generation_) outputs_.push_back(std::move(output));
  }

  void Run() {
    ZipVoice voice;
    std::string error;
    const auto start = Clock::now();
    const bool loaded = voice.Load(directory_, error);
    Log("ZipVoice balanced load ok=" + std::to_string(loaded) +
        " ms=" + std::to_string(Milliseconds(start, Clock::now())));
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
      wake_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
      if (stopping_) break;
      auto job = std::move(jobs_.front());
      jobs_.pop_front();
      const uint64_t generation = generation_;
      lock.unlock();
      if (loaded) Synthesize(voice, job, generation);
      else Emit(generation, {job.id, {}, true, error});
      lock.lock();
    }
  }

  void Synthesize(ZipVoice& voice, const Job& job, uint64_t generation) {
    const auto start = Clock::now();
    long long first = -1;
    const auto cancelled = [&] { return generation_ != generation; };
    const bool ok = voice.Speak(job.text, cancelled, [&](const std::vector<float>& audio) {
      SpeechTrimmer trimmer;
      auto pcm = trimmer.Push(audio.data(), audio.size());
      pcm += trimmer.Finish();
      if (pcm.empty()) return;
      if (first < 0) first = Milliseconds(start, Clock::now());
      Emit(generation, {job.id, std::move(pcm)});
    });
    if (cancelled()) return;
    Log("Synthesis sentence ok=" + std::to_string(ok) + " first_audio_ms=" + std::to_string(first) +
        " ms=" + std::to_string(Milliseconds(start, Clock::now())));
    Emit(generation, {job.id, {}, true, ok ? "" : "轴伊的声音暂时无法合成，请稍后重试"});
  }

  std::string directory_;
  std::function<void(const std::string&)> log_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<Job> jobs_;
  std::deque<Output> outputs_;
  std::atomic<uint64_t> generation_{0};
  bool stopping_ = false;
  std::thread worker_;
};
}  // namespace

std::unique_ptr<Synthesizer> MakeLocalSynthesizer(std::string directory,
                                                  std::function<void(const std::string&)> log) {
  return std::make_unique<LocalSynthesizer>(std::move(directory), std::move(log));
}

std::string SpeechTrimmer::Push(const float* samples, size_t count) {
  pending_.insert(pending_.end(), samples, samples + count);
  size_t first = 0, end = 0;  // First voiced frame and the end of the last one.
  for (size_t at = 0; at < pending_.size(); at += TrimFrame) {
    const size_t stop = (std::min)(pending_.size(), at + TrimFrame);
    float peak = 0;
    for (size_t i = at; i < stop; ++i) peak = (std::max)(peak, std::fabs(pending_[i]));
    if (peak < VoicedPeak) continue;
    if (end == 0) first = at;
    end = stop;
  }
  if (end == 0) {
    // Before speech starts only the lead-in can still be played.
    if (!voiced_ && pending_.size() > LeadIn) pending_.erase(pending_.begin(), pending_.end() - LeadIn);
    return {};
  }
  const size_t from = voiced_ || first < LeadIn ? 0 : first - LeadIn;
  voiced_ = true;
  auto pcm = ToPcm(pending_.data() + from, end - from);
  pending_.erase(pending_.begin(), pending_.begin() + end);
  return pcm;
}

std::string SpeechTrimmer::Finish() {
  auto pcm = voiced_ ? ToPcm(pending_.data(), (std::min)(pending_.size(), Tail)) : std::string{};
  pending_.clear();
  voiced_ = false;
  return pcm;
}
}  // namespace Voice
