#include "mesh/Mesh.h"
#include "mesh/UvUnwrap.h"

#include <array>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <map>
#include <cmath>

namespace sx {

Mat4 Mat4::Identity() {
    Mat4 r;
    for (int i = 0; i < 4; ++i) r.m[i][i] = 1;
    return r;
}

Mat4 Mat4::LookAtLH(float3 eye, float3 at, float3 up) {
    float3 z = Normalize(at - eye);
    float3 x = Normalize(Cross(up, z));
    float3 y = Cross(z, x);
    Mat4 r = Identity();
    r.m[0][0] = x.x; r.m[0][1] = x.y; r.m[0][2] = x.z; r.m[0][3] = -Dot(x, eye);
    r.m[1][0] = y.x; r.m[1][1] = y.y; r.m[1][2] = y.z; r.m[1][3] = -Dot(y, eye);
    r.m[2][0] = z.x; r.m[2][1] = z.y; r.m[2][2] = z.z; r.m[2][3] = -Dot(z, eye);
    return r;
}

Mat4 Mat4::PerspectiveLH(float fovY, float aspect, float zn, float zf) {
    float f = 1.0f / std::tan(fovY * 0.5f);
    Mat4 r;
    r.m[0][0] = f / aspect;
    r.m[1][1] = f;
    r.m[2][2] = zf / (zf - zn);
    r.m[2][3] = -zn * zf / (zf - zn);
    r.m[3][2] = 1;
    return r;
}

Mat4 Mat4::OrthoLH(float halfW, float halfH, float zn, float zf) {
    Mat4 r;
    r.m[0][0] = 1.0f / halfW;
    r.m[1][1] = 1.0f / halfH;
    r.m[2][2] = 1.0f / (zf - zn);
    r.m[2][3] = -zn / (zf - zn);
    r.m[3][3] = 1;
    return r;
}

Mat4 Mat4::operator*(const Mat4& b) const {
    Mat4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) r.m[i][j] += m[i][k] * b.m[k][j];
    return r;
}

float4 Mat4::Transform(float4 v) const {
    float4 r;
    for (int i = 0; i < 4; ++i) r[i] = m[i][0] * v.x + m[i][1] * v.y + m[i][2] * v.z + m[i][3] * v.w;
    return r;
}

static void ComputeBounds(MeshData& m) {
    m.boundsMin = {1e30f, 1e30f, 1e30f};
    m.boundsMax = {-1e30f, -1e30f, -1e30f};
    for (auto& v : m.vertices) {
        m.boundsMin = {std::min(m.boundsMin.x, v.pos.x), std::min(m.boundsMin.y, v.pos.y), std::min(m.boundsMin.z, v.pos.z)};
        m.boundsMax = {std::max(m.boundsMax.x, v.pos.x), std::max(m.boundsMax.y, v.pos.y), std::max(m.boundsMax.z, v.pos.z)};
    }
}

// Positions that are not numbers (a damaged file) spoil the bounds, then every vertex, then whatever sorts the triangles.
// Their triangles shrink to nothing; the lists that go with the triangles keep their size.
static void DropBadPositions(MeshData& m) {
    auto bad = [](float3 p) { return !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z); };
    if (std::none_of(m.vertices.begin(), m.vertices.end(), [&](const auto& v) { return bad(v.pos); })) return;
    const auto good = std::find_if(m.vertices.begin(), m.vertices.end(), [&](const auto& v) { return !bad(v.pos); });
    const float3 place = good == m.vertices.end() ? float3{0, 0, 0} : good->pos;
    for (size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        bool any = false;
        for (int k = 0; k < 3; ++k) any |= m.indices[t + k] < m.vertices.size() && bad(m.vertices[m.indices[t + k]].pos);
        if (any) m.indices[t + 1] = m.indices[t + 2] = m.indices[t];
    }
    for (auto& v : m.vertices) if (bad(v.pos)) v.pos = place;
}

