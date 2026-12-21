#include "ai/ModelHub.h"
#include <cymodelhub/client.hpp>

namespace sx::modelhub {
namespace {
cymodelhub::Options Options(const std::string& service) {
    cymodelhub::Options options;
    options.service_executable = std::filesystem::u8path(service);
    options.request_timeout = std::chrono::seconds(10);
    return options; // The client owns discovery, token handling and startup.
}
Model Describe(const cymodelhub::Model& model) {
    return {model.id, model.name, model.format, model.type, model.modality, model.state, model.path};
}
Result Failure(const cymodelhub::Error& error) {
    Result result;
    result.status = "error";
    result.errorCode = error.code;
    // Do not surface request bodies, credentials or download URLs from service errors.
    result.message = (error.code == "ServiceUnavailable" || error.code == "NetworkError" || error.code == "Timeout")
        ? std::string("CyModelHub indisponible. Installez ou réparez CyModelHub : ") + SetupUrl
        : "CyModelHub : " + error.code;
    return result;
}
Result Describe(const cymodelhub::Resolution& resolution) {
    Result result;
    result.status = resolution.status_name;
    if (resolution.model) {
        result.modelId = resolution.model->id;
        result.models.push_back(Describe(*resolution.model));
    }
    if (resolution.ready()) result.path = resolution.entry.empty() ? resolution.path : resolution.entry;
    else if (resolution.status == cymodelhub::Availability::absent)
        result.message = "Modèle absent du catalogue CyModelHub.";
    else if (resolution.status == cymodelhub::Availability::unverified)
        result.message = "Modèle pas encore vérifié dans CyModelHub.";
    else if (resolution.status == cymodelhub::Availability::incomplete)
        result.message = "Modèle incomplet dans CyModelHub.";
    else if (resolution.status == cymodelhub::Availability::invalid)
        result.message = "Validation du modèle échouée dans CyModelHub.";
    else if (resolution.status == cymodelhub::Availability::incompatible)
        result.message = "Modèle incompatible avec les critères demandés.";
    else if (resolution.status == cymodelhub::Availability::ambiguous)
        result.message = "Plusieurs modèles correspondent : choisissez une entrée du catalogue.";
    else result.message = "Installation du modèle en cours dans CyModelHub.";
    return result;
}
void Cancelled(std::stop_token stop) {
    if (stop.stop_requested()) throw cymodelhub::Error("Cancelled", "Request cancelled");
}
}
std::string Utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}
Result List(const std::string& service, const std::string& text, std::size_t offset) {
    try {
        cymodelhub::Client hub(Options(service));
        cymodelhub::Query query;
        query.text = text; query.offset = offset; query.limit = 100;
        Result result; result.status = "listed";
        for (const auto& model : hub.list(query, &result.total)) result.models.push_back(Describe(model));
        return result;
    } catch (const cymodelhub::Error& error) { return Failure(error); }
      catch (const std::exception&) { return Failure({"ClientError", "Client failed"}); }
}
Result Resolve(const std::string& service, const std::string& wanted) {
    try {
        cymodelhub::Client hub(Options(service));
        const auto model = hub.resolve(wanted);
        if (!model) { Result result; result.status = "absent"; result.message = "Modèle absent du catalogue CyModelHub."; return result; }
        cymodelhub::Requirement need;
        need.id = model->id;
        return Describe(hub.check(need));
    } catch (const cymodelhub::Error& error) { return Failure(error); }
      catch (const std::exception&) { return Failure({"ClientError", "Client failed"}); }
}
Result CharacterCheckpoint(const std::string& service, const std::string& modelId) {
    auto result = Resolve(service, modelId);
    if (result.ready() && (result.path.extension() != ".safetensors" ||
                           !std::filesystem::is_regular_file(result.path))) {
        result.path.clear();
        result.status = "incompatible";
        result.message = "Choisissez un checkpoint .safetensors local vérifié dans CyModelHub.";
    }
    return result;
}
Result Subject(const std::string& service, const std::string& modelId, bool install,
               std::stop_token stop, const SubjectSource& source) {
    try {
        Cancelled(stop);
        cymodelhub::Client hub(Options(service));
        cymodelhub::Requirement need;
        need.id = modelId; need.file = SubjectFile; need.format = "onnx"; need.integrity = "hashes";
        if (!source.sha256.empty()) {
            need.sha256 = source.sha256;
            need.files = {{SubjectFile, {}, source.sha256, "weights"}};
        }
        auto found = hub.check(need);
        auto progress = [stop](const cymodelhub::Json&) { Cancelled(stop); };
        if (found.status == cymodelhub::Availability::unverified && found.model) {
            hub.wait(hub.verify(found.model->id), std::chrono::hours(6), progress);
            found = hub.check(need);
        }
        Cancelled(stop);
        if (install && (found.status == cymodelhub::Availability::absent ||
                        found.status == cymodelhub::Availability::installing ||
                        found.status == cymodelhub::Availability::incomplete)) {
            // A user-selected record is never silently replaced with the default model.
            if (!modelId.empty()) return Describe(found);
            cymodelhub::InstallRequest request;
            request.url = source.url; request.filename = SubjectFile; request.sha256 = source.sha256;
            const auto installation = hub.install(std::move(request));
            try { hub.wait(installation, std::chrono::hours(6), progress); }
            catch (...) {
                if (stop.stop_requested() && !installation.ticket.empty()) {
                    try { hub.leave(installation); } catch (...) {}
                }
                throw;
            }
            Cancelled(stop);
            found = hub.check(need); // A completed job is not, by itself, proof of compatibility.
        }
        auto result = Describe(found);
        if (result.ready() && (result.path.filename() != SubjectFile || result.path.extension() != ".onnx")) {
            result.path.clear(); result.status = "incompatible";
            result.message = "Le moteur de sujet attend isnet-general-use.onnx.";
        }
        return result;
    } catch (const cymodelhub::Error& error) { return Failure(error); }
      catch (const std::exception&) { return Failure({"ClientError", "Client failed"}); }
}
} // namespace sx::modelhub
