#pragma once
// OS services used by the existing desktop code. Windows keeps its native API;
// the Linux implementation uses POSIX and SDL, with UTF-8 filesystem paths.
#ifdef _WIN32
#include <windows.h>
#else
#include <algorithm>
#include <chrono>
#include <cerrno>
#include <ctime>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <thread>
#include <unistd.h>
#include <strings.h>

struct SDL_Window;
using HWND = SDL_Window *;
using HMODULE = void *;
using HANDLE = void *;
using DWORD = uint32_t;
using LONG = int32_t;
using BOOL = int;
using UINT = unsigned;
using BYTE = unsigned char;
using WORD = uint16_t;
using WPARAM = uintptr_t;
using LPARAM = intptr_t;
using INT_PTR = intptr_t;
struct POINT {
    LONG x, y;
};
struct RECT {
    LONG left, top, right, bottom;
};
constexpr int FALSE = 0, TRUE = 1, MAX_PATH = 4096;
constexpr int SW_HIDE = 0, SW_SHOWNORMAL = 1, SW_SHOWMAXIMIZED = 3, SW_SHOWNOACTIVATE = 4;
constexpr int SW_RESTORE = 9;
constexpr int MB_OK = 0, MB_ICONERROR = 16;
constexpr unsigned SWP_NOACTIVATE = 16, SWP_NOZORDER = 4, SPI_GETWORKAREA = 48;
constexpr unsigned WM_CLOSE = 16, WM_SYSCOMMAND = 274, SC_MINIMIZE = 0xf020, SC_MAXIMIZE = 0xf030, SC_RESTORE = 0xf120, SC_CLOSE = 0xf060;
inline HWND const HWND_BOTTOM = reinterpret_cast<HWND>(uintptr_t(1));
inline DWORD GetCurrentProcessId() { return static_cast<DWORD>(getpid()); }
inline uint64_t GetTickCount64() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline void Sleep(DWORD ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
[[noreturn]] inline void ExitProcess(unsigned code) { std::exit(static_cast<int>(code)); }
inline DWORD GetEnvironmentVariableA(const char *name, char *out, DWORD size) {
    const char *value = std::getenv(name);
    if (!value) {
        if (out && size)
            *out = 0;
        return 0;
    }
    const auto n = std::strlen(value);
    if (!out || size <= n)
        return static_cast<DWORD>(n + 1);
    std::memcpy(out, value, n + 1);
    return static_cast<DWORD>(n);
}
inline BOOL SetEnvironmentVariableA(const char *name, const char *value) { return (value ? setenv(name, value, 1) : unsetenv(name)) == 0; }
DWORD GetEnvironmentVariableW(const wchar_t *name, wchar_t *out, DWORD size);
inline int _dupenv_s(char **out, size_t *size, const char *name) {
    const auto value = std::getenv(name);
    *out = value ? strdup(value) : nullptr;
    if (size)
        *size = value ? std::strlen(value) + 1 : 0;
    return 0;
}
int _wfopen_s(FILE **out, const wchar_t *path, const wchar_t *mode);
int _wfopen_s(FILE **out, const char *path, const wchar_t *mode);
template <size_t N> int strcpy_s(char (&out)[N], const char *text) {
    if (std::strlen(text) >= N) {
        out[0] = 0;
        return ERANGE;
    }
    std::strcpy(out, text);
    return 0;
}
inline int _wtoi(const wchar_t *s) { return static_cast<int>(std::wcstol(s, nullptr, 10)); }
inline long long _wtoi64(const wchar_t *s) { return std::wcstoll(s, nullptr, 10); }
inline int _stricmp(const char *a, const char *b) { return strcasecmp(a, b); }
inline int _wcsnicmp(const wchar_t *a, const wchar_t *b, size_t n) { return wcsncasecmp(a, b, n); }
inline int localtime_s(std::tm *out, const std::time_t *t) { return localtime_r(t, out) ? 0 : 1; }
inline int gmtime_s(std::tm *out, const std::time_t *t) { return gmtime_r(t, out) ? 0 : 1; }
inline unsigned CharUpperBuffW(wchar_t *s, unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        s[i] = std::towupper(s[i]);
    return n;
}
DWORD GetModuleFileNameW(HMODULE, wchar_t *out, DWORD size);
DWORD GetTempPathW(DWORD size, wchar_t *out);
DWORD GetTempPathA(DWORD size, char *out);
BOOL GetClientRect(HWND, RECT *);
BOOL GetCursorPos(POINT *);
BOOL SetCursorPos(int, int);
BOOL ClientToScreen(HWND, POINT *);
BOOL IsIconic(HWND);
BOOL IsZoomed(HWND);
BOOL ShowWindow(HWND, int);
BOOL SetForegroundWindow(HWND);
BOOL SetWindowPos(HWND, HWND, int, int, int, int, unsigned);
BOOL SystemParametersInfoW(unsigned, unsigned, RECT *, unsigned);
BOOL PostMessageW(HWND, unsigned, WPARAM, LPARAM);
inline BOOL UpdateWindow(HWND) { return TRUE; }
int MessageBoxW(HWND, const wchar_t *, const wchar_t *, unsigned);
intptr_t ShellExecuteW(HWND, const wchar_t *, const wchar_t *, const wchar_t *, const wchar_t *, int);
intptr_t ShellExecuteW(HWND, const wchar_t *, const char *, const wchar_t *, const wchar_t *, int);
HMODULE LoadLibraryExW(const char *path, void *, unsigned);
HMODULE LoadLibraryExW(const wchar_t *path, void *, unsigned);
void *GetProcAddress(HMODULE, const char *);
BOOL FreeLibrary(HMODULE);
inline DWORD GetLastError() { return errno; }
constexpr unsigned LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR = 0, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS = 0;
inline HANDLE const INVALID_HANDLE_VALUE = reinterpret_cast<HANDLE>(intptr_t(-1));
constexpr DWORD INFINITE = 0xffffffffu, WAIT_TIMEOUT = 258, WAIT_OBJECT_0 = 0, STILL_ACTIVE = 259;
constexpr DWORD CREATE_NO_WINDOW = 0, CREATE_NEW_PROCESS_GROUP = 0, CREATE_BREAKAWAY_FROM_JOB = 0, CREATE_UNICODE_ENVIRONMENT = 0;
constexpr DWORD STARTF_USESTDHANDLES = 0x100, STARTF_USESHOWWINDOW = 1;
constexpr DWORD GENERIC_WRITE = 0x40000000, GENERIC_READ = 0x80000000;
constexpr DWORD FILE_SHARE_READ = 1, CREATE_NEW = 1, CREATE_ALWAYS = 2, OPEN_EXISTING = 3, FILE_ATTRIBUTE_NORMAL = 0;
constexpr DWORD ERROR_FILE_EXISTS = EEXIST, ERROR_ALREADY_EXISTS = EEXIST, HANDLE_FLAG_INHERIT = 1, PIPE_NOWAIT = 1;
struct SECURITY_ATTRIBUTES {
    DWORD nLength;
    void *lpSecurityDescriptor;
    BOOL bInheritHandle;
};
struct STARTUPINFOW {
    DWORD cb = 0, dwFlags = 0;
    WORD wShowWindow = 0;
    HANDLE hStdInput = nullptr, hStdOutput = nullptr, hStdError = nullptr;
};
struct PROCESS_INFORMATION {
    HANDLE hProcess = nullptr, hThread = nullptr;
    DWORD dwProcessId = 0, dwThreadId = 0;
};
struct JOBOBJECT_EXTENDED_LIMIT_INFORMATION {
    struct {
        DWORD LimitFlags = 0;
    } BasicLimitInformation;
};
constexpr int JobObjectExtendedLimitInformation = 9, JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x2000;
BOOL CreateProcessW(const wchar_t *, wchar_t *, void *, void *, BOOL, DWORD, void *, const wchar_t *, STARTUPINFOW *,
                    PROCESS_INFORMATION *);
BOOL CreateProcessW(const char *, wchar_t *, void *, void *, BOOL, DWORD, void *, const char *, STARTUPINFOW *, PROCESS_INFORMATION *);
BOOL CreateProcessW(std::nullptr_t, wchar_t *, void *, void *, BOOL, DWORD, void *, std::nullptr_t, STARTUPINFOW *, PROCESS_INFORMATION *);
HANDLE CreateFileW(const char *, DWORD, DWORD, SECURITY_ATTRIBUTES *, DWORD, DWORD, HANDLE);
HANDLE CreateFileW(const wchar_t *, DWORD, DWORD, SECURITY_ATTRIBUTES *, DWORD, DWORD, HANDLE);
BOOL CloseHandle(HANDLE);
DWORD WaitForSingleObject(HANDLE, DWORD);
BOOL GetExitCodeProcess(HANDLE, DWORD *);
BOOL TerminateProcess(HANDLE, unsigned);
BOOL CreatePipe(HANDLE *, HANDLE *, SECURITY_ATTRIBUTES *, DWORD);
BOOL SetHandleInformation(HANDLE, DWORD, DWORD);
BOOL SetNamedPipeHandleState(HANDLE, DWORD *, void *, void *);
BOOL ReadFile(HANDLE, void *, DWORD, DWORD *, void *);
BOOL WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
HANDLE CreateJobObjectW(void *, const wchar_t *);
inline BOOL SetInformationJobObject(HANDLE, int, const void *, DWORD) { return TRUE; }
BOOL AssignProcessToJobObject(HANDLE, HANDLE);
inline BOOL CancelSynchronousIo(HANDLE) { return TRUE; } // the process group is closed before joining the pipe reader
wchar_t *GetEnvironmentStringsW();
void FreeEnvironmentStringsW(wchar_t *);
const wchar_t *GetCommandLineW();
using LPWSTR = wchar_t *;
LPWSTR *CommandLineToArgvW(const wchar_t *, int *);
inline void LocalFree(void *p) { std::free(p); }
using REFKNOWNFOLDERID = int;
constexpr int FOLDERID_Pictures = 1, FOLDERID_Documents = 2, FOLDERID_Desktop = 3, FOLDERID_Downloads = 4;
std::string LinuxKnownFolder(int);
inline DWORD GetLogicalDrives() { return 0; }
#endif
