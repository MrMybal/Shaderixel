#pragma once
#include "doc/Document.h"

namespace sx::iceqa {
// Preserve the precedence of existing projects. Explicit ice overrides also select
// its tint and depth as a unit. Path tracing measures the actual exit distance.
inline bool PreferIce(const MaterialInputs& in) {
    return in.ice["enabled"].B() && in.ice["diffusionSource"].S()=="ice";
}
inline bool UseFinish(const MaterialInputs& in) {
    return in.sources["finish"].Has("scatter") && !PreferIce(in);
}
inline Json Effective(const MaterialInputs& in) {
    const auto& ice=in.ice;
    const auto& finish=in.sources["finish"];
    bool active=ice["enabled"].B() && in.masks;
    bool use=UseFinish(in);
    Json out=Json::Object();
    out["policy"]=ice["diffusionSource"].S("auto");
    out["bothConfigured"]=active && finish.Has("scatter");
    out["localScatterDelta"]=bool(in.opticsFlags&4);
    for (auto target:{"raster","pathtrace","unreal"}) {
        auto& contribution=out[target];
        bool path=std::string_view(target)=="pathtrace";
        bool mask=active && !path;
        bool profile=active && !use && (!path || PreferIce(in));
        contribution["source"]=profile?"ice":use?"finish":"none";
        contribution["strength"]=profile?ice["ScatterStrength"].F():use?finish["scatter"].F():0.f;
        contribution["depthCm"]=profile?ice["DepthCm"].F():finish["depthCm"].F(1);
        contribution["tint"]=profile?ice["TransmissionTint"]:finish["tint"];
        contribution["thicknessSource"]=path?"closedGeometry":mask?"mask.A":"finish.thicknessCm";
        if (mask) {
            double scale=ice["Scale"].Num(1);
            double span=in.profile["spanCm"].Num()*scale;
            contribution["spanCm"]=in.profile["spanCm"];
            contribution["scale"]=scale;
            contribution["alphaHalfCm"]=span*.25;
            const auto& stats=in.profile["validation"]["channels"]["A"];
            if (stats.Has("min")) {
                for (auto key:{"min","max"}) {
                    double a=std::clamp(stats[key].Num(),0.,1.);
                    contribution["vertexThicknessCm"][key]=a*a*span;
                }
            }
        } else if (!path) contribution["thicknessCm"]=finish["thicknessCm"].F(1);
        if (path) contribution["unitToCm"]=finish["unitToCm"].F(100);
    }
    return out;
}
} // namespace sx::iceqa
