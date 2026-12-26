#pragma once

#ifndef __APPLE__
#include "WinWebView.hpp"
#endif

#include <memory>
#include <string>

/**
 * @brief A simple wrapper for webview of cookie window for bypass bilibili
 * check
 */
class CookieWindow {
 public:
#ifdef __APPLE__
  std::string userAgent;
  std::string cookie;
#endif
  /**
   * @brief Construct a new GamePanel object
   *
   * @param[in] parent The parent window handle
   */
#ifdef __APPLE__
  CookieWindow(void* parent = nullptr);
#else
  CookieWindow(HWND parent, HINSTANCE instance);
#endif

  // Read snapshots rather than sharing mutable browser state with the watcher.
  std::string GetUserAgent() const;
  std::string GetCookies() const;

  /**
   * @brief Destroy the GamePanel object
   */
  ~CookieWindow();

  /**
   * @brief Navigate to the given URL
   *
   * @param[in] url The URL to navigate to
   */
  void Navigate(const std::string& url);

  void Reload();

#ifdef __APPLE__
  void doReload();
#endif

  /**
   * @brief Resize the panel
   *
   * @param[in] width The new width
   * @param[in] height The new height
   */
  void Resize(int width, int height);

  /**
   * @brief Show the panel
   */
  void Show();

  /**
   * @brief Hide the panel
   */
  void Hide();

  /**
   * @brief Check if the panel is visible
   *
   * @return true if the panel is visible
   */
  bool IsVisible();

 private:
#ifdef __APPLE__
  struct Impl;
  std::shared_ptr<Impl> _impl;
#else
  struct Snapshot;
  std::shared_ptr<Snapshot> _snapshot;
  WinWebView _host;
#endif
};
