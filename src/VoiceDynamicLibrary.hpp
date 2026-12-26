#pragma once

#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace Voice {
namespace Detail {
#ifdef _WIN32
// Windows file APIs take UTF-16 paths, while JPet passes UTF-8 everywhere else.
inline std::wstring WidePath(const std::string& value) {
  if (value.empty()) return {};
  const int length = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
  std::wstring out(length, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), length);
  return out;
}
#endif

// A shared library resolved by path and kept loaded for the process lifetime.
class DynamicLibrary {
 public:
  explicit DynamicLibrary(const std::string& path) {
#ifdef _WIN32
    // A full path avoids picking up an older DLL from System32.
    handle_ = LoadLibraryExW(WidePath(path).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
#else
    handle_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
  }
  DynamicLibrary(const DynamicLibrary&) = delete;
  DynamicLibrary& operator=(const DynamicLibrary&) = delete;
  // Never unloaded: loaded modules stay mapped until the process exits.
  ~DynamicLibrary() = default;

  void* Symbol(const char* name) const {
    if (!handle_) return nullptr;
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(handle_, name));
#else
    return dlsym(handle_, name);
#endif
  }
  // Resolves one symbol into a function pointer; false keeps it null.
  template <typename Function>
  bool Bind(Function& function, const char* name) const {
    function = reinterpret_cast<Function>(Symbol(name));
    return function != nullptr;
  }

 private:
#ifdef _WIN32
  HMODULE handle_ = nullptr;
#else
  void* handle_ = nullptr;
#endif
};
}  // namespace Detail
}  // namespace Voice
