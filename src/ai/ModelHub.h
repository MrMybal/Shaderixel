#pragma once
// Blocking model operations. Call only from a worker; paths belong to the Hub.
#include <filesystem>
#include <stop_token>
#include <string>
#include <vector>

namespace sx::modelhub {
inline constexpr char SetupUrl[] = "https://github.com/MrMybal/CyModelHub/releases/latest";
inline constexpr char SubjectFile[] = "isnet-general-use.onnx";
struct Model {
    std::string id, name, format, type, modality, state;
    std::filesystem::path path;
};
struct Result {
    std::vector<Model> models;
    std::size_t total = 0;
    std::string status, errorCode, message;
    std::filesystem::path path;
    std::string modelId;
    bool ready() const { return status == "ready" && !path.empty(); }
};
// The source is separate from resolution: installation is always an explicit user action.
struct SubjectSource {
    std::string url = "https://github.com/danielgatis/rembg/releases/download/v0.0.0/isnet-general-use.onnx";
    std::string sha256;
};
Result List(const std::string& service, const std::string& query, std::size_t offset = 0);
Result Resolve(const std::string& service, const std::string& wanted);
// A ComfyUI checkpoint must already be installed and visible to both services.
Result CharacterCheckpoint(const std::string& service, const std::string& modelId);
Result Subject(const std::string& service, const std::string& modelId, bool install,
               std::stop_token stop = {}, const SubjectSource& source = {});
std::string Utf8(const std::filesystem::path& path);
} // namespace sx::modelhub
