#pragma once

#include <windows.h>
#include <functional>
#include <memory>
#include <string>

struct ICoreWebView2;

// Owns a hidden top-level window and its WebView2 on the UI thread.
class WinWebView {
 public:
  struct Options {
    LPCWSTR className;
    std::wstring title;
    DWORD style;
    int width, height;
    LPCTSTR icon;
    std::wstring dataFolder;
    std::wstring url;
  };

  using Ready = std::function<void(ICoreWebView2*)>;
  WinWebView(HINSTANCE instance, Options options, Ready beforeNavigate = {});
  ~WinWebView();
  WinWebView(const WinWebView&) = delete;
  WinWebView& operator=(const WinWebView&) = delete;

  HWND Window() const;
  void Reload();  // Posts to the window thread.
  void Close();   // Stops the browser. WM_CLOSE only hides the window.

 private:
  struct State;
  std::shared_ptr<State> _state;
};
