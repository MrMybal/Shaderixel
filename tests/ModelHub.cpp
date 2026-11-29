#include "ai/ModelHub.h"
#include <cymodelhub/client.hpp>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
namespace mh = sx::modelhub;
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
    std::cout << "PASS: " << message << '\n';
}
int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const std::string mode = argv[1], service = argv[2];
    const fs::path root = fs::u8path(argv[3]);
    try {
        if (mode == "unavailable") {
            const auto result = mh::List(service, "");
            check(result.errorCode == "ServiceUnavailable" && result.message.find(mh::SetupUrl) != std::string::npos,
                  "unavailable service has a clear error and the official setup link");
            return 0;
        }
        cymodelhub::Options options;
        options.service_executable = fs::u8path(service);
        options.start_service = mode != "alive" && mode != "stop";
        cymodelhub::Client hub(options);
        if (mode == "stop") { hub.invoke("hub_shutdown"); return 0; }
        check(hub.available(), "client connects to the isolated real service");
        if (mode == "alive") return 0;
        if (mode == "install") {
            if (argc < 6) return 2;
            mh::SubjectSource source{argv[4], argv[5]};
            cymodelhub::InstallRequest request;
            request.url = source.url; request.filename = mh::SubjectFile; request.sha256 = source.sha256;
            const auto first = hub.install(request);
            const auto result = mh::Subject(service, "", true, {}, source);
            check(result.ready(), "subject installation joins and waits for the shared job");
            const auto model = hub.wait(first);
            check(result.path == model.path && fs::is_regular_file(result.path), "both callers receive the same shared file");
            check(mh::Subject(service, "", false, {}, source).path == result.path, "subsequent use resolves the installed path directly");
            return 0;
        }
        const auto missing = mh::Resolve(service, "shaderixel-fiction-model-does-not-exist");
        check(missing.status == "absent" && missing.path.empty(), "fictitious absent model never produces a usable path");
        check(mh::Subject(service, "", false).status == "absent", "missing engine model does not download implicitly");
        const auto folder = root / fs::u8path("shared modèle");
        fs::create_directories(folder);
        const auto file = folder / mh::SubjectFile;
        // Deliberately fictitious model bytes: catalogue/path checks only, never inference.
        const std::string bytes(300000, 'S');
        std::ofstream(file, std::ios::binary).write(bytes.data(), bytes.size());
        hub.invoke("roots_add", {{"path", mh::Utf8(folder)}});
        cymodelhub::Package package;
        package.name = "Shaderixel fictitious subject";
        package.application = "Shaderixel-test";
        package.format = "onnx"; package.type = "model"; package.modality = "image";
        package.entry = mh::SubjectFile;
        package.files = {{mh::SubjectFile, bytes.size(), "", "weights"}};
        const auto registered = hub.wait(hub.register_model(folder, package));
        check(registered.state == "ready", "synthetic package is registered with its recorded hashes");
        fs::permissions(file, fs::perms::owner_read | fs::perms::group_read | fs::perms::others_read,
                        fs::perm_options::replace);
        const auto catalogue = mh::List(service, "Shaderixel fictitious");
        check(catalogue.models.size() == 1 && catalogue.models.front().id == registered.id,
              "application catalogue lists the fictitious model");
        const auto resolved = mh::Resolve(service, "Shaderixel fictitious subject");
        check(resolved.ready() && resolved.path == file, "user resolution returns the package entry, not a private copy");
        const auto subject = mh::Subject(service, registered.id, false);
        check(subject.ready() && subject.path == file, "strict subject check returns the original Unicode shared path");
        std::ifstream input(file, std::ios::binary);
        const std::string after((std::istreambuf_iterator<char>(input)), {});
        check(after == bytes, "read-only shared weights are unchanged");
        std::stop_source stop;
        stop.request_stop();
        check(mh::Subject(service, registered.id, true, stop.get_token()).errorCode == "Cancelled",
              "cancelled application work does not start an installation");
        check(mh::Subject(service, "missing-explicit-choice", true).status == "absent",
              "an absent saved choice is not replaced or downloaded as another model");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
