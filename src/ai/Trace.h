#pragma once
#include <cymcp/insight.hpp>
#include <filesystem>
#if CYMCP_INSIGHT_ENABLED
#include <CyInsightLib/CyInsight.hpp>
#include <cstdlib>
#include <cstdio>
#endif

namespace sx::mcp {
// Declare before all SDK consumers: their workers finish before this session stops.
class TraceSession {
#if CYMCP_INSIGHT_ENABLED
    cyi::Session session;
#endif
public:
    TraceSession() {
#if CYMCP_INSIGHT_ENABLED
        if (const auto* path = std::getenv("SHADERIXEL_TRACE_FILE"); path && *path) {
            cyi::Config config;
            config.file = path;
            std::string error;
            if (!session.Start(config, error)) std::fputs("CyInsight capture could not start\n", stderr);
        }
#endif
        CYMCP_INSIGHT_THREAD_NAME("Shaderixel/Main");
    }
};
}