void NormalizeMesh(MeshData& m) {
    DropBadPositions(m);
    ComputeBounds(m);
    float3 c = (m.boundsMin + m.boundsMax) * 0.5f;
    float r = 0;
    for (auto& v : m.vertices) r = std::max(r, Length(v.pos - c));
    float s = r > 0 ? 1.0f / r : 1.0f;
    for (auto& v : m.vertices) v.pos = (v.pos - c) * s;
    // Combined with an earlier normalization (meshes normalized twice keep their first origin).
    m.srcCenter = m.srcCenter + c * (1.0f / m.srcScale);
    m.srcScale *= s;
    ComputeBounds(m);
}

bool SaveObj(const std::string& path, const MeshData& m, bool original, std::string* error, bool udimSpace) {
    std::ofstream f(Utf8Path(path), std::ios::binary);
    if (!f) { if (error) *error = "écriture impossible : " + path; return false; }
    f << "# Shaderixel: " << m.name << " (Y up" << (original ? ", original units" : ", normalized") << ")\n";
    std::vector<std::string> materialNames;
    if (udimSpace && !m.materials.empty() && m.triMaterial.size() == m.indices.size() / 3) {
        auto library = Utf8Path(path);
        library.replace_extension(".mtl");
        std::ofstream mtl(library, std::ios::binary);
        if (!mtl) { if (error) *error = "écriture MTL impossible"; return false; }
        f << "mtllib " << PathUtf8(library.filename()) << "\n";
        for (const auto& material : m.materials) {
            std::string name = material.name.empty() ? "Materiau" + std::to_string(materialNames.size()+1) : material.name;
            for (char& c : name) if (c == '\n' || c == '\r') c = ' ';
            materialNames.push_back(name);
            const auto& color = material.baseColor;
            mtl << "newmtl " << name << "\nKd " << LinearToSrgb(color.x) << ' ' << LinearToSrgb(color.y) << ' '
                << LinearToSrgb(color.z) << "\nPr " << material.roughness << "\nPm " << material.metallic << "\n\n";
        }
        mtl.close();
        if (!mtl) { if (error) *error = "écriture MTL incomplète"; return false; }
    }
    f << "o " << (m.name.empty() ? std::string("Mesh") : m.name) << "\n";
    char b[128];
    const float k = original && m.srcScale > 0 ? 1.0f / m.srcScale : 1.0f;
    for (auto& v : m.vertices) {
        float3 p = original ? v.pos * k + m.srcCenter : v.pos;
        snprintf(b, sizeof(b), "v %.6f %.6f %.6f\n", p.x, p.y, -p.z);  // back to right-handed, like LoadObj reads it
        f << b;
    }
    std::vector<float2> uvs;
    if (udimSpace) uvs = UdimUvs(m);  // (UDIM: the tiles' own UV space)
    else for (auto& v : m.vertices) uvs.push_back(v.uv);
    for (const float2& uv : uvs) {
        snprintf(b, sizeof(b), "vt %.6f %.6f\n", uv.x, 1.0f - uv.y);
        f << b;
    }
    for (auto& v : m.vertices) {
        snprintf(b, sizeof(b), "vn %.5f %.5f %.5f\n", v.normal.x, v.normal.y, -v.normal.z);
        f << b;
    }
    int previousMaterial = -1;
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        if (!materialNames.empty()) {
            const int index = m.triMaterial[i / 3];
            if (index != previousMaterial && (size_t)index < materialNames.size())
                f << "usemtl " << materialNames[index] << "\n";
            previousMaterial = index;
        }
        const u32 a = m.indices[i] + 1, c = m.indices[i + 1] + 1, d = m.indices[i + 2] + 1;
        snprintf(b, sizeof(b), "f %u/%u/%u %u/%u/%u %u/%u/%u\n", a, a, a, d, d, d, c, c, c);  // winding of the file
        f << b;
    }
    f.close();
    return (bool)f;
}

