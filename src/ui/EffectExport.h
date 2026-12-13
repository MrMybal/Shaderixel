#pragma once

#include "doc/Document.h"
#include "doc/EffectGraph.h"
#include "render/Renderer.h"

namespace sx {

// Re-evaluate the same pins as the viewport, including edits made earlier
// in this script before the next frame is rendered.
inline std::vector<float4> EffectValues(Document& doc, Renderer& renderer, const EffectInstance& fx, Id source) {
    if (source && doc.Mode() == DocMode::Nodes) {
        const auto* node = doc.S().graph.Find(source);
        if (node && &node->fx == &fx && !node->paramPins.empty()) {
            renderer.BeginGraph(doc);
            return renderer.EffectParams(doc, *node);
        }
    }
    return fx.params;
}

// Keep linear values for Unreal. The inspector displays sRGB swatches.
inline void ReadUnrealValues(EGUnrealOptions& options, Document& doc, Renderer& renderer, const EffectInstance& fx, Id source) {
    options.width = int(doc.Width());
    options.height = int(doc.Height());
    options.values.clear();
    const auto values = EffectValues(doc, renderer, fx, source);
    if (auto def = fx.Def())
        for (size_t i = 0; i < def->params.size() && i < values.size(); ++i)
            options.values[def->params[i].id] = values[i];
}

struct CoatingPalette {
    Id node;
    std::string name;
    std::map<std::string, float4> colors;
};

inline std::vector<CoatingPalette> CoatingPalettes(Document& doc, Renderer& renderer, Id source) {
    std::vector<CoatingPalette> palettes;
    if (!source || doc.Mode() != DocMode::Nodes) return palettes;
    for (const Node& n : doc.S().graph.nodes) {
        if (n.kind != NodeKind::Effect || n.bypass || !n.fx.enabled || n.inputs.empty() || n.inputs[0] != source) continue;
        auto def = n.fx.Def();
        if (!def) continue;
        CoatingPalette palette{n.id, n.name, {}};
        const auto values = EffectValues(doc, renderer, n.fx, n.id);
        for (size_t i = 0; i < def->params.size(); ++i) {
            const auto& p = def->params[i];
            if (p.type != ParamType::Color) continue;
            const auto name = p.id.starts_with("P_") ? p.id.substr(2) : p.id;
            if (name == "Paint" || name == "Alloy" || name == "Oxide")
                palette.colors[name] = i < values.size() ? values[i] : p.def;
        }
        if (palette.colors.size() == 3) palettes.push_back(std::move(palette));
    }
    return palettes;
}

}  // namespace sx
