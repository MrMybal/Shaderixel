#pragma once
#include "ai/Character.h"
#include "ai/CharacterPhoto.h"

#include <filesystem>

namespace sx::character {
// Skin textures from photos: no GPU, no model, no connection.
const std::vector<Operation>& SkinOperations();
bool IsSkinOperation(const std::string& name);
// Writes the files of the result and report.json into an existing empty folder, and returns the report.
Json RunSkin(const std::string& name, const Json& args, const std::filesystem::path& folder);
// Delight with ai=false: light and missing skin by calculation.
Photo DelightOffline(const Json& args);
} // namespace sx::character
