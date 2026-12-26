#pragma once
// Image files written by a worker thread. A file appears complete under its name, or not at all: encoded
// beside the destination, then renamed.

#include "core/Common.h"

#include <functional>
#include <string>
#include <vector>

namespace sx {

// encode receives the path of the temporary file. Returns an empty string, or what failed.
std::string WriteThenRename(const std::string& path, const std::function<bool(const std::string& temporary)>& encode);

// Straight 8-bit RGBA. opaque: the alpha is written as 255.
std::string WritePngFile(const std::string& path, const std::vector<u8>& rgba, u32 w, u32 h, bool opaque = false);
// Writes what an stb "to_func" encoder produces. False when the encoder or the disk fails: stb's own file functions
// do not report a full disk, and the cut file would replace the good one.
bool EncodeToFile(const std::string& path, const std::function<bool(void (*write)(void*, void*, int), void* to)>& encode);
// Resampled with a real reduction filter (a bilinear tap skips texels below one half). srgb: colors are averaged as light.
std::vector<u8> ResizeRgba8(const u8* rgba, int w, int h, int outW, int outH, bool srgb);
std::vector<u16> ResizeRgba16(const u16* rgba, int w, int h, int outW, int outH);
std::string EncodePng(const std::vector<u8>& rgba, u32 w, u32 h);  // the bytes of the file; empty: failure

}  // namespace sx
