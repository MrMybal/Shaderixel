#pragma once
#include "core/Json.h"
#include "skin/Image.h"

namespace sx::character {
struct Photo {
    int size = 0;
    std::vector<u8> rgb;
};
// The light field of Delight alone, on 8-bit values: linear RGB in and out, square. `visible` has one channel.
skin::Image FlattenGrid(const skin::Image& color, const skin::Image& visible);
Photo Delight(const Json& args, const std::string& service);
} // namespace sx::character
