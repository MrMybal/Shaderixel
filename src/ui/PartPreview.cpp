// Paint 3D: the material on the real parts (see PartPreview.h). Contact sheet for the assistants, live window for people.

#include "ui/PartPreview.h"
#include "ui/App.h"
#include "ui/AiSchema.h"
#include "ui/Lang.h"
#include "ui/Theme.h"
#include "io/ImageWrite.h"
#include "render/Dispatch.h"
#include "stb_image.h"

#include <atomic>
#include <filesystem>
#include <fstream>

namespace sx {
namespace {

using ai::Enum;
using ai::Range;
using ai::T;

constexpr size_t kKeptParts = 8;
constexpr u32 kGutter = 4;

using Bytes = std::vector<u8>;

struct Pixels {
    int w = 0, h = 0;
    Bytes rgba;
    explicit operator bool() const { return !rgba.empty(); }
};

// Context maps only: the tested material keeps the resolution of its project.
Pixels Decode(const u8* data, size_t size, int limit, bool color) {
    Pixels out;
    int w = 0, h = 0, channels = 0;
    if (!data || !size || size > size_t(INT_MAX) || !stbi_info_from_memory(data, int(size), &w, &h, &channels) || w > 16384 || h > 16384) return out;
    std::unique_ptr<u8, void (*)(void*)> image(stbi_load_from_memory(data, int(size), &w, &h, &channels, 4), stbi_image_free);
    if (!image) return out;
    const float k = std::min(1.f, float(limit) / std::max(w, h));
    out.w = std::max(1, int(w * k));
    out.h = std::max(1, int(h * k));
    if (out.w == w && out.h == h) out.rgba.assign(image.get(), image.get() + size_t(w) * h * 4);
    else out.rgba = ResizeRgba8(image.get(), w, h, out.w, out.h, color);
    if (out.rgba.size() != size_t(out.w) * out.h * 4) out = {};
    return out;
}

// rgb: painted (sRGB encoded) or linear values, stored linear like the channels of a project.
template <class F> PartModel::Map Bake(int w, int h, F&& pixel) {
    PartModel::Map m;
    m.w = std::max(1, w);
    m.h = std::max(1, h);
    m.half.resize(size_t(m.w) * m.h * 4);
    for (size_t i = 0; i < size_t(m.w) * m.h; ++i) {
        const float3 c = pixel(i);
        m.half[i * 4] = FloatToHalf(c.x);
        m.half[i * 4 + 1] = FloatToHalf(c.y);
        m.half[i * 4 + 2] = FloatToHalf(c.z);
        m.half[i * 4 + 3] = FloatToHalf(1.f);
    }
    return m;
}

float3 Gray(float v) { v = SrgbToLinear(std::clamp(v, 0.f, 1.f)); return {v, v, v}; }

PartModel::Look ReadLook(const MeshMaterialInfo& m, const std::filesystem::path& folder, int limit) {
    PartModel::Look look;
    const auto shared = [&](const std::shared_ptr<const Bytes>& a, const MeshMaterialInfo::TiledMap& b, bool color = false) {
        const auto& data = a ? a : b.data;
        return data ? Decode(data->data(), data->size(), limit, color) : Pixels{};
    };
    Pixels base = m.baseColorData.empty() ? shared(nullptr, m.tiledBaseColor, true)
                                          : Decode(m.baseColorData.data(), m.baseColorData.size(), limit, true);
    if (!base && !m.baseColorPath.empty()) {
        auto file = Utf8Path(m.baseColorPath);
        if (file.is_relative()) file = folder / file;
        std::ifstream in(file, std::ios::binary | std::ios::ate);
        if (in && in.tellg() > 0 && in.tellg() < std::streamoff(256) << 20) {
            Bytes data(size_t(in.tellg()));
            if (in.seekg(0).read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size())))
                base = Decode(data.data(), data.size(), limit, true);
        }
    }
    const bool factors = m.pbrFactors || !base;
    look.base = Bake(base.w, base.h, [&](size_t i) {
        const float3 k = factors ? float3{m.baseColor.x, m.baseColor.y, m.baseColor.z} : float3{1, 1, 1};
        if (!base) return k;
        const u8* p = &base.rgba[i * 4];
        return float3{k.x * SrgbToLinear(p[0] / 255.f), k.y * SrgbToLinear(p[1] / 255.f), k.z * SrgbToLinear(p[2] / 255.f)};
    });
    const Pixels orm = shared(m.metalRoughData, m.tiledMetalRough);
    const float rough = !orm || m.pbrFactors ? m.roughness : 1.f, metal = !orm || m.pbrFactors ? m.metallic : 1.f;
    look.rough = Bake(orm.w, orm.h, [&](size_t i) { return Gray(rough * (orm ? orm.rgba[i * 4 + 1] / 255.f : 1.f)); });
    look.metal = Bake(orm.w, orm.h, [&](size_t i) { return Gray(metal * (orm ? orm.rgba[i * 4 + 2] / 255.f : 1.f)); });
    if (const Pixels normal = shared(m.normalData, m.tiledNormal))
        look.normal = Bake(normal.w, normal.h, [&](size_t i) {
            // glTF: Y up. The view reads the DirectX convention.
            const u8* p = &normal.rgba[i * 4];
            const float3 n = Normalize({(p[0] / 127.5f - 1) * m.normalScale, -(p[1] / 127.5f - 1) * m.normalScale, std::max(.01f, p[2] / 127.5f - 1)});
            return float3{SrgbToLinear(n.x * .5f + .5f), SrgbToLinear(n.y * .5f + .5f), SrgbToLinear(n.z * .5f + .5f)};
        });
    const Pixels ao = m.occlusionData ? Decode(m.occlusionData->data(), m.occlusionData->size(), limit, false) :
                      orm && (m.packedOcclusion || m.tiledPackedOcclusion) ? orm : Pixels{};
    if (ao) look.ao = Bake(ao.w, ao.h, [&](size_t i) { return Gray(ao.rgba[i * 4] / 255.f); });
    const bool glows = m.emissive.x > 0 || m.emissive.y > 0 || m.emissive.z > 0;
    if (glows) {
        const Pixels light = m.emissiveData ? Decode(m.emissiveData->data(), m.emissiveData->size(), limit, true) : Pixels{};
        look.emissive = Bake(light.w, light.h, [&](size_t i) {
            if (!light) return m.emissive;
            const u8* p = &light.rgba[i * 4];
            return float3{m.emissive.x * SrgbToLinear(p[0] / 255.f), m.emissive.y * SrgbToLinear(p[1] / 255.f), m.emissive.z * SrgbToLinear(p[2] / 255.f)};
        });
    }
    return look;
}

