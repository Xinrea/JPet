#include "WinWebView.hpp"

#include <wrl.h>
#include <WebView2.h>

#include <cassert>
#include <string>

namespace {
using Microsoft::WRL::ComPtr;
using EnvironmentHandler = ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler;
using ControllerHandler = ICoreWebView2CreateCoreWebView2ControllerCompletedHandler;

constexpr wchar_t profile[] = L"JPet-test-profile";
bool failImmediately = true;
int attempts = 0;
ComPtr<EnvironmentHandler> pending;

WinWebView::Options Options() {
  return {L"JPetWinWebViewTest", L"Test", WS_OVERLAPPEDWINDOW, 800, 600,
          IDI_APPLICATION, std::wstring(profile), L"about:blank"};
}

// A successful late completion must not even start controller creation.
class Environment : public Microsoft::WRL::RuntimeClass<
                        Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                        ICoreWebView2Environment> {
 public:
  HWND parent = nullptr;
  ComPtr<ControllerHandler> controllerHandler;

  HRESULT STDMETHODCALLTYPE CreateCoreWebView2Controller(
      HWND window, ControllerHandler* handler) override {
    assert(!controllerHandler && handler);
    parent = window;
    controllerHandler = handler;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE CreateWebResourceResponse(
      IStream*, int, LPCWSTR, LPCWSTR, ICoreWebView2WebResourceResponse**) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE get_BrowserVersionString(LPWSTR*) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE add_NewBrowserVersionAvailable(
      ICoreWebView2NewBrowserVersionAvailableEventHandler*, EventRegistrationToken*) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE remove_NewBrowserVersionAvailable(EventRegistrationToken) override {
    return E_NOTIMPL;
  }
};

void CompleteEnvironment(Environment* environment) {
  assert(pending);
  pending->Invoke(S_OK, environment);
  pending.Reset();
}

void TestImmediateFailure() {
  HWND window;
  {
    WinWebView view(GetModuleHandle(nullptr), Options());
    window = view.Window();
    assert(attempts == 1 && !pending);
    assert(IsWindow(window));

    // On a noninteractive desktop IsWindowVisible can be false even when
    // the window itself has WS_VISIBLE. Check the flag WM_CLOSE must clear.
    const BOOL shown = SetWindowPos(window, nullptr, -32000, -32000, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    assert(shown && (GetWindowLongPtr(window, GWL_STYLE) & WS_VISIBLE));
    SendMessage(window, WM_CLOSE, 0, 0);
    assert(IsWindow(window) && !(GetWindowLongPtr(window, GWL_STYLE) & WS_VISIBLE));
  }
  assert(!IsWindow(window));
}

void TestCloseDuringInitialization() {
  HWND window;
  {
    WinWebView view(GetModuleHandle(nullptr), Options());
    window = view.Window();
    assert(IsWindow(window) && pending);
    SendMessage(window, WM_SIZE, SIZE_RESTORED, MAKELPARAM(640, 480));
    view.Reload();
    constexpr UINT reload = WM_USER + 2;
    MSG message{};
    const BOOL posted = PeekMessage(&message, window, reload, reload, PM_REMOVE);
    assert(posted && message.message == reload && message.hwnd == window);
    DispatchMessage(&message);

    view.Close();
    view.Close();
    view.Reload();
    auto environment = Microsoft::WRL::Make<Environment>();
    CompleteEnvironment(environment.Get());
    assert(!environment->controllerHandler);
    assert(view.Window() == window && IsWindow(window));
  }
  assert(!IsWindow(window));
}

void TestFailedCallbacks() {
  WinWebView view(GetModuleHandle(nullptr), Options());
  assert(pending);
  pending->Invoke(E_FAIL, nullptr);
  pending.Reset();
  assert(IsWindow(view.Window()));

  auto environment = Microsoft::WRL::Make<Environment>();
  WinWebView other(GetModuleHandle(nullptr), Options());
  CompleteEnvironment(environment.Get());
  assert(environment->parent == other.Window() && environment->controllerHandler);
  environment->controllerHandler->Invoke(E_FAIL, nullptr);
  other.Close();
  assert(IsWindow(other.Window()));
}

void TestLateCallbacks() {
  auto environment = Microsoft::WRL::Make<Environment>();
  HWND window;
  {
    WinWebView view(GetModuleHandle(nullptr), Options());
    window = view.Window();
    assert(IsWindow(window));
  }
  assert(!IsWindow(window));
  CompleteEnvironment(environment.Get());
  assert(!environment->controllerHandler);

  // The OS can destroy the HWND while the C++ wrapper is still alive.
  {
    WinWebView view(GetModuleHandle(nullptr), Options());
    const BOOL destroyed = DestroyWindow(view.Window());
    assert(destroyed && !view.Window());
    CompleteEnvironment(environment.Get());
    assert(!environment->controllerHandler);
  }

  // With a live window the same completion must request a controller.
  {
    WinWebView view(GetModuleHandle(nullptr), Options());
    window = view.Window();
    assert(IsWindow(window));
    CompleteEnvironment(environment.Get());
    assert(environment->parent == window && environment->controllerHandler);
  }
  assert(!IsWindow(window));
  environment->controllerHandler->Invoke(E_FAIL, nullptr);
}
}  // namespace

STDAPI CreateCoreWebView2EnvironmentWithOptions(
    PCWSTR, PCWSTR userDataFolder, ICoreWebView2EnvironmentOptions*,
    EnvironmentHandler* handler) {
  assert(userDataFolder && std::wstring(userDataFolder) == profile);
  assert(handler && !pending);
  ++attempts;
  if (failImmediately) return E_FAIL;
  pending = handler;
  return S_OK;
}

int main() {
  TestImmediateFailure();
  failImmediately = false;
  TestCloseDuringInitialization();
  TestFailedCallbacks();
  TestLateCallbacks();
}
