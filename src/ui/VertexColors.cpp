// Masks carried by the vertices of the model (COLOR_0): baked curvature, channels of the project, elevation or constants,
// with the role of each component kept in the project and written in the exports.
#include "ui/App.h"
#include "ui/AiSchema.h"
#include "ui/Procedural.h"
#include "render/MeshPaint.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

namespace sx {
namespace {

constexpr const char* kKeys[] = {"r", "g", "b", "a"};
constexpr const char* kBaked[] = {"ao", "convexity", "concavity", "thickness"};  // R, G, B, A of the mesh maps

struct Component {
    enum { Value, Keep, Baked, Channel, Up, Elevation } kind = Keep;
    int index = 0;              // component of the baked maps, or channel of the project
    float value = 0, low = 0, high = 1;
    bool invert = false;
};

struct Input {
    std::array<Component, 4> parts;
    MeshData mesh;
    gpu::ReadbackPtr baked;
    std::array<gpu::ReadbackPtr, (int)PbrChannel::Count> channels;
};

float Texel(const gpu::Readback& rb, int x, int y, int c, bool encoded) {
    x = ((x % (int)rb.width) + rb.width) % rb.width;
    y = ((y % (int)rb.height) + rb.height) % rb.height;
    const size_t i = ((size_t)y * rb.width + x) * 4;
    auto read = [&](int k) {
        if (rb.format == gpu::Format::RGBA8) return rb.data[i + k] / 255.f;
        return rb.format == gpu::Format::RGBA32F ? reinterpret_cast<const float*>(rb.data.data())[i + k] : HalfToFloat(reinterpret_cast<const u16*>(rb.data.data())[i + k]);
    };
    if (!encoded) return read(c);
    const float a = read(3);
    return a > 1e-4f ? LinearToSrgb(std::max(0.f, read(c) / std::min(a, 1.f))) : 0.f;
}

// Bilinear, a little inside the triangle: the color of the vertex is never read in the empty space between UV islands.
float Sample(const gpu::Readback& rb, float2 uv, float2 center, int c, bool encoded) {
    const float dx = (center.x - uv.x) * rb.width, dy = (center.y - uv.y) * rb.height, length = std::sqrt(dx * dx + dy * dy);
    const float move = length > 1e-6f ? std::min(1.5f / length, .5f) : 0;
    const float x = (uv.x + (center.x - uv.x) * move) * rb.width - .5f, y = (uv.y + (center.y - uv.y) * move) * rb.height - .5f;
    const int ix = (int)std::floor(x), iy = (int)std::floor(y);
    const float fx = x - ix, fy = y - iy;
    return (Texel(rb, ix, iy, c, encoded) * (1 - fx) + Texel(rb, ix + 1, iy, c, encoded) * fx) * (1 - fy) +
           (Texel(rb, ix, iy + 1, c, encoded) * (1 - fx) + Texel(rb, ix + 1, iy + 1, c, encoded) * fx) * fy;
}

std::vector<float4> Compute(const Input& in) {
    const MeshData& mesh = in.mesh;
    const size_t count = mesh.vertices.size();
    // Vertices split by the UVs or the normals share their value: no visible seam.
    std::vector<u32> group(count);
    struct Key { float x, y, z; bool operator==(const Key&) const = default; };
    struct Hash { size_t operator()(const Key& k) const { return std::hash<float>{}(k.x) * 73856093u ^ std::hash<float>{}(k.y) * 19349663u ^ std::hash<float>{}(k.z) * 83492791u; } };
    std::unordered_map<Key, u32, Hash> seen;
    seen.reserve(count);
    float lo = 1e30f, hi = -1e30f;
    for (size_t i = 0; i < count; ++i) {
        const auto& p = mesh.vertices[i].pos;
        group[i] = seen.emplace(Key{p.x + 0.f, p.y + 0.f, p.z + 0.f}, (u32)seen.size()).first->second;
        lo = std::min(lo, p.y);
        hi = std::max(hi, p.y);
    }
    std::vector<float4> out(count);
    if (mesh.color0.size() == count) out = mesh.color0;
    for (int k = 0; k < 4; ++k) {
        const auto& part = in.parts[k];
        if (part.kind == Component::Keep) continue;
        std::vector<double> sum(seen.size());
        std::vector<u32> weight(seen.size());
        const gpu::Readback* image = part.kind == Component::Baked ? in.baked.get() : part.kind == Component::Channel ? in.channels[part.index].get() : nullptr;
        if (image) for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
            const u32* v = &mesh.indices[t];
            const float2 center = (mesh.vertices[v[0]].uv + mesh.vertices[v[1]].uv + mesh.vertices[v[2]].uv) * (1 / 3.f);
            for (int c = 0; c < 3; ++c) {
                const float s = Sample(*image, mesh.vertices[v[c]].uv, center, part.kind == Component::Baked ? part.index : 0, part.kind == Component::Channel);
                if (!std::isfinite(s)) continue;
                sum[group[v[c]]] += s;
                ++weight[group[v[c]]];
            }
        }
        for (size_t i = 0; i < count; ++i) {
            const auto& vertex = mesh.vertices[i];
            float v = part.value;
            if (image) v = weight[group[i]] ? float(sum[group[i]] / weight[group[i]]) : 0.f;
            else if (part.kind == Component::Up) v = vertex.normal.y * .5f + .5f;
            else if (part.kind == Component::Elevation) v = (vertex.pos.y - lo) / std::max(hi - lo, 1e-9f);
            v = std::clamp((v - part.low) / (part.high - part.low), 0.f, 1.f);
            out[i][k] = part.invert ? 1 - v : v;
        }
    }
    return out;
}

}  // namespace

