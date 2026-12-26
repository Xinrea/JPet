#include "DataManager.hpp"

#include "DisplayScale.hpp"
#include "LAppDefine.hpp"
#include "LAppPal.hpp"
#include "PanelServer.hpp"
#include "VoicePlatform.hpp"
#include "VoiceCascade.hpp"
#include "VoiceCommon.hpp"
#include "VoiceShortcut.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>

bool DataManager::init() {
  const std::wstring configPath = LAppDefine::documentPath + L"/jpet.toml";
  // check file existence
  if (!std::filesystem::exists(std::filesystem::path(configPath))) {
    // create a new config file
    std::ofstream file{std::filesystem::path(configPath)};
    if (!file.is_open()) {
      LAppPal::PrintLog(LogLevel::Error, L"Failed to create config file: %ls", configPath.c_str());
      return false;
    }
    file.close();
    // initialize with default values
    LAppPal::PrintLog(LogLevel::Info, L"Created config file: %ls",
                      configPath.c_str());
  } else {
    try {
      data = toml::parse_file(LAppPal::WStringToString(configPath));
    } catch (const toml::parse_error& err) {
      LAppPal::PrintLog("Failed to parse config file: %s", err.what());
      return false;
    }
  }

  NormalizeConfig();
  const std::wstring oldDataPath = LAppDefine::documentPath + L"/jpet.dat";
  // initialize game data
  gameData = std::make_shared<GameData>(oldDataPath);
  if (!gameData->Initialized()) {
    LAppPal::PrintLog(LogLevel::Error, "[DataManager]Failed to initialize GameData");
    return false;
  }
  return true;
}

DataManager::DataManager() {
  if (!init()) {
    LAppPal::PrintLog(LogLevel::Error, "Failed to initialize DataManager");
    throw std::runtime_error("Failed to initialize DataManager");
  }
}

DataManager* DataManager::GetInstance() {
  static DataManager instance;
  return &instance;
}

void DataManager::GetWindowPos(int* x, int* y) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  // get x,y from data
  if (!data.contains("window")) {
    // update x,y in data
    data.insert_or_assign("window", toml::table{{"x", 0}, {"y", 0}});
    return;
  }
  *x = GetConfig("window", "x", 0);
  *y = GetConfig("window", "y", 0);
}

void DataManager::UpdateWindowPos(int x, int y) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  // update x,y in data
  data.insert_or_assign("window", toml::table{{"x", x}, {"y", y}});
}

AudioSettings DataManager::GetAudio() {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  // Fields missing from older config files keep their defaults.
  AudioSettings audio;
  const auto percent = [&](const char* key, int value) { return std::clamp(GetConfig("audio", key, value), 0, 100); };
  audio.volume = percent("volume", audio.volume);
  audio.mute = GetConfig("audio", "mute", audio.mute);
  audio.touch_volume = percent("touch_volume", audio.touch_volume);
  audio.touch_audio = GetConfig("audio", "touch_audio", audio.touch_audio);
  audio.idle_volume = percent("idle_volume", audio.idle_volume);
  audio.idle_audio = GetConfig("audio", "idle_audio", audio.idle_audio);
  return audio;
}

void DataManager::UpdateAudio(const AudioSettings& audio) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  data.insert_or_assign("audio", toml::table{{"volume", audio.volume},
                                             {"mute", audio.mute},
                                             {"touch_volume", audio.touch_volume},
                                             {"touch_audio", audio.touch_audio},
                                             {"idle_volume", audio.idle_volume},
                                             {"idle_audio", audio.idle_audio}});
}

void DataManager::GetDisplay(float* scale, bool* green, bool* rateLimit) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  if (!data.contains("display")) {
    // update scale, green, rateLimit in data
    data.insert_or_assign(
        "display",
        toml::table{{"scale", 1.0f}, {"green", false}, {"rateLimit", false}});
    return;
  }
  // get scale, green, rateLimit from data
  *scale = DisplayScale::FromConfig(GetConfig("display", "scale", 1.0f));
  *green = GetConfig("display", "green", false);
  *rateLimit = GetConfig("display", "rateLimit", false);
}

