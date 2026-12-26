#pragma once

#ifndef __APPLE__
#include <string>
#include <vector>
#include <wintoastlib.h>

class WinToastEventHandler : public WinToastLib::IWinToastHandler {
 private:
  std::string url;

 public:
  WinToastEventHandler(std::string u);
  static std::vector<std::string> PollPanelEvents();
  void toastActivated() const;
  void toastActivated(int actionIndex) const;
  void toastDismissed(WinToastDismissalReason state) const;
  void toastFailed() const;
};
#endif
