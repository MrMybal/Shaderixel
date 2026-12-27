#include "core/AppPaths.h"
#include "core/Json.h"
#include <cymcp/core.hpp>
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#endif
#ifdef _WIN32
#include <shlobj.h>
#endif

namespace sx {
std::filesystem::path ApplicationDirectory() {
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    const auto count = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!count || count == path.size()) throw std::runtime_error("Cannot locate Shaderixel");
    path.resize(count);
    return std::filesystem::path(path).parent_path();
#else
    char path[4096];auto n=readlink("/proc/self/exe",path,sizeof(path));
    if(n<=0 || n==sizeof(path))throw std::runtime_error("Cannot locate Shaderixel");
    return Utf8Path(std::string(path,n)).parent_path();
#endif
}
InstallationPaths ReadInstallationPaths(const std::filesystem::path& root) {
    InstallationPaths out;
    out.root = std::filesystem::weakly_canonical(std::filesystem::absolute(root));
    out.config = out.root;
#ifdef _WIN32
    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
        out.data = std::filesystem::path(local) / L"Shaderixel";
    CoTaskMemFree(local);
#else
    const char* home=getenv("HOME");
    const std::filesystem::path user=home?home:"/tmp";
    const auto xdg=[&](const char* name,const char* fallback) {
        const char* value=getenv(name);auto path=value?Utf8Path(value):user/fallback;
        return path.is_absolute()?path:user/fallback;
    };
    out.config=xdg("XDG_CONFIG_HOME",".config")/"Shaderixel";
    out.data=xdg("XDG_DATA_HOME",".local/share")/"Shaderixel";
    out.cache=xdg("XDG_CACHE_HOME",".cache")/"Shaderixel";
    out.logs=xdg("XDG_STATE_HOME",".local/state")/"Shaderixel"/"logs";
#endif
#ifdef _WIN32
    out.cache = out.root / "shadercache";
    out.logs = out.root;
#endif
    std::string bytes;
    Json receipt;
    const auto engine = out.root / "_cyinstall";
    const auto portableMarker = engine / "portable.json";
    if (!ReadTextFile(PathUtf8((engine / "app-install.json")), bytes) ||
        !Json::Parse(bytes, receipt) || receipt["app_id"].S() != CyInstallerAppId ||
        receipt["schema_version"].I() != 1) {
        if (std::filesystem::exists(portableMarker))
            throw std::runtime_error("The Shaderixel portable receipt is missing or invalid. Extract the complete archive again.");
        return out;
    }
    std::error_code error;
    if (receipt["portable"].B() || std::filesystem::exists(portableMarker)) {
        Json marker;
        if (!receipt["portable"].B() || receipt["install_dir"].S() != "." ||
            !ReadTextFile(PathUtf8(portableMarker), bytes) || !Json::Parse(bytes, marker) ||
            marker["portable_format"].I() != 1 || marker["app_id"].S() != CyInstallerAppId)
            throw std::runtime_error("Invalid Shaderixel portable metadata. Extract a complete portable archive or repair this copy.");
        const auto local = [&](const std::filesystem::path& relative) {
            if (relative.empty() || relative.is_absolute() || relative == ".")
                throw std::runtime_error("Portable data paths must be relative directories.");
            const auto resolved = std::filesystem::weakly_canonical(out.root / relative);
            const auto below = resolved.lexically_relative(out.root);
            if (below.empty() || below == "." || *below.begin() == "..")
                throw std::runtime_error("Portable data path escapes the application directory.");
            return resolved;
        };
        local("_cyinstall");
        out.config = local(Utf8Path(receipt["paths"]["config"].S()));
        out.data = local(Utf8Path(receipt["paths"]["data"].S()));
        out.cache = local(Utf8Path(receipt["paths"]["cache"].S()));
        out.logs = local(Utf8Path(receipt["paths"]["logs"].S()));
        out.portable = true;
    } else {
        if (!std::filesystem::equivalent(Utf8Path(receipt["install_dir"].S()), out.root, error) || error) return out;
#ifndef _WIN32
        // Native packages own their receipt, not the current user's data paths.
        // Keep the normal XDG defaults rather than /etc, /var or build-host homes.
        out.deb = receipt["package"]["type"].S() == "deb" &&
                  receipt["package"]["name"].S() == CyInstallerAppId &&
                  std::filesystem::is_regular_file(engine / "deb-install.json");
#endif
        if (!out.deb) {
            auto config = Utf8Path(receipt["paths"]["config"].S());
            auto data = Utf8Path(receipt["paths"]["data"].S());
            auto cache = Utf8Path(receipt["paths"]["cache"].S());
            auto logs = Utf8Path(receipt["paths"]["logs"].S());
            if (!config.is_absolute() || !data.is_absolute() || !cache.is_absolute() || !logs.is_absolute()) return out;
            out.config = config; out.data = data; out.cache = cache; out.logs = logs;
        }
    }
#ifdef _WIN32
    out.managed = std::filesystem::is_regular_file(engine / "cyinstall.exe") &&
                  std::filesystem::is_regular_file(engine / "cyinstall-ui.exe");
#else
    out.managed = std::filesystem::is_regular_file(engine / "cyinstall") &&
                  std::filesystem::is_regular_file(engine / "cyinstall-ui");
#endif
    return out;
}
std::filesystem::path PrepareShaderDirectory(const InstallationPaths& paths, const std::filesystem::path& builtins) {
    if (!paths.deb) return builtins;
    // Debian owns /opt. Keep editable shaders and patterns in this user's data;
    // refresh unchanged defaults while preserving local edits and additions.
    namespace fs = std::filesystem;
    const auto destination = paths.data / "Shaders";
    fs::create_directories(destination);
    const auto canonical = fs::weakly_canonical(destination);
    const auto ledger = destination / ".builtin-shaders.json";
    Json previous, next = Json::Object();
    std::string bytes;
    if (ReadTextFile(PathUtf8(ledger), bytes)) Json::Parse(bytes, previous);
    for (const auto& entry : fs::recursive_directory_iterator(builtins)) {
        if (!entry.is_regular_file()) continue;
        const auto relative = entry.path().lexically_relative(builtins);
        const auto key = PathUtf8(relative);
        const auto target = destination / relative;
        const auto hash = cymcp::sha256_file(entry.path());
        next[key] = hash;
        const auto below = fs::weakly_canonical(target).lexically_relative(canonical);
        if (below.empty() || *below.begin() == ".." || fs::is_symlink(target)) continue;
        if (fs::exists(target)) {
            if (!fs::is_regular_file(target)) continue;
            const auto localHash = cymcp::sha256_file(target);
            if (localHash == hash) continue;
            if (localHash != previous[key].S()) continue;
        }
        fs::create_directories(target.parent_path());
        fs::copy_file(entry.path(), target, fs::copy_options::overwrite_existing);
    }
    std::ofstream output(ledger, std::ios::binary | std::ios::trunc);
    output << next.Dump(2);
    output.close();
    if (!output) throw std::runtime_error("Cannot record the user's editable shader library.");
    return destination;
}
const InstallationPaths& AppPaths() {
    static const auto paths = [] {
        auto out = ReadInstallationPaths(ApplicationDirectory());
#ifdef _WIN32
        // Tests: another data folder, as XDG_DATA_HOME on Linux. Neither the library of the user nor the documents to recover.
        if (const auto* folder = _wgetenv(L"SHADERIXEL_DATA_DIR"); folder && std::filesystem::path(folder).is_absolute()) out.data = folder;
        // A batch worker is launched directly from the installation. Keep
        // preferences, recent files, update checks and IPC out of the user's session.
        if (const auto* folder = _wgetenv(L"SHADERIXEL_BATCH_PROFILE"); folder && *folder) {
            std::filesystem::path profile(folder);
            const auto* state = _wgetenv(L"SHADERIXEL_MCP_STATE_DIR");
            if (!profile.is_absolute() || !state || profile / "state" != std::filesystem::path(state) ||
                !std::filesystem::is_regular_file(profile / "batch-worker.json"))
                throw std::runtime_error("Invalid isolated Shaderixel batch directory");
            out.config = profile / "config";
            out.data = profile / "data";
            out.logs = profile / "logs";
            out.cache = profile / "cache";
            out.managed = out.portable = false;
            out.batch = true;
        }
#endif
        return out;
    }();
    return paths;
}
std::string AppConfigDirectory() { return PathUtf8(AppPaths().config); }
std::string UserDataDirectory(const std::string& child) {
    return AppPaths().data.empty() ? std::string{} : PathUtf8((AppPaths().data / Utf8Path(child)));
}
}