nlohmann::json DataManager::GetVoiceSettings() {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  // Fall back to defaults when a saved value is no longer valid or offered.
  auto chatProvider = GetConfig<std::string>("voice", "chat_provider", "");
  auto chatModel = GetConfig<std::string>("voice", "chat_model", "");
  auto chatUrl = GetConfig<std::string>("voice", "chat_base_url", "");
  if (!chatUrl.empty() && !Voice::ValidChatBaseUrl(chatUrl)) chatUrl.clear();
  auto chatKeys = nlohmann::json::object();
  for (const auto& provider : Voice::ChatProviders())
    chatKeys[provider.id] = GetConfig<bool>("voice", std::string("chat_key_") + provider.id, false);
  if (!VoiceTable().contains("chat_provider")) {
    // Before chat services: a custom endpoint is now a third-party service with
    // the same key; Bailian chat (no endpoint) has no counterpart.
    chatProvider = chatUrl.empty() ? "" : "thirdparty";
    if (chatUrl.empty()) chatModel.clear();
    chatKeys["thirdparty"] = !chatUrl.empty() && GetConfig<bool>("voice", "has_chat_api_key", false);
  }
  if (!Voice::FindChatProvider(chatProvider) || (chatProvider == "thirdparty" && chatUrl.empty())) chatProvider.clear();
  if (!Voice::ValidChatModel(chatModel)) chatModel.clear();
  const auto contextDefault = Voice::kDefaultChatContextWindow;
  const auto* savedContextWindow = VoiceTable()["chat_context_window"].as_integer();
  const auto chatContextWindow = savedContextWindow ?
      Voice::ParseChatContextWindow(savedContextWindow->get()).value_or(contextDefault) : contextDefault;
  auto providers = nlohmann::json::array();
  for (const auto& provider : Voice::ChatProviders())
    providers.push_back({{"id", provider.id}, {"name", provider.name}, {"base_url", provider.baseUrl}});
  auto inputMode = GetConfig<std::string>("voice", "input_mode", "toggle");
  if (inputMode != "hold") inputMode = "toggle";
  const auto shortcut = Voice::SavedShortcut(GetConfig<std::string>("voice", "shortcut", ""));
  auto inputDevice = GetConfig<std::string>("voice", "input_device", "");
  if (!Voice::ValidAudioDeviceId(inputDevice)) inputDevice.clear();
  auto outputDevice = GetConfig<std::string>("voice", "output_device", "");
  if (!Voice::ValidAudioDeviceId(outputDevice)) outputDevice.clear();
  return {{"input_mode", inputMode}, {"shortcut", shortcut.Code()}, {"shortcut_name", shortcut.Name()},
          {"shortcut_default", shortcut.Code() == Voice::DefaultShortcut().Code()},
          {"input_device", inputDevice}, {"output_device", outputDevice},
          {"chat_provider", chatProvider}, {"chat_model", chatModel}, {"chat_base_url", chatUrl},
          // Whether the model reads images, i.e. may be offered view_desktop.
          {"chat_vision", !chatModel.empty() && GetConfig<bool>("voice", "chat_vision", false)},
          {"chat_context_window", chatContextWindow},
          {"chat_keys", chatKeys}, {"chat_providers", providers}};
}

nlohmann::json DataManager::LoadVoiceHistory() {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  return nlohmann::json::parse(GetWithDefault("voice.history", std::string{}), nullptr, false);
}

void DataManager::SaveVoiceHistory(const nlohmann::json& history) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  gameData->UpdateBatch({}, {{"voice.history", history.dump()}});
}

