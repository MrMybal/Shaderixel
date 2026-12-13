#pragma once
#include "ai/Net.h"
#include "core/Json.h"
#include "mesh/Decal.h"
#include <filesystem>
#include <fstream>

namespace sx::decalio {
namespace fs = std::filesystem;

// Stage all files together. Never modify a partially populated or existing destination.
struct Package {
    fs::path dest, scratch;
    explicit Package(const fs::path& out) : dest(out) {}
    Package(const Package&) = delete;
    Package& operator=(const Package&) = delete;
    ~Package() { std::error_code ec; if (!scratch.empty()) fs::remove_all(scratch, ec); }
    bool Begin() {
        std::error_code ec;
        if (!dest.is_absolute() || dest.filename().empty() || fs::exists(dest, ec) || ec) return false;
        const auto token = net::RandomToken(12);
        if (token.empty()) return false;
        const auto path = dest.parent_path() / ("sx-decal-" + token);
        if (!fs::create_directories(path, ec)) return false;
        scratch = path;
        return true;
    }
    bool Publish() {
        std::error_code ec;
        if (scratch.empty() || fs::exists(dest, ec) || ec) return false;
        fs::rename(scratch, dest, ec);
        if (ec) return false;
        scratch.clear();
        return true;
    }
};

inline bool Write(const fs::path& file, const void* data, size_t count) {
    std::ofstream out(file, std::ios::binary);
    out.write(static_cast<const char*>(data), count);
    out.close();
    return bool(out);
}
inline bool WriteJson(const fs::path& file, const Json& value) {
    const auto text = value.Dump(2);
    return Write(file, text.data(), text.size());
}
inline Json Preset(const Json& maps, float opacity) {
    auto result = Json::Object();
    result["format"] = "MeshShade.Decal.1";
    result["opacity"] = opacity;
    result["maps"] = maps;
    return result;
}
inline Json NativePreset(const Json& maps, float opacity, const PomSettings& pom) {
    auto result = Preset(maps, opacity);
    result["format"] = "Shaderixel.Decal.1";
    result["pom"] = PomProperties(pom);
    return result;
}
}  // namespace sx::decalio
