#pragma once
// Files of a folder and simple questions about them. Nothing here throws: a drive that is not ready, a removed share,
// a folder without access rights or a file that vanishes counts as absent.

#include "core/Common.h"

#include <system_error>

namespace sx {

inline bool FileExists(const std::string& utf8) {
    std::error_code ec;
    return !utf8.empty() && std::filesystem::exists(Utf8Path(utf8), ec);
}

// The same file on disk, whatever the spelling of the two paths. Other names are told apart without a disk access.
inline bool SameFile(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty()) return false;
    if (a == b) return true;
    std::error_code ec;
    return std::filesystem::equivalent(Utf8Path(a), Utf8Path(b), ec);
}

// Regular files of a folder, sub-folders without access rights skipped.
template <class F>
void ForEachFile(const std::string& folder, bool subfolders, F visit) {
    namespace fs = std::filesystem;
    if (folder.empty()) return;
    std::error_code ec;
    auto walk = [&](auto it) {
        for (; !ec && it != decltype(it){}; it.increment(ec)) {
            std::error_code gone;
            if (it->is_regular_file(gone)) visit(it->path());
        }
    };
    constexpr auto options = fs::directory_options::skip_permission_denied;
    if (subfolders) walk(fs::recursive_directory_iterator(Utf8Path(folder), options, ec));
    else walk(fs::directory_iterator(Utf8Path(folder), options, ec));
}

}  // namespace sx