float2 Placed(float2 uv, const MeshMaterialInfo* m) {
    if (!m) return uv;
    const auto& t = m->tiledBaseColor.data ? m->tiledBaseColor : m->tiledNormal.data ? m->tiledNormal : m->tiledMetalRough;
    return t.data ? float2{uv.x * t.scale.x + t.offset.x, uv.y * t.scale.y + t.offset.y} : uv;
}

struct PartView {
    std::string label;
    Json camera;
    bool material = false;  // framed on the tested slots
};

struct KeepCamera {
    MeshScene& s;
    bool& relight;
    float yaw, pitch, distance, fov;
    bool ortho;
    float3 target;
    KeepCamera(MeshScene& scene, bool& light)
        : s(scene), relight(light), yaw(s.yaw), pitch(s.pitch), distance(s.distance), fov(s.fov), ortho(s.ortho), target(s.target) {}
    ~KeepCamera() {
        s.yaw = yaw; s.pitch = pitch; s.distance = distance; s.fov = fov; s.ortho = ortho; s.target = target;
        relight = true;
    }
};

Json CameraOf(const MeshScene& s) {
    Json r = Json::Object();
    r["yaw"] = s.yaw; r["pitch"] = s.pitch; r["distance"] = s.distance; r["fov"] = s.fov; r["ortho"] = s.ortho;
    for (float v : {s.target.x, s.target.y, s.target.z}) r["target"].Push(v);
    return r;
}

}  // namespace

std::string PartOptions::Key() const {
    Json r = Json::Object();
    for (const auto& s : slots) r["slots"].Push(s);
    r["uv"] = materialUv; r["period"] = period; r["repeat"] = repeat; r["unit"] = unit; r["others"] = int(others);
    return r.Dump();
}

std::string PartModel::Stamp(const std::string& path) {
    std::error_code ec;
    const auto file = Utf8Path(path);
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) return {};
    return std::to_string(size) + "/" + std::to_string(std::filesystem::last_write_time(file, ec).time_since_epoch().count());
}

std::shared_ptr<PartModel> PartModel::Load(const std::string& path) {
    auto part = std::make_shared<PartModel>();
    part->path = path;
    part->stamp = Stamp(path);
    auto& mesh = part->mesh;
    if (!LoadMesh(path, mesh, &part->error)) {
        part->error = "Modèle illisible : " + part->error;
        return part;
    }
    if (!mesh.hasUvs || mesh.indices.empty()) {
        part->error = "Ce modèle n’a pas d’UV : la matière ne peut pas y être placée.";
        return part;
    }
    for (const auto& v : mesh.vertices)
        if (!std::isfinite(v.uv.x) || !std::isfinite(v.uv.y) || !std::isfinite(v.pos.x) || !std::isfinite(v.pos.y) || !std::isfinite(v.pos.z)) {
            part->error = "Coordonnées non finies dans ce modèle.";
            return part;
        }
    NormalizeMesh(mesh);
    const auto folder = Utf8Path(path).parent_path();
    const int limit = mesh.materials.size() <= 8 ? 1024 : 512;
    // Large embedded images: a few at a time, each one may take 64 MB while it is read.
    part->looks.resize(mesh.materials.size());
    std::atomic<size_t> next{0};
    auto work = [&] { for (size_t i; (i = next++) < mesh.materials.size();) part->looks[i] = ReadLook(mesh.materials[i], folder, limit); };
    std::vector<std::future<void>> workers;
    for (size_t i = 1; i < std::min<size_t>(4, mesh.materials.size()); ++i) workers.push_back(std::async(std::launch::async, work));
    work();
    for (auto& w : workers) w.get();
    // Only the decoded copies are used from here.
    for (auto& m : mesh.materials) {
        m.baseColorData = {};
        m.normalData = m.metalRoughData = m.occlusionData = m.emissiveData = nullptr;
    }
    return part;
}