namespace {
// OBJ corner (position / uv / normal indices): full key, no packing that collides on large files.
struct ObjCorner {
    int v, t, n;
    bool operator==(const ObjCorner& o) const { return v == o.v && t == o.t && n == o.n; }
};
struct ObjCornerHash {
    size_t operator()(const ObjCorner& c) const {
        u64 h = (u64)(u32)c.v * 0x9E3779B97F4A7C15ull;
        h ^= (u64)(u32)c.t + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h ^= (u64)(u32)c.n + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        return (size_t)h;
    }
};
}  // namespace

bool LoadObj(const std::string& path, MeshData& out, std::string* error) {
    std::ifstream f(Utf8Path(path));
    if (!f) { if (error) *error = "fichier introuvable"; return false; }
    std::vector<float3> pos, nrm;
    std::vector<float2> uvs;
    std::unordered_map<ObjCorner, u32, ObjCornerHash> dedup;
    out = MeshData{};
    out.name = PathUtf8(Utf8Path(path).stem());
    bool hasNormals = false;
    std::vector<u8> vertexHasUv, missingUvs;
    std::string line;
    std::unordered_map<std::string, int> matByName;
    int curMat = -1;
    auto loadMtl = [&](const std::string& file) {
        auto mp = Utf8Path(path).parent_path() / Utf8Path(file);
        std::ifstream mf(mp);
        std::string ml;
        MeshMaterialInfo* m = nullptr;
        while (std::getline(mf, ml)) {
            ml = ToUtf8(ml);
            std::istringstream ms(ml);
            std::string t;
            ms >> t;
            if (t == "newmtl") {
                MeshMaterialInfo info;
                std::getline(ms >> std::ws, info.name);
                matByName[info.name] = (int)out.materials.size();
                out.materials.push_back(info);
                m = &out.materials.back();
            } else if (!m) continue;
            else if (t == "Kd") { float r, g, b; ms >> r >> g >> b; m->baseColor = {SrgbToLinear(r), SrgbToLinear(g), SrgbToLinear(b), 1}; }
            else if (t == "Ke") { float r, g, b; ms >> r >> g >> b; m->emissive = {r, g, b}; }
            else if (t == "Ns") { float ns; ms >> ns; m->roughness = std::clamp(std::sqrt(2.0f / (ns + 2.0f)), 0.02f, 1.0f); }
            else if (t == "Pr") ms >> m->roughness;
            else if (t == "Pm") ms >> m->metallic;
            else if (t == "map_Kd") {
                std::string rest;
                std::getline(ms >> std::ws, rest);
                size_t sp = rest.find_last_of(' ');  // options (-bm ...) before the file name
                while (!rest.empty() && (rest.back() == '\r' || rest.back() == ' ')) rest.pop_back();
                sp = rest.find_last_of(' ');
                if (rest.empty()) continue;
                std::string tex = rest[0] == '-' && sp != std::string::npos ? rest.substr(sp + 1) : rest;
                m->baseColorPath = PathUtf8((mp.parent_path() / Utf8Path(tex)));
            }
        }
    };
    u32 part = 0;
    out.partNames.push_back(out.name);
    while (std::getline(f, line)) {
        if (line.size() < 2) continue;
        if (line[0] != 'v' && line[0] != 'f') line = ToUtf8(line);  // names written by older tools
        if (line.back() == '\r') line.pop_back();
        std::istringstream s(line);
        std::string tag;
        s >> tag;
        if (tag == "o" || tag == "g") {
            std::string name;
            std::getline(s >> std::ws, name);
            if (!name.empty()) {
                part = (u32)out.partNames.size();
                out.partNames.push_back(name);
            }
        } else if (tag == "mtllib") { std::string file; std::getline(s >> std::ws, file); loadMtl(file); }
        else if (tag == "usemtl") {
            std::string name;
            std::getline(s >> std::ws, name);
            auto it = matByName.find(name);
            curMat = it == matByName.end() ? -1 : it->second;
        }
        else if (tag == "v") { float3 p; s >> p.x >> p.y >> p.z; pos.push_back({p.x, p.y, -p.z}); }  // RH -> LH
        else if (tag == "vt") { float2 t; s >> t.x >> t.y; uvs.push_back({t.x, 1.0f - t.y}); }
        else if (tag == "vn") { float3 n; s >> n.x >> n.y >> n.z; nrm.push_back({n.x, n.y, -n.z}); }
        else if (tag == "f") {
            std::vector<u32> poly;
            std::string tok;
            while (s >> tok) {
                int vi = 0, ti = 0, ni = 0;
                size_t a = tok.find('/');
                vi = std::atoi(tok.substr(0, a).c_str());
                if (a != std::string::npos) {
                    size_t b = tok.find('/', a + 1);
                    std::string t = tok.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
                    if (!t.empty()) ti = std::atoi(t.c_str());
                    if (b != std::string::npos) ni = std::atoi(tok.substr(b + 1).c_str());
                }
                if (vi < 0) vi = (int)pos.size() + vi + 1;
                if (ti < 0) ti = (int)uvs.size() + ti + 1;
                if (ni < 0) ni = (int)nrm.size() + ni + 1;
                const ObjCorner k = {vi, ti, ni};
                auto it = dedup.find(k);
                if (it == dedup.end()) {
                    MeshVertex v;
                    if (vi > 0 && vi <= (int)pos.size()) v.pos = pos[vi - 1];
                    if (ti > 0 && ti <= (int)uvs.size()) v.uv = uvs[ti - 1];
                    if (ni > 0 && ni <= (int)nrm.size()) { v.normal = nrm[ni - 1]; hasNormals = true; }
                    it = dedup.emplace(k, (u32)out.vertices.size()).first;
                    out.vertices.push_back(v);
                    vertexHasUv.push_back(ti > 0 && ti <= (int)uvs.size());
                }
                poly.push_back(it->second);
            }
            // Reverse winding together with the Z flip so faces stay front-facing.
            for (size_t i = 1; i + 1 < poly.size(); ++i) {
                out.indices.push_back(poly[0]);
                out.indices.push_back(poly[i + 1]);
                out.indices.push_back(poly[i]);
                out.triPart.push_back(part);
                missingUvs.push_back(!vertexHasUv[poly[0]] || !vertexHasUv[poly[i + 1]] || !vertexHasUv[poly[i]]);
                out.triMaterial.push_back((u16)std::max(curMat, 0));
            }
        }
    }
    if (out.indices.empty()) { if (error) *error = "aucune face"; return false; }
    if (out.materials.empty()) out.triMaterial.clear();
    if (!hasNormals) {
        for (auto& v : out.vertices) v.normal = {};
        for (size_t i = 0; i + 2 < out.indices.size(); i += 3) {
            MeshVertex &a = out.vertices[out.indices[i]], &b = out.vertices[out.indices[i + 1]], &c = out.vertices[out.indices[i + 2]];
            float3 n = Cross(b.pos - a.pos, c.pos - a.pos);
            a.normal = a.normal + n; b.normal = b.normal + n; c.normal = c.normal + n;
        }
        for (auto& v : out.vertices) v.normal = Normalize(v.normal);
    }
    out.hasUvs = RepairPartialUvs(out, missingUvs);
    NormalizeMesh(out);
    return true;
}

