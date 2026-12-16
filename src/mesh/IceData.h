#pragma once
#include "core/Json.h"
#include "mesh/Mesh.h"

namespace sx::iceqa {
constexpr double Tolerance=1e-6;
bool Error(Json& result, const char* code, const std::string& reason);
bool Validate(std::vector<float4>& values, Json& result, bool repair);
bool Companion(const std::string& path, const MeshData* mesh, std::vector<float4>& values,
               float& span, Json& result, bool repair);
bool CheckUV(const MeshData& mesh, Json& result);
std::vector<u32> Islands(const MeshData& mesh);
std::string Fingerprint(const void* ptr, size_t count);
} // namespace sx::iceqa