std::string PartModel::Build(gpu::CommandContext& ctx, const PartOptions& options) {
    const auto key = options.Key();
    if (built == key) return {};
    const size_t count = std::max<size_t>(1, mesh.materials.size());
    const auto slotOf = [&](u32 t) { return t < mesh.triMaterial.size() ? std::min<size_t>(mesh.triMaterial[t], count - 1) : 0; };
    std::vector<PartSlot> next(count);
    for (size_t i = 0; i < count; ++i) {
        next[i].index = u32(i);
        next[i].name = i < mesh.materials.size() ? mesh.materials[i].name : "";
        next[i].tested = options.slots.empty();
    }
    for (u32 t = 0; t < mesh.indices.size() / 3; ++t) ++next[slotOf(t)].triangles;
    for (const auto& wanted : options.slots) {
        bool found = false;
        for (auto& s : next) if (s.name == wanted) s.tested = found = true;
        if (!found && !wanted.empty() && wanted.size() < 6 && std::ranges::all_of(wanted, [](char c) { return c >= '0' && c <= '9'; }))
            if (const size_t i = std::stoul(wanted); i < next.size()) next[i].tested = found = true;
        if (!found) {
            std::string names;
            for (const auto& s : next) if (s.triangles && names.size() < 400) names += (names.empty() ? "" : ", ") + std::to_string(s.index) + " " + s.name;
            return "Matériau absent du modèle : " + wanted + ". Présents : " + names;
        }
    }
    if (std::ranges::none_of(next, [](const auto& s) { return s.tested && s.triangles; })) return "Aucune face pour les matériaux choisis";

    unit = options.unit > 0 ? options.unit : 1.f;
    others = options.others;
    std::vector<MeshVertex> vertices;
    std::vector<std::vector<u32>> indices(count);
    std::vector<u32> remap(mesh.vertices.size());
    for (size_t i = 0; i < count; ++i) {
        auto& slot = next[i];
        if (!slot.triangles || (!slot.tested && options.others == PartOthers::Hidden)) continue;
        const auto* info = i < mesh.materials.size() ? &mesh.materials[i] : nullptr;
        // Each slot has its own vertices: its material may move the UVs.
        std::ranges::fill(remap, ~0u);
        const size_t first = vertices.size();
        for (u32 t = 0; t < mesh.indices.size() / 3; ++t) {
            if (slotOf(t) != i) continue;
            for (int k = 0; k < 3; ++k) {
                const u32 v = mesh.indices[3 * t + k];
                if (remap[v] == ~0u) {
                    remap[v] = u32(vertices.size());
                    vertices.push_back(mesh.vertices[v]);
                    if (!slot.tested || options.materialUv) vertices.back().uv = Placed(vertices.back().uv, info);
                }
                indices[i].push_back(remap[v]);
            }
        }
        double surface = 0, texture = 0;
        for (size_t t = 0; t < indices[i].size(); t += 3) {
            const auto &a = vertices[indices[i][t]], &b = vertices[indices[i][t + 1]], &c = vertices[indices[i][t + 2]];
            surface += Length(Cross(b.pos - a.pos, c.pos - a.pos));
            texture += std::fabs(double(b.uv.x - a.uv.x) * (c.uv.y - a.uv.y) - double(c.uv.x - a.uv.x) * (b.uv.y - a.uv.y));
        }
        double density = surface > 0 ? std::sqrt(texture / surface) : 0;  // repeats per normalized unit
        const double meters = unit / mesh.srcScale;                       // per normalized unit
        if (slot.tested && density > 0) {
            const double k = (options.period > 0 ? meters / (options.period * density) : 1.) * options.repeat;
            for (size_t v = first; v < vertices.size(); ++v) vertices[v].uv = {float(vertices[v].uv.x * k), float(vertices[v].uv.y * k)};
            density *= k;
        }
        slot.repeatsPerUnit = float(density);
        slot.metersPerRepeat = density > 0 ? float(meters / density) : 0;
    }
    auto vb = gpu::Dev().CreateBuffer(ctx, vertices.data(), vertices.size() * sizeof(MeshVertex), "PartVB");
    if (!vb) return "Mémoire GPU insuffisante pour ce modèle";
    for (size_t i = 0; i < count; ++i) {
        if (indices[i].empty()) continue;
        next[i].count = u32(indices[i].size());
        next[i].indices = gpu::Dev().CreateBuffer(ctx, indices[i].data(), indices[i].size() * sizeof(u32), "PartIB");
        if (!next[i].indices) return "Mémoire GPU insuffisante pour ce modèle";
    }
    if (!neutral && (neutral = gpu::Dev().CreateTexture(1, 1, gpu::Format::RGBA16F, "Part neutral"))) {
        const auto gray = Bake(1, 1, [](size_t) { return float3{.2f, .2f, .2f}; });
        ctx.Upload(neutral.get(), gray.half.data(), 8);
    }
    if (textures.empty()) {
        textures.resize(count);
        for (size_t i = 0; i < looks.size(); ++i) {
            auto upload = [&](PbrChannel c, Map& m) {
                if (m.half.empty()) return;
                auto& t = textures[i][(int)c];
                t = gpu::Dev().CreateTexture(u32(m.w), u32(m.h), gpu::Format::RGBA16F, "Part material");
                if (t) ctx.Upload(t.get(), m.half.data(), u32(m.w) * 8);
                m = {};
            };
            upload(PbrChannel::BaseColor, looks[i].base);
            upload(PbrChannel::Roughness, looks[i].rough);
            upload(PbrChannel::Metallic, looks[i].metal);
            upload(PbrChannel::Normal, looks[i].normal);
            upload(PbrChannel::Occlusion, looks[i].ao);
            upload(PbrChannel::Emissive, looks[i].emissive);
        }
        looks.clear();
    }
    slots = std::move(next);
    scene.vb = std::move(vb);
    scene.data.vertices = std::move(vertices);
    scene.data.boundsMin = mesh.boundsMin;
    scene.data.boundsMax = mesh.boundsMax;
    scene.repeatMaterialUV = true;
    scene.gpuDirty = false;
    ++scene.revision;
    built = key;
    return {};
}

void PartModel::Fit(float aspect, bool testedOnly) {
    std::vector<u32> tested;
    if (testedOnly) {
        // The vertices of the slots follow one another.
        const size_t count = std::max<size_t>(1, mesh.materials.size());
        for (u32 t = 0; t < mesh.indices.size() / 3; ++t) {
            const size_t i = t < mesh.triMaterial.size() ? std::min<size_t>(mesh.triMaterial[t], count - 1) : 0;
            if (slots[i].tested) for (int k = 0; k < 3; ++k) tested.push_back(mesh.indices[3 * t + k]);
        }
    }
    auto each = [&](auto&& f) {
        if (testedOnly) for (u32 v : tested) f(mesh.vertices[v].pos);
        else for (const auto& v : mesh.vertices) f(v.pos);
    };
    float3 lo{1e20f, 1e20f, 1e20f}, hi = lo * -1.f;
    each([&](float3 p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    });
    auto& s = scene;
    s.target = (lo + hi) * .5f;
    s.distance = 1;
    s.UpdateCamera(aspect);
    const float3 forward = Normalize(s.target - s.camPos);
    float3 right = Cross(float3{0, 1, 0}, forward);
    right = Length(right) < 1e-4f ? float3{1, 0, 0} : Normalize(right);
    const float3 up = Cross(forward, right);
    const float ty = std::tan(s.fov * .5f), tx = ty * aspect;
    float need = 0;
    each([&](float3 p) {
        const float3 d = p - s.target;
        const float depth = s.ortho ? 0 : Dot(d, forward);
        need = std::max({need, std::fabs(Dot(d, right)) / tx - depth, std::fabs(Dot(d, up)) / ty - depth});
    });
    s.distance = std::clamp(need * 1.08f, .06f, 50.f);
    s.UpdateCamera(aspect);
}

PartEntry* App::PartFor(const std::string& path) {
    static u64 clock = 0;
    for (auto& e : parts)
        if (e.path == path) {
            e.used = ++clock;
            if (!e.model && e.loading.valid() && e.loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                try { e.model = e.loading.get(); }
                catch (const std::exception& x) { e.model = std::make_shared<PartModel>(); e.model->error = x.what(); }
            }
            return &e;
        }
    // Entries still loading are kept: dropping them would wait for their worker.
    while (parts.size() >= kKeptParts) {
        auto oldest = parts.end();
        for (auto it = parts.begin(); it != parts.end(); ++it) if (it->model && (oldest == parts.end() || it->used < oldest->used)) oldest = it;
        if (oldest == parts.end()) break;
        parts.erase(oldest);
    }
    PartEntry e;
    e.path = path;
    e.used = ++clock;
    e.loading = std::async(std::launch::async, [path] { return PartModel::Load(path); }).share();
    parts.push_back(std::move(e));
    return &parts.back();
}

void App::DropChangedPart(const std::string& path) {
    std::erase_if(parts, [&](const PartEntry& e) { return e.path == path && e.model && e.model->stamp != PartModel::Stamp(path); });
}

