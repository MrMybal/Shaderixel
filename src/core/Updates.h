#pragma once
#include "core/Json.h"
#include "core/AppPaths.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

#ifndef SX_APP_VERSION
#define SX_APP_VERSION "0.0.0"
#endif
namespace sx::updates {
inline constexpr const char* Version = SX_APP_VERSION;
inline constexpr const char* ReleasesUrl = "https://github.com/MrMybal/Shaderixel/releases";
enum class Phase { Idle, Checking, Current, Available, Ready, NeedsSetup, Rollback, Error };
struct Snapshot {
    Phase phase = Phase::Idle;
    std::string version, notes, severity, error;
    bool cached = false, offline = false, windowOpen = false, busy = false;
    std::optional<bool> autoCheck, prereleases;
};
struct EngineResult { int code = -1; Json result; std::string diagnostic; };
EngineResult ParseEngineResult(int code, const std::vector<std::string>& lines);
class Client {
public:
    explicit Client(std::filesystem::path root = ApplicationDirectory());
    ~Client();
    Snapshot Get() const;
    bool Managed() const { return paths.managed; }
    void Startup();
    void ConfirmStartup();
    void CheckNow(bool automatic = false);
    void SetPreferences(std::optional<bool> autoCheck, std::optional<bool> prereleases, bool migrate = false);
    bool OpenWindow(bool rollback = false);
    void Cancel();
private:
    enum class Task { Startup, Confirm, Check, AutoCheck, Preferences, Migrate };
    struct Work { Task task; std::optional<bool> autoCheck, prereleases; };
    InstallationPaths paths;
    mutable std::mutex mutex;
    std::condition_variable_any wake;
    Snapshot state;
    std::deque<Work> queue;
    std::jthread worker;
    void* windowProcess = nullptr;
    bool startupFailed = false;
    EngineResult Run(const std::vector<std::string>& args, std::stop_token stop);
    void ReadPreferences(std::stop_token stop);
    void Enqueue(Work work);
    void Loop(std::stop_token stop);
};
}
