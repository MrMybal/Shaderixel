#pragma once
#include <filesystem>
#include <string>

namespace sx {
inline constexpr const char* CyInstallerAppId = "mrmybal.shaderixel";
struct InstallationPaths {
    std::filesystem::path root, config, data, cache, logs;
    bool managed = false;
    bool portable = false;
    bool deb = false;
    bool batch = false;  // private worker profile, never an interactive document
};
std::filesystem::path ApplicationDirectory();
InstallationPaths ReadInstallationPaths(const std::filesystem::path& root);
std::filesystem::path PrepareShaderDirectory(const InstallationPaths& paths, const std::filesystem::path& builtins);
const InstallationPaths& AppPaths();
std::string AppConfigDirectory();
std::string UserDataDirectory(const std::string& child);
}