namespace {
bool ReadVoiceText(const nlohmann::json& payload, const char* key, const std::string& fallback, std::string& value) {
  const auto field = payload.find(key);
  if (field == payload.end()) { value = fallback; return true; }
  if (!field->is_string()) return false;
  value = Voice::Trim(field->get_ref<const std::string&>());
  return true;
}

struct ChatSettingsUpdate {
  std::string provider, model, baseUrl;
  bool vision;
  size_t contextWindow;
  bool updateKey;
  std::string key;
};

bool ParseChatSettingsUpdate(const nlohmann::json& payload, const nlohmann::json& current,
                             ChatSettingsUpdate& chat, std::string& error) {
  const auto& savedProvider = current.at("chat_provider").get_ref<const std::string&>();
  const auto& savedModel = current.at("chat_model").get_ref<const std::string&>();
  const auto& savedUrl = current.at("chat_base_url").get_ref<const std::string&>();
  if (!ReadVoiceText(payload, "chat_provider", savedProvider, chat.provider) ||
      (!chat.provider.empty() && !Voice::FindChatProvider(chat.provider))) {
    error = "请选择大模型服务";
    return false;
  }
  // A different service must supply its own model. Only third-party services keep a URL.
  const bool providerChanged = chat.provider != savedProvider;
  if (!ReadVoiceText(payload, "chat_model", providerChanged ? "" : savedModel, chat.model) ||
      (!chat.model.empty() && !Voice::ValidChatModel(chat.model))) {
    error = "请选择有效的模型";
    return false;
  }
  if (!ReadVoiceText(payload, "chat_base_url", savedUrl, chat.baseUrl) ||
      (!chat.baseUrl.empty() && !Voice::ValidChatBaseUrl(chat.baseUrl))) {
    error = "接口地址需以 https:// 开头（本机地址可用 http://），且不能包含账号信息";
    return false;
  }
  const bool thirdParty = chat.provider == "thirdparty";
  if (!thirdParty) chat.baseUrl.clear();
  else if (chat.baseUrl.empty()) { error = "请填写第三方服务的 OpenAI 兼容接口地址"; return false; }

  // Unless explicitly supplied, vision follows the model id; capacity also depends on the endpoint.
  const bool modelChanged = chat.model != savedModel;
  const bool urlChanged = chat.baseUrl != savedUrl;
  if (const auto vision = payload.find("chat_vision"); vision != payload.end()) {
    if (!vision->is_boolean()) { error = "请选择模型是否支持图片输入"; return false; }
    chat.vision = vision->get<bool>();
  } else {
    chat.vision = !modelChanged && current.at("chat_vision").get<bool>();
  }
  if (const auto window = payload.find("chat_context_window"); window != payload.end()) {
    const auto capacity = Voice::ParseChatContextWindow(*window);
    if (!capacity) { error = "上下文窗口需为 4096 至 10000000 之间的整数（token）"; return false; }
    chat.contextWindow = *capacity;
  } else {
    chat.contextWindow = providerChanged || modelChanged || urlChanged
        ? Voice::kDefaultChatContextWindow : current.at("chat_context_window").get<size_t>();
  }

  // Keys are write-only. An explicit clear takes precedence over a supplied key.
  const bool clearKey = payload.value("clear_chat_api_key", false);
  chat.updateKey = clearKey || payload.contains("chat_api_key");
  if (clearKey) chat.key.clear();
  else if (chat.updateKey && (!ReadVoiceText(payload, "chat_api_key", "", chat.key) ||
                              (!chat.key.empty() && !Voice::ValidApiKey(chat.key)))) {
    error = "大模型 API Key 格式不正确，请检查是否包含空格";
    return false;
  }
  if (chat.updateKey && chat.provider.empty()) { error = "请先选择大模型服务"; return false; }
  // The third-party credential slot is shared by all custom endpoints. Never
  // associate a saved key with a different URL just by editing the settings.
  if (thirdParty && current["chat_keys"].at("thirdparty").get<bool>() && urlChanged && !chat.updateKey) {
    error = "修改第三方接口地址后，请重新填写 API Key";
    return false;
  }
  return true;
}
}  // namespace

