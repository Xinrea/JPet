#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "AudioSettings.hpp"

class AudioFiles {
 public:
  static constexpr wchar_t Directory[] = L"resources/audios/";
  enum class IndexMode { Windows, MacOS };

  // ListFolder supplies filenames in playback order, not necessarily sorted.
  void Append(const std::vector<std::wstring>& names) {
    for (const auto& name : names) {
      if (name.empty()) continue;
      switch (name.front()) {
        case L's': files_[AudioType::START].push_back(name); break;
        case L'i': files_[AudioType::IDLE].push_back(name); break;
        case L'r': files_[AudioType::CLICK].push_back(name); break;
      }
    }
  }

  std::optional<std::wstring> Indexed(AudioType type, int no, IndexMode mode) const {
    return Select(type, [=](std::size_t size) {
      // Windows historically used no % vector::size(), converting no to size_t first.
      if (mode == IndexMode::Windows) return static_cast<std::size_t>(no) % size;
      // macOS wraps negative indices from the end, including INT_MIN.
      const auto count = static_cast<std::int64_t>(size);
      return static_cast<std::size_t>((static_cast<std::int64_t>(no) % count + count) % count);
    });
  }

  std::optional<std::wstring> Random(AudioType type, std::mt19937& random) const {
    return Select(type, [&](std::size_t size) {
      return std::uniform_int_distribution<std::size_t>(0, size - 1)(random);
    });
  }

 private:
  template <typename Choose>
  std::optional<std::wstring> Select(AudioType type, Choose choose) const {
    const auto it = files_.find(type);
    if (it == files_.end() || it->second.empty()) return std::nullopt;
    const auto& names = it->second;
    return Directory + names[choose(names.size())];
  }

  std::map<AudioType, std::vector<std::wstring>> files_;
};