bool App::DrawPart(PartModel& part, DocView& v, gpu::Texture* target, const Rect& cell, u32 samples, bool parallax) {
    auto& s = part.scene;
    auto& r = v.renderer;
    auto* resolve = Kernel("mesh_resolve.slang");
    auto* reduce = Kernel("part_lod.slang");
    if (!resolve || !reduce || !target) return false;
    r.Prepare(*v.doc, *ctx);
    auto* image = r.EvaluateComplete(*v.doc, *ctx);
    MeshMaterial project = GatherMaterial(v);
    if (v.doc->Mode() != DocMode::Layers || !FindChannelGroup(*v.doc, PbrChannel::BaseColor)) project.tex[(int)PbrChannel::BaseColor] = image;
    const u64 version = ChannelsHash(v);
    // What belongs to the shape of the project's own mesh stays there: decals, thickness masks.
    if (project.iceMask) {
        project.iceMask = nullptr;
        project.iceParams = {};
    }
    s.pomParams = {};
    s.pomHeight.reset();
    s.opticsMap.reset();
    s.opticsFlags = 0;
    if (v.mesh) {
        s.pomParams = v.mesh->pomParams;
        s.pomHeight = v.mesh->pomHeight;
        s.opticsMap = v.mesh->opticsMap;
        s.opticsFlags = v.mesh->opticsFlags;
    }
    const u32 w = u32(cell.Width()) * samples, h = u32(cell.Height()) * samples;
    s.UpdateCamera(float(w) / h);
    const float pixels = h / (2 * std::max(1e-4f, s.OrthoHalfHeight()));  // per normalized unit, at the target

    static u64 frame = 0;
    ++frame;
    auto reduced = [&](gpu::Texture* t, int mode, float repeats, u64 version, u32* factorOut = nullptr) -> gpu::Texture* {
        if (!t) return nullptr;
        // No mipmaps in the view: without this, a motif repeated many times is sampled at random texels.
        const float texels = std::max(t->Width(), t->Height()) * repeats / pixels;
        u32 factor = 1;
        while (float(factor) * 1.4142f < texels && std::min(t->Width(), t->Height()) / (factor * 2) >= 2) factor *= 2;
        if (factorOut) *factorOut = factor;
        if (factor == 1) return t;
        char key[96];
        snprintf(key, sizeof(key), "%p/%u/%d/%llu/%u", (void*)t, factor, mode, (unsigned long long)version, v.uid);
        auto& entry = part.reduced[key];
        entry.used = frame;
        if (entry.texture && entry.source == t && version) return entry.texture.get();
        const u32 rw = std::max(1u, t->Width() / factor), rh = std::max(1u, t->Height() / factor);
        entry.texture = gpu::Dev().CreateTexture(rw, rh, gpu::Format::RGBA16F, "Part level");
        entry.source = t;
        if (!entry.texture) return t;
        gpu::DispatchDesc d;
        d.pipeline = reduce;
        d.srv[0] = t;
        d.uav[0] = entry.texture.get();
        SetConstants(d, std::array<u32, 6>{rw, rh, t->Width(), t->Height(), factor, u32(mode)});
        Dispatch2D(*ctx, d, rw, rh);
        return entry.texture.get();
    };
    const auto modeOf = [](int c) {
        return c == (int)PbrChannel::BaseColor || c == (int)PbrChannel::Emissive ? 0 : c == (int)PbrChannel::Normal ? 2 : 1;
    };
    std::vector<MeshMaterial> draws;
    for (size_t i = 0; i < part.slots.size(); ++i) {
        const auto& slot = part.slots[i];
        if (!slot.indices) continue;
        MeshMaterial m;
        if (slot.tested) {
            m = project;
            for (int c = 0; c <= (int)PbrChannel::Opacity; ++c) {
                u32 factor = 1;
                m.tex[c] = reduced(project.tex[c], modeOf(c), slot.repeatsPerUnit, version, &factor);
                if (c == (int)PbrChannel::Height) m.bumpScale = m.bumpScale * (1.f / factor);
            }
            if (s.pomHeight) m.pomHeight = reduced(s.pomHeight.get(), 3, slot.repeatsPerUnit, version);
        } else {
            m.sceneRelief = false;
            m.optics = {0, 1.5f, 0, 0};
            m.absorption = {1, 1, 1, 10};
            if (part.others == PartOthers::Neutral) m.tex[(int)PbrChannel::BaseColor] = part.neutral.get();
            else if (i < part.textures.size() && part.others == PartOthers::Source)
                for (int c = 0; c < (int)PbrChannel::Height; ++c) m.tex[c] = reduced(part.textures[i][c].get(), modeOf(c), slot.repeatsPerUnit, 1);
        }
        m.previewIndices = slot.indices.get();
        m.previewCount = slot.count;
        draws.push_back(m);
    }
    std::erase_if(part.reduced, [&](const auto& e) { return e.second.used + 64 < frame; });
    if (draws.empty()) return false;
    const std::vector<MeshMaterial> context(draws.begin() + 1, draws.end());
    draws.front().context = &context;
    auto* rendered = r.MeshRender(*ctx, s, draws.front(), w, h, parallax, true);
    if (!rendered || rendered->GetFormat() != gpu::Format::RGBA8) return false;
    gpu::DispatchDesc d;
    d.pipeline = resolve;
    d.srv[0] = rendered;
    d.uav[0] = target;
    SetConstants(d, std::array<u32, 6>{u32(cell.Width()), u32(cell.Height()), samples, 0, u32(cell.x0), u32(cell.y0)});
    Dispatch2D(*ctx, d, u32(cell.Width()), u32(cell.Height()));
    return true;
}

void App::LightPart(PartModel& part, const DocView& v, const std::string& studio) {
    auto& s = part.scene;
    const auto* from = v.mesh.get();
    static const MeshScene plain;
    const auto& light = from ? *from : plain;
    s.envAtlas = light.envAtlas;
    s.envIntensity = light.envIntensity;
    s.envRotation = light.envRotation;
    s.envBackground = false;
    s.post = light.post;
    s.lightFollow = light.lightFollow;
    s.lightYaw = light.lightYaw;
    s.lightPitch = light.lightPitch;
    s.lightIntensity = light.lightIntensity;
    s.sunIntensity = light.sunIntensity;
    s.lights = light.lights;
    if (studio != "scene") s.SetStudio(studio);
}

u64 App::ChannelsHash(DocView& v) {
    if (v.renderer.AnyPending()) return 0;
    const auto& d = *v.doc;
    Hasher h;
    h.Pod(v.uid);
    h.Pod(d.ContentVersion());
    h.Pod(v.renderer.NodeHash(d.S().graph.output));
    for (int c = 0; c <= (int)PbrChannel::Opacity; ++c) {
        const Id group = d.Mode() == DocMode::Layers ? FindChannelGroup(*v.doc, (PbrChannel)c) : 0;
        if (!group) continue;
        for (const auto& n : d.S().graph.nodes)
            if (n.kind == NodeKind::Blend && n.layer == group && n.inputs.size() > 1 && n.inputs[1]) h.Pod(v.renderer.NodeHash(n.inputs[1]));
        if (const auto it = v.setChannelPreviews.find(c); it != v.setChannelPreviews.end()) h.Pod(it->second.key);
    }
    if (v.mesh) {
        h.Pod(v.mesh->pomHeight.get());
        h.Pod(v.mesh->opticsMap.get());
    }
    return h.h ? h.h : 1;
}

