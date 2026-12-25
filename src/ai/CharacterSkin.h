#pragma once
#include "ai/Character.h"

#include <filesystem>

namespace sx::character {
// Skin textures from photos: no GPU, no model, no connection.
const std::vector<Operation>& SkinOperations();
bool IsSkinOperation(const std::string& name);
// Writes the files of the result and report.json into an existing empty folder, and returns the report.
Json RunSkin(const std::string& name, const Json& args, const std::filesystem::path& folder);
} // namespace sx::character
