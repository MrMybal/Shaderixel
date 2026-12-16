#pragma once
#include "mesh/SurfaceStudio.h"

namespace sx::studio {
// All ids crossing the API are one-based. Only visible members of the requested page may be proposed.
struct HybridPlan {
    std::string context;
    Json groups=Json::Array();
    std::vector<Bitmap> boards;
};
HybridPlan PrepareHybrid(const MeshData& mesh,const Layout& layout,u32 offset,u32 count,const std::string& context);
std::string HybridPrompt(const HybridPlan& plan);
bool ResolveHybrid(const HybridPlan& plan,const Json& answers,Json& result);
} // namespace sx::studio