bool App::ChannelsReady(DocView& v) {
    v.renderer.Prepare(*v.doc, *ctx);
    v.renderer.EvaluateComplete(*v.doc, *ctx);
    GatherMaterial(v);
    return !v.renderer.AnyPending() && !ProceduralPending(v);
}

AiResult App::WhenChannelsReady(DocView& v, std::function<AiResult(DocView&)> run) {
    return WhenReady(v, [this](DocView& view) { return ChannelsReady(view); }, std::move(run));
}

AiResult App::WhenReady(DocView& v, std::function<bool(DocView&)> ready, std::function<AiResult(DocView&)> run, int seconds) {
    if (ready(v)) return run(v);
    AiResult waiting;
    waiting.done = false;
    auto started = std::make_shared<std::function<bool(AiResult&)>>();
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    waiting.poll = [this, uid = v.uid, ready = std::move(ready), run = std::move(run), started, limit](AiResult& out) {
        if (*started) return (*started)(out);
        DocView* view = nullptr;
        for (auto& d : docs) if (d->uid == uid) view = d.get();
        if (!view) { out = AiResult::Fail("NoDocument", "Le document a été fermé pendant le rendu"); return true; }
        if (!ready(*view)) {
            if (std::chrono::steady_clock::now() < limit) return false;
            out = AiResult::Fail("NotReady", "Un effet ne finit pas de se compiler, réessayez");
            return true;
        }
        AiResult r = run(*view);
        if (r.done || !r.poll) { out = std::move(r); return true; }
        *started = std::move(r.poll);
        return false;
    };
    return waiting;
}

