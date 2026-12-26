#include "WinWebView.hpp"
#include "resource.h"

#include <wrl.h>
#include <WebView2.h>
#include <atomic>
#include <utility>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace {
constexpr UINT ReloadMessage = WM_USER + 2;
}

struct WinWebView::State {
  // The watcher can post a reload while the window thread handles WM_NCDESTROY.
  std::atomic<HWND> window{nullptr};
  ComPtr<ICoreWebView2Controller> controller;
  ComPtr<ICoreWebView2> view;
  bool closed = false;

  void Resize() {
    RECT bounds;
    if (controller && GetClientRect(window, &bounds))
      controller->put_Bounds(bounds);
  }

  void Close() {
    closed = true;
    view.Reset();
    auto current = std::move(controller);
    if (current) current->Close();
  }

  static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto state = reinterpret_cast<State*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    // Creation can send WM_SIZE before the window is bound.
    if (!state) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
      case WM_SIZE:
        state->Resize();
        return 0;
      case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;
      case ReloadMessage:
        if (state->view) state->view->Reload();
        return 0;
      case WM_NCDESTROY:
        SetWindowLongPtr(hwnd, GWLP_USERDATA, 0);
        state->window = nullptr;
        state->Close();
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
  }
};

WinWebView::WinWebView(HINSTANCE instance, Options options, Ready beforeNavigate)
    : _state(std::make_shared<State>()) {
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = State::WindowProc;
  wc.hInstance = instance;
  wc.hIcon = LoadIcon(instance, options.icon);
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  wc.lpszClassName = options.className;
  wc.hIconSm = LoadIcon(instance, MAKEINTRESOURCE(IDI_ICON1));
  if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    OutputDebugStringA("Failed to register WebView window class\n");
    return;
  }

  HWND hwnd = CreateWindowW(options.className, options.title.c_str(), options.style,
                            CW_USEDEFAULT, CW_USEDEFAULT, options.width, options.height,
                            nullptr, nullptr, instance, nullptr);
  if (!hwnd) {
    OutputDebugStringA("Failed to create WebView window\n");
    return;
  }
  _state->window = hwnd;
  SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(_state.get()));
  SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
  ShowWindow(hwnd, SW_HIDE);
  UpdateWindow(hwnd);

  std::weak_ptr<State> weak = _state;
  auto onController = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
      [weak, url = std::move(options.url), ready = std::move(beforeNavigate)](
          HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
        auto state = weak.lock();
        if (!state || state->closed || FAILED(result) || !controller) {
          if (controller) controller->Close();
          return S_OK;
        }
        ComPtr<ICoreWebView2> view;
        ComPtr<ICoreWebView2Settings> settings;
        if (FAILED(controller->get_CoreWebView2(&view)) || !view ||
            FAILED(view->get_Settings(&settings)) || !settings) {
          controller->Close();
          return S_OK;
        }
        settings->put_IsScriptEnabled(TRUE);
        settings->put_AreDefaultScriptDialogsEnabled(TRUE);
        settings->put_IsWebMessageEnabled(TRUE);
        state->controller = controller;
        state->view = view;
        state->Resize();
        if (!state->closed && ready) ready(view.Get());
        if (!state->closed) {
          view->Navigate(url.c_str());
          // A WebView created in a hidden window needs explicit visibility.
          controller->put_IsVisible(TRUE);
        }
        return S_OK;
      });
  auto onEnvironment = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
      [weak, onController](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
        auto state = weak.lock();
        if (!state || state->closed || FAILED(result) || !env) return S_OK;
        return env->CreateCoreWebView2Controller(state->window, onController.Get());
      });
  if (FAILED(CreateCoreWebView2EnvironmentWithOptions(
          nullptr, options.dataFolder.c_str(), nullptr, onEnvironment.Get())))
    OutputDebugStringA("Failed to start WebView2 environment creation\n");
}

WinWebView::~WinWebView() {
  Close();
  if (HWND hwnd = Window()) DestroyWindow(hwnd);
}

HWND WinWebView::Window() const { return _state->window; }

void WinWebView::Reload() {
  if (HWND hwnd = Window()) PostMessage(hwnd, ReloadMessage, 0, 0);
}

void WinWebView::Close() { _state->Close(); }
