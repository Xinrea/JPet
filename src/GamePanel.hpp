#pragma once

#ifndef __APPLE__
#include "WinWebView.hpp"
#endif
#include <memory>
#include <string>

/**
 * @brief A simple wrapper for webview of game info
 */
class GamePanel {
 public:
  /**
   * @brief Construct a new GamePanel object
   *
   * @param[in] parent The parent window handle
   */
#ifdef __APPLE__
  GamePanel(void* parent = nullptr);
#else
  GamePanel(HWND parent, HINSTANCE instance);
#endif

  /**
   * @brief Destroy the GamePanel object
   */
  ~GamePanel();

  /**
   * @brief Navigate to the given URL
   *
   * @param[in] url The URL to navigate to
   */
  void Navigate(const std::string& url);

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
  void ForceShow();
  void Close();

 private:
#ifdef __APPLE__
  struct Impl;
  std::shared_ptr<Impl> _impl;
#else
  WinWebView _host;
#endif
};
