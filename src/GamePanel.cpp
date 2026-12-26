#include "GamePanel.hpp"
#include "LAppDefine.hpp"
#include "LAppPal.hpp"
#include "resource.h"

GamePanel::GamePanel(HWND parent, HINSTANCE instance)
    : _host(instance, {L"GamePanel", L"设置面板 - " + LAppPal::StringToWString(VERSION),
                       WS_OVERLAPPED | WS_CAPTION | WS_MINIMIZEBOX | WS_SYSMENU,
                       800, 1300, MAKEINTRESOURCE(IDI_ICON1),
                       LAppDefine::documentPath + L"\\GamePanelData",
                       L"http://localhost:8053/index.html"}) {
  LAppPal::PrintLog(LogLevel::Debug, "[GamePanel]Parent: %p, Instance: %p",
                    parent, instance);
  LAppPal::PrintLog(LogLevel::Debug, "[GamePanel]Window: %p", _host.Window());
}

GamePanel::~GamePanel() = default;

void GamePanel::Show() {
  if (HWND hwnd = _host.Window())
    ShowWindow(hwnd, IsWindowVisible(hwnd) ? SW_HIDE : SW_SHOWNORMAL);
}

void GamePanel::ForceShow() {
  if (HWND hwnd = _host.Window()) ShowWindow(hwnd, SW_SHOWNORMAL);
}

void GamePanel::Close() { _host.Close(); }
