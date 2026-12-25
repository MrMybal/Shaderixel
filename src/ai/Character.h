#pragma once
#include "core/Json.h"

namespace sx::character {
inline constexpr const char* zones[] = {"1001_Head","1002_Body","1003_Eyes","1004_Mouth"};
struct Operation {
    std::string name, description;
    Json schema;
    std::vector<std::string> files;  // arguments holding a path to read
};
const std::vector<Operation>& Operations();
Json DnaSchema();
Json MaterialParams(const Json& dna);
// Call on a worker. No GPU or open document required.
Json Run(const std::string& name, const Json& args, const std::string& hubService = {});
} // namespace sx::character
