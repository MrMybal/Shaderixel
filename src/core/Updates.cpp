#include "core/Updates.h"
#include <cymcp/process.hpp>
#ifdef _WIN32
#include <windows.h>
#endif
#include <fstream>

#ifdef _WIN32
#define SX_EXE_SUFFIX ".exe"
#else
#define SX_EXE_SUFFIX ""
#endif
namespace sx::updates {
namespace {
std::wstring Quote(const std::string& value) {
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (auto c : Widen(value)) {
        if (c == L'\\') { ++slashes; continue; }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0; out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}
}
EngineResult ParseEngineResult(int code, const std::vector<std::string>& lines) {
    EngineResult out; out.code = code;
    for (const auto& line : lines) {
        Json event;
        if (Json::Parse(line, event) && event["type"].S() == "result") out.result = event;
        else if (!line.empty()) out.diagnostic = line.substr(0, 4096);
    }
    if (!out.result.IsObject()) throw std::runtime_error("CyInstaller returned no result event. " + out.diagnostic);
    if (out.result["code"].I(-1) != code) throw std::runtime_error("CyInstaller returned inconsistent result and exit codes.");
    return out;
}
Client::Client(std::filesystem::path root) : paths(ReadInstallationPaths(root)) {
    if (!paths.managed) state.phase = Phase::NeedsSetup;
    worker = std::jthread([this](std::stop_token stop) { Loop(stop); });
}
Client::~Client() {
    Cancel();
    if (worker.joinable()) worker.join();
    if (windowProcess) CloseHandle(windowProcess);
}
Snapshot Client::Get() const {
    std::lock_guard lock(mutex);
    auto out = state;
    out.busy = out.busy || !queue.empty();
    out.windowOpen = windowProcess && WaitForSingleObject(windowProcess, 0) == WAIT_TIMEOUT;
    return out;
}
void Client::Cancel() { worker.request_stop(); wake.notify_all(); }
void Client::Enqueue(Work work) {
    if (!paths.managed || worker.get_stop_token().stop_requested()) return;
    std::lock_guard lock(mutex);
    if (windowProcess && WaitForSingleObject(windowProcess, 0) == WAIT_TIMEOUT) return;
    for (const auto& item : queue) if (item.task == work.task) return;
    queue.push_back(work); wake.notify_all();
}
void Client::Startup() { Enqueue({Task::Startup}); }
void Client::ConfirmStartup() { Enqueue({Task::Confirm}); }
void Client::CheckNow(bool automatic) { Enqueue({automatic ? Task::AutoCheck : Task::Check}); }
void Client::SetPreferences(std::optional<bool> autoCheck, std::optional<bool> prereleases, bool migrate) {
    Enqueue({migrate ? Task::Migrate : Task::Preferences, autoCheck, prereleases});
}
EngineResult Client::Run(const std::vector<std::string>& args, std::stop_token stop) {
    cymcp::ProcessOptions options;
    options.executable = paths.root / "_cyinstall/cyinstall" SX_EXE_SUFFIX;
    options.cwd = options.executable.parent_path();
    options.arguments = {"--json"};
    options.arguments.insert(options.arguments.end(), args.begin(), args.end());
    options.max_line_bytes = 1024 * 1024;
    options.max_queue_bytes = 4 * 1024 * 1024;
    cymcp::Cancellation cancellation;
    cancellation.deadline = cymcp::Clock::now() + std::chrono::minutes(3);
    std::stop_callback cancelled(stop, [&] { cancellation.cancel(); });
    cymcp::Process child(options);
    child.close_input();
    cymcp::ProcessLine line;
    std::vector<std::string> lines;
    size_t bytes = 0;
    while (child.next(line, cancellation)) {
        bytes += line.text.size();
        if (bytes > 4 * 1024 * 1024) throw std::runtime_error("CyInstaller output exceeded its limit.");
        lines.push_back(std::move(line.text));
    }
    return ParseEngineResult(child.wait(cancellation), lines);
}
void Client::ReadPreferences(std::stop_token stop) {
    auto automatic = Run({"config", "get", "auto_check"}, stop);
    auto channel = Run({"config", "get", "channel"}, stop);
    if (automatic.code != 0) throw std::runtime_error(automatic.result.Dump(0));
    if (channel.code != 0) throw std::runtime_error(channel.result.Dump(0));
    std::lock_guard lock(mutex);
    if (automatic.result.Has("value")) state.autoCheck = automatic.result["value"].B();
    if (channel.result.Has("value")) state.prereleases = channel.result["value"].S() == "beta";
}
void Client::Loop(std::stop_token stop) {
    while (!stop.stop_requested()) {
        Work work;
        {
            std::unique_lock lock(mutex);
            if (!wake.wait(lock, stop, [&] { return !queue.empty(); })) return;
            work = queue.front(); queue.pop_front();
            if (state.phase == Phase::Rollback || startupFailed) continue;
            if (work.task != Task::Confirm) state.error.clear();
            state.busy = true;
            if (work.task == Task::Check || work.task == Task::AutoCheck) state.phase = Phase::Checking;
        }
        try {
            if (work.task == Task::Migrate || work.task == Task::Preferences) {
                const auto marker = paths.config / "cyinstaller-preferences-v1.json";
                if (work.task != Task::Migrate || !std::filesystem::exists(marker)) {
                    std::vector<std::vector<std::string>> settings;
                    if (work.autoCheck.has_value()) settings.push_back({"config", "set", "auto_check", *work.autoCheck ? "true" : "false"});
                    if (work.prereleases.has_value()) settings.push_back({"config", "set", "channel", *work.prereleases ? "beta" : "stable"});
                    for (const auto& args : settings) {
                        auto result = Run(args, stop);
                        if (result.code != 0) throw std::runtime_error(result.result.Dump(0));
                    }
                    std::filesystem::create_directories(paths.config);
                    std::ofstream markerFile(marker, std::ios::binary);
                    markerFile << "{\"imported\":true}\n";
                    if (!markerFile) throw std::runtime_error("Cannot record the CyInstaller preference migration.");
                }
            } else {
                const auto command = work.task == Task::Startup ? "startup" : work.task == Task::Confirm ? "confirm" : "check";
                auto result = Run(work.task == Task::AutoCheck ? std::vector<std::string>{command, "--auto"}
                                                             : std::vector<std::string>{command}, stop);
                std::lock_guard lock(mutex);
                if (work.task == Task::Startup && result.code == 103) {
                    state.phase = Phase::Rollback; queue.clear();
                } else if (result.code != 0 &&
                    ((work.task != Task::Check && work.task != Task::AutoCheck) ||
                     (result.code != 100 && result.code != 102))) {
                    throw std::runtime_error(result.result.Dump(0));
                } else if (work.task == Task::Check || work.task == Task::AutoCheck) {
                    state.phase = result.code == 100 ? Phase::Available : result.code == 102 ? Phase::Ready :
                        result.result["status"].S() == "up_to_date" ? Phase::Current : Phase::Idle;
                    state.version = result.result["latest_version"].S();
                    state.notes.clear();
                    for (const auto& entry : result.result["changelog"].Elements())
                        state.notes += entry["version"].S() + "\n" + entry["notes"].S() + "\n";
                    if (result.code == 0 && state.phase != Phase::Current) state.notes = result.result["message"].S();
                    state.severity = result.result["severity"].S();
                    state.cached = result.result["cached"].B(); state.offline = result.result["offline"].B();
                }
            }
            if (Get().phase != Phase::Rollback) ReadPreferences(stop);
        } catch (const std::exception& error) {
            if (stop.stop_requested()) return;
            std::lock_guard lock(mutex);
            state.phase = Phase::Error; state.error = error.what();
            if (work.task == Task::Startup) { startupFailed = true; queue.clear(); }
        }
        { std::lock_guard lock(mutex); state.busy = false; }
    }
}
bool Client::OpenWindow(bool rollback) {
    std::lock_guard lock(mutex);
    if (!paths.managed || state.busy || !queue.empty()) return false;
    if (windowProcess) {
        if (WaitForSingleObject(windowProcess, 0) == WAIT_TIMEOUT) return true;
        CloseHandle(windowProcess); windowProcess = nullptr;
    }
    const auto exe = paths.root / "_cyinstall/cyinstall-ui" SX_EXE_SUFFIX;
    std::vector<std::string> args = rollback ? std::vector<std::string>{"startup"} : std::vector<std::string>{"update", "ui"};
    args.insert(args.end(), {"--wait-pid", std::to_string(GetCurrentProcessId()), "--relaunch"});
#ifdef _WIN32
    std::wstring module(32768, L'\0');
    module.resize(GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size())));
    if (std::filesystem::path(module).filename() == L"ShaderixelVk.exe")
        args.insert(args.end(), {"--relaunch-args", "--cy-backend vulkan"});
#endif
    std::wstring line = Quote(PathUtf8(exe));
    for (const auto& arg : args) line += L" " + Quote(arg);
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    DWORD flags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB;
    bool launched = CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, flags,
                                  nullptr, exe.parent_path().c_str(), &startup, &process) != FALSE;
    if (!launched) launched = CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE,
        flags & ~CREATE_BREAKAWAY_FROM_JOB, nullptr, exe.parent_path().c_str(), &startup, &process) != FALSE;
    if (!launched) { state.error = "Could not open CyInstaller. Repair this installation."; state.phase = Phase::Error; return false; }
    CloseHandle(process.hThread); windowProcess = process.hProcess;
    return true;
}
}
