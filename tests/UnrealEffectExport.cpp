#include "doc/EffectGraph.h"

#include <cstdio>

using namespace sx;

// The generated script carries the material definition and overrides as separate dictionaries.
static Json Dictionary(const EGUnrealExport& ex, const std::string& name) {
    const auto prefix = "\n" + name + " = ";
    auto begin = ex.python.find(prefix);
    if (begin == std::string::npos) return {};
    begin += prefix.size();
    const auto end = ex.python.find("\n}", begin);
    Json data;
    if (end == std::string::npos || !Json::Parse(ex.python.substr(begin, end + 2 - begin), data)) return {};
    return data;
}

int main() {
    int failures = 0;
    auto check = [&](bool ok, const char* message) {
        if (!ok) { std::fprintf(stderr, "FAIL %s\n", message); ++failures; }
    };
    EffectGraph graph;
    auto add = [&](const char* op, std::vector<EGLink> links = {}) {
        EGNode n;
        n.id = graph.nextId++;
        n.op = op;
        n.inputs = std::move(links);
        graph.nodes.push_back(n);
        return n.id;
    };
    const Id uv = add("uv");
    const Id wrap = add("frac", {{uv}});
    const Id sample = add("sample", {{wrap}});
    const Id wear = add("param");
    graph.Find(wear)->name = "Wear";
    graph.Find(wear)->value.x = 0.25f;
    const Id mul = add("mul", {{sample}, {wear}});
    add("output", {{mul}, {}, {wrap}});
    add("param");  // disconnected
    const auto original = graph.Serialize();
    auto legacy = ExportEffectGraphToUnreal(graph, "M_Test", "/Game/Test");
    check(legacy.error.empty() && Dictionary(legacy, "spec")["mode"].S() == "translucent", "default mode");
    check(legacy.customCode.find("Tex0Sampler, n2_0)") != std::string::npos, "translucent UVs");
    check(legacy.python.find("delete_asset") == std::string::npos, "never delete a material");

    EGUnrealOptions opt;
    opt.mode = EGUnrealMode::Coating;
    opt.instanceName = "MI_One";
    opt.textures[0] = "/Game/Textures/T_Mask";
    opt.detailNormal = "/Game/Textures/T_Detail_N";
    opt.values["P_Wear"].x = 0.75f;
    opt.palette["Paint"] = {0.25f, 0.5f, 1, 1};
    auto run = [&] { return ExportEffectGraphToUnreal(graph, "M_Test", "/Game/Test", opt); };
    auto coating = run();
    const Json spec = Dictionary(coating, "spec");
    const Json values = Dictionary(coating, "values");
    check(coating.error.empty() && spec["mode"].S() == "coating" && coating.usedInputs == std::set<int>{0}, "coating mode");
    check(coating.customCode.find("Tex0Sampler, UV)") != std::string::npos &&
          coating.customCode.find("(n2_0).x") != std::string::npos, "sampler bypasses frac but alpha keeps it");
    check(spec["textures"]["Tex0"]["path"].S() == opt.textures[0] && spec["normal"].S() == opt.detailNormal, "shared textures");
    check(spec["params"].Size() == 1 && spec["params"].At(0)["default"].F() == 0.25f, "parent defaults");
    check(values.Size() == 2 && values["Wear"].F() == 0.75f && Float4FromJson(values["Paint"]) == opt.palette["Paint"], "live values");
    opt.instanceName = "MI_Two";
    opt.values["P_Wear"].x = 0.125f;
    check(Dictionary(run(), "spec").Dump() == spec.Dump(), "variants share an identical parent");
    opt.instanceOnly = true;
    auto transfer = run();
    check(transfer.error.empty() && Dictionary(transfer, "values")["Wear"].F() == 0.125f &&
          transfer.python.find("create_material_expression") == std::string::npos &&
          transfer.python.find("save(parent)") == std::string::npos, "transfer only touches instance");
    opt.instanceOnly = false;
    opt.mode = EGUnrealMode::BaseColor;
    auto base = run();
    check(Dictionary(base, "spec")["mode"].S() == "base" && !Dictionary(base, "values").Has("Paint") &&
          base.customCode == legacy.customCode, "base color preserves sampling and ignores coating palette");
    check(!ExportEffectGraphToUnreal(graph, "M_Test", "/Game/../Test", opt).error.empty(), "reject invalid package");
    opt.mode = EGUnrealMode::SkinSSSWrinkles;
    opt.subsurfaceProfile = "/Game/Test/SSS";
    auto skin = run();
    check(skin.error.empty() && Dictionary(skin, "spec")["regions"].Size()==8 &&
          Dictionary(skin,"spec")["profile"].S()==opt.subsurfaceProfile && skin.customCode.empty(),
          "parametric skin material independent of graph");
    opt.mode = EGUnrealMode::SkinStylized;
    check(Dictionary(run(),"spec")["mode"].S()=="skin_stylized","stylized skin");
    opt.instanceName = "m_test";
    check(!run().error.empty(), "reject parent and instance collision");
    check(graph.Serialize() == original, "export leaves source graph unchanged");
    return failures ? 1 : 0;
}
