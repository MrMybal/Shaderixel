#include "core/Common.h"

#ifdef _WIN32
#include <windows.h>
#include <share.h>
#else
#include <codecvt>
#include <locale>
#endif
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace sx {

namespace {
FILE* logFile = nullptr;
std::string logPath = "shaderixel.log";
}
void SetLogFile(const std::string& path) {
    if (logFile) { fclose(logFile); logFile = nullptr; }
    logPath = path;
}
void Log(const char* fmt, ...) {
    char buf[4096];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
  #ifdef _WIN32
    OutputDebugStringA(buf);
    OutputDebugStringA("\n");
    if (!logFile) logFile = _wfsopen(Widen(logPath).c_str(), L"w", _SH_DENYWR);
  #else
    if (!logFile) logFile = fopen(logPath.c_str(), "w");
  #endif
    if (logFile) { fputs(buf, logFile); fputc('\n', logFile); fflush(logFile); }
}

std::wstring Widen(const std::string& s) {
  #ifndef _WIN32
    return std::wstring_convert<std::codecvt_utf8<wchar_t>>{}.from_bytes(s);
  #else
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
  #endif
}

std::string Narrow(const std::wstring& w) {
  #ifndef _WIN32
    return std::wstring_convert<std::codecvt_utf8<wchar_t>>{}.to_bytes(w);
  #else
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
  #endif
}

bool ReadTextFile(const std::string& path, std::string& out) {
    std::ifstream f(Utf8Path(path), std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

}  // namespace sx