void App::RegisterVertexColors() {
    using namespace ai;
    Json component = Json::Object();
    component["description"] = "Un nombre constant, ou {source, low, high, invert, role}. source : ao, convexity, concavity, thickness (cartes cuites du modèle), "
        "channel:roughness ou tout autre canal du projet, up (faces vers le haut), elevation (du bas vers le haut), keep (valeur actuelle). role décrit l'usage dans le moteur";
    bridge.Register({"shaderixel.paint3d_vertex_colors",
        "Écrit des masques dans les couleurs de sommets du modèle, par exemple r = usure des arêtes et g = saleté des creux, et garde le rôle de chaque composante avec le projet. "
        "low et high sont les valeurs écrites 0 et 1. Les valeurs sont prises aux sommets : un modèle peu dense donne un masque grossier. "
        "ao, convexity, concavity et thickness demandent paint3d.bake (kind smart_masks). paint3d.export_gltf écrit ensuite COLOR_0 et les rôles. "
        "Sans argument, lecture des rôles et des valeurs. clear les retire.",
        Schema({{"r", component}, {"g", component}, {"b", component}, {"a", component}, {"clear", T("boolean")}}),
        true, {}, [this](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || !v->mesh || v->doc->kind != 1) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            auto bad = [](const std::string& why) { return AiResult::Fail("InvalidParameters", why); };
            auto describe = [](const DocView& view) {
                const MeshData& mesh = view.mesh->data;
                Json r = Json::Object();
                r["present"] = mesh.colorComponents >= 3 && mesh.color0.size() == mesh.vertices.size();
                r["vertices"] = (u32)mesh.vertices.size();
                r["components"] = Json::Object();
                const Json& roles = std::as_const(view.doc->S().inputs.sources)["vertexColors"];
                if (r["present"].B()) for (int k = 0; k < mesh.colorComponents; ++k) {
                    float lo = 1e30f, hi = -1e30f;
                    double sum = 0;
                    for (const auto& c : mesh.color0) { lo = std::min(lo, c[k]); hi = std::max(hi, c[k]); sum += c[k]; }
                    Json row = roles[kKeys[k]].IsObject() ? roles[kKeys[k]] : Json::Object();
                    row["min"] = lo;
                    row["max"] = hi;
                    row["mean"] = sum / std::max<size_t>(1, mesh.color0.size());
                    r["components"][kKeys[k]] = row;
                }
                return r;
            };
            if (!p.Size()) return AiResult::Ok(describe(*v));
            if (p["clear"].B()) {
                Edit e(*v->doc, v->history, "Couleurs de sommets");
                v->doc->S().inputs.sources.Erase("vertexColors");
                e.Commit();
                v->mesh->data.color0.clear();
                v->mesh->data.colorComponents = 0;
                v->doc->dirty = true;
                return AiResult::Ok(describe(*v));
            }
            auto in = std::make_shared<Input>();
            Json roles = std::as_const(v->doc->S().inputs.sources)["vertexColors"];
            if (!roles.IsObject()) roles = Json::Object();
            const bool present = v->mesh->data.color0.size() == v->mesh->data.vertices.size() && v->mesh->data.colorComponents == 4;
            bool baked = false;
            u32 channels = 0;
            for (int k = 0; k < 4; ++k) {
                auto& part = in->parts[k];
                if (!p.Has(kKeys[k])) {  // not asked: kept, or 0 (1 in alpha) in new colors
                    if (!present) { part.kind = Component::Value; part.value = k == 3; }
                    continue;
                }
                const Json& j = p[kKeys[k]];
                if (j.GetType() == Json::Type::Number) {
                    part.kind = Component::Value;
                    part.value = j.F();
                    roles[kKeys[k]] = Json::Object();
                    roles[kKeys[k]]["source"] = "constant";
                    if (part.value < 0 || part.value > 1) return bad(std::string(kKeys[k]) + " attend une valeur de 0 à 1");
                    continue;
                }
                if (!j.IsObject()) return bad(std::string(kKeys[k]) + " attend un nombre ou un objet avec source");
                const std::string source = j["source"].S(j.Has("value") ? "constant" : "");
                part.low = j["low"].F(0);
                part.high = j["high"].F(1);
                part.invert = j["invert"].B();
                if (std::fabs(part.high - part.low) < 1e-6f) return bad("low et high doivent différer");
                if (source == "constant") { part.kind = Component::Value; part.value = j["value"].F(); }
                else if (source == "keep") part.kind = Component::Keep;
                else if (source == "up") part.kind = Component::Up;
                else if (source == "elevation") part.kind = Component::Elevation;
                else if (source.rfind("channel:", 0) == 0) {
                    const auto c = procedural::ChannelFromKey(source.substr(8));
                    if (!c || *c == PbrChannel::BaseColor || *c == PbrChannel::Normal || *c == PbrChannel::Emissive) return bad("Canal à une valeur attendu, " + source);
                    if (!(v->doc->pbrChannels & 1u << (int)*c)) return bad("Le projet n'a pas le canal " + source.substr(8));
                    part.kind = Component::Channel;
                    part.index = (int)*c;
                    channels |= 1u << (int)*c;
                } else {
                    const auto it = std::ranges::find(kBaked, source, [](const char* name) { return std::string(name); });
                    if (it == std::end(kBaked)) return bad("source inconnue " + source);
                    part.kind = Component::Baked;
                    part.index = int(it - std::begin(kBaked));
                    baked = true;
                }
                if (part.kind == Component::Keep && !j.Has("role")) continue;
                Json row = part.kind == Component::Keep && roles[kKeys[k]].IsObject() ? roles[kKeys[k]] : Json::Object();
                for (const char* key : {"source", "low", "high", "invert", "role"}) if (j.Has(key) && (part.kind != Component::Keep || std::string(key) == "role")) row[key] = j[key];
                roles[kKeys[k]] = row;
            }
            if (baked && !(v->mesh->maps && v->mesh->mapsForRevision == v->mesh->revision))
                return AiResult::Fail("NotReady", "Cuisez d'abord les cartes du modèle : paint3d.bake, action start, kind smart_masks");
            const u32 uid = v->uid, revision = v->mesh->revision;
            return WhenMaterialsReady(*v, [=, this](DocView& view) {
                return WhenChannelsReady(view, [=, this](DocView& view) {
                    if (baked) in->baked = ctx->ReadbackTexture(view.mesh->maps.get());
                    for (int c = 0; c < (int)PbrChannel::Count; ++c) if (channels & 1u << c) {
                        auto* texture = ChannelTexture(view, (PbrChannel)c);
                        if (!texture) return AiResult::Fail("RenderError", "Canal indisponible");
                        in->channels[c] = ctx->ReadbackTexture(texture);
                    }
                    in->mesh.vertices = view.mesh->data.vertices;
                    in->mesh.indices = view.mesh->data.indices;
                    if (present) in->mesh.color0 = view.mesh->data.color0;
                    auto job = std::make_shared<std::future<std::vector<float4>>>();
                    AiResult r;
                    r.done = false;
                    r.ended = [job] { return !job->valid() || job->wait_for(std::chrono::seconds(0)) == std::future_status::ready; };
                    r.poll = [=, this](AiResult& out) {
                        if (!job->valid()) {
                            if (in->baked && !in->baked->ready) return false;
                            for (const auto& rb : in->channels) if (rb && !rb->ready) return false;
                            *job = std::async(std::launch::async, [in] { return Compute(*in); });
                            return false;
                        }
                        if (job->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
                        std::vector<float4> colors;
                        try { colors = job->get(); }
                        catch (const std::exception& e) { out = AiResult::Fail("InternalError", e.what()); return true; }
                        DocView* target = nullptr;
                        for (auto& d : docs) if (d->uid == uid) target = d.get();
                        if (!target || !target->mesh || target->mesh->revision != revision || target->mesh->data.vertices.size() != colors.size()) {
                            out = AiResult::Fail("Conflict", "Le modèle a changé pendant le calcul");
                            return true;
                        }
                        Edit e(*target->doc, target->history, "Couleurs de sommets");
                        target->doc->S().inputs.sources["vertexColors"] = roles;
                        e.Commit();
                        target->mesh->data.color0 = std::move(colors);
                        target->mesh->data.colorComponents = 4;
                        target->doc->dirty = true;
                        out = AiResult::Ok(describe(*target));
                        return true;
                    };
                    return r;
                });
            });
        }});
}

}  // namespace sx
