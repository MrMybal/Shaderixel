#pragma once
#include "core/Common.h"

#include <filesystem>
#include <vector>

namespace sx {
// `rows`: h rows of one spare byte then w * channels samples of 8 or 16 bits (most significant byte first).
// The buffer is filtered in place. Colors are tagged sRGB, data linear. Throws when the file cannot be written.
void WritePng(const std::filesystem::path& file, std::vector<u8>& rows, int w, int h, int channels, int bits, bool color);
}  // namespace sx
