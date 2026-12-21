#pragma once
#include "core/Json.h"

namespace sx::character {
struct Photo {
    int size = 0;
    std::vector<u8> rgb;
};
Photo Delight(const Json& args, const std::string& service);
} // namespace sx::character
