#include "CookieWindow.hpp"
#include "DataManager.hpp"
#include "LAppDefine.hpp"
#include "LAppPal.hpp"

#include <mutex>
#include <wrl.h>
#include <wil/com.h>
#include <WebView2.h>

using Microsoft::WRL::Callback;

// The watcher reads only string snapshots, never the UI thread's WebView.
struct CookieWindow::Snapshot {
  std::mutex mutex;
  std::string userAgent;
  std::string cookie;

  static void Bind(ICoreWebView2* view, std::weak_ptr<Snapshot> weak) {
    EventRegistrationToken token;
    view->add_WebMessageReceived(
        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [weak](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
              auto state = weak.lock();
              wil::unique_cotaskmem_string message;
              if (!state || FAILED(args->TryGetWebMessageAsString(&message)) || !message)
                return S_OK;
              auto str = LAppPal::WStringToString(message.get());
              if (str.empty()) return S_OK;
              if (str[0] == 'C') {
                {
                  std::lock_guard<std::mutex> lock(state->mutex);
                  state->cookie = str.substr(1);
                }
                LAppPal::PrintLog(LogLevel::Info, "[CookieWindow]New cookie received");
              } else if (str[0] == 'U') {
                auto value = str.substr(1);
                {
                  std::lock_guard<std::mutex> lock(state->mutex);
                  state->userAgent = value;
                }
                DataManager::GetInstance()->SetRaw("user-agent", value);
              }
              return S_OK;
            }).Get(),
        &token);
    view->add_NavigationCompleted(
        Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [weak](ICoreWebView2* sender,
                   ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
              BOOL isSuccess = FALSE;
              if (!weak.expired() && SUCCEEDED(args->get_IsSuccess(&isSuccess)) && isSuccess) {
                sender->ExecuteScript(
                    L"window.chrome.webview.postMessage('C'+"
                    L"window."
                    L"document.cookie);"
                    L"window.chrome.webview.postMessage('U'+"
                    L"window.navigator.userAgent);",
                    nullptr);
              }
              return S_OK;
            }).Get(),
        &token);
  }
};

CookieWindow::CookieWindow(HWND parent, HINSTANCE instance)
    : _snapshot(std::make_shared<Snapshot>()),
      _host(instance,
            {L"CookieWindow", L"CookieWindow", WS_OVERLAPPEDWINDOW, 800, 600,
             IDI_APPLICATION, LAppDefine::documentPath + L"\\CookieWindowData",
             L"https://space.bilibili.com/475210/dynamic"},
            [weak = std::weak_ptr<Snapshot>(_snapshot)](ICoreWebView2* view) {
              Snapshot::Bind(view, weak);
            }) {
  LAppPal::PrintLog(LogLevel::Debug, "[CookieWindow]Parent: %p, Instance: %p",
                    parent, instance);
  LAppPal::PrintLog(LogLevel::Debug, "[CookieWindow]Window: %p", _host.Window());
}

CookieWindow::~CookieWindow() { _snapshot.reset(); }

std::string CookieWindow::GetUserAgent() const {
  std::lock_guard<std::mutex> lock(_snapshot->mutex);
  return _snapshot->userAgent;
}

std::string CookieWindow::GetCookies() const {
  std::lock_guard<std::mutex> lock(_snapshot->mutex);
  return _snapshot->cookie;
}

void CookieWindow::Reload() { _host.Reload(); }

void CookieWindow::Show() {
  if (HWND hwnd = _host.Window()) {
    Reload();
    // The UI thread joins the watcher during shutdown; don't wait for it here.
    ShowWindowAsync(hwnd, SW_SHOWNORMAL);
  }
}
