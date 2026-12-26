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
  // Scalar round-trips and malformed stored values keep the output unchanged.
  {
    GameData store((root / "absent.dat").wstring());
    int32_t i = 0;
    bool b = false;
    float f = 0.0f;
    std::string s;
    store.Update("neg", -42);
    store.Update("yes", true);
    store.Update("no", false);
    store.Update("pi", 3.5f);
    store.Update("empty", std::string());
    store.UpdateBatch({{"batch", 7}}, {{"text", "v"}});
    assert(store.Get("neg", i) && i == -42);
    assert(store.Get("yes", b) && b);
    assert(store.Get("no", b) && !b);
    assert(store.Get("pi", f) && f == 3.5f);
    assert(store.Get("empty", s) && s.empty());
    assert(store.Get("batch", i) && i == 7);
    assert(store.Get("text", s) && s == "v");

    // Wrong byte length for a scalar is rejected without touching the output.
    store.Update("int-bad", std::string(3, '\0'));
    store.Update("int-long", std::string(5, '\0'));
    store.Update("float-bad", std::string(1, '\0'));
    store.Update("bool-bad", std::string(1, '\2'));
    store.Update("bool-long", std::string(2, '\0'));
    i = 11;
    assert(!store.Get("int-bad", i) && i == 11);
    assert(!store.Get("int-long", i) && i == 11);
    assert(!store.Get("empty", i) && i == 11);
    f = 1.25f;
    assert(!store.Get("float-bad", f) && f == 1.25f);
    b = true;
    assert(!store.Get("bool-bad", b) && b);
    assert(!store.Get("bool-long", b) && b);
    assert(!store.Get("neg", b) && b);
  }
  fs::remove_all(root);
}
