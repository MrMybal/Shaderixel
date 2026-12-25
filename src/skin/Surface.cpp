#include "skin/Surface.h"

#include <charconv>
#include <stdexcept>
#include <unordered_map>

namespace sx::skin {

Surface::Surface(const std::string& path, const SurfaceOptions& o) : face(o.face) {
    if (!Utf8Path(path).is_absolute()) throw std::runtime_error("Chemin absolu du maillage attendu");
    std::string error;
    if (!LoadMesh(path, mesh, &error)) throw std::runtime_error("Maillage illisible : " + error);
    auto extension = PathUtf8(Utf8Path(path).extension());
    for (char& c : extension) c = char(std::tolower(u8(c)));
    Prepare(o, o.unitToCm > 0 ? o.unitToCm : extension == ".obj" ? 1 : 100);
}

Surface::Surface(MeshData model, const SurfaceOptions& o) : face(o.face), mesh(std::move(model)) {
    if (!(o.unitToCm > 0)) throw std::runtime_error("Unité du modèle requise");
    Prepare(o, o.unitToCm);
}

void Surface::Prepare(const SurfaceOptions& o, double unitToCm) {
    if (!mesh.hasUvs || mesh.indices.empty()) throw std::runtime_error("Maillage avec UV requis");
    ModelFrame frame;
    frame.unitToCm = unitToCm;
    frame.zUp = o.zUp;
    std::copy_n(o.origin, 3, frame.origin);
    for (auto& v : mesh.vertices) {
        v.pos = frame.ToCm(mesh, v.pos);
        v.normal = Normalize(frame.DirectionToCm(v.normal));
    }
    mesh.srcCenter = {}; mesh.srcScale = 1;

    // Only the triangles of the slot and tile painted by the texture receive texels. The others still hide them.
    int slot = -1;
    if (!o.material.empty()) {
        for (size_t i = 0; i < mesh.materials.size(); ++i) if (mesh.materials[i].name == o.material) slot = int(i);
        if (slot < 0) std::from_chars(o.material.data(), o.material.data() + o.material.size(), slot);
        if (slot < 0 || slot >= int(std::max<size_t>(1, mesh.materials.size()))) throw std::runtime_error("Matériau inconnu : " + o.material);
    }
    const int column = (o.tile - 1001) % 10, row = (o.tile - 1001) / 10;
    painted.assign(mesh.indices.size() / 3, 0);
    size_t used = 0;
    for (size_t t = 0; t < painted.size(); ++t) {
        if (slot >= 0 && (t < mesh.triMaterial.size() ? mesh.triMaterial[t] : 0) != slot) continue;
        bool inside = true;
        for (int k = 0; k < 3; ++k) {
            const float2 uv = Uv(mesh.indices[t * 3 + k]);
            inside &= uv.x >= column - 1e-3f && uv.x <= column + 1 + 1e-3f && uv.y >= -row - 1e-3f && uv.y <= 1 - row + 1e-3f;
        }
        used += painted[t] = inside;
    }
    if (!used) throw std::runtime_error("Aucune face dans la tuile UV " + std::to_string(o.tile));
    for (auto& v : mesh.vertices) { v.uv.x -= column; v.uv.y += row; }

    struct Key {
        float3 p;
        bool operator==(const Key& o) const { return p.x == o.p.x && p.y == o.p.y && p.z == o.p.z; }
    };
    struct Hash {
        size_t operator()(const Key& k) const {
            u64 x = 0xCBF29CE484222325ull;
            for (float f : {k.p.x, k.p.y, k.p.z}) { x ^= u32(std::lround(f * 65536)); x *= 0x100000001B3ull; x ^= x >> 29; }
            return size_t(x);
        }
    };
    // Copies of a point on both sides of a seam come out of a file with the same bits.
    std::unordered_map<Key, u32, Hash> seen;
    seen.reserve(mesh.vertices.size());
    weld.resize(mesh.vertices.size());
    for (u32 i = 0; i < weld.size(); ++i) weld[i] = seen.emplace(Key{mesh.vertices[i].pos}, i).first->second;
    rays.Build(mesh);
    if (o.w && o.h) Resize(o.w, o.h);
}

void Surface::Resize(int width, int height) {
    if (width < 16 || height < 16 || width > 16384 || height > 16384) throw std::runtime_error("Texture de 16 à 16384 pixels de côté");
    w = width; h = height;
    const size_t count = size_t(w) * h, triangles = painted.size();
    tri.assign(count, kNoTriangle);
    bary.assign(count, {});
    area.assign(triangles, 0);
    auto corner = [&](size_t t, int k) { const float2 uv = Uv(mesh.indices[t * 3 + k]); return float2{uv.x * w, uv.y * h}; };
    // Bands of rows are filled in triangle order: the first one wins, whatever the number of threads.
    constexpr int band = 32;
    const int bands = (h + band - 1) / band;
    std::vector<std::vector<u32>> lists(bands);
    std::vector<float> density;
    for (size_t t = 0; t < triangles; ++t) {
        if (!painted[t]) continue;
        const float2 a = corner(t, 0), b = corner(t, 1), c = corner(t, 2);
        const float texels = .5f * std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
        if (!(texels > 1e-9f)) continue;
        const u32* i = &mesh.indices[t * 3];
        const float3 p = mesh.vertices[i[0]].pos;
        const float cm2 = .5f * Length(Cross(mesh.vertices[i[1]].pos - p, mesh.vertices[i[2]].pos - p));
        area[t] = cm2 / texels;
        if (cm2 > 0) density.push_back(std::sqrt(texels / cm2));
        const int y0 = std::max(0, int(std::floor(std::min({a.y, b.y, c.y}))) / band), y1 = std::min(bands - 1, int(std::ceil(std::max({a.y, b.y, c.y}))) / band);
        for (int y = y0; y <= y1; ++y) lists[y].push_back(u32(t));
    }
    pxPerCm = float(Median(density));
    std::atomic<size_t> filled{0};
    std::atomic<int> shared{0};
    Parallel(size_t(bands), 1, [&](size_t from, size_t to) {
        for (size_t s = from; s < to; ++s) {
            size_t added = 0;
            int twice = 0;
            for (u32 t : lists[s]) {
                const float2 a = corner(t, 0), b = corner(t, 1), c = corner(t, 2);
                const double det = double(b.x - a.x) * (c.y - a.y) - double(b.y - a.y) * (c.x - a.x);
                const int y0 = std::max(int(s) * band, int(std::floor(std::min({a.y, b.y, c.y}) - .5f)));
                const int y1 = std::min({h - 1, int(s) * band + band - 1, int(std::ceil(std::max({a.y, b.y, c.y}) - .5f))});
                const int x0 = std::max(0, int(std::floor(std::min({a.x, b.x, c.x}) - .5f))), x1 = std::min(w - 1, int(std::ceil(std::max({a.x, b.x, c.x}) - .5f)));
                for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
                    const double px = x + .5 - a.x, py = y + .5 - a.y;
                    const double u = (px * (c.y - a.y) - py * (c.x - a.x)) / det, v = (py * (b.x - a.x) - px * (b.y - a.y)) / det;
                    if (u < -1e-5 || v < -1e-5 || u + v > 1 + 1e-5) continue;
                    const size_t i = size_t(y) * w + x;
                    if (tri[i] != kNoTriangle) { twice += u > 1e-4 && v > 1e-4 && u + v < 1 - 1e-4; continue; }
                    tri[i] = t;
                    bary[i] = {float(std::clamp(u, 0., 1.)), float(std::clamp(v, 0., 1. - std::clamp(u, 0., 1.)))};
                    ++added;
                }
            }
            filled += added;
            shared += twice;
        }
    });
    covered = filled;
    overlaps = shared;
    if (!covered) throw std::runtime_error("Aucun texel couvert par les UV");
}

std::vector<u8> Surface::Mask() const {
    std::vector<u8> mask(tri.size());
    for (size_t i = 0; i < mask.size(); ++i) mask[i] = Has(i);
    return mask;
}

ViewMap Look(const Surface& surface, const PhotoCamera& camera, int w, int h) {
    ViewMap view{w, h, std::vector<u32>(size_t(w) * h, kNoTriangle), std::vector<float2>(size_t(w) * h), std::vector<float>(size_t(w) * h, 1e30f)};
    const float sx = float(camera.w) / w, sy = float(camera.h) / h;
    Rows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const float3 ray = camera.forward + camera.right * (((x + .5f) * sx - camera.center.x) / camera.focal)
                             - camera.up * (((y + .5f) * sy - camera.center.y) / camera.focal);
            const float length = Length(ray);
            const size_t i = size_t(y) * w + x;
            float t = 0;
            float3 weights;
            if (!surface.rays.Ray(camera.eye, ray * (1 / length), 1e6f, nullptr, nullptr, &t, &view.tri[i], &weights)) continue;
            view.bary[i] = {weights.y, weights.z};
            view.depth[i] = t / length;
        }
    });
    return view;
}

}  // namespace sx::skin
