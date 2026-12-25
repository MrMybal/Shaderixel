#pragma once
#include <string>

namespace sx {
// Empty when the computer has room for these bytes, otherwise what to tell the user.
std::string MissingMemory(double bytes);
}  // namespace sx