bool DataManager::UpdateVoiceSettings(const nlohmann::json& payload, std::string& error) {
  if (!payload.is_object()) { error = "语音设置格式不正确"; return false; }
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  const auto current = GetVoiceSettings();
  const auto text = [&](const char* key, std::string& value) {
    return ReadVoiceText(payload, key, current.at(key).get_ref<const std::string&>(), value);
  };
  std::string inputMode, shortcutText, inputDevice, outputDevice;
  if (!text("input_mode", inputMode) || (inputMode != "toggle" && inputMode != "hold")) {
    error = "请选择开关或按住的快捷键方式";
    return false;
  }
  // A recorded combination such as "ControlLeft+Space"; empty restores the default.
  if (!text("shortcut", shortcutText)) { error = "请重新录制语音对话的快捷键"; return false; }
  const auto shortcut = Voice::ParseShortcut(shortcutText, error);
  if (!shortcut) return false;
  // Not checked against connected devices: an unplugged device stays selected
  // and the default is used until it returns.
  if (!text("input_device", inputDevice) || !Voice::ValidAudioDeviceId(inputDevice) ||
      !text("output_device", outputDevice) || !Voice::ValidAudioDeviceId(outputDevice)) {
    error = "请重新选择麦克风和扬声器";
    return false;
  }
  ChatSettingsUpdate chat{};
  if (!ParseChatSettingsUpdate(payload, current, chat, error)) return false;

  const auto profile = LAppPal::WStringToString(LAppDefine::documentPath);
  if (chat.updateKey && !Voice::SaveChatApiKey(profile, chat.provider, chat.key, error)) return false;
  auto& table = VoiceTable();
  // Settings of the removed Omni engine, JPet Server provider, CosyVoice
  // synthesis, single custom chat key and Bailian search/vision key.
  if (table["has_api_key"].value_or(false)) Voice::RemoveLegacyApiKey(profile);
  for (const auto* legacy : {"provider", "model", "voice", "engine", "stt", "tts_model", "tts_voice", "has_chat_api_key",
                             "workspace_id", "has_api_key"})
    table.erase(legacy);
  table.insert_or_assign("input_mode", inputMode);
  // The default stays empty, so it follows the platform (Option on macOS, Ctrl on Windows).
  table.insert_or_assign("shortcut", shortcut->Code() == Voice::DefaultShortcut().Code() ? "" : shortcut->Code());
  table.insert_or_assign("input_device", inputDevice);
  table.insert_or_assign("output_device", outputDevice);
  table.insert_or_assign("chat_provider", chat.provider);
  table.insert_or_assign("chat_model", chat.model);
  table.insert_or_assign("chat_base_url", chat.baseUrl);
  table.insert_or_assign("chat_vision", chat.vision);
  table.insert_or_assign("chat_context_window", static_cast<int64_t>(chat.contextWindow));
  for (const auto& provider : Voice::ChatProviders())
    table.insert_or_assign(std::string("chat_key_") + provider.id, current["chat_keys"].value(provider.id, false));
  if (chat.updateKey) table.insert_or_assign("chat_key_" + chat.provider, !chat.key.empty());
  return true;
}

toml::table& DataManager::VoiceTable() {
  if (!data["voice"].is_table()) data.insert_or_assign("voice", toml::table{});
  return *data["voice"].as_table();
}

void DataManager::UpdateDisplay(float scale, bool green, bool rateLimit) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  // update scale, green, rateLimit in data
  data.insert_or_assign("display", toml::table{{"scale", scale},
                                               {"green", green},
                                               {"rateLimit", rateLimit}});
}

bool DataManager::GetDropFile() {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  if (!data.contains("other")) {
    data.insert_or_assign("other", toml::table{});
    return true;
  }
  auto other = data.at("other").as_table();
  if (!other->contains("dropfile")) {
    other->insert("dropfile", true);
    return true;
  }
  return GetConfig("other", "dropfile", true);
}

void DataManager::UpdateDropFile(bool enable) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  if (!data.contains("other")) {
    data.insert_or_assign("other", toml::table{});
  }
  auto other = data.at("other").as_table();
  other->insert_or_assign("dropfile", enable);
}

bool DataManager::IsTracking() {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  if (!data.contains("other")) {
    data.insert_or_assign("other", toml::table{});
    return true;
  }
  auto other = data.at("other").as_table();
  if (!other->contains("track")) {
    other->insert("track", true);
    return true;
  }
  return GetConfig("other", "track", true);
}

void DataManager::IsTracking(bool enable) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  if (!data.contains("other")) {
    data.insert_or_assign("other", toml::table{});
  }
  auto other = data.at("other").as_table();
  other->insert_or_assign("track", enable);
}

// Valid TOML can still have the wrong shape. Repair only known sections,
// before exposing the settings to the render, panel and voice threads.
void DataManager::NormalizeConfig() {
  for (const char* section : {"window", "display", "audio", "other", "voice", "notify"}) {
    if (data.contains(section) && !data[section].is_table()) data.erase(section);
  }
  data.insert("notify", toml::table{});
  auto& notify = *data["notify"].as_table();
  notify.insert("dynamic", true);
  notify.insert("live", true);
  notify.insert("update", true);
  if (!notify["followList"].is_array()) notify.insert_or_assign("followList", toml::array{});
  auto& list = *notify["followList"].as_array();
  for (auto it = list.begin(); it != list.end();) {
    if (it->is_string()) ++it;
    else it = list.erase(it);
  }
}

