#include "PanelServer.hpp"
#include "BilibiliLogin.hpp"
#include "BuffManager.hpp"
#include "GameManager.hpp"
#include "DataManager.hpp"
#include "DisplayScale.hpp"
#include "LAppDefine.hpp"
#include "LAppPal.hpp"
#include "PartStateManager.h"
#include "LAppDelegate.hpp"
#include "Wbi.hpp"
#include "Platform.hpp"
#include "UpdateManager.hpp"
#include "UserStateManager.h"
#include "VoiceChat.hpp"
#include "VoicePlatform.hpp"

#include <cstdlib>
#include <map>
#include <nlohmann/json.hpp>
#include <string_view>

namespace {

constexpr char PassportHost[] = "passport.bilibili.com";

void SetAccountTimeouts(httplib::SSLClient& client) {
  client.set_connection_timeout(std::chrono::seconds(3));
  client.set_read_timeout(std::chrono::seconds(5));
}

// Use the same request identity for QR generation, polling and ticket exchange.
httplib::Result LoginGet(const std::string& host, const std::string& path,
                         const std::string& cookies = {}) {
  httplib::SSLClient client(host, 443);
  SetAccountTimeouts(client);
  // Only BilibiliLogin::Resolve may follow a ticket redirect after checking its host.
  client.set_follow_location(false);
  httplib::Headers headers = {{"User-Agent", BilibiliLogin::UserAgent},
                              {"Referer", "https://passport.bilibili.com/"}};
  if (!cookies.empty()) headers.emplace("Cookie", cookies);
  return client.Get(path, headers);
}

BilibiliLogin::Response LoginResponse(const httplib::Response& response) {
  BilibiliLogin::Response result;
  result.status = response.status;
  result.location = response.get_header_value("Location");
  const auto count = response.get_header_value_count("Set-Cookie");
  for (size_t i = 0; i < count; ++i) {
    result.setCookies.push_back(response.get_header_value("Set-Cookie", i));
  }
  return result;
}

BilibiliLogin::Result ResolveQrLoginCookies(const httplib::Response& poll,
                                           const std::string& loginUrl) {
  return BilibiliLogin::Resolve(LoginResponse(poll), loginUrl,
      [](const std::string& host, const std::string& path,
         const std::string& cookies) -> std::optional<BilibiliLogin::Response> {
        auto response = LoginGet(host, path, cookies);
        if (!response) return std::nullopt;
        return LoginResponse(*response);
      });
}

std::string CookieValue(const std::string& cookies, std::string_view wanted) {
  size_t start = 0;
  while (start < cookies.size()) {
    while (start < cookies.size() &&
           (cookies[start] == ';' || cookies[start] == ' ' ||
            cookies[start] == '\t')) {
      ++start;
    }
    const auto end = cookies.find(';', start);
    const auto pair = cookies.substr(start, end == std::string::npos
                                             ? std::string::npos
                                             : end - start);
    const auto equals = pair.find('=');
    if (equals != std::string::npos && pair.substr(0, equals) == wanted) {
      return pair.substr(equals + 1);
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return {};
}

void LogoutBilibili(const std::string& cookies) {
  const auto csrf = CookieValue(cookies, "bili_jct");
  if (csrf.empty()) {
    LAppPal::PrintLog(LogLevel::Warn, "[PanelServer]bili_jct not found during logout");
    return;
  }
  httplib::SSLClient client(PassportHost, 443);
  SetAccountTimeouts(client);
  client.set_follow_location(true);
  httplib::Headers headers = {{"cookie", cookies}};
  auto resp = client.Post("/login/exit/v2", headers, "biliCSRF=" + csrf,
                          "application/x-www-form-urlencoded");
  if (!resp || resp->status != 200) return;
  try {
    auto json = nlohmann::json::parse(resp->body);
    if (json["code"].get<int>() == 0) {
      LAppPal::PrintLog(LogLevel::Info, "[PanelServer]Logout successed");
    } else {
      LAppPal::PrintLog(LogLevel::Warn, "[PanelServer]Logout failed but still reset cookies");
    }
  } catch (const std::exception&) {
    LAppPal::PrintLog(LogLevel::Error, "[PanelServer]Parse logout failed: %s",
                      resp->body.c_str());
  }
}

std::string DownloadAvatar(const std::string& source) {
  std::string host, path;
  if (!BilibiliLogin::ParseHttpsUrl(source, host, path)) return {};
  httplib::SSLClient client(host, 443);
  SetAccountTimeouts(client);
  // Do not forward login cookies or follow redirects to other hosts.
  httplib::Headers headers = {{"Referer", "https://www.bilibili.com/"}};
  std::string body;
  auto response = client.Get(path, headers, [&body](const char* data, size_t size) {
    if (size > AccountAvatarCache::MaxImageSize - body.size()) return false;
    body.append(data, size);
    return true;
  });
  if (!response || response->status != 200) return {};
  return body;
}

// Voice settings plus the connected microphones and speakers to choose from.
nlohmann::json VoiceSettingsWithDevices() {
  auto settings = DataManager::GetInstance()->GetVoiceSettings();
  const auto devices = Voice::ListAudioDevices();
  const auto list = [](const std::vector<Voice::AudioDevice>& items) {
    auto out = nlohmann::json::array();
    for (const auto& device : items) out.push_back({{"id", device.id}, {"name", device.name}});
    return out;
  };
  settings["audio_devices"] = {{"inputs", list(devices.inputs)}, {"outputs", list(devices.outputs)}};
  return settings;
}

// Guard shared by the voice routes: only the local panel page may call them and
// responses are never cached. expectJson requires a JSON body within limit bytes;
// operations that ignore the request body pass false.
bool LocalRequest(const httplib::Request& req, httplib::Response& res, int port,
                  bool expectJson, size_t limit = 2048) {
  const auto authority = "127.0.0.1:" + std::to_string(port);
  const auto localhost = "localhost:" + std::to_string(port);
  const auto host = req.get_header_value("Host");
  const auto origin = req.get_header_value("Origin");
  if ((host != authority && host != localhost) ||
      (!origin.empty() && origin != "http://" + authority && origin != "http://" + localhost) ||
      (expectJson && (req.get_header_value("Content-Type").find("application/json") != 0 ||
                      req.body.size() > limit))) {
    res.status = 403;
    res.set_content(R"({"error":"请求来源无效"})", "application/json");
    return false;
  }
  res.set_header("Cache-Control", "no-store");
  return true;
}

void JsonError(httplib::Response& res, int status, const std::string& error) {
  res.status = status;
  res.set_content(nlohmann::json{{"error", error}}.dump(), "application/json");
}

void HandleWebViewLog(const httplib::Request& req, httplib::Response& res) {
  if (req.body.size() > 4096) {
    res.status = 413;
    return;
  }
  try {
    const auto json = nlohmann::json::parse(req.body);
    const auto message = json.value("message", std::string{});
    if (message.empty()) {
      res.status = 400;
      return;
    }
    const auto level = json.value("level", std::string{"error"});
    auto logLevel = LogLevel::Error;
    if (level == "debug") logLevel = LogLevel::Debug;
    else if (level == "info") logLevel = LogLevel::Info;
    else if (level == "warn") logLevel = LogLevel::Warn;
    LAppPal::PrintLog(logLevel, "[WebView] %s", message.c_str());
    res.status = 204;
  } catch (const std::exception& e) {
    LAppPal::PrintLog(LogLevel::Warn, "[WebView]Invalid log payload: %s", e.what());
    res.status = 400;
  }
}

void RegisterUpdateRoutes(httplib::Server& server) {
  server.Get("/api/version", [](const httplib::Request&, httplib::Response& res) {
    res.set_header("Cache-Control", "no-store");
    res.set_content(UpdateManager::GetInstance()->Status().dump(), "application/json");
  });
  const auto updateAction = [](auto action) {
    return [action](const httplib::Request& req, httplib::Response& res) {
      // The panel is same-origin. Reject browser requests from other sites.
      const auto origin = req.get_header_value("Origin");
      if (!origin.empty() && origin != "http://127.0.0.1:8053" && origin != "http://localhost:8053") {
        res.status = 403;
        res.set_content(R"({"error":"请求来源无效"})", "application/json");
        return;
      }
      std::string error;
      const bool accepted = (UpdateManager::GetInstance()->*action)(error);
      auto status = UpdateManager::GetInstance()->Status();
      if (!accepted) status["error"] = error;
      res.status = accepted ? 202 : 409;
      res.set_content(status.dump(), "application/json");
    };
  };
  server.Post("/api/update/check", updateAction(&UpdateManager::Check));
  server.Post("/api/update/download", updateAction(&UpdateManager::Download));
  server.Post("/api/update/install", updateAction(&UpdateManager::Install));
}

void SendGameProfile(httplib::Response& res) {
  res.set_content(GameManager::GetInstance()->Snapshot()["profile"].dump(), "application/json");
}

void ApplyProfileAction(httplib::Response& res, const nlohmann::json& action) {
  const auto error = GameManager::GetInstance()->Command(action);
  if (!error.empty()) return JsonError(res, 409, error);
  res.status = 200;
  SendGameProfile(res);
}

void RegisterGameRoutes(httplib::Server& server) {
  server.Post("/api/star", [](const httplib::Request&, httplib::Response& res) {
    ApplyProfileAction(res, {{"type", "star"}});
  });
  server.Post("/api/attr/:attr", [](const httplib::Request& req, httplib::Response& res) {
    ApplyProfileAction(res, {{"type", "attr.buy"}, {"attr", req.path_params.at("attr")}});
  });
  server.Delete("/api/attr/:attr", [](const httplib::Request& req, httplib::Response& res) {
    ApplyProfileAction(res, {{"type", "attr.refund"}, {"attr", req.path_params.at("attr")}});
  });
  server.Get("/api/profile", [](const httplib::Request&, httplib::Response& res) {
    SendGameProfile(res);
  });
  server.Get("/api/achievements", [](const httplib::Request&, httplib::Response& res) {
    try {
      res.set_content(GameManager::GetInstance()->Snapshot()["achievements"].dump(), "application/json");
    } catch (const std::exception& e) {
      LAppPal::PrintLog(LogLevel::Error, "[Achievements]Load failed: %s", e.what());
      JsonError(res, 500, "成就加载失败，请重试");
    }
  });
  server.Get("/api/parts", [](const httplib::Request&, httplib::Response& res) {
    const nlohmann::json parts = PartStateManager::GetInstance()->GetStatus();
    res.set_content(parts.dump(), "application/json");
  });
  server.Post("/api/parts", [](const httplib::Request& req, httplib::Response&) {
    auto json = nlohmann::json::parse(req.body);
    const auto param = json["param"].get<std::string>();
    const auto enable = json["enable"].get<bool>();
    LAppPal::PrintLog(LogLevel::Debug, "POST /api/parts [%s]%d", param.c_str(), enable);
    PartStateManager::GetInstance()->Toggle(param, enable);
  });
  server.Post("/api/clothes/:id", [](const httplib::Request& req, httplib::Response& res) {
    const int id = std::stoi(req.path_params.at("id"));
    LAppPal::PrintLog(LogLevel::Debug, "POST /api/clothes/%d", id);
    if (id < 0 || id > 2) {
      LAppPal::PrintLog(LogLevel::Warn, "[PanelServer]Invalid clothes id");
      res.status = 400;
      return;
    }
    const auto error = GameManager::GetInstance()->Command({{"type", "clothes"}, {"id", id}});
    if (!error.empty()) return JsonError(res, 409, error);
    res.status = 200;
    res.set_content(R"({"success":true})", "application/json");
  });
}

void SendTaskStatus(httplib::Response& res) {
  res.set_content(GameManager::GetInstance()->Snapshot()["tasks"].dump(), "application/json");
}

template <typename MakeCommand>
auto TaskHandler(MakeCommand makeCommand) {
  return [makeCommand](const httplib::Request& req, httplib::Response& res) {
    try {
      const auto error = GameManager::GetInstance()->Command(makeCommand(req));
      if (!error.empty()) return JsonError(res, 409, error);
      SendTaskStatus(res);
    } catch (const std::exception& e) {
      JsonError(res, 400, "任务操作失败，请刷新后重试");
      LAppPal::PrintLog(LogLevel::Warn, "[Tasks]API request failed: %s", e.what());
    }
  };
}

void RegisterTaskRoutes(httplib::Server& server) {
  server.Get("/api/task", [](const httplib::Request&, httplib::Response& res) {
    LAppPal::PrintLog(LogLevel::Debug, "GET /api/task");
    try {
      SendTaskStatus(res);
    } catch (const std::exception& e) {
      res.status = 500;
      res.set_content(e.what(), "text/plain");
      LAppPal::PrintLog(LogLevel::Error, "%s", e.what());
    }
  });

  const auto byId = [](std::string type) {
    return TaskHandler([type](const httplib::Request& req) {
      return nlohmann::json{{"type", type}, {"id", std::stoi(req.path_params.at("id"))}};
    });
  };
  server.Post("/api/task/:id/start", byId("task.start"));
  server.Post("/api/task/:id/queue", byId("task.queue"));
  server.Post("/api/task/:id/cancel", byId("task.cancel"));

  server.Post("/api/task/queue/upgrade", TaskHandler([](const httplib::Request&) {
    return nlohmann::json{{"type", "queue.upgrade"}};
  }));
  server.Delete("/api/task/queue/:entryId", TaskHandler([](const httplib::Request& req) {
    return nlohmann::json{{"type", "queue.remove"}, {"entry_id", std::stoll(req.path_params.at("entryId"))}};
  }));
  server.Post("/api/task/queue/:entryId/move", TaskHandler([](const httplib::Request& req) {
    const auto payload = nlohmann::json::parse(req.body);
    return nlohmann::json{{"type", "queue.move"}, {"entry_id", std::stoll(req.path_params.at("entryId"))},
                          {"direction", payload.at("direction").get<int>()}};
  }));
}

// Voice settings and chat endpoints share the local-request guard and no-store responses.
void RegisterVoiceRoutes(httplib::Server& server, int port) {
  server.Get("/api/config/voice", [](const httplib::Request&, httplib::Response& res) {
    res.set_header("Cache-Control", "no-store");
    res.set_content(VoiceSettingsWithDevices().dump(), "application/json");
  });
  server.Post("/api/config/voice", [port](const httplib::Request& req, httplib::Response& res) {
    if (!LocalRequest(req, res, port, true, 4096)) return;
    try {
      const auto payload = nlohmann::json::parse(req.body);
      std::string error;
      if (!DataManager::GetInstance()->UpdateVoiceSettings(payload, error)) {
        JsonError(res, 400, error);
        return;
      }
      VoiceChat::GetInstance()->ConfigurationChanged();
      if (!DataManager::GetInstance()->Save()) {
        res.status = 500;
        res.set_content(nlohmann::json{{"error", "设置已应用，但无法保存到磁盘，重启后可能丢失。"},
                                       {"applied", VoiceSettingsWithDevices()}}.dump(), "application/json");
        return;
      }
      res.set_content(VoiceSettingsWithDevices().dump(), "application/json");
    } catch (const nlohmann::json::exception&) {
      JsonError(res, 400, "语音设置格式不正确");
    }
  });
  server.Get("/api/voice", [](const httplib::Request&, httplib::Response& res) {
    res.set_header("Cache-Control", "no-store");
    auto status = VoiceChat::GetInstance()->Status();
#ifdef __APPLE__
    status["microphone_permission"] = Voice::MicrophonePermission();
#endif
    res.set_content(status.dump(), "application/json");
  });
#ifdef __APPLE__
  server.Post("/api/voice/microphone-permission", [port](const httplib::Request& req, httplib::Response& res) {
    if (!LocalRequest(req, res, port, true)) return;
    Voice::RequestMicrophonePermission();
    res.set_content("{}", "application/json");
  });
#endif
  // The panel records a new voice shortcut: {active: bool}.
  server.Post("/api/voice/shortcut-recording", [port](const httplib::Request& req, httplib::Response& res) {
    if (!LocalRequest(req, res, port, true)) return;
    const auto payload = nlohmann::json::parse(req.body, nullptr, false);
    if (!payload.is_object() || !payload.contains("active") || !payload["active"].is_boolean()) {
      JsonError(res, 400, "录制状态格式不正确");
      return;
    }
    VoiceChat::GetInstance()->SuspendShortcut(payload["active"].get<bool>());
    res.set_content("{}", "application/json");
  });
  // POST because the request may carry an API key that is not saved yet.
  server.Post("/api/voice/chat-models", [port](const httplib::Request& req, httplib::Response& res) {
    if (!LocalRequest(req, res, port, true, 4096)) return;
    const auto payload = nlohmann::json::parse(req.body, nullptr, false);
    std::string error;
    const auto models = payload.is_object() ? VoiceChat::GetInstance()->ChatModels(payload, error) : nlohmann::json();
    if (!models.is_object()) {
      JsonError(res, 400, error.empty() ? "请求格式不正确" : error);
      return;
    }
    res.set_content(models.dump(), "application/json");
  });
  server.Post("/api/voice/speech-model", [port](const httplib::Request& req, httplib::Response& res) {
    if (!LocalRequest(req, res, port, true)) return;
    const auto payload = nlohmann::json::parse(req.body, nullptr, false);
    std::string error;
    if (!payload.is_object() || !payload.contains("action") || !payload["action"].is_string() ||
        !VoiceChat::GetInstance()->SpeechModelAction(payload["action"].get<std::string>(), error)) {
      JsonError(res, 400, error.empty() ? "模型操作格式不正确" : error);
      return;
    }
    res.set_content(VoiceChat::GetInstance()->SpeechModelStatus().dump(), "application/json");
  });
  server.Post("/api/voice/chat", [port](const httplib::Request& req, httplib::Response& res) {
    if (!LocalRequest(req, res, port, true, 8192)) return;
    const auto payload = nlohmann::json::parse(req.body, nullptr, false);
    std::string error = "消息格式不正确";
    // `speak` (optional, default false) asks for the reply to be read aloud too.
    const bool speak = payload.is_object() && payload.contains("speak") && payload["speak"].is_boolean() &&
        payload["speak"].get<bool>();
    if (!payload.is_object() || !payload.contains("text") || !payload["text"].is_string() ||
        !VoiceChat::GetInstance()->SendText(payload["text"].get<std::string>(), speak, error)) {
      JsonError(res, 400, error);
      return;
    }
    res.set_content(R"({"success":true})", "application/json");
  });
  server.Post("/api/voice/chat/stop", [port](const httplib::Request& req, httplib::Response& res) {
    // The request body is ignored.
    if (!LocalRequest(req, res, port, false)) return;
    VoiceChat::GetInstance()->StopReply();
    res.set_content(R"({"success":true})", "application/json");
  });
  server.Get("/api/voice/history", [](const httplib::Request&, httplib::Response& res) {
    res.set_header("Cache-Control", "no-store");
    res.set_content(VoiceChat::GetInstance()->History().dump(), "application/json");
  });
  server.Delete("/api/voice/history", [port](const httplib::Request& req, httplib::Response& res) {
    // The request body is ignored.
    if (!LocalRequest(req, res, port, false)) return;
    if (!VoiceChat::GetInstance()->ClearHistory()) {
      JsonError(res, 500, "对话记录已清空，但暂时无法保存，重启后可能恢复。");
      return;
    }
    res.set_content(R"({"success":true})", "application/json");
  });
}

void SendCurrentWatchList(httplib::Response& res, UserStateManager& watchers) {
  std::map<std::string, WatchTarget> targets;
  watchers.GetTargetList(targets);
  nlohmann::json watchList;
  for (const auto& entry : targets) {
    const auto& target = entry.second;
    watchList.push_back({{"uid", target.uid}, {"uname", target.uname}});
  }
  res.set_content(nlohmann::json{{"watch_list", watchList}}.dump(), "application/json");
}

void RegisterNotificationRoutes(httplib::Server& server, UserStateManager* watchers) {
  server.Get("/api/config/notify", [watchers](const httplib::Request&, httplib::Response& res) {
    bool dynamic, live, update;
    const auto followList = DataManager::GetInstance()->GetFollowList();
    DataManager::GetInstance()->GetNotify(&dynamic, &live, &update);

    // Unlike PUT and DELETE, GET keeps configured order and unresolved UIDs.
    std::map<std::string, WatchTarget> targets;
    if (watchers) watchers->GetTargetList(targets);
    nlohmann::json watchList;
    for (const auto& uid : followList) {
      watchList.push_back({{"uid", uid}, {"uname", targets[uid].uname}});
    }
    nlohmann::json resp = {{"dynamic", dynamic},
                           {"live", live},
                           {"update", update},
                           {"watch_list", watchList}};
    res.set_content(resp.dump(), "application/json");
  });
  server.Post("/api/config/notify", [](const httplib::Request& req, httplib::Response&) {
    nlohmann::json json = nlohmann::json::parse(req.body);
    DataManager::GetInstance()->UpdateNotify(json.at("dynamic"),
                                             json.at("live"),
                                             json.at("update"));
    LAppDelegate::GetInstance()->DynamicNotify = json.at("dynamic");
    LAppDelegate::GetInstance()->LiveNotify = json.at("live");
    LAppDelegate::GetInstance()->UpdateNotify = json.at("update");
  });
  if (!watchers) {
    const auto unavailable = [](const httplib::Request&, httplib::Response& res) {
      JsonError(res, 503, "通知服务尚未就绪");
    };
    server.Put("/api/config/notify", unavailable);
    server.Delete("/api/config/notify", unavailable);
    return;
  }
  server.Put("/api/config/notify", [watchers](const httplib::Request& req, httplib::Response& res) {
    nlohmann::json json = nlohmann::json::parse(req.body);
    std::string uid = json.at("uid");
    if (uid == "") {
      LAppPal::PrintLog("[PUT /api/config/notify]UID is empty");
      res.status = 400;
    } else {
      watchers->AddWatcher(uid);
      DataManager::GetInstance()->AddFollow(uid);
    }
    SendCurrentWatchList(res, *watchers);
  });
  server.Delete("/api/config/notify", [watchers](const httplib::Request& req, httplib::Response& res) {
    auto json = nlohmann::json::parse(req.body);
    std::string uid = json.at("uid");
    watchers->RemoveWatcher(uid);
    DataManager::GetInstance()->RemoveFollow(uid);
    SendCurrentWatchList(res, *watchers);
  });
}

void RegisterDesktopOpenRoutes(httplib::Server& server) {
  server.Post("/api/config/folder", [](const httplib::Request&, httplib::Response&) {
    Platform::Open(LAppPal::WStringToString(LAppDefine::documentPath));
  });
  server.Post("/api/openlink", [](const httplib::Request& req, httplib::Response&) {
    auto json = nlohmann::json::parse(req.body);
    Platform::Open(json.at("link").get<std::string>());
  });
}

void RegisterConfigRoutes(httplib::Server& server, int port) {
  server.Get("/api/config/audio", [](const httplib::Request&, httplib::Response& res) {
    const nlohmann::json json = DataManager::GetInstance()->GetAudio();
    res.set_content(json.dump(), "application/json");
  });
  RegisterVoiceRoutes(server, port);
  server.Post("/api/config/audio", [](const httplib::Request& req, httplib::Response& res) {
    LAppPal::PrintLog("POST /api/config/audio");
    try {
      auto json = nlohmann::json::parse(req.body);
      DataManager::GetInstance()->UpdateAudio(json.get<AudioSettings>());
      res.status = DataManager::GetInstance()->Save() ? 200 : 500;
    } catch (nlohmann::json::exception& e) {
      LAppPal::PrintLog("json parse error: %s", e.what());
      res.status = 400;
    }
  });

  server.Get("/api/config/display", [](const httplib::Request&, httplib::Response& res) {
    bool green = LAppDelegate::GetInstance()->Green;
    bool limit = LAppDelegate::GetInstance()->isLimit;
    nlohmann::json resp = {{"green", green},
                           {"limit", limit},
                           {"scale", LAppDelegate::GetInstance()->GetScale()}};
    res.set_content(resp.dump(), "application/json");
  });
  server.Post("/api/config/display", [](const httplib::Request& req, httplib::Response& res) {
    LAppPal::PrintLog("POST /api/config/display");
    try {
      const auto json = nlohmann::json::parse(req.body);
      if (!json.at("scale").is_number() || !DisplayScale::Valid(json.at("scale").get<double>())) {
        res.status = 400;
        res.set_content(R"({"error":"角色缩放需在 0.1 到 3 倍之间"})", "application/json");
        return;
      }
      const bool green = json.at("green").get<bool>();
      const bool limit = json.at("limit").get<bool>();
      auto* app = LAppDelegate::GetInstance();
      app->SetGreen(green);
      app->SetLimit(limit);
      app->SetScale(json.at("scale"));
      res.status = app->SaveSettings() ? 200 : 500;
    } catch (nlohmann::json::exception& e) {
      LAppPal::PrintLog("json parse error: %s", e.what());
      res.status = 400;
    }
  });

  server.Get("/api/config/other", [](const httplib::Request&, httplib::Response& res) {
    nlohmann::json resp;
    resp["track"] = DataManager::GetInstance()->IsTracking();
    resp["dropfile"] = DataManager::GetInstance()->GetDropFile();
    res.set_content(resp.dump(), "application/json");
  });
  server.Post("/api/config/other", [](const httplib::Request& req, httplib::Response& res) {
    auto json = nlohmann::json::parse(req.body);
    DataManager::GetInstance()->IsTracking(json.at("track"));
    DataManager::GetInstance()->UpdateDropFile(json.at("dropfile"));
    res.status = DataManager::GetInstance()->Save() ? 200 : 500;
  });

  server.Get("/api/config/shortcut", [](const httplib::Request&, httplib::Response& res) {
    nlohmann::json shortcuts;
    auto dm = DataManager::GetInstance();
    for (int i = 0; i < 4; i++) {
      const auto prefix = "shortcut." + std::to_string(i);
      shortcuts.push_back({{"type", dm->GetWithDefault(prefix + ".type", 3)},
                           {"param", dm->GetWithDefault(prefix + ".param", "")}});
    }
    res.set_content(shortcuts.dump(), "application/json");
  });
  server.Post("/api/config/shortcut/:id", [](const httplib::Request& req, httplib::Response&) {
    std::string id = req.path_params.at("id");
    auto json = nlohmann::json::parse(req.body);
    auto dm = DataManager::GetInstance();
    dm->SetRaw("shortcut." + id + ".type", json.at("type").get<int>());
    dm->SetRaw<std::string>("shortcut." + id + ".param", json.at("param").get<std::string>());
  });
}

void RegisterBrowseAndSnapshotRoutes(httplib::Server& server) {
  server.Get("/api/dialog/browse/:type", [](const httplib::Request& req, httplib::Response& res) {
    const auto& type = req.path_params.at("type");
    std::wstring path;
    bool success = false;
    if (type == "file") {
      success = LAppPal::BrowseFile(path);
    } else if (type == "folder") {
      success = LAppPal::BrowseFolder(path);
    }
    nlohmann::json response = {{"success", success}};
    if (success) response["path"] = LAppPal::WStringToString(path);
    res.set_content(response.dump(), "application/json");
  });
  server.Post("/api/snapshot", [](const httplib::Request&, httplib::Response&) {
    LAppDelegate::GetInstance()->Snapshot();
  });
}

}  // namespace

void PanelServer::Start(UserStateManager* watchers) {
  worker_ = std::thread(&PanelServer::doServe, this, watchers);
  // Wait for listen() to start or fail before opening the panel or calling Stop().
  server->wait_until_ready();
}

void PanelServer::Stop() {
  _stopping = true;
  server->stop();
  _cv.notify_all();
  if (worker_.joinable()) worker_.join();
}

bool PanelServer::DataSinkHandle(httplib::DataSink &sink, uint64_t& cursor) {
  std::unique_lock<std::mutex> lock(_mtx);
  _cv.wait_for(lock, std::chrono::seconds(10), [&] { return _stopping || _messageId != cursor; });
  if (_stopping) return false;
  std::string message;
  for (const auto& [id, event] : _messages) if (id > cursor) message += event;
  cursor = _messageId;
  if (message.empty()) message = ": keepalive\n\n";
  lock.unlock();
  return sink.write(message.c_str(), message.size());
}

void PanelServer::Notify(const std::string &message) {
  std::lock_guard<std::mutex> lock(_mtx);
  // A task can unlock several achievements, then immediately send UPDATE.
  // Retain recent events so the refresh cannot overwrite the unlock notice.
  _messages.emplace_back(++_messageId, "data: " + message + "\n\n");
  if (_messages.size() > 64) _messages.pop_front();
  _cv.notify_all();
}

void PanelServer::initSSE() {
  // client send a request and wait for response
  // if any message is sent to the client, the client will wait for response
  // again so we get a connection to notify the client
  server->Get("/api/sse", [this](const httplib::Request &req,
                                 httplib::Response &res) {
    LAppPal::PrintLog(LogLevel::Debug, "GET /api/sse");
    uint64_t cursor;
    {
      std::lock_guard<std::mutex> lock(_mtx);
      cursor = _messageId;
    }
    res.set_chunked_content_provider(
        "text/event-stream", [this, cursor](size_t /*offset*/, httplib::DataSink &sink) mutable {
          // this will block until server wants to send message
          return DataSinkHandle(sink, cursor);
        });
  });
}

void PanelServer::doServe(UserStateManager* watchers) {
  int port = 8053;
  // A smoke test can run beside the user's app with an isolated profile/port.
  if (std::getenv("JPET_SMOKE_TEST")) {
    if (const auto* testPort = std::getenv("JPET_SMOKE_PORT")) {
      char* end = nullptr;
      const auto parsed = std::strtol(testPort, &end, 10);
      if (*testPort && !*end && parsed > 0 && parsed <= 65535) port = static_cast<int>(parsed);
    }
  }
  server->set_base_dir("resources/panel/dist");
  server->Post("/api/log", HandleWebViewLog);
  RegisterGameRoutes(*server);
  RegisterTaskRoutes(*server);
  RegisterDesktopOpenRoutes(*server);
  RegisterConfigRoutes(*server, port);
  RegisterNotificationRoutes(*server, watchers);
  RegisterBrowseAndSnapshotRoutes(*server);
  RegisterUpdateRoutes(*server);

  registerAccountRoutes();
  registerAvatarRoute();
  registerQrRoutes();
  initSSE();
  server->listen("127.0.0.1", port);
  LAppPal::PrintLog(LogLevel::Info, "[PanelServer]Worker exit");
}

void PanelServer::registerAccountRoutes() {
  server->Delete("/api/account", [this](const httplib::Request&, httplib::Response& res) {
    auto* dm = DataManager::GetInstance();
    const auto cookies = dm->GetWithDefault("cookies", "");
    dm->SetRaw("cookies", std::string{});
    dm->SetRaw("uid", std::string{});
    LogoutBilibili(cookies);
    avatarCache_.ClearAccount();
    BuffManager::GetInstance()->Update();
    res.set_content(R"({"success":true})", "application/json");
  });

  server->Get("/api/account", [this](const httplib::Request&, httplib::Response& res) {
    auto* dm = DataManager::GetInstance();
    const auto cookies = dm->GetWithDefault("cookies", "");
    nlohmann::json resp_json = {{"login", false}, {"info", nlohmann::json::object()}};
    if (cookies.empty()) {
      avatarCache_.ClearAccount();
      res.set_content(resp_json.dump(), "application/json");
      return;
    }

    httplib::Headers headers = {
        {"cookie", cookies},
        {"user-agent",
         "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, "
         "like Gecko) Chrome/128.0.0.0 Safari/537.36"}};
    // nav is the authoritative login check and supplies the current UID.
    // Do not infer account state from the presence of a cookie string.
    httplib::SSLClient client("api.bilibili.com", 443);
    SetAccountTimeouts(client);
    auto resp = client.Get("/x/web-interface/nav", headers);
    if (resp && resp->status == 200) {
      try {
        auto json = nlohmann::json::parse(resp->body);
        const auto& data = json.at("data");
        const bool loggedIn = json.at("code").get<int>() == 0 &&
                              data.at("isLogin").get<bool>();
        if (loggedIn && data.contains("mid") && !data.at("mid").is_null() &&
            data.at("mid").get<long long>() > 0) {
          const auto uid = std::to_string(data.at("mid").get<long long>());
          dm->SetRaw("uid", uid);
          dm->SetRaw("uname", data.value("uname", std::string{"用户 "} + uid));
          resp_json["login"] = true;
          resp_json["info"]["uname"] =
              data.value("uname", std::string{});
          resp_json["info"]["uid"] = uid;
          resp_json["info"]["avatar"] =
              avatarCache_.SetAccount(uid, data.value("face", std::string{}));
          resp_json["info"]["level"] = BuffManager::GetInstance()->MedalLevel();
        } else {
          avatarCache_.ClearAccount();
          dm->SetRaw("uid", std::string{});
        }
        res.set_content(resp_json.dump(), "application/json");
        return;
      } catch (const std::exception &e) {
        LAppPal::PrintLog("[PanelServer]Parse account nav failed: %s", e.what());
      }
    }
    res.status = 502;
    resp_json["error"] = "账号信息服务暂时不可用";
    res.set_content(resp_json.dump(), "application/json");
  });
}

void PanelServer::registerAvatarRoute() {
  server->Get("/api/account/avatar", [this](const httplib::Request& req, httplib::Response& res) {
    if (!req.has_param("uid") || !req.has_param("v")) {
      res.set_header("Cache-Control", "no-store");
      res.status = 400;
      return;
    }
    const auto directory = std::filesystem::path(LAppDefine::documentPath) /
                           "cache" / "avatars";
    auto image = avatarCache_.Get(req.get_param_value("uid"), req.get_param_value("v"),
                                  directory, DownloadAvatar);
    if (image.body.empty()) {
      res.set_header("Cache-Control", "no-store");
      res.status = 404;
      return;
    }
    res.set_header("Cache-Control", "private, max-age=86400, immutable");
    res.set_header("X-Content-Type-Options", "nosniff");
    res.set_content(std::move(image.body), image.contentType);
  });
}

void PanelServer::registerQrRoutes() {
  server->Get("/api/account/qr", [](const httplib::Request&, httplib::Response& res) {
    auto resp = LoginGet(PassportHost, "/x/passport-login/web/qrcode/generate");
    if (resp && resp->status == 200) {
      try {
        const auto json = nlohmann::json::parse(resp->body);
        const auto& data = json.at("data");
        const auto qrKey = data.at("qrcode_key").get<std::string>();
        nlohmann::json result = {{"url", data.at("url")}, {"key", qrKey}};
        res.set_content(result.dump(), "application/json");
        return;
      } catch (const std::exception& e) {
        LAppPal::PrintLog(LogLevel::Warn,
                          "[PanelServer]Parse QR generate failed: %s", e.what());
      }
    }
    if (resp) {
      LAppPal::PrintLog(LogLevel::Warn, "[PanelServer]Get QrCode failed %d", resp->status);
    } else {
      LAppPal::PrintLog(LogLevel::Warn, "[PanelServer]Get QrCode failed");
    }
    JsonError(res, 502, "登录服务暂时不可用");
  });

  server->Get("/api/account/qr-status", [](const httplib::Request& req, httplib::Response& res) {
    nlohmann::json resp_json = {{"success", false}};
    const auto qrKey = req.get_param_value("qrcode_key");
    if (qrKey.empty()) {
      res.status = 400;
      resp_json["error"] = "二维码尚未生成";
      res.set_content(resp_json.dump(), "application/json");
      return;
    }
    auto resp = LoginGet(PassportHost, "/x/passport-login/web/qrcode/poll?qrcode_key=" + qrKey);
    if (!resp || resp->status != 200) {
      res.status = 502;
      resp_json["error"] = "登录服务暂时不可用";
      res.set_content(resp_json.dump(), "application/json");
      return;
    }
    try {
      const auto json = nlohmann::json::parse(resp->body);
      const auto& data = json.at("data");
      const int code = data.at("code").get<int>();
      resp_json["code"] = code;
      if (code == 0) {
        // A complete poll response needs no ticket URL or second request.
        const auto url = data.contains("url") && data.at("url").is_string()
                             ? data.at("url").get<std::string>() : std::string{};
        const auto login = ResolveQrLoginCookies(*resp, url);
        if (!login.error.empty()) {
          LAppPal::PrintLog(LogLevel::Warn, "[PanelServer]QR login failed: %s",
                            login.error.c_str());
          res.status = 502;
          resp_json["error"] = "登录成功但未获得完整账号凭据";
        } else {
          auto* dm = DataManager::GetInstance();
          dm->SetRaw("cookies", BilibiliLogin::CookieHeader(login.cookies));
          dm->SetRaw("uid", login.cookies.at("DedeUserID"));
          resp_json["success"] = true;
          BuffManager::GetInstance()->Update();
        }
      }
    } catch (const std::exception& e) {
      res.status = 502;
      resp_json["success"] = false;
      resp_json["error"] = "登录响应格式错误";
      LAppPal::PrintLog(LogLevel::Warn,
                        "[PanelServer]Parse QR status failed: %s", e.what());
    }
    res.set_content(resp_json.dump(), "application/json");
  });
}