void App::RegisterPartPreview() {
    using namespace ai;
    Json part = Schema({{"path", T("string", "Modèle GLB, glTF, OBJ ou FBX, chemin absolu")},
                        {"slots", T("array", "Matériaux du modèle qui reçoivent la matière, noms ou indices. Tous par défaut")},
                        {"uv", Enum({"material", "mesh"})}, {"period", Range("number", .0001, 10000)}, {"repeat", Range("number", .0001, 10000)},
                        {"unitMeters", Range("number", .000001, 1000000)}, {"others", Enum({"source", "neutral", "hidden"})}, {"label", T("string")}},
                       {"path"});
    Json partList = T("array", "De 1 à 8 pièces. period est la taille réelle du motif en mètres. uv=material reprend la répétition de la matière du modèle");
    partList["items"] = part;
    partList["minItems"] = 1;
    partList["maxItems"] = 8;
    Json view = Schema({{"label", T("string")}, {"preset", Enum({"front", "back", "left", "right", "top", "bottom"})},
                        {"yaw", Range("number", -20, 20)}, {"pitch", Range("number", -1.5695, 1.5695)}, {"distance", Range("number", .06, 50)},
                        {"fov", Range("number", .1, 2.3)}, {"target", T("array")}, {"ortho", T("boolean")}, {"frame", Enum({"part", "material"})},
                        {"zoom", Range("number", .1, 50)}});
    Json viewList = T("array", "De 1 à 6 vues. Sans distance, la pièce remplit l’image, ou seulement les faces testées avec frame=material");
    viewList["items"] = view;
    viewList["minItems"] = 1;
    viewList["maxItems"] = 6;
    Json variants = T("array", "Projets ouverts à comparer, identifiants document. Le projet actif par défaut, 4 au plus");
    variants["items"] = T("integer");
    variants["minItems"] = 1;
    variants["maxItems"] = 4;
    bridge.Register({"shaderixel.paint3d_preview_parts",
        "Montre la matière du projet sur de vraies pièces, avec leurs UV, leur échelle et leurs autres matériaux. Rien n’est ouvert ni modifié. "
        "Une seule planche PNG réunit les pièces, les vues et les projets comparés, à caméra et lumière identiques. "
        "Contrôlez metersPerRepeat pour chaque matériau. Prévu pour une matière répétable.",
        Schema({{"parts", partList}, {"views", viewList}, {"documents", variants},
                {"width", Range("integer", 64, 4096)}, {"height", Range("integer", 64, 4096)}, {"supersample", Range("integer", 1, 4)},
                {"studio", Enum({"scene", "neutral", "softbox", "rim", "grazing"})}, {"lightYaw", Range("number", -20, 20)},
                {"lightPitch", Range("number", -1.57, 1.57)}, {"lightIntensity", Range("number", 0, 20)}, {"exposure", Range("number", -12, 12)},
                {"viewChannel", Range("integer", 0, 7)}, {"quality", Range("integer", 0, 1)}, {"parallax", T("boolean")},
                {"showWindow", T("boolean", "Ouvre aussi la fenêtre Essai sur pièces avec ces pièces, pour l’utilisateur")}},
               {"parts"}),
        false, {}, [this](const Json& p, const std::string& workspace) {
            const auto invalid = [](const std::string& text) { return AiResult::Fail("InvalidParameters", text); };
            if (!Active()) return AiResult::Fail("NoDocument", "Ouvrez le projet qui contient la matière");
            struct Item { std::string path, label; PartOptions options; };
            std::vector<Item> items;
            for (const auto& e : p["parts"].Elements()) {
                Item item;
                item.path = e["path"].S();
                const auto file = Utf8Path(item.path);
                std::error_code ec;
                if (!file.is_absolute() || !std::filesystem::is_regular_file(file, ec)) return AiResult::Fail("FileError", "Modèle absent ou chemin non absolu : " + item.path);
                item.label = e["label"].S(PathUtf8(file.stem()));
                for (const auto& s : e["slots"].Elements())
                    item.options.slots.push_back(s.GetType() == Json::Type::Number ? std::to_string(s.U()) : s.S());
                item.options.materialUv = e["uv"].S("material") != "mesh";
                item.options.period = e["period"].F();
                item.options.repeat = e["repeat"].F(1);
                item.options.unit = e["unitMeters"].F();
                const auto others = e["others"].S("source");
                item.options.others = others == "hidden" ? PartOthers::Hidden : others == "neutral" ? PartOthers::Neutral : PartOthers::Source;
                items.push_back(std::move(item));
            }
            if (items.empty() || items.size() > 8) return invalid("De 1 à 8 pièces requises");
            std::vector<PartView> views;
            for (const auto& e : p["views"].Elements()) {
                if (e.Has("target")) {
                    if (e["target"].Size() != 3) return invalid("target attend trois coordonnées");
                    for (const auto& c : e["target"].Elements())
                        if (c.GetType() != Json::Type::Number || !(std::fabs(c.Num()) <= 100)) return invalid("target attend trois coordonnées finies");
                }
                views.push_back({e["label"].S("Vue " + std::to_string(views.size() + 1)), e, e["frame"].S() == "material"});
            }
            if (views.empty()) views.push_back({"Vue 1", Json::Object(), false});
            if (views.size() > 6) return invalid("6 vues au plus");
            std::vector<u32> uids;
            for (const auto& e : p["documents"].Elements()) {
                if (std::ranges::none_of(docs, [&](const auto& d) { return d->uid == e.U(); }))
                    return invalid("Document " + std::to_string(e.U()) + " introuvable ou fermé. Relisez document.list");
                uids.push_back(e.U());
            }
            if (uids.empty()) uids.push_back(Active()->uid);
            if (uids.size() > 4) return invalid("4 projets au plus");

            // One row per part (and view when projects are compared side by side), one lone series wraps.
            const size_t total = items.size() * views.size() * uids.size();
            size_t columns = uids.size() > 1 ? uids.size() : views.size();
            if (columns == 1) columns = size_t(std::ceil(std::sqrt(double(total))));
            const size_t rows = (total + columns - 1) / columns;
            const u32 w = p["width"].U(total > 1 ? 640 : 1024), h = p["height"].U(total > 1 ? 480 : 768), ss = p["supersample"].U(2);
            const u64 sheetW = columns * w + (columns - 1) * kGutter, sheetH = rows * h + (rows - 1) * kGutter;
            if (sheetW > 4096 || sheetH > 4096)
                return invalid("Planche de " + std::to_string(sheetW) + " x " + std::to_string(sheetH) + " px, maximum 4096. Réduisez width, height, les vues ou les pièces");
            if (w * ss > 4096 || h * ss > 4096) return invalid("width et height multipliés par supersample : 4096 px au plus");
            for (const auto& item : items) DropChangedPart(item.path);
            if (p["showWindow"].B()) {
                for (const auto& item : items) {
                    AddPreviewPart(item.path);
                    partPreview.list[partPreview.selected].options = item.options;
                }
                partPreview.selected = int(std::ranges::find(partPreview.list, items[0].path, &PartChoice::path) - partPreview.list.begin());
                for (u32 uid : uids) if (uid != Active()->uid) partPreview.compare = uid;
            }

            auto capture = std::make_shared<AiResult>();
            AiResult job;
            job.done = false;
            job.poll = [=, this, start = std::chrono::steady_clock::now()](AiResult& out) mutable {
                if (capture->poll) return capture->poll(out);
                const auto fail = [&](const char* code, const std::string& text) { out = AiResult::Fail(code, text); return true; };
                bool ready = true;
                for (const auto& item : items) {
                    const auto* e = PartFor(item.path);
                    if (!e->model) { ready = false; continue; }
                    if (!e->model->error.empty()) return fail("FileError", item.label + " : " + e->model->error);
                }
                if (std::chrono::steady_clock::now() - start > std::chrono::seconds(170)) return fail("Timeout", "Chargement ou rendu trop long");
                if (!ready) return false;
                std::vector<DocView*> variants;
                for (u32 uid : uids)
                    for (const auto& d : docs) if (d->uid == uid) variants.push_back(d.get());
                if (variants.size() != uids.size()) return fail("CaptureFailed", "Projet fermé pendant le rendu");
                for (auto* v : variants) if (!ChannelsReady(*v)) return false;
                auto sheet = gpu::Dev().CreateTexture(u32(sheetW), u32(sheetH), gpu::Format::RGBA8, "Part sheet");
                if (!sheet) return fail("CaptureFailed", "Mémoire GPU insuffisante");
                variants[0]->renderer.FillTexture(*ctx, sheet.get(), {.05f, .055f, .065f, 1});
                Json settings = Json::Object();
                const auto studio = p["studio"].S("softbox");
                settings["studio"] = studio;
                settings["supersample"] = ss;
                settings["columns"] = u64(columns);
                settings["rows"] = u64(rows);
                size_t index = 0;
                for (const auto& item : items) {
                    auto& model = *PartFor(item.path)->model;
                    if (const auto error = model.Build(*ctx, item.options); !error.empty()) return fail("InvalidParameters", item.label + " : " + error);
                    Json about = Json::Object();
                    about["label"] = item.label;
                    about["path"] = item.path;
                    const float3 size = (model.mesh.boundsMax - model.mesh.boundsMin) * (model.unit / model.mesh.srcScale);
                    for (float x : {size.x, size.y, size.z}) about["sizeMeters"].Push(x);
                    about["materials"] = Json::Array();
                    for (const auto& slot : model.slots) {
                        if (!slot.triangles) continue;
                        Json row = Json::Object();
                        row["index"] = slot.index;
                        row["slot"] = slot.name;
                        row["triangles"] = slot.triangles;
                        row["tested"] = slot.tested;
                        if (slot.tested) {
                            row["metersPerRepeat"] = slot.metersPerRepeat;
                            if (slot.metersPerRepeat > 0) row["texelsPerMeter"] = variants[0]->doc->Width() / slot.metersPerRepeat;
                            else about["warnings"].Push("UV dégénérés, matière non lisible : " + slot.name);
                        }
                        about["materials"].Push(std::move(row));
                    }
                    settings["parts"].Push(std::move(about));
                    // The window may be showing this model: its camera comes back, its light is set again.
                    const KeepCamera keep(model.scene, partPreview.relight);
                    for (const auto& view : views) {
                        for (auto* v : variants) {
                            auto& s = model.scene;
                            const Json& c = view.camera;
                            s.yaw = .7f; s.pitch = .35f; s.fov = .6f; s.ortho = false;
                            constexpr const char* presets[] = {"front", "back", "left", "right", "top", "bottom"};
                            const auto preset = std::ranges::find(presets, c["preset"].S());
                            if (preset != std::end(presets)) SetView3DPreset(s, int(preset - std::begin(presets)));
                            s.yaw = c["yaw"].F(s.yaw);
                            s.pitch = c["pitch"].F(s.pitch);
                            s.fov = c["fov"].F(s.fov);
                            s.ortho = c["ortho"].B(s.ortho);
                            model.Fit(float(w) / h, view.material);
                            s.distance = c["distance"].F(std::max(.06f, s.distance / c["zoom"].F(1)));
                            if (c.Has("target")) s.target = {c["target"].At(0).F(), c["target"].At(1).F(), c["target"].At(2).F()};
                            s.UpdateCamera(float(w) / h);
                            // Every variant is lit like the first one.
                            LightPart(model, *variants[0], studio);
                            if (p.Has("lightYaw") || p.Has("lightPitch")) {
                                s.lightFollow = false;
                                s.lightYaw = p["lightYaw"].F(s.lightYaw);
                                s.lightPitch = p["lightPitch"].F(s.lightPitch);
                            }
                            if (p.Has("lightIntensity")) s.lightIntensity = s.sunIntensity = p["lightIntensity"].F();
                            s.post.exposure = p["exposure"].F(studio == "scene" ? s.post.exposure : 0);
                            s.quality = p["quality"].I(1);
                            s.viewChannel = p["viewChannel"].I();
                            const int x = int(index % columns) * int(w + kGutter), y = int(index / columns) * int(h + kGutter);
                            if (!DrawPart(model, *v, sheet.get(), {x, y, x + int(w), y + int(h)}, ss, p["parallax"].B(true))) return false;
                            Json cell = Json::Object();
                            cell["part"] = item.label;
                            cell["view"] = view.label;
                            cell["document"] = v->uid;
                            cell["project"] = v->doc->Name();
                            cell["x"] = x; cell["y"] = y; cell["width"] = w; cell["height"] = h;
                            cell["camera"] = CameraOf(s);
                            settings["cells"].Push(std::move(cell));
                            ++index;
                        }
                    }
                }
                *capture = CapturePng(ctx->ReadbackTexture(sheet.get()), workspace, std::move(settings));
                if (capture->done) { out = *capture; return true; }
                return false;
            };
            return job;
        }, Schema({{"width", T("integer")}, {"height", T("integer")}, {"reference", T("object")}, {"settings", T("object")}},
                  {"width", "height", "reference", "settings"}), true});
}

