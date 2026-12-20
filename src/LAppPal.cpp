/**
 * Copyright(c) Live2D Inc. All rights reserved.
 *
 * Use of this source code is governed by the Live2D Open Software license
 * that can be found at
 * https://www.live2d.com/eula/live2d-open-software-license-agreement_en.html.
 */

#include "LAppPal.hpp"

#include <GLFW/glfw3.h>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>

#include <Model/CubismMoc.hpp>
#include <cstdarg>
#include <iostream>
#include <codecvt>
#include <locale>
#include <filesystem>
#include <cmath>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <ShlObj.h>
#else
#include "Platform.hpp"
#endif

#include "LAppDefine.hpp"

using namespace Csm;
using namespace std;
using namespace LAppDefine;

double LAppPal::s_currentFrame = 0.0;
double LAppPal::s_lastFrame = 0.0;
double LAppPal::s_deltaTime = 0.0;
std::wfstream LAppPal::s_logFile;

void LAppPal::Init() {
  // Write UTF-8. In the default "C" locale the first non-ASCII character (a
  // Chinese device name or message) fails the stream and drops every later line.
#ifdef _WIN32
  s_logFile.imbue(std::locale(std::locale::classic(), new std::codecvt_utf8_utf16<wchar_t>));
#else
  s_logFile.imbue(std::locale(std::locale::classic(), new std::codecvt_utf8<wchar_t>));
#endif
  s_logFile.open(std::filesystem::path(documentPath) / "jpet.log", std::ios::out | std::ios::app);
}

csmByte* LAppPal::LoadFileAsBytes(const string& filePath, csmSizeInt* outSize) {
  // Never leave a stale/uninitialized length behind when a resource is missing.
  *outSize = 0;
  std::ifstream file(std::filesystem::u8path(filePath),
                     std::ios::binary | std::ios::ate);
  const auto size = file.tellg();
  if (!file || size <= 0 || size > std::numeric_limits<csmSizeInt>::max()) {
    PrintLog(LogLevel::Error, "[LAppPal]Load file failed: %s", filePath.c_str());
    return nullptr;
  }

  auto buffer = std::make_unique<csmByte[]>(static_cast<csmSizeInt>(size));
  file.seekg(0);
  if (!file.read(reinterpret_cast<char*>(buffer.get()),
                 static_cast<std::streamsize>(size))) {
    PrintLog(LogLevel::Error, "[LAppPal]Read file failed: %s", filePath.c_str());
    return nullptr;
  }

  *outSize = static_cast<csmSizeInt>(size);
  return buffer.release();
}

void LAppPal::ReleaseBytes(const csmByte* byteData) { delete[] byteData; }

csmFloat32 LAppPal::GetDeltaTime() {
  return static_cast<csmFloat32>(s_deltaTime);
}

void LAppPal::UpdateTime() {
  s_currentFrame = glfwGetTime();
  s_deltaTime = s_currentFrame - s_lastFrame;
  s_lastFrame = s_currentFrame;
}

void LAppPal::PrintLog(const csmChar* format, ...) {
  va_list args;
  csmChar buf[4096];
  va_start(args, format);
  vsnprintf(buf, sizeof(buf), format, args);
#ifdef CSM_DEBUG_MEMORY_LEAKING
  // メモリリークチェック時は大量の標準出力がはしり重いのでprintfを利用する
  std::printf(buf);
#else
  // add time info
  time_t now = time(nullptr);
  struct tm* pnow = localtime(&now);
  char timebuf[32];
  strftime(timebuf, sizeof(timebuf), "[%Y-%m-%d %H:%M:%S]", pnow);
  wstring output = StringToWString(string(timebuf) + "[INFO]" + buf);
  s_logFile << output << std::endl;
  std::wcerr << output << std::endl;
#endif
  va_end(args);
}

void LAppPal::PrintLog(LogLevel level, const wchar_t* format, ...) {
  if (!DebugLogEnable && level == LogLevel::Debug) {
    return;
  }
  va_list args;
  wchar_t buf[4096];
  va_start(args, format);
  vswprintf(buf, sizeof(buf) / sizeof(wchar_t), format, args);
  // add time info
  time_t now = time(nullptr);
  struct tm* pnow = localtime(&now);
  wchar_t timebuf[64];
  wcsftime(timebuf, sizeof(timebuf) / sizeof(wchar_t), L"[%Y-%m-%d %H:%M:%S]", pnow);
  wstring levelStr = L"[INFO]";
  if (level == LogLevel::Debug) levelStr = L"[DEBUG]";
  if (level == LogLevel::Info) levelStr = L"[INFO]";
  if (level == LogLevel::Warn) levelStr = L"[WARN]";
  if (level == LogLevel::Error) levelStr = L"[ERROR]";
  s_logFile << timebuf << levelStr << buf << std::endl;
  std::wcerr << timebuf << levelStr << buf << std::endl;
  va_end(args);
}

