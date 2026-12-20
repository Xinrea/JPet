#include "GameData.hpp"

#include <cassert>
#include <chrono>

namespace fs = std::filesystem;

// Exercise the real store without opening the app's data directory or log.
std::wstring LAppDefine::documentPath;
void LAppPal::PrintLog(LogLevel, const char*, ...) {}
std::string LAppPal::WStringToString(const std::wstring& path) {
  return fs::path(path).u8string();
}

int main() {
  const auto root = fs::temp_directory_path() /
      ("jpet-migration-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  assert(fs::create_directory(root));
  LAppDefine::documentPath = root.wstring();
  const auto legacy = root / "jpet.dat";
  const auto first = Entry(EntryType::TypeInt, "exp", 500).serialize();
  const auto write = [&](const std::vector<char>& rest) {
    std::ofstream file(legacy, std::ios::binary);
    file.write(first.data(), first.size());
    file.write(rest.data(), rest.size());
    file.close();
    assert(file);
  };

  // Even a failure after a complete entry must leave the source and DB intact.
  const char more = static_cast<char>(0x80);
  for (const auto& bad : std::vector<std::vector<char>>{
           {0}, {0, 3, 'x'}, {0, 1, 'x', 2, 'a'}, {1, 1, 'x', 1, more},
           {2, 1, 'x', 0}, {3, 1, 'x', 1, 0}, {4, 1, 'x', 0},
           {0, more, more, more, more, more, 1}}) {
    write(bad);
    {
      GameData failed(legacy.wstring());
      assert(!failed.Initialized());
    }
    assert(fs::file_size(legacy) == first.size() + bad.size());
    GameData check((root / "absent.dat").wstring());
    int value;
    assert(check.Initialized() && !check.Get("exp", value));
  }

  const auto last = Entry(EntryType::TypeString, "name", std::string("pet")).serialize();
  write(last);
  {
    GameData store(legacy.wstring());
    int value;
    std::string name;
    assert(store.Initialized() && !fs::exists(legacy));
    assert(store.Get("exp", value) && value == 500);
    assert(store.Get("name", name) && name == "pet");
    store.Update("exp", 600);
  }
  // A crash between the database commit and cleanup must not replay old data.
  write(last);
  {
    GameData reopened(legacy.wstring());
    int value;
    assert(reopened.Initialized() && reopened.Get("exp", value) && value == 600);
  }
  fs::remove_all(root);
}
