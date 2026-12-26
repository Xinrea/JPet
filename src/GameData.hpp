#pragma once

#include <cstring>
#include <string>
#include <fstream>
#include <vector>
#include <filesystem>
#include <limits>
#include <rocksdb/db.h>
#include <rocksdb/write_batch.h>
#include <map>

#include "LAppPal.hpp"
#include "LAppDefine.hpp"

enum class EntryType {
  TypeString,
  TypeInt,
  TypeBool,
  TypeFloat,
};

class Entry {
 public:
  EntryType type;
  std::string key;
  std::vector<char> value;

  Entry(EntryType type, const std::string& key, int v)
      : type(EntryType::TypeInt), key(key) {
    value = EncodeVarint(v);
  }

  Entry(EntryType type, const std::string& key, bool v)
      : type(EntryType::TypeBool), key(key) {
    value.push_back(v ? 1 : 0);
  }

  Entry(EntryType type, const std::string& key, float v)
      : type(EntryType::TypeFloat), key(key) {
    value.resize(sizeof(float));
    memcpy(value.data(), &v, sizeof(float));
  }

  Entry(EntryType type, const std::string& key, const std::string& v)
      : type(EntryType::TypeString), key(key) {
    value.insert(value.end(), v.begin(), v.end());
  }

  Entry(const std::vector<char>& data, size_t& offset) {
    type = static_cast<EntryType>(data.at(offset++));
    // read key
    const size_t keySize = DecodeVarint(data, offset);
    if (keySize > data.size() - offset) throw std::runtime_error("Truncated legacy key");
    key.resize(keySize);
    std::copy(data.begin() + offset, data.begin() + offset + keySize,
              key.begin());
    offset += keySize;
    // read value
    const size_t valueSize = DecodeVarint(data, offset);
    if (valueSize > data.size() - offset) throw std::runtime_error("Truncated legacy value");
    value.resize(valueSize);
    std::copy(data.begin() + offset, data.begin() + offset + valueSize,
              value.begin());
    offset += valueSize;
  }

  // Get value
  int getInt() {
    if (type != EntryType::TypeInt) {
      throw std::runtime_error("Type mismatch");
    }
    size_t offset = 0;
    const int result = DecodeVarint(value, offset);
    if (offset != value.size()) throw std::runtime_error("Invalid legacy integer");
    return result;
  }

  bool getBool() {
    if (type != EntryType::TypeBool || value.size() != 1 || (value[0] != 0 && value[0] != 1)) {
      throw std::runtime_error("Invalid legacy boolean");
    }
    return value[0] == 1;
  }

  float getFloat() {
    if (type != EntryType::TypeFloat || value.size() != sizeof(float)) {
      throw std::runtime_error("Invalid legacy float");
    }
    float v;
    memcpy(&v, value.data(), sizeof(float));
    return v;
  }

  std::string getString() {
    if (type != EntryType::TypeString) {
      throw std::runtime_error("Type mismatch");
    }
    return std::string(value.begin(), value.end());
  }

  std::vector<char> serialize() {
    // serialize data depends on type
    std::vector<char> data;
    // write type
    data.push_back(static_cast<char>(type));
    // write key length with varint
    auto keySizeEncoded = EncodeVarint(key.size());
    data.insert(data.end(), keySizeEncoded.begin(), keySizeEncoded.end());
    // write key
    data.insert(data.end(), key.begin(), key.end());
    // write value length with varint
    auto valueSizeEncoded = EncodeVarint(value.size());
    data.insert(data.end(), valueSizeEncoded.begin(), valueSizeEncoded.end());
    // write value
    data.insert(data.end(), value.begin(), value.end());
    return data;
  }

  std::vector<char> EncodeVarint(int value) {
    std::vector<char> result;
    while (value >= 0x80) {
      result.push_back((value & 0x7F) | 0x80);
      value >>= 7;
    }
    result.push_back(value);
    return result;
  }

  int DecodeVarint(const std::vector<char>& data, size_t& offset) {
    int result = 0;
    for (int shift = 0; shift <= 28 && offset < data.size(); shift += 7) {
      const auto byte = static_cast<unsigned char>(data[offset++]);
      if (shift == 28 && byte > 7) throw std::runtime_error("Legacy integer overflow");
      result |= (byte & 0x7F) << shift;
      if ((byte & 0x80) == 0) {
        return result;
      }
    }
    throw std::runtime_error("Varint decode failed");
  }
};

/**
 * @brief  GameData manager
 * basicly a simple kv store for game data
 */
class GameData {
 private:
  rocksdb::DB* db = nullptr;
  rocksdb::WriteOptions writeOptions;

  template <typename T>
  static std::string EncodeScalar(const T& value) {
    std::string bytes(sizeof(T), '\0');
    std::memcpy(bytes.data(), &value, sizeof(T));
    return bytes;
  }

  static std::string EncodeBool(bool value) {
    return std::string(1, value ? '\1' : '\0');
  }

  template <typename T>
  static bool DecodeScalar(const std::string& bytes, T& value) {
    if (bytes.size() != sizeof(T)) return false;
    std::memcpy(&value, bytes.data(), sizeof(T));
    return true;
  }

  static bool DecodeBool(const std::string& bytes, bool& value) {
    if (bytes.size() != 1 || (bytes[0] != 0 && bytes[0] != 1)) return false;
    value = bytes[0] == 1;
    return true;
  }