void LAppPal::PrintLog(LogLevel level, const csmChar* format, ...) {
  if (!DebugLogEnable && level == LogLevel::Debug) {
    return;
  }
  va_list args;
  csmChar buf[4096];
  va_start(args, format);
  vsnprintf(buf, sizeof(buf), format, args);
#ifdef CSM_DEBUG_MEMORY_LEAKING
  // メモリリークチェック時は大量の標準出力がはしり重いのでprintfを利用する
  std::printf(buf);
#else
  // add time info
  time_t now = time(nullptr);
  struct tm* pnow = localtime(&now);
  char timebuf[32];
  strftime(timebuf, sizeof(timebuf), "[%Y-%m-%d %H:%M:%S]", pnow);
  string levelStr = "[INFO]";
  if (level == LogLevel::Debug) levelStr = "[DEBUG]";
  if (level == LogLevel::Info) levelStr = "[INFO]";
  if (level == LogLevel::Warn) levelStr = "[WARN]";
  if (level == LogLevel::Error) levelStr = "[ERROR]";
  wstring output = StringToWString(timebuf + levelStr + buf);
  s_logFile << output << std::endl;
  std::wcerr << output << std::endl;
#endif
  va_end(args);
}

void LAppPal::PrintMessage(const csmChar* message) { PrintLog("%s", message); }

std::wstring LAppPal::StringToWString(const std::string& str) {
  std::wstring_convert<std::codecvt_utf8<wchar_t>, wchar_t> converter;
  return converter.from_bytes(str);
}

std::string LAppPal::WStringToString(const std::wstring& str) {
  std::wstring_convert<std::codecvt_utf8<wchar_t>, wchar_t> converter;
  return converter.to_bytes(str);
}

double LAppPal::EaseInOut(int x) {
  if (x <= 0) {
    return 0;
  }
  if (x >= 100) {
    return 100;
  }
  if (x <= 69) {
    // 30*(1-(1-0.03x)^3)
    return 30.0 * (1.0 - pow(1 - 0.03 * double(x), 3));
  }
  return 100 * (1 - 0.5 * pow(-0.03 * double(x) + 2.94, 3));
}

double LAppPal::EaseOut(int x) {
  if (x <= 0) {
    return 0;
  }
  if (x >= 100) {
    return 100;
  }
  double p = double(x) / 100.0f;
  return 100 * (1 - (1 - p)*(1 - p));
}


std::vector<std::wstring> LAppPal::ListFolder(const std::wstring& folder_path) {
#ifdef __APPLE__
  std::vector<std::wstring> result;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(
           std::filesystem::path(folder_path), error)) {
    if (entry.is_regular_file() && entry.path().extension() == ".mp3")
      result.push_back(entry.path().filename().wstring());
  }
  return result;
#else
    std::vector<std::wstring> ret;
    std::wstring searchPath = folder_path + L"\\*.mp3";
    WIN32_FIND_DATAW findData;
    HANDLE hFind = FindFirstFileW(searchPath.c_str(), &findData);

    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            // 检查是不是目录，如果不是目录则输出文件名
            if (!(findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                ret.push_back(std::wstring(findData.cFileName));
            }
        } while (FindNextFileW(hFind, &findData));
        FindClose(hFind);
    } else {
        std::wcout << L"Failed to read directory." << std::endl;
    }
  return ret;
#endif
}

bool LAppPal::BrowseFile(wstring &path) {
#ifdef __APPLE__
  return Platform::Browse(path, false);
#else
  OPENFILENAME ofn; // 公共对话框结构体
  wchar_t szFile[MAX_PATH]; // 缓冲区存放文件名

  // 初始化选择文件对话框
  ZeroMemory(&ofn, sizeof(ofn));
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = NULL;
  ofn.lpstrFile = szFile;
  ofn.lpstrFile[0] = '\0';
  ofn.nMaxFile = static_cast<DWORD>(std::size(szFile));
  ofn.lpstrFilter = L"可执行文件\0*.exe\0";
  ofn.nFilterIndex = 1;
  ofn.lpstrFileTitle = NULL;
  ofn.nMaxFileTitle = 0;
  ofn.lpstrInitialDir = NULL;
  ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

  // 显示打开文件对话框
  if (GetOpenFileName(&ofn) == TRUE) {
    path = ofn.lpstrFile;
    return true;
  }
  return false;
#endif
}

bool LAppPal::BrowseFolder(wstring &path) {
#ifdef __APPLE__
    return Platform::Browse(path, true);
#else
    bool ret = false;
    BROWSEINFO bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.lpszTitle = L"请选择一个文件夹";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;

    LPITEMIDLIST pidl = SHBrowseForFolder(&bi);
    if (pidl != 0) {
        // 获取选择的文件夹的路径
        TCHAR cpath[MAX_PATH];
        if (SHGetPathFromIDList(pidl, cpath)) {
          ret = true;
          path = cpath;
        }

        // 释放由SHBrowseForFolder分配的内存
        IMalloc *imalloc = 0;
        if (SUCCEEDED(SHGetMalloc(&imalloc))) {
            imalloc->Free(pidl);
            imalloc->Release();
        }
    }
    return ret;
#endif
}