void App::DrawPartPreview() {
    auto& w = partPreview;
    if (!w.open) return;
    ImGui::SetNextWindowSize(ImVec2(880 * dpi, 640 * dpi), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Essai sur pièces", &w.open)) { ImGui::End(); return; }
    auto* v = Active();
    if (!v) {
        ImGui::TextWrapped("Ouvrez le projet qui contient la matière.");
        ImGui::End();
        return;
    }
    if (ImGui::Button("Ajouter une pièce...")) {
        const auto file = platform::OpenFileDialog(hwnd, L"Maillages (*.glb, *.gltf, *.obj, *.fbx)\0*.glb;*.gltf;*.obj;*.fbx\0");
        if (!file.empty()) AddPreviewPart(file);
    }
    ui::HelpTooltip("La matière du projet est montrée sur le modèle choisi, avec ses vrais UV et ses autres matériaux.\nLe projet et le fichier ne sont pas modifiés.");
    if (w.list.empty()) {
        ImGui::TextWrapped("Ajoutez un modèle pour y voir la matière de ce projet.");
        ImGui::End();
        return;
    }
    w.selected = std::clamp(w.selected, 0, int(w.list.size()) - 1);
    const float field = 190 * dpi;
    const auto sameRow = [&](float width) {
        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
    };
    sameRow(field);
    ImGui::SetNextItemWidth(field);
    const auto name = [](const std::string& path) { return PathUtf8(Utf8Path(path).filename()); };
    if (ImGui::BeginCombo("##part", name(w.list[w.selected].path).c_str())) {
        for (int i = 0; i < int(w.list.size()); ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(name(w.list[i].path).c_str(), i == w.selected) && i != w.selected) { w.selected = i; w.fit = true; }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    sameRow(80 * dpi);
    if (ImGui::Button("Retirer")) {
        w.list.erase(w.list.begin() + w.selected);
        w.fit = true;
        ImGui::End();
        return;
    }
    auto& choice = w.list[w.selected];
    sameRow(90 * dpi);
    if (ImGui::Button("Recharger")) { std::erase_if(parts, [&](const PartEntry& e) { return e.path == choice.path && e.model; }); }
    auto* entry = PartFor(choice.path);
    if (!entry->model) {
        ImGui::TextUnformatted("Chargement du modèle...");
        ImGui::End();
        return;
    }
    auto model = entry->model;
    if (!model->error.empty()) {
        ImGui::TextWrapped("%s", model->error.c_str());
        ImGui::End();
        return;
    }
    if (const auto error = model->Build(*ctx, choice.options); !error.empty()) {
        ImGui::TextWrapped("%s", error.c_str());
        if (!choice.options.slots.empty() && ImGui::Button("Tous les matériaux")) choice.options.slots.clear();
        ImGui::End();
        return;
    }
    auto& o = choice.options;
    ImGui::SetNextItemWidth(field);
    std::vector<const PartSlot*> chosen;
    for (const auto& slot : model->slots) if (slot.tested && slot.triangles) chosen.push_back(&slot);
    const auto shown = o.slots.empty() || chosen.empty() ? Tr("Tous les matériaux") :
        chosen.size() == 1 ? chosen[0]->name : std::to_string(chosen.size()) + " " + Tr("matériaux");
    if (ImGui::BeginCombo("##slots", shown.c_str(), ImGuiComboFlags_HeightLarge)) {
        if (ImGui::Selectable("Tous les matériaux", o.slots.empty(), ImGuiSelectableFlags_NoAutoClosePopups)) o.slots.clear();
        ImGui::Separator();
        for (const auto& slot : model->slots) {
            if (!slot.triangles) continue;
            const auto id = std::to_string(slot.index);
            bool on = !o.slots.empty() && slot.tested;
            ImGui::PushID(int(slot.index));
            if (ImGui::Checkbox((slot.name.empty() ? "Matériau " + id : slot.name).c_str(), &on)) {
                std::vector<std::string> next;
                for (const auto& other : model->slots)
                    if (other.triangles && (other.index == slot.index ? on : !o.slots.empty() && other.tested)) next.push_back(std::to_string(other.index));
                o.slots = std::move(next);
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ui::HelpTooltip("Matériaux du modèle qui reçoivent la matière");
    sameRow(field);
    int scale = o.period > 0 ? 2 : o.materialUv ? 0 : 1;
    ImGui::SetNextItemWidth(field);
    if (ImGui::Combo("##scale", &scale, "Répétition du modèle\0UV du maillage\0Taille du motif\0")) {
        const float current = std::ranges::find_if(model->slots, [](const auto& s) { return s.tested && s.metersPerRepeat > 0; }) != model->slots.end()
            ? std::ranges::find_if(model->slots, [](const auto& s) { return s.tested && s.metersPerRepeat > 0; })->metersPerRepeat : 1.f;
        o.period = scale == 2 ? current : 0;
        o.materialUv = scale != 1;
    }
    ui::HelpTooltip("Répétition du modèle : celle de sa propre matière, telle qu'elle sera livrée.\nTaille du motif : dimension réelle d'une répétition sur la pièce.");
    if (scale == 2) {
        sameRow(110 * dpi);
        ImGui::SetNextItemWidth(110 * dpi);
        float cm = o.period * 100;
        if (ImGui::DragFloat("##period", &cm, std::max(.01f, cm * .01f), .01f, 1000000.f, "%.4g cm", ImGuiSliderFlags_AlwaysClamp)) o.period = cm / 100;
    }
    sameRow(150 * dpi);
    ImGui::SetNextItemWidth(150 * dpi);
    int others = int(o.others);
    if (ImGui::Combo("##others", &others, "Autres : d'origine\0Autres : neutres\0Autres : masqués\0")) o.others = PartOthers(others);
    sameRow(130 * dpi);
    ImGui::SetNextItemWidth(130 * dpi);
    constexpr const char* studios[] = {"scene", "neutral", "softbox", "rim", "grazing"};
    bool relight = ImGui::Combo("##studio", &w.studio, "Lumière du projet\0Neutre\0Studio\0Contre-jour\0Rasante\0");
    DocView* other = nullptr;
    for (const auto& d : docs) if (d->uid == w.compare && d.get() != v) other = d.get();
    if (docs.size() > 1) {
        sameRow(field);
        ImGui::SetNextItemWidth(field);
        if (ImGui::BeginCombo("##compare", other ? other->doc->Name().c_str() : "Comparer avec...")) {
            if (ImGui::Selectable("Aucune comparaison", !other)) { w.compare = 0; other = nullptr; }
            for (const auto& d : docs) {
                if (d.get() == v) continue;
                ImGui::PushID(int(d->uid));
                if (ImGui::Selectable(d->doc->Name().c_str(), other == d.get())) { w.compare = d->uid; other = d.get(); }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    sameRow(80 * dpi);
    if (ImGui::Button("Recadrer")) w.fit = true;
    // A slot, a scale: the buffers follow at once.
    if (const auto error = model->Build(*ctx, o); !error.empty()) { ImGui::End(); return; }
    for (const auto& slot : model->slots)
        if (slot.tested && slot.metersPerRepeat > 0) {
            ImGui::TextDisabled("%s", (Tr("Motif :") + " ").c_str());
            ImGui::SameLine(0, 0);
            ImGui::TextDisabled("%.4g cm, %.4g px/cm", slot.metersPerRepeat * 100, v->doc->Width() / (slot.metersPerRepeat * 100));
            break;
        }

    const ImVec2 room = ImGui::GetContentRegionAvail(), origin = ImGui::GetCursorScreenPos();
    const int columns = other ? 2 : 1;
    const int cw = std::clamp(int((room.x - (columns - 1) * 4 * dpi) / columns), 16, 2048), ch = std::clamp(int(room.y - (other ? ImGui::GetTextLineHeightWithSpacing() : 0)), 16, 2048);
    if (room.x < 32 || room.y < 32) { ImGui::End(); return; }
    ImGui::InvisibleButton("##view", room, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    auto& s = model->scene;
    auto& io = ImGui::GetIO();
    const float aspect = float(cw) / ch;
    if (w.fit || w.framed != model.get()) {
        s.yaw = .7f; s.pitch = .35f; s.fov = .6f; s.ortho = false;
        model->Fit(aspect, false);
        w.fit = false;
        w.framed = model.get();
        relight = true;
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        const float3 forward = Normalize(s.target - s.camPos), right = Normalize(Cross({0, 1, 0}, forward)), up = Cross(forward, right);
        const float k = 2 * s.OrthoHalfHeight() / ch;
        s.target = s.target - right * (io.MouseDelta.x * k) + up * (io.MouseDelta.y * k);
    } else if (ImGui::IsItemActive()) {
        s.yaw -= io.MouseDelta.x * .008f;
        s.pitch = std::clamp(s.pitch + io.MouseDelta.y * .008f, -1.5695f, 1.5695f);
    }
    if (ImGui::IsItemHovered() && io.MouseWheel != 0) s.distance = std::clamp(s.distance * std::pow(.88f, io.MouseWheel), .06f, 50.f);
    if (relight || w.relight || w.studio == 0) LightPart(*model, *v, studios[w.studio]);
    w.relight = false;
    if (w.studio) s.post.exposure = 0;
    s.quality = 1;
    s.viewChannel = 0;
    DocView* shownDocs[] = {v, other};
    for (int i = 0; i < columns; ++i) {
        auto& target = w.target[i];
        if (!target || target->Width() != u32(cw) || target->Height() != u32(ch)) {
            target = gpu::Dev().CreateTexture(u32(cw), u32(ch), gpu::Format::RGBA8, "Part view");
            w.drawn[i] = 0;
        }
        // Redrawn when something changed only: a heavy part costs nothing while it is looked at.
        auto& project = *shownDocs[i];
        project.renderer.Prepare(*project.doc, *ctx);
        project.renderer.EvaluateComplete(*project.doc, *ctx);
        const MeshMaterial look = GatherMaterial(project);
        Hasher h;
        const u64 channels = ChannelsHash(project);
        h.Pod(channels);
        for (const float4& x : {look.finish, look.relief, look.scatter, look.optics, look.absorption, look.skin, look.iceParams, look.iceTint}) h.Pod(x);
        if (project.mesh) h.Pod(project.mesh->pomParams);
        h.Pod(model.get());
        h.Bytes(model->built.data(), model->built.size());
        for (float x : {s.yaw, s.pitch, s.distance, s.fov, s.target.x, s.target.y, s.target.z, s.lightYaw, s.lightPitch, s.lightIntensity,
                        s.sunIntensity, s.envIntensity, s.envRotation}) h.Pod(x);
        for (const auto& l : s.lights) h.Pod(l);
        h.Pod(s.envAtlas.get());
        h.Bytes(&s.post, sizeof(s.post));
        h.Pod(gpu::Shaders().FileGeneration());
        const u32 samples = cw * 2 <= 4096 && ch * 2 <= 4096 && size_t(cw) * ch <= 1500000 ? 2 : 1;
        if (!channels || w.drawn[i] != h.h) {
            if (!DrawPart(*model, project, target.get(), {0, 0, cw, ch}, samples, true)) continue;
            w.drawn[i] = channels ? h.h : 0;
        }
        const ImVec2 a(origin.x + i * (cw + 4 * dpi), origin.y), b(a.x + cw, a.y + ch);
        ImGui::GetWindowDrawList()->AddImage((ImTextureID)gpu::Dev().UiTextureId(target.get()), a, b);
        if (other) ImGui::GetWindowDrawList()->AddText(ImVec2(a.x + 4 * dpi, b.y + 2 * dpi), ImGui::GetColorU32(ImGuiCol_Text), shownDocs[i]->doc->Name().c_str());
    }
    ImGui::End();
}

void App::AddPreviewPart(const std::string& path) {
    auto& w = partPreview;
    w.open = w.fit = true;
    DropChangedPart(path);
    const auto it = std::ranges::find(w.list, path, &PartChoice::path);
    w.selected = int(it - w.list.begin());
    if (it == w.list.end()) w.list.push_back({path, {}});
}
}  // namespace sx
