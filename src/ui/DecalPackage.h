#pragma once
#include "ai/Net.h"
#include "core/Json.h"
#include "mesh/Decal.h"
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#include <direct.h>
#endif

namespace sx::decalio {
namespace fs = std::filesystem;

// Validate the destination twice. Only publish a complete sibling directory.
struct Package {
    fs::path dest, scratch;
    std::string code = "WriteFailed", message = "Création du dossier temporaire impossible";
    bool emptyAllowed = false;
    explicit Package(const fs::path& out) : dest(out) {
        while (!dest.empty() && dest != dest.root_path() && dest.filename().empty()) dest = dest.parent_path();
    }
    Package(const Package&) = delete;
    Package& operator=(const Package&) = delete;
    ~Package() { std::error_code ec; if (!scratch.empty()) fs::remove_all(scratch, ec); }
    bool Fail(const char* type, const std::string& reason) {
        code = type;
        message = reason;
        return false;
    }
    bool Available(bool allowEmpty) {
        std::error_code ec;
        auto status = fs::symlink_status(dest, ec);
        if (status.type() == fs::file_type::not_found) return true;
        if (ec) return Fail("WriteFailed", "Destination inaccessible");
        if (!fs::is_directory(status)) return Fail("AlreadyExists", "Un fichier ou un lien occupe la destination");
        if (allowEmpty && fs::is_empty(dest, ec)) return true;
        if (ec) return Fail("WriteFailed", "Lecture du dossier impossible");
        return Fail("AlreadyExists", allowEmpty ? "Dossier non vide. Choisissez un dossier vide ou une nouvelle destination."
                                               : "Ce dossier existe déjà.");
    }
    bool Begin(bool allowEmpty = false, bool newRevision = false) {
        if (!dest.is_absolute() || dest.filename().empty() || dest.filename() == "." || dest.filename() == "..")
            return Fail("InvalidParameters", "Chemin absolu vers un sous-dossier requis");
        emptyAllowed = allowEmpty;
        if (!Available(emptyAllowed)) {
            if (!newRevision || code != "AlreadyExists") return false;
            const auto base = dest;
            emptyAllowed = false;
            for (int i = 2; ; ++i) {
                if (i > 10000) return Fail("AlreadyExists", "Aucune révision disponible");
                dest = base;
                dest += "_" + std::to_string(i);
                if (Available(false)) break;
                if (code != "AlreadyExists") return false;
            }
        }
        std::error_code ec;
        const auto token = net::RandomToken(12);
        const auto path = dest.parent_path() / ("sx-decal-" + token);
        if (token.empty() || !fs::create_directories(path, ec))
            return Fail("WriteFailed", "Création du dossier temporaire impossible");
        scratch = path;
        return true;
    }
    bool Publish() {
        std::error_code ec;
        if (scratch.empty() || !Available(emptyAllowed)) return false;
#ifdef _WIN32
        // Windows cannot rename over an empty directory. _wrmdir only accepts
        // empty directories, even if a concurrent writer just created a file.
        const bool removeEmpty = emptyAllowed && fs::exists(dest, ec);
        if (removeEmpty && _wrmdir(dest.c_str()) != 0) {
            if (!Available(true)) return false;
            return Fail("WriteFailed", "Dossier vide verrouillé ou inaccessible");
        }
#endif
        fs::rename(scratch, dest, ec);
        if (ec) {
#ifdef _WIN32
            if (removeEmpty) fs::create_directory(dest, ec);
#endif
            if (!Available(emptyAllowed)) return false;
            return Fail("WriteFailed", "Publication du dossier impossible");
        }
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
// colors: roles of the vertex colors to write as COLOR_0, null = none.
bool WriteModel(const fs::path& folder, MeshData& mesh, const Json& maps, float cm, const Json& finish, bool cutout, const Json* colors = nullptr);
}  // namespace sx::decalio