void WeldVertices(MeshData& m) {
    const bool colors = !m.color0.empty();
    if (colors && m.color0.size() != m.vertices.size()) return;
    struct Key {
        std::array<u32, 12> bits{};
        bool operator==(const Key&) const = default;
    };
    struct Hash {
        size_t operator()(const Key& k) const {
            u64 h = 0xCBF29CE484222325ull;
            for (u32 b : k.bits) { h ^= b; h *= 0x100000001B3ull; h ^= h >> 29; }
            return (size_t)h;
        }
    };
    std::unordered_map<Key, u32, Hash> seen;
    seen.reserve(m.vertices.size() / 2);
    std::vector<u32> remap(m.vertices.size());
    u32 count = 0;
    for (size_t i = 0; i < m.vertices.size(); ++i) {
        Key k;
        static_assert(sizeof(MeshVertex) == 32);
        memcpy(k.bits.data(), &m.vertices[i], 32);
        if (colors) memcpy(k.bits.data() + 8, &m.color0[i], 16);
        const auto [it, first] = seen.emplace(k, count);
        if (first) {
            m.vertices[count] = m.vertices[i];
            if (colors) m.color0[count] = m.color0[i];
            ++count;
        }
        remap[i] = it->second;
    }
    m.vertices.resize(count);
    m.vertices.shrink_to_fit();
    if (colors) m.color0.resize(count);
    for (u32& ix : m.indices) ix = remap[ix];
}