void DataManager::GetNotify(bool *dynamic, bool *live, bool *update) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  *dynamic = GetConfig("notify", "dynamic", true);
  *live = GetConfig("notify", "live", true);
  *update = GetConfig("notify", "update", true);
}

void DataManager::UpdateNotify(bool dynamic, bool live, bool update) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  auto notifyTable = data.at("notify").as_table();
  notifyTable->insert_or_assign("dynamic", dynamic);
  notifyTable->insert_or_assign("live", live);
  notifyTable->insert_or_assign("update", update);
}

std::vector<std::string> DataManager::GetFollowList() {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  std::vector<std::string> ret;
  auto notifyTable = data.at("notify").as_table();
  auto& followListArray = *notifyTable->get_as<toml::array>("followList");
  for (const auto& follow : followListArray) {
    ret.push_back(follow.as_string()->get());
  }
  return ret;
}

void DataManager::AddFollow(const std::string& uid) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  auto notifyTable = data.at("notify").as_table();
  auto& followListArray = *notifyTable->get_as<toml::array>("followList");
  // check exist
  for (const auto& follow : followListArray) {
    if (follow.as_string()->get() == uid) {
      return;
    }
  }
  followListArray.push_back(uid);
}

void DataManager::RemoveFollow(const std::string& uid) {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  auto notifyTable = data.at("notify").as_table();
  auto& followListArray = *notifyTable->get_as<toml::array>("followList");
  auto iter = followListArray.cbegin();
  for (;iter != followListArray.cend();) {
    if (iter->as_string()->get() == uid) {
      iter = followListArray.erase(iter);
    } else {
      iter++;
    }
  }
}

bool DataManager::Save() {
  std::lock_guard<std::recursive_mutex> lock(gameMutex);
  namespace fs = std::filesystem;
  const auto directory = fs::path(LAppDefine::documentPath);
  // Never truncate the last readable config. Keep the temporary file on the
  // same filesystem so rename replaces the old file in a single operation.
  const auto temporary = directory /
      ("jpet.toml." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp");
  try {
    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(temporary);
#ifdef __APPLE__
    fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_write);
#endif
    file << data;
    file.close();  // A buffered write can fail here, e.g. when the disk is full.
    fs::rename(temporary, directory / "jpet.toml");
    return true;
  } catch (const std::exception&) {
    std::error_code ignored;
    fs::remove(temporary, ignored);
    LAppPal::PrintLog(LogLevel::Error, "Failed to save jpet.toml; keeping the previous file");
    return false;
  }
}

int DataManager::GetWithDefault(const std::string& key, int default_value) {
  int value = 0;
  if (gameData->Get(key, value)) {
    return value;
  }
  return default_value;
}

float DataManager::GetWithDefault(const std::string& key, float default_value) {
  float value = 0;
  if (gameData->Get(key, value)) {
    return value;
  }
  return default_value;
}

std::string DataManager::GetWithDefault(const std::string& key, const std::string& default_value) {
  std::string value = default_value;
  if (gameData->Get(key, value)) {
    return value;
  }
  return default_value;
}

std::vector<int> DataManager::TaskStatus(int id) {
  std::vector<int> status_vec;
  int start_time = 0;
  int end_time = 0;
  int success = 0;
  int status = 0;
  int cost_snapshot = 0;
  gameData->Get("task." + std::to_string(id) + ".start_time", start_time);
  gameData->Get("task." + std::to_string(id) + ".end_time", end_time);
  gameData->Get("task." + std::to_string(id) + ".success", success);
  gameData->Get("task." + std::to_string(id) + ".status", status);
  gameData->Get("task." + std::to_string(id) + ".cost_snapshot", cost_snapshot);
  status_vec.push_back(start_time);
  status_vec.push_back(end_time);
  status_vec.push_back(success);
  status_vec.push_back(status);
  status_vec.push_back(cost_snapshot);
  return status_vec;
}
