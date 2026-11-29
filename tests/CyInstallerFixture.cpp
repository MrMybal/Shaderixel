#include "core/Json.h"
#include <fstream>
#include <iostream>
#include <thread>
using namespace sx;
int main(int argc, char** argv) {
    const auto mode = getenv("SX_CY_FIXTURE_MODE");
    const std::string selected = mode ? mode : "";
    if (const auto file = getenv("SX_CY_FIXTURE_LOG")) {
        std::ofstream log(Utf8Path(file), std::ios::app);
        for (int i = 1; i < argc; ++i) log << argv[i] << '|';
        log << '\n';
    }
    if (argc < 3 || std::string(argv[1]) != "--json") {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return 0;
    }
    const std::string command = argv[2];
    if (selected == "hang" && command == "check")
        std::this_thread::sleep_for(std::chrono::seconds(30));
    const int code = selected == "error" ? 5 : selected == "rollback" && command == "startup" ? 103 :
                     command == "check" ? 100 : 0;
    std::cout << "{\"type\":\"progress\",\"message\":\"fixture\"}\n";
    if (selected == "missing") return code;
    Json result = Json::Object();
    result["type"] = "result"; result["code"] = code;
    result["latest_version"] = "1.2.3";
    result["message"] = code == 5 ? "offline fixture error" : "fixture";
    std::cout << result.Dump(0) << '\n';
    return code;
}