MeshData MakeSphere(int seg, int rings) {
    MeshData m;
    m.name = "Sphère";
    for (int r = 0; r <= rings; ++r) {
        float v = (float)r / rings, phi = v * 3.14159265f;
        for (int s = 0; s <= seg; ++s) {
            float u = (float)s / seg, th = u * 6.2831853f;
            float3 n = {std::sin(phi) * std::cos(th), std::cos(phi), std::sin(phi) * std::sin(th)};
            m.vertices.push_back({n, n, {u, v}});
        }
    }
    for (int r = 0; r < rings; ++r)
        for (int s = 0; s < seg; ++s) {
            u32 a = r * (seg + 1) + s, b = a + seg + 1;
            m.indices.insert(m.indices.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    NormalizeMesh(m);
    return m;
}

bool TileMaterialUvs(MeshData& m, u32 resolution, int mode, std::vector<u32>* sourceVertex) {
    const size_t nm = m.materials.size(), nt = m.indices.size() / 3;
    if (nm < 2 || m.triMaterial.size() != nt) return false;
    // UV bounds of each material.
    std::vector<float4> box(nm, float4{1e30f, 1e30f, -1e30f, -1e30f});
    std::vector<bool> used(nm, false);
    for (size_t t = 0; t < nt; ++t) {
        const u16 mi = std::min<u16>(m.triMaterial[t], (u16)(nm - 1));
        used[mi] = true;
        for (int k = 0; k < 3; ++k) {
            const float2 uv = m.vertices[m.indices[t * 3 + k]].uv;
            float4& b = box[mi];
            b = {std::min(b.x, uv.x), std::min(b.y, uv.y), std::max(b.z, uv.x), std::max(b.w, uv.y)};
        }
    }
    std::vector<int> mats;
    for (size_t i = 0; i < nm; ++i) if (used[i]) mats.push_back((int)i);
    if (mats.size() < 2) return false;
    if (mode == 0) {
        bool need = false;
        for (int i : mats) {
            const float4& a = box[i];
            if (a.x < -0.02f || a.y < -0.02f || a.z > 1.02f || a.w > 1.02f) need = true;  // tiling UVs
            for (int j : mats) {
                if (j <= i) continue;
                const float4& b = box[j];
                const float ix = std::min(a.z, b.z) - std::max(a.x, b.x), iy = std::min(a.w, b.w) - std::max(a.y, b.y);
                const float inter = std::max(ix, 0.0f) * std::max(iy, 0.0f);
                const float sa = (a.z - a.x) * (a.w - a.y), sb = (b.z - b.x) * (b.w - b.y);
                if (inter > 0.1f * std::max(std::min(sa, sb), 1e-6f)) need = true;  // overlapping layouts
            }
        }
        if (!need) return false;
    }
    // Vertices shared by several materials are split: each copy moves into its own tile.
    std::vector<MeshVertex> verts = m.vertices;
    std::vector<u32> source(m.vertices.size());
    for (size_t i = 0; i < source.size(); ++i) source[i] = (u32)i;
    std::vector<int> vmat(m.vertices.size(), -1);
    std::map<std::pair<u32, int>, u32> copies;
    for (size_t t = 0; t < nt; ++t) {
        const int mi = std::min<int>(m.triMaterial[t], (int)nm - 1);
        for (int k = 0; k < 3; ++k) {
            u32& idx = m.indices[t * 3 + k];
            if (vmat[idx] < 0) { vmat[idx] = mi; continue; }
            if (vmat[idx] == mi) continue;
            auto it = copies.find({idx, mi});
            if (it == copies.end()) {
                const u32 n = (u32)verts.size();
                verts.push_back(m.vertices[idx]);
                if (!m.color0.empty()) m.color0.push_back(m.color0[idx]);
                source.push_back(idx);
                vmat.push_back(mi);
                it = copies.emplace(std::make_pair(idx, mi), n).first;
            }
            idx = it->second;
        }
    }
    m.vertices = std::move(verts);
    if (sourceVertex) *sourceVertex = std::move(source);
    // Grid of tiles (row-major), each material's bounds fitted inside its tile with its proportions.
    const int count = (int)mats.size();
    // Square tiles, a power of two per side: each material exports a square power-of-two texture.
    int cols = 1;
    while (cols * cols < count) cols *= 2;
    const int rows = cols;
    const float tw = 1.0f / cols, th = 1.0f / rows;
    const float pad = std::max(4.0f / std::max(resolution, 64u), 0.01f * std::min(tw, th));
    m.uvTiles.assign(nm, float4{0, 0, 0, 0});
    std::vector<float4> xf(nm, float4{0, 0, 1, 1});  // offset x, y, scale, unused
    for (int k = 0; k < count; ++k) {
        const int mi = mats[k];
        const float x0 = (k % cols) * tw, y0 = (k / cols) * th;
        m.uvTiles[mi] = {x0, y0, x0 + tw, y0 + th};
        const float4 b = box[mi];
        const float bw = std::max(b.z - b.x, 1e-6f), bh = std::max(b.w - b.y, 1e-6f);
        const float iw = tw - 2 * pad, ih = th - 2 * pad;
        const float s = std::min(iw / bw, ih / bh);
        // Centered in the tile.
        const float ox = x0 + pad + (iw - bw * s) * 0.5f - b.x * s, oy = y0 + pad + (ih - bh * s) * 0.5f - b.y * s;
        xf[mi] = {ox, oy, s, 0};
    }
    for (size_t i = 0; i < m.vertices.size(); ++i) {
        const int mi = vmat[i];
        if (mi < 0) continue;
        float2& uv = m.vertices[i].uv;
        uv = {xf[mi].x + uv.x * xf[mi].z, xf[mi].y + uv.y * xf[mi].z};
    }
    return true;
}

bool PackUdims(MeshData& m, std::vector<u32>* sourceVertex, bool character) {
    const size_t nt = m.indices.size() / 3;
    if (!nt || m.vertices.empty()) return false;
    // Tile of each triangle (its center), in the file's V-up convention (the UVs are stored with V down).
    using Tile = std::pair<u16, u16>;  // material, UDIM number
    const bool indexedMaterials = m.triMaterial.size() == nt && !m.materials.empty();
    std::vector<Tile> faceTiles(nt);
    auto order = [character](Tile a, Tile b) {
        return character && a.second != b.second ? a.second < b.second : a < b;
    };
    std::map<Tile, int, decltype(order)> cellOf(order);
    const bool local = character && indexedMaterials && std::ranges::all_of(m.indices, [&](u32 i) {
        return m.vertices[i].uv.x <= 1.00001f;
    });
    const char* names[] = {"Head", "Body", "Eyes", "Mouth"};
    bool outsideUnit = false;
    for (size_t t = 0; t < nt; ++t) {
        float2 c = {0, 0};
        for (int k = 0; k < 3; ++k) c = c + m.vertices[m.indices[t * 3 + k]].uv;
        c = c * (1.0f / 3.0f);
        if (character && (!std::isfinite(c.x) || !std::isfinite(c.y) || c.x<0 || c.x>=4 || c.y<=0 || c.y>1)) return false;
        const int tu = (int)std::floor(c.x), tv = (int)std::floor(1.0f - c.y);
        if (tu < 0 || tu > 9 || tv < 0 || tv > 99) return false;  // negative or wrapping UVs: not a UDIM layout
        for (int k = 0; k < 3; ++k) {
            const float2 uv = m.vertices[m.indices[t * 3 + k]].uv;
            const float lu = uv.x - tu, lv = (1.0f - uv.y) - tv;
            const float eps = character ? .00001f : .01f;
            if (lu < -eps || lu > 1+eps || lv < -eps || lv > 1+eps) return false;
        }
        const u16 material = indexedMaterials ? m.triMaterial[t] : 0;
        if (indexedMaterials && material >= m.materials.size()) return false;
        auto udim = (u16)(1001 + tu + 10 * tv);
        if (character && indexedMaterials && m.materials.size()>1) {
            const auto& name = m.materials[material].name;
            int zone = -1;
            for (int k=0; k<4; ++k)
                if (name==names[k] || name==std::to_string(1001+k)+"_"+names[k]) zone=k;
            if (local && zone<0) return false;
            if (local) udim = u16(1001+zone);
            else if (zone>=0 && zone!=tu) return false;
        }
        outsideUnit |= udim != 1001;
        faceTiles[t] = {material, udim};
        cellOf[faceTiles[t]] = 0;
    }
    if (!outsideUnit) return false;  // ordinary 0..1 UVs follow the material tiling option
    if (character) {
        if (cellOf.size()!=4) return false;
        int expected = 1001;
        for (auto& entry : cellOf) if (entry.first.second!=expected++) return false;
    }
    int cols = 1;
    while (cols * cols < (int)cellOf.size()) cols *= 2;
    m.udims.clear();
    m.udimScale.clear();
    m.udimMaterials.clear();
    const bool multipleMaterials = std::ranges::any_of(cellOf, [&](const auto& entry) {
        return entry.first.first != cellOf.begin()->first.first;
    });
    for (auto& [tile, cell] : cellOf) {
        cell = (int)m.udims.size();
        m.udims.push_back(tile.second);
        if (multipleMaterials) m.udimMaterials.push_back(tile.first);
    }
    m.udimCols = cols;
    // Vertices shared by two tiles are split: each copy moves into its own cell.
    std::vector<MeshVertex> verts = m.vertices;
    std::vector<u32> source(m.vertices.size());
    for (size_t i = 0; i < source.size(); ++i) source[i] = (u32)i;
    std::vector<int> vtile(m.vertices.size(), -1);
    std::map<std::pair<u32, int>, u32> copies;
    for (size_t t = 0; t < nt; ++t) {
        const int cell = cellOf[faceTiles[t]];
        for (int k = 0; k < 3; ++k) {
            u32& idx = m.indices[t * 3 + k];
            if (vtile[idx] < 0) { vtile[idx] = cell; continue; }
            if (vtile[idx] == cell) continue;
            auto it = copies.find({idx, cell});
            if (it == copies.end()) {
                const u32 n = (u32)verts.size();
                verts.push_back(m.vertices[idx]);
                if (!m.color0.empty()) m.color0.push_back(m.color0[idx]);
                source.push_back(idx);
                vtile.push_back(cell);
                it = copies.emplace(std::make_pair(idx, cell), n).first;
            }
            idx = it->second;
        }
    }
    m.vertices = std::move(verts);
    if (sourceVertex) *sourceVertex = std::move(source);
    const float inv = 1.0f / cols;
    for (size_t i = 0; i < m.vertices.size(); ++i) {
        if (vtile[i] < 0) continue;
        const int cell = vtile[i], udim = m.udims[cell] - 1001, tu = udim % 10, tv = udim / 10;
        float2& uv = m.vertices[i].uv;
        const float lu = uv.x - (local ? 0 : tu), lvDown = 1.0f - ((1.0f - uv.y) - tv);
        uv = {((cell % cols) + lu) * inv, ((cell / cols) + lvDown) * inv};
    }
    return true;
}

std::vector<float2> UdimUvs(const MeshData& m) {
    std::vector<float2> out(m.vertices.size());
    for (size_t i = 0; i < out.size(); ++i) out[i] = m.vertices[i].uv;
    if (m.udims.empty() || m.udimCols <= 0) return out;
    // Cell of each vertex: the one of its triangles' centers (a vertex on a cell's edge would be ambiguous).
    std::vector<int> cellOfVertex(m.vertices.size(), -1);
    for (size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        float2 c = {0, 0};
        for (int k = 0; k < 3; ++k) c = c + m.vertices[m.indices[t + k]].uv;
        const int cell = UdimCellAt(m, c * (1.0f / 3.0f));
        for (int k = 0; k < 3; ++k) if (cellOfVertex[m.indices[t + k]] < 0) cellOfVertex[m.indices[t + k]] = cell;
    }
    for (size_t i = 0; i < out.size(); ++i) {
        const int cell = cellOfVertex[i];
        if (cell < 0 || cell >= (int)m.udims.size()) continue;
        const int udim = m.udims[cell] - 1001, tu = udim % 10, tv = udim / 10;
        const float4 r = UdimRect(m, cell);
        const float lu = (m.vertices[i].uv.x-r.x)/(r.z-r.x), lvDown = (m.vertices[i].uv.y-r.y)/(r.w-r.y);
        out[i] = {tu + lu, 1.0f - (tv + (1.0f - lvDown))};
    }
    return out;
}

int UdimCellAt(const MeshData& m, float2 uv) {
    if (m.udims.empty() || m.udimCols <= 0) return -1;
    const int cx = (int)std::floor(uv.x * m.udimCols), cy = (int)std::floor(uv.y * m.udimCols);
    if (cx < 0 || cy < 0 || cx >= m.udimCols || cy >= m.udimCols) return -1;
    const int cell = cy * m.udimCols + cx;
    return cell < (int)m.udims.size() ? cell : -1;
}

float4 UdimRect(const MeshData& m, int cell) {
    const int cols = std::max(1, m.udimCols);
    const float x = (float)(cell % cols) / cols, y = (float)(cell / cols) / cols;
    const float width = (m.udimScale.empty() ? 1.0f : m.udimScale[cell]) / cols;
    return {x, y, x + width, y + width};
}

MeshData MakeCube() {
    MeshData m;
    m.name = "Cube";
    // Each face gets its own cell of a 3x2 UV atlas.
    const float3 dirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (int f = 0; f < 6; ++f) {
        float3 n = dirs[f];
        float3 up = std::abs(n.y) > 0.5f ? float3{0, 0, 1} : float3{0, 1, 0};
        float3 right = Cross(up, n);
        float cu = (f % 3) / 3.0f, cv = (f / 3) / 2.0f;
        u32 base = (u32)m.vertices.size();
        for (int k = 0; k < 4; ++k) {
            float a = (k == 1 || k == 2) ? 1.0f : -1.0f, b = (k >= 2) ? 1.0f : -1.0f;
            float3 p = n + right * a + up * b;
            float2 uv = {cu + (a * 0.5f + 0.5f) / 3.0f * 0.96f + 0.0066f, cv + (0.5f - b * 0.5f) / 2.0f * 0.96f + 0.01f};
            m.vertices.push_back({p * 0.6f, n, uv});
        }
        m.indices.insert(m.indices.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
    }
    NormalizeMesh(m);
    return m;
}

MeshData MakePlane() {
    MeshData m;
    m.name = "Plan";
    m.vertices = {{{-1, 0, -1}, {0, 1, 0}, {0, 1}}, {{1, 0, -1}, {0, 1, 0}, {1, 1}}, {{1, 0, 1}, {0, 1, 0}, {1, 0}}, {{-1, 0, 1}, {0, 1, 0}, {0, 0}}};
    m.indices = {0, 2, 1, 0, 3, 2};
    NormalizeMesh(m);
    return m;
}

}  // namespace sx