  void PutValue(const std::string& key, const std::string& bytes) {
    auto status = db->Put(writeOptions, key, bytes);
    if (!status.ok()) {
      LAppPal::PrintLog(LogLevel::Error, "[GameData]Failed to update %s", key.c_str());
    }
  }

  bool ReadValue(const std::string& key, std::string& bytes) {
    try {
      std::string stored;
      auto status = db->Get(rocksdb::ReadOptions(), key, &stored);
      if (status.ok()) {
        bytes = stored;
        return true;
      }
    } catch (const std::exception& e) {
      LAppPal::PrintLog(LogLevel::Debug, "[GameData]Get key failed %s: %s", key.c_str(), e.what());
    }
    return false;
  }

  void ImportLegacy(const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) return;
    // Commit the marker with the data: a crash or failed removal after Write
    // must not roll back newer progress on the next launch.
    constexpr const char* marker = "migration.jpet.dat";
    std::string imported;
    auto status = db->Get(rocksdb::ReadOptions(), marker, &imported);
    if (status.ok()) return;
    if (!status.IsNotFound()) throw std::runtime_error(status.ToString());

    const auto size = std::filesystem::file_size(path);
    if (size > static_cast<uintmax_t>((std::numeric_limits<std::streamsize>::max)()))
      throw std::runtime_error("Legacy save too large");
    std::vector<char> data(size);
    std::ifstream file(path, std::ios::binary);
    if (!file || (size && !file.read(data.data(), static_cast<std::streamsize>(size))))
      throw std::runtime_error("Cannot read legacy save");
    file.close();

    rocksdb::WriteBatch batch;
    size_t offset = 0;
    while (offset < data.size()) {
      Entry entry(data, offset);
      switch (entry.type) {
        case EntryType::TypeInt:
          status = batch.Put(entry.key, EncodeScalar(static_cast<int32_t>(entry.getInt())));
          break;
        case EntryType::TypeBool:
          status = batch.Put(entry.key, EncodeBool(entry.getBool()));
          break;
        case EntryType::TypeFloat:
          status = batch.Put(entry.key, EncodeScalar(entry.getFloat()));
          break;
        case EntryType::TypeString:
          status = batch.Put(entry.key, entry.getString());
          break;
        default:
          throw std::runtime_error("Unknown legacy entry type");
      }
      if (!status.ok()) throw std::runtime_error(status.ToString());
    }
    status = batch.Put(marker, "1");
    if (status.ok()) status = db->Write(writeOptions, &batch);
    if (!status.ok()) throw std::runtime_error(status.ToString());

    std::error_code error;
    std::filesystem::remove(path, error);
    if (error) LAppPal::PrintLog(LogLevel::Warn, "[GameData]Could not remove imported jpet.dat");
  }

 public:
  GameData(const std::wstring& old_datapath) {
    writeOptions.sync = true;
    rocksdb::Options options;
    options.create_if_missing = true;
    std::wstring dbPath = LAppDefine::documentPath + L"/GameData";
    rocksdb::Status status =
        rocksdb::DB::Open(options, LAppPal::WStringToString(dbPath), &db);
    if (!status.ok()) {
      LAppPal::PrintLog(LogLevel::Error, "[GameData]Failed to open db: %d", status.code());
      return;
    }
    try {
      ImportLegacy(old_datapath);
    } catch (const std::exception& e) {
      // Do not let first-run initialization save defaults over a failed import.
      delete db;
      db = nullptr;
      LAppPal::PrintLog(LogLevel::Error, "[GameData]Legacy import failed: %s", e.what());
    }
  }

  ~GameData() {
    if (db) db->Close();
    delete db;
  }

  bool Initialized() {
    return db != nullptr;
  }

  // Rewards, task status and queue transitions must survive restarts together.
  void UpdateBatch(const std::map<std::string, int>& integers,
                   const std::map<std::string, std::string>& strings = {}) {
    rocksdb::WriteBatch batch;
    for (const auto& [key, value] : integers) {
      batch.Put(key, EncodeScalar(static_cast<int32_t>(value)));
    }
    for (const auto& [key, value] : strings) batch.Put(key, value);
    auto status = db->Write(writeOptions, &batch);
    if (!status.ok()) throw std::runtime_error(status.ToString());
  }

  void Update(const std::string& key, int32_t value) {
    PutValue(key, EncodeScalar(value));
  }

  void Update(const std::string& key, bool value) {
    PutValue(key, EncodeBool(value));
  }

  void Update(const std::string& key, float value) {
    PutValue(key, EncodeScalar(value));
  }

  void Update(const std::string& key, const std::string& value) {
    PutValue(key, value);
  }

  bool Get(const std::string& key, int32_t& value) {
    std::string bytes;
    return ReadValue(key, bytes) && DecodeScalar(bytes, value);
  }

  bool Get(const std::string& key, bool& value) {
    std::string bytes;
    return ReadValue(key, bytes) && DecodeBool(bytes, value);
  }

  bool Get(const std::string& key, float& value) {
    std::string bytes;
    return ReadValue(key, bytes) && DecodeScalar(bytes, value);
  }

  bool Get(const std::string& key, std::string& value) {
    return ReadValue(key, value);
  }
};
