#include "WinToastEventHandler.h"

#ifndef __APPLE__
#include <Windows.h>
#include <shellapi.h>
#include <mutex>

#include "LAppPal.hpp"

namespace {
struct PanelEvents {
  std::mutex mutex;
  std::vector<std::string> pending;
};

PanelEvents& GetPanelEvents() {
  // WinToast callbacks can outlive the UI loop and static destructors.
  static auto* events = new PanelEvents;
  return *events;
}
}  // namespace

WinToastEventHandler::WinToastEventHandler(std::string u) { url = u; }

std::vector<std::string> WinToastEventHandler::PollPanelEvents() {
  auto& events = GetPanelEvents();
  std::lock_guard<std::mutex> lock(events.mutex);
  std::vector<std::string> result;
  result.swap(events.pending);
  return result;
}

void WinToastEventHandler::toastActivated() const {
  if (url.empty()) {
    return;
  }
  if (url == "TASK_COMPLETE" || url == "SOFTWARE_UPDATE") {
    auto& events = GetPanelEvents();
    std::lock_guard<std::mutex> lock(events.mutex);
    events.pending.emplace_back(url == "TASK_COMPLETE" ? "OPEN_TASKS" : "SOFTWARE_UPDATE");
    return;
  }
  std::wstring w_url = LAppPal::StringToWString(url);
  ShellExecute(NULL, L"open", w_url.c_str(), NULL, NULL, SW_SHOWNORMAL);
}

void WinToastEventHandler::toastActivated(int actionIndex) const {}

void WinToastEventHandler::toastDismissed(WinToastDismissalReason state) const {
}

void WinToastEventHandler::toastFailed() const {}
#endif
