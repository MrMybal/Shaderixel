#include "core/Common.h"
#include <spawn.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <signal.h>
#include <fcntl.h>
#include <fstream>
#include <mutex>

extern char **environ;
namespace {
struct NativeHandle {
    enum Kind { File, Process, Group } kind;
    int value;
    bool done = false;
    DWORD code = STILL_ACTIVE;
    std::mutex mutex;
    NativeHandle(Kind k, int v) : kind(k), value(v) {}
};
NativeHandle *H(HANDLE h) { return h && h != INVALID_HANDLE_VALUE ? static_cast<NativeHandle *>(h) : nullptr; }
std::vector<std::string> Split(const std::wstring &line) {
    std::vector<std::string> result;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && iswspace(line[i]))
            ++i;
        if (i == line.size())
            break;
        std::wstring arg;
        bool quoted = false;
        while (i < line.size() && (quoted || !iswspace(line[i]))) {
            size_t slashes = 0;
            while (i < line.size() && line[i] == L'\\') {
                ++slashes;
                ++i;
            }
            if (i < line.size() && line[i] == L'"') {
                arg.append(slashes / 2, L'\\');
                if (slashes % 2)
                    arg += L'"';
                else
                    quoted = !quoted;
                ++i;
            } else {
                arg.append(slashes, L'\\');
                if (i < line.size())
                    arg += line[i++];
            }
        }
        result.push_back(sx::Narrow(arg));
    }
    return result;
}
BOOL Spawn(const char *exe, wchar_t *line, void *env, const char *cwd, STARTUPINFOW *si, PROCESS_INFORMATION *out) {
    auto args = Split(line ? line : L"");
    if (args.empty())
        return FALSE;
    // Existing plugin manifests use a shell command. Only their explicit cmd /c
    // wrapper is translated; ordinary child launches always use an argv vector.
    if (args.size() >= 3 && args[0] == "cmd" && args[1] == "/c") {
        std::wstring source(line);
        auto start = source.find(L"/c");
        args = {"/bin/sh", "-c", sx::Narrow(source.substr(start + 2))};
        exe = nullptr;
    }
    std::vector<char *> argv;
    for (auto &a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);
    std::vector<std::string> envStrings;
    std::vector<char *> envp;
    if (env) {
        for (auto p = static_cast<const wchar_t *>(env); *p; p += wcslen(p) + 1)
            envStrings.push_back(sx::Narrow(p));
        for (auto &s : envStrings)
            envp.push_back(s.data());
        envp.push_back(nullptr);
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (cwd && *cwd)
        posix_spawn_file_actions_addchdir_np(&actions, cwd);
    if (si && (si->dwFlags & STARTF_USESTDHANDLES)) {
        HANDLE handles[] = {si->hStdInput, si->hStdOutput, si->hStdError};
        for (int fd = 0; fd < 3; ++fd) {
            auto h = H(handles[fd]);
            if (h && h->kind == NativeHandle::File)
                posix_spawn_file_actions_adddup2(&actions, h->value, fd);
            else
                posix_spawn_file_actions_addopen(&actions, fd, "/dev/null", fd ? O_WRONLY : O_RDONLY, 0);
        }
    }
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attr, 0);
    pid_t pid = 0;
    int error = posix_spawnp(&pid, exe && *exe ? exe : argv[0], &actions, &attr, argv.data(), env ? envp.data() : environ);
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);
    if (error) {
        errno = error;
        return FALSE;
    }
    out->hProcess = new NativeHandle(NativeHandle::Process, pid);
    out->dwProcessId = pid;
    out->hThread = nullptr;
    return TRUE;
}
} // namespace
BOOL CreateProcessW(const char *exe, wchar_t *line, void *, void *, BOOL, DWORD, void *env, const char *cwd, STARTUPINFOW *si,
                    PROCESS_INFORMATION *out) {
    return Spawn(exe, line, env, cwd, si, out);
}
BOOL CreateProcessW(const wchar_t *exe, wchar_t *line, void *, void *, BOOL, DWORD, void *env, const wchar_t *cwd, STARTUPINFOW *si,
                    PROCESS_INFORMATION *out) {
    auto e = exe ? sx::Narrow(exe) : "", d = cwd ? sx::Narrow(cwd) : "";
    return Spawn(e.c_str(), line, env, d.c_str(), si, out);
}
BOOL CreateProcessW(std::nullptr_t, wchar_t *line, void *, void *, BOOL, DWORD, void *env, std::nullptr_t, STARTUPINFOW *si,
                    PROCESS_INFORMATION *out) {
    return Spawn(nullptr, line, env, nullptr, si, out);
}
DWORD WaitForSingleObject(HANDLE raw, DWORD timeout) {
    auto h = H(raw);
    if (!h || h->kind != NativeHandle::Process)
        return WAIT_OBJECT_0;
    std::lock_guard lock(h->mutex);
    const auto start = GetTickCount64();
    while (!h->done) {
        int status = 0;
        auto r = waitpid(h->value, &status, WNOHANG);
        if (r == h->value) {
            h->done = true;
            h->code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            break;
        }
        if (r < 0 && errno != EINTR) {
            h->done = true;
            h->code = 1;
            break;
        }
        if (timeout != INFINITE && GetTickCount64() - start >= timeout)
            return WAIT_TIMEOUT;
        Sleep(5);
    }
    return WAIT_OBJECT_0;
}
BOOL GetExitCodeProcess(HANDLE raw, DWORD *code) {
    auto h = H(raw);
    if (!h)
        return FALSE;
    WaitForSingleObject(raw, 0);
    *code = h->code;
    return TRUE;
}
BOOL TerminateProcess(HANDLE raw, unsigned) {
    auto h = H(raw);
    return h && kill(-h->value, SIGTERM) == 0;
}
BOOL CloseHandle(HANDLE raw) {
    auto h = H(raw);
    if (!h)
        return FALSE;
    if (h->kind == NativeHandle::File)
        close(h->value);
    else if (h->kind == NativeHandle::Group && h->value > 0)
        kill(-h->value, SIGKILL);
    else if (h->kind == NativeHandle::Process && WaitForSingleObject(raw, 0) == WAIT_TIMEOUT) {
        // Closing a process handle never terminates an independent service.
        const auto pid = h->value;
        std::thread([pid] {
            int status;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
        }).detach();
    }
    delete h;
    return TRUE;
}
HANDLE CreateFileW(const char *path, DWORD access, DWORD, SECURITY_ATTRIBUTES *, DWORD creation, DWORD, HANDLE) {
    int flags = (access & GENERIC_WRITE) ? O_WRONLY : O_RDONLY;
    flags |= O_CLOEXEC;
    if (creation == CREATE_NEW)
        flags |= O_CREAT | O_EXCL;
    if (creation == CREATE_ALWAYS)
        flags |= O_CREAT | O_TRUNC;
    int fd = open(path, flags, 0600);
    return fd < 0 ? INVALID_HANDLE_VALUE : new NativeHandle(NativeHandle::File, fd);
}
HANDLE CreateFileW(const wchar_t *p, DWORD a, DWORD b, SECURITY_ATTRIBUTES *c, DWORD d, DWORD e, HANDLE f) {
    return CreateFileW(sx::Narrow(p).c_str(), a, b, c, d, e, f);
}
BOOL CreatePipe(HANDLE *r, HANDLE *w, SECURITY_ATTRIBUTES *, DWORD) {
    int fds[2];
    if (pipe2(fds, O_CLOEXEC))
        return FALSE;
    *r = new NativeHandle(NativeHandle::File, fds[0]);
    *w = new NativeHandle(NativeHandle::File, fds[1]);
    return TRUE;
}
BOOL SetHandleInformation(HANDLE h, DWORD, DWORD) { return H(h) != nullptr; }
BOOL SetNamedPipeHandleState(HANDLE raw, DWORD *, void *, void *) {
    auto h = H(raw);
    return h && fcntl(h->value, F_SETFL, fcntl(h->value, F_GETFL) | O_NONBLOCK) == 0;
}
BOOL ReadFile(HANDLE raw, void *data, DWORD size, DWORD *n, void *) {
    auto h = H(raw);
    if (!h)
        return FALSE;
    ssize_t r;
    do {
        r = read(h->value, data, size);
    } while (r < 0 && errno == EINTR);
    *n = r > 0 ? r : 0;
    return r >= 0;
}
BOOL WriteFile(HANDLE raw, const void *data, DWORD size, DWORD *n, void *) {
    auto h = H(raw);
    if (!h)
        return FALSE;
    ssize_t r;
    do {
        r = write(h->value, data, size);
    } while (r < 0 && errno == EINTR);
    *n = r > 0 ? r : 0;
    return r >= 0;
}
HANDLE CreateJobObjectW(void *, const wchar_t *) { return new NativeHandle(NativeHandle::Group, 0); }
BOOL AssignProcessToJobObject(HANDLE group, HANDLE process) {
    auto g = H(group), p = H(process);
    if (!g || !p)
        return FALSE;
    g->value = p->value;
    return TRUE;
}
wchar_t *GetEnvironmentStringsW() {
    std::wstring block;
    for (char **p = environ; *p; ++p) {
        block += sx::Widen(*p);
        block.push_back(0);
    }
    block.push_back(0);
    auto out = static_cast<wchar_t *>(malloc(block.size() * sizeof(wchar_t)));
    memcpy(out, block.data(), block.size() * sizeof(wchar_t));
    return out;
}
void FreeEnvironmentStringsW(wchar_t *p) { free(p); }
const wchar_t *GetCommandLineW() {
    static const auto line = [] {
        std::ifstream f("/proc/self/cmdline", std::ios::binary);
        std::wstring result;
        std::string arg;
        while (std::getline(f, arg, '\0')) {
            result += L'"';
            for (auto c : sx::Widen(arg)) {
                if (c == L'"' || c == L'\\')
                    result += L'\\';
                result += c;
            }
            result += L"\" ";
        }
        return result;
    }();
    return line.c_str();
}
LPWSTR *CommandLineToArgvW(const wchar_t *line, int *count) {
    auto args = Split(line);
    size_t bytes = (args.size() + 1) * sizeof(wchar_t *);
    std::vector<std::wstring> wide;
    for (auto &a : args) {
        wide.push_back(sx::Widen(a));
        bytes += (wide.back().size() + 1) * sizeof(wchar_t);
    }
    auto out = static_cast<wchar_t **>(calloc(1, bytes));
    auto next = reinterpret_cast<wchar_t *>(out + args.size() + 1);
    for (size_t i = 0; i < wide.size(); ++i) {
        out[i] = next;
        wcscpy(next, wide[i].c_str());
        next += wide[i].size() + 1;
    }
    *count = args.size();
    return out;
}
int _wfopen_s(FILE **out, const wchar_t *path, const wchar_t *mode) {
    *out = fopen(sx::Narrow(path).c_str(), sx::Narrow(mode).c_str());
    return *out ? 0 : errno;
}
int _wfopen_s(FILE **out, const char *path, const wchar_t *mode) {
    *out = fopen(path, sx::Narrow(mode).c_str());
    return *out ? 0 : errno;
}
DWORD GetModuleFileNameW(HMODULE, wchar_t *out, DWORD size) {
    char path[4096];
    auto n = readlink("/proc/self/exe", path, sizeof(path));
    if (n <= 0)
        return 0;
    auto s = sx::Widen(std::string(path, n));
    if (s.size() >= size)
        return size;
    wcscpy(out, s.c_str());
    return s.size();
}
DWORD GetTempPathA(DWORD size, char *out) {
    auto tmp = std::filesystem::temp_directory_path().string() + "/";
    if (tmp.size() >= size)
        return tmp.size() + 1;
    memcpy(out, tmp.c_str(), tmp.size() + 1);
    return tmp.size();
}
DWORD GetTempPathW(DWORD size, wchar_t *out) {
    auto tmp = sx::Widen(std::filesystem::temp_directory_path().string() + "/");
    if (tmp.size() >= size)
        return tmp.size() + 1;
    wcscpy(out, tmp.c_str());
    return tmp.size();
}
DWORD GetEnvironmentVariableW(const wchar_t *name, wchar_t *out, DWORD size) {
    const auto value = getenv(sx::Narrow(name).c_str());
    if (!value) {
        if (out && size)
            *out = 0;
        return 0;
    }
    auto text = sx::Widen(value);
    if (!out || size <= text.size())
        return text.size() + 1;
    wcscpy(out, text.c_str());
    return text.size();
}
