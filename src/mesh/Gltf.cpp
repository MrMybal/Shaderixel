// glTF 2.0 loader (.gltf with external/base64 buffers, and binary .glb).
// Flattens the default scene: every triangle primitive is transformed by its
// node's world matrix into one mesh (positions, normals, first UV set).
// Converted to the engine's left-handed space like the OBJ loader (z flip +
// reversed winding). glTF UVs already have v pointing down.
#include "mesh/Mesh.h"
#include "mesh/UvUnwrap.h"
#include "core/Json.h"
#include "ai/Net.h"  // Base64

#include <algorithm>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>

namespace sx {

namespace {
struct M4 {
    float m[16];  // column-major like glTF
    static M4 Identity() { M4 r{}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
    M4 operator*(const M4& b) const {
        M4 r{};
        for (int c = 0; c < 4; ++c)
            for (int rr = 0; rr < 4; ++rr) {
                float s = 0;
                for (int k = 0; k < 4; ++k) s += m[k * 4 + rr] * b.m[c * 4 + k];
                r.m[c * 4 + rr] = s;
            }
        return r;
    }
    float3 Point(float3 p) const { return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13], m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]}; }
    float3 Dir(float3 p) const { return {m[0] * p.x + m[4] * p.y + m[8] * p.z, m[1] * p.x + m[5] * p.y + m[9] * p.z, m[2] * p.x + m[6] * p.y + m[10] * p.z}; }
    // Determinant of the upper 3x3 (negative: mirrored transform, triangle winding flips).
    float Det3() const {
        return m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
    }
    // Normal transformed by the inverse-transpose of the upper 3x3 (cofactor matrix, sign of the
    // determinant restored), normalized: right under non-uniform scale and mirroring.
    float3 Normal(float3 n) const {
        const float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], k = m[10];  // rows
        float3 r = {(e * k - f * h) * n.x + (f * g - d * k) * n.y + (d * h - e * g) * n.z,
                    (c * h - b * k) * n.x + (a * k - c * g) * n.y + (b * g - a * h) * n.z,
                    (b * f - c * e) * n.x + (c * d - a * f) * n.y + (a * e - b * d) * n.z};
        if (Det3() < 0) r = {-r.x, -r.y, -r.z};
        return Normalize(r);
    }
};

M4 NodeMatrix(const Json& n) {
    if (n.Has("matrix") && n["matrix"].Size() == 16) {
        M4 r;
        for (int i = 0; i < 16; ++i) r.m[i] = n["matrix"].At(i).F();
        return r;
    }
    float t[3] = {0, 0, 0}, q[4] = {0, 0, 0, 1}, s[3] = {1, 1, 1};
    if (n.Has("translation")) for (int i = 0; i < 3; ++i) t[i] = n["translation"].At(i).F();
    if (n.Has("rotation")) for (int i = 0; i < 4; ++i) q[i] = n["rotation"].At(i).F();
    if (n.Has("scale")) for (int i = 0; i < 3; ++i) s[i] = n["scale"].At(i).F();
    float x = q[0], y = q[1], z = q[2], w = q[3];
    M4 r = M4::Identity();
    r.m[0] = (1 - 2 * (y * y + z * z)) * s[0]; r.m[1] = (2 * (x * y + z * w)) * s[0]; r.m[2] = (2 * (x * z - y * w)) * s[0];
    r.m[4] = (2 * (x * y - z * w)) * s[1]; r.m[5] = (1 - 2 * (x * x + z * z)) * s[1]; r.m[6] = (2 * (y * z + x * w)) * s[1];
    r.m[8] = (2 * (x * z + y * w)) * s[2]; r.m[9] = (2 * (y * z - x * w)) * s[2]; r.m[10] = (1 - 2 * (x * x + y * y)) * s[2];
    r.m[12] = t[0]; r.m[13] = t[1]; r.m[14] = t[2];
    return r;
}

struct Gltf {
    Json doc;
    std::vector<std::vector<u8>> buffers;
    std::string error;

    static int ComponentSize(int type) { return type == 5126 || type == 5125 ? 4 : type == 5123 || type == 5122 ? 2 : 1; }
    // Bytes [offset, offset + size) of a buffer view, null when they are not in the file.
    const u8* Bytes(int view, double offset, u64 size) const {
        if (view < 0 || (size_t)view >= doc["bufferViews"].Size()) return nullptr;
        const Json& bv = doc["bufferViews"].At(view);
        const int buf = bv["buffer"].I(-1);
        const double base = bv["byteOffset"].Num(0) + offset;
        if (buf < 0 || (size_t)buf >= buffers.size() || !(base >= 0) || base > (double)buffers[buf].size() ||
            size > buffers[buf].size() - (u64)base) return nullptr;
        return buffers[buf].data() + (u64)base;
    }
    // Sparse accessor: replaces the listed elements.
    bool ApplySparse(const Json& acc, int comps, int want, std::vector<float>* f, std::vector<u32>* u) {
        const Json& sp = acc["sparse"];
        const int n = sp["count"].I(0), type = acc["componentType"].I(), itype = sp["indices"]["componentType"].I();
        const int csize = ComponentSize(type), isize = ComponentSize(itype);
        const u8* ids = n > 0 ? Bytes(sp["indices"]["bufferView"].I(-1), sp["indices"]["byteOffset"].Num(0), (u64)n * isize) : nullptr;
        const u8* values = n > 0 ? Bytes(sp["values"]["bufferView"].I(-1), sp["values"]["byteOffset"].Num(0), (u64)n * comps * csize) : nullptr;
        if (!ids || !values) { error = "accesseur creux invalide"; return false; }
        const size_t total = f ? f->size() / want : u->size();
        for (int i = 0; i < n; ++i) {
            u32 at = 0;
            memcpy(&at, ids + (size_t)i * isize, isize);
            if (at >= total) { error = "accesseur creux invalide"; return false; }
            for (int c = 0; c < (f ? want : 1); ++c) {
                double v = 0;
                if (!Component(values + ((size_t)i * comps + c) * csize, type, acc["normalized"].B(false), v)) return false;
                if (f) (*f)[(size_t)at * want + c] = (float)v;
                else (*u)[at] = (u32)v;
            }
        }
        return true;
    }
    bool Component(const u8* q, int ctype, bool normalized, double& v) {
        switch (ctype) {
            case 5126: { float x; memcpy(&x, q, 4); v = x; break; }
            case 5125: { u32 x; memcpy(&x, q, 4); v = x; break; }
            case 5123: { u16 x; memcpy(&x, q, 2); v = normalized ? x / 65535.0 : x; break; }
            case 5122: { i16 x; memcpy(&x, q, 2); v = normalized ? std::max(x / 32767.0, -1.0) : x; break; }
            case 5121: { v = normalized ? q[0] / 255.0 : q[0]; break; }
            case 5120: { i8 x = (i8)q[0]; v = normalized ? std::max(x / 127.0, -1.0) : x; break; }
            default: error = "type de composante inconnu"; return false;
        }
        return true;
    }

    // Reads accessor `index` as floats (normalized ints mapped to 0..1) or as u32 indices.
    bool Read(int index, int wantComponents, std::vector<float>* f, std::vector<u32>* u) {
        if (index < 0 || (size_t)index >= doc["accessors"].Size()) { error = "accesseur manquant"; return false; }
        const Json& acc = doc["accessors"].At(index);
        int count = acc["count"].I();
        int ctype = acc["componentType"].I();
        if (count < 0 || count > 400'000'000) { error = "nombre d'éléments invalide"; return false; }
        std::string type = acc["type"].S("SCALAR");
        int comps = type == "SCALAR" ? 1 : type == "VEC2" ? 2 : type == "VEC3" ? 3 : type == "VEC4" ? 4 : 0;
        if (!comps || comps < wantComponents) { error = "accesseur de type inattendu"; return false; }
        int csize = ComponentSize(ctype);
        if (!acc.Has("bufferView")) {
            // Without a sparse part, no data at all: a compressed file (Draco...) must not become a flat mesh.
            if (!acc.Has("sparse")) { error = "données de géométrie absentes (maillage compressé ?)"; return false; }
            if (f) f->assign((size_t)count * wantComponents, 0.0f);
            if (u) u->assign(count, 0);
            return ApplySparse(acc, comps, wantComponents, f, u);
        }
        const Json& bv = doc["bufferViews"].At(acc["bufferView"].I());
        int buf = bv["buffer"].I();
        if (buf < 0 || buf >= (int)buffers.size()) { error = "tampon manquant"; return false; }
        if (bv["byteOffset"].I() < 0 || acc["byteOffset"].I() < 0 || bv["byteStride"].I() < 0) { error = "accesseur hors du tampon"; return false; }
        size_t base = (size_t)bv["byteOffset"].I() + (size_t)acc["byteOffset"].I();
        size_t stride = bv.Has("byteStride") ? (size_t)bv["byteStride"].I() : (size_t)comps * csize;
        const std::vector<u8>& b = buffers[buf];
        if (count > 0 && base + stride * (count - 1) + (size_t)comps * csize > b.size()) { error = "accesseur hors du tampon"; return false; }
        bool normalized = acc["normalized"].B(false);
        if (f) f->reserve((size_t)count * wantComponents);
        else u->reserve(count);
        for (int i = 0; i < count; ++i) {
            const u8* p = &b[base + stride * i];
            for (int c = 0; c < (f ? wantComponents : 1); ++c) {
                const u8* q = p + (size_t)c * csize;
                double v = 0;
                if (!Component(q, ctype, normalized, v)) return false;
                if (f) f->push_back((float)v);
                else u->push_back((u32)v);
            }
        }
        return !acc.Has("sparse") || ApplySparse(acc, comps, wantComponents, f, u);
    }
};

bool ReadWhole(const std::filesystem::path& path, std::vector<u8>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    const auto size = f ? (std::streamoff)f.tellg() : -1;
    if (size < 0) return false;
    out.resize((size_t)size);
    return !size || (bool)f.seekg(0).read((char*)out.data(), size);
}

// File URIs are percent-encoded ("My%20Mesh.bin").
std::string DecodeUri(const std::string& uri) {
    auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    std::string out;
    for (size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size() && hex(uri[i + 1]) >= 0 && hex(uri[i + 2]) >= 0) {
            out.push_back((char)(hex(uri[i + 1]) * 16 + hex(uri[i + 2])));
            i += 2;
        } else out.push_back(uri[i]);
    }
    return out;
}
}  // namespace

bool LoadGltf(const std::string& path, MeshData& out, std::string* error, int uvSet) {
    auto fail = [&](const std::string& e) { if (error) *error = e; return false; };
    std::vector<u8> bytes;
    if (!ReadWhole(Utf8Path(path), bytes)) return fail("fichier introuvable");
    Gltf g;
    std::string jsonText;
    std::vector<u8> glbBin;
    if (bytes.size() >= 12 && memcmp(bytes.data(), "glTF", 4) == 0) {
        size_t pos = 12;
        while (pos + 8 <= bytes.size()) {
            u32 len, type;
            memcpy(&len, &bytes[pos], 4);
            memcpy(&type, &bytes[pos + 4], 4);
            if (pos + 8 + len > bytes.size()) return fail("GLB tronqué");
            if (type == 0x4E4F534A) jsonText.assign((const char*)&bytes[pos + 8], len);        // JSON
            else if (type == 0x004E4942) glbBin.assign(bytes.begin() + pos + 8, bytes.begin() + pos + 8 + len);  // BIN
            pos += 8 + ((len + 3) & ~3u);
        }
    } else {
        jsonText.assign(bytes.begin(), bytes.end());
    }
    std::vector<u8>().swap(bytes);
    std::string perr;
    if (!Json::Parse(jsonText, g.doc, &perr)) return fail("JSON glTF invalide : " + perr);
    std::vector<std::string> notes;
    auto note = [&](const std::string& text) {
        if (notes.size() < 24 && std::find(notes.begin(), notes.end(), text) == notes.end()) notes.push_back(text);
    };
    for (const auto& ext : g.doc["extensionsRequired"].Elements()) {
        const std::string name = ext.S();
        if (name == "KHR_draco_mesh_compression" || name == "EXT_meshopt_compression" || name == "KHR_meshopt_compression")
            return fail("maillage compressé (" + name + ") : réexportez-le sans compression");
        if (name != "KHR_texture_transform" && name != "KHR_mesh_quantization" && !name.starts_with("KHR_materials_"))
            note("extension requise non prise en charge : " + name);
    }
    auto dir = Utf8Path(path).parent_path();
    for (auto& b : g.doc["buffers"].Elements()) {
        std::string uri = b["uri"].S("");
        if (uri.empty()) { g.buffers.push_back(std::move(glbBin)); glbBin.clear(); continue; }
        if (uri.rfind("data:", 0) == 0) {
            size_t comma = uri.find(',');
            g.buffers.push_back(net::Base64Decode(comma == std::string::npos ? "" : uri.substr(comma + 1)));
            continue;
        }
        std::vector<u8> file;
        if (!ReadWhole(dir / Utf8Path(DecodeUri(uri)), file) && !ReadWhole(dir / Utf8Path(uri), file)) return fail("tampon introuvable : " + uri);
        g.buffers.push_back(std::move(file));
    }

    out = MeshData{};
    out.name = PathUtf8(Utf8Path(path).stem());
    std::map<int, std::shared_ptr<const std::vector<u8>>> images;  // several slots often share one file
    for (auto& m : g.doc["materials"].Elements()) {
        MeshMaterialInfo info;
        info.name = m["name"].S("");
        const Json& pbr = m["pbrMetallicRoughness"];
        if (pbr["baseColorFactor"].Size() == 4)
            info.baseColor = {pbr["baseColorFactor"].At(0).F(), pbr["baseColorFactor"].At(1).F(), pbr["baseColorFactor"].At(2).F(), 1.0f};
        info.roughness = pbr["roughnessFactor"].F(1.0f);
        info.metallic = pbr["metallicFactor"].F(1.0f);
        if (m["emissiveFactor"].Size() == 3) info.emissive = {m["emissiveFactor"].At(0).F(), m["emissiveFactor"].At(1).F(), m["emissiveFactor"].At(2).F()};
        const Json& strength = m["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"];
        if (!strength.IsNull()) info.emissive = info.emissive * std::max(0.f, strength.F(1));
        const std::string slotName = info.name.empty() ? "matériau " + std::to_string(out.materials.size() + 1) : info.name;
        info.pbrFactors = true;
        // The maps are read on the first UV set, without tiling: a map meant otherwise would land in the wrong place.
        auto usable = [&](const Json& texture, const char* role, MeshMaterialInfo::TiledMap* tiled = nullptr) {
            if (texture["index"].I(-1) < 0) return false;
            const Json& tr = texture["extensions"]["KHR_texture_transform"];
            const int uv = tr["texCoord"].I(texture["texCoord"].I(0));
            if (uv != 0) { note(slotName + " : carte " + role + " ignorée (jeu d’UV " + std::to_string(uv) + ")"); return false; }
            if (tr["rotation"].F(0) != 0 || (tr.Has("scale") && (tr["scale"].At(0).F(1) != 1 || tr["scale"].At(1).F(1) != 1)) ||
                (tr.Has("offset") && (tr["offset"].At(0).F(0) != 0 || tr["offset"].At(1).F(0) != 0))) {
                if (tiled && tr["rotation"].F(0) == 0) {  // kept for a transfer to an atlas
                    if (tr.Has("scale")) tiled->scale = {tr["scale"].At(0).F(1), tr["scale"].At(1).F(1)};
                    if (tr.Has("offset")) tiled->offset = {tr["offset"].At(0).F(0), tr["offset"].At(1).F(0)};
                    note(slotName + " : carte " + role + " répétée ou décalée, disponible avec paint3d.reproject");
                    tiled->data = std::make_shared<const std::vector<u8>>();
                } else note(slotName + " : carte " + role + " ignorée (répétition ou décalage de texture)");
                return false;
            }
            return true;
        };
        auto embedded = [&](const Json& texture, std::string* path) -> std::shared_ptr<const std::vector<u8>> {
            int ti = texture["index"].I(-1);
            int si = ti >= 0 && (size_t)ti < g.doc["textures"].Size() ? g.doc["textures"].At(ti)["source"].I(-1) : -1;
            if (si >= 0 && (size_t)si < g.doc["images"].Size()) {
                const Json& img = g.doc["images"].At(si);
                std::string uri = img["uri"].S("");
                if (path && !uri.empty() && uri.rfind("data:", 0) != 0) *path = PathUtf8(dir / Utf8Path(DecodeUri(uri)));
                if (auto it = images.find(si); it != images.end()) return it->second;
                std::vector<u8> bytes;
                if (uri.rfind("data:", 0) == 0) {
                    size_t comma = uri.find(',');
                    bytes = net::Base64Decode(comma == std::string::npos ? "" : uri.substr(comma + 1));
                } else if (!uri.empty()) {
                    if (!ReadWhole(dir / Utf8Path(DecodeUri(uri)), bytes) && !ReadWhole(dir / Utf8Path(uri), bytes)) note("image introuvable : " + uri);
                } else if (img.Has("bufferView")) {
                    const Json& bv = g.doc["bufferViews"].At(img["bufferView"].I());
                    size_t b = (size_t)bv["buffer"].I(), off = (size_t)bv["byteOffset"].I(0), len = (size_t)bv["byteLength"].I(0);
                    if (b < g.buffers.size() && off <= g.buffers[b].size() && len <= g.buffers[b].size() - off)
                        bytes.assign(g.buffers[b].begin() + off, g.buffers[b].begin() + off + len);
                }
                if (!bytes.empty()) return images[si] = std::make_shared<const std::vector<u8>>(std::move(bytes));
                note(slotName + " : image illisible ou absente");
            }
            return nullptr;
        };
        auto read = [&](const Json& texture, const char* role, MeshMaterialInfo::TiledMap* tiled = nullptr) -> std::shared_ptr<const std::vector<u8>> {
            if (usable(texture, role, tiled)) return embedded(texture, nullptr);
            if (tiled && tiled->data) tiled->data = embedded(texture, nullptr);
            return nullptr;
        };
        if (usable(pbr["baseColorTexture"], "couleur", &info.tiledBaseColor)) {
            if (auto data = embedded(pbr["baseColorTexture"], &info.baseColorPath)) info.baseColorData = *data;
        } else if (info.tiledBaseColor.data) info.tiledBaseColor.data = embedded(pbr["baseColorTexture"], nullptr);
        info.normalData = read(m["normalTexture"], "normale", &info.tiledNormal);
        info.metalRoughData = read(pbr["metallicRoughnessTexture"], "métal/rugosité", &info.tiledMetalRough);
        info.normalScale = m["normalTexture"]["scale"].F(1);
        const bool sharedOcclusion = m["occlusionTexture"]["index"].I(-1) >= 0 &&
            m["occlusionTexture"]["index"].I() == pbr["metallicRoughnessTexture"]["index"].I(-1);
        info.packedOcclusion = info.metalRoughData && sharedOcclusion;
        info.tiledPackedOcclusion = info.tiledMetalRough.data && sharedOcclusion;
        if (!info.packedOcclusion && !info.tiledPackedOcclusion) info.occlusionData = read(m["occlusionTexture"], "occlusion");
        info.emissiveData = read(m["emissiveTexture"], "émissive");
        if (m["normalTexture"]["scale"].F(1) != 1) note(slotName + " : intensité de normale non reprise");
        if (m["occlusionTexture"]["strength"].F(1) != 1) note(slotName + " : intensité d’occlusion non reprise");
        if (m["alphaMode"].S("OPAQUE") != "OPAQUE") note(slotName + " : transparence non reprise");
        for (auto& [ext, value] : m["extensions"].Items())
            if (ext != "KHR_materials_emissive_strength") note(slotName + " : " + ext + " non repris");
        out.materials.push_back(std::move(info));
    }
    const size_t fileMaterials = out.materials.size();
    std::vector<u8> missingUvs;
    bool found = false;
    std::string without;  // parts without the texture coordinate set asked for
    std::function<void(int, const M4&, int)> visit = [&](int ni, const M4& parent, int depth) {
        if (depth > 64) return;  // malformed file with a cycle in the node hierarchy
        const Json& node = g.doc["nodes"].At(ni);
        M4 world = parent * NodeMatrix(node);
        const bool mirrored = world.Det3() < 0;  // the transform already reverses the winding
        if (node.Has("mesh")) {
            const Json& mesh = g.doc["meshes"].At(node["mesh"].I());
            const u32 part = (u32)out.partNames.size();
            out.partNames.push_back(node["name"].S(mesh["name"].S(out.name)));
            for (auto& prim : mesh["primitives"].Elements()) {
                if (prim["mode"].I(4) != 4) continue;  // triangles only
                const Json& at = prim["attributes"];
                if (!at.Has("POSITION")) continue;
                std::vector<float> P, N, T;
                std::vector<u32> I;
                if (!g.Read(at["POSITION"].I(), 3, &P, nullptr)) return;
                if (at.Has("NORMAL") && !g.Read(at["NORMAL"].I(), 3, &N, nullptr)) return;
                for (int k = (int)out.uvSets.size(); at.Has("TEXCOORD_" + std::to_string(k)); ++k) out.uvSets.push_back("TEXCOORD_" + std::to_string(k));
                std::string coordinates = "TEXCOORD_" + std::to_string(uvSet);
                if (uvSet > 0 && at.Has(coordinates)) found = true;
                else if (uvSet > 0) {
                    if (without.find(out.partNames.back()) == std::string::npos) without += (without.empty() ? "" : ", ") + out.partNames.back();
                    coordinates = "TEXCOORD_0";
                }
                if (at.Has(coordinates) && !g.Read(at[coordinates].I(), 2, &T, nullptr)) return;
                size_t nv = P.size() / 3;
                if (at.Has("COLOR_0")) {
                    int ci = at["COLOR_0"].I(-1);
                    const auto& acc = g.doc["accessors"].At(ci);
                    int nc = acc["type"].S() == "VEC4" ? 4 : 3;
                    std::vector<float> colors;
                    if (acc.Has("sparse") || !acc.Has("bufferView") || acc["count"].Num() != double(nv) ||
                        (acc["type"].S() != "VEC3" && acc["type"].S() != "VEC4")) {
                        // Unsupported optional data must not prevent normal PBR use.
                        out.colorComponents = -1;
                    } else {
                        if (!g.Read(ci,nc,&colors,nullptr)) return;
                        out.colorComponents = out.colorComponents ? std::min(nc,out.colorComponents) : nc;
                        for (size_t i = 0; i < nv; ++i)
                            out.color0.push_back({colors[i*nc], colors[i*nc+1], colors[i*nc+2], nc == 4 ? colors[i*nc+3] : 0.f});
                    }
                }
                if (N.size() / 3 < nv) N.clear();  // attributes shorter than POSITION: ignored
                if (T.size() / 2 < nv) T.clear();
                if (prim.Has("indices")) { if (!g.Read(prim["indices"].I(), 1, nullptr, &I)) return; }
                else for (u32 i = 0; i < nv; ++i) I.push_back(i);
                u32 base = (u32)out.vertices.size();
                for (size_t i = 0; i < nv; ++i) {
                    MeshVertex v;
                    float3 p = world.Point({P[i * 3], P[i * 3 + 1], P[i * 3 + 2]});
                    v.pos = {p.x, p.y, -p.z};
                    if (!N.empty()) {
                        float3 n = world.Normal({N[i * 3], N[i * 3 + 1], N[i * 3 + 2]});
                        v.normal = {n.x, n.y, -n.z};
                    }
                    if (!T.empty()) v.uv = {T[i * 2], T[i * 2 + 1]};
                    out.vertices.push_back(v);
                }
                int mat = prim["material"].I(-1);
                if (mat < 0 || (size_t)mat >= fileMaterials) {
                    mat = 0;
                    if (fileMaterials) {  // faces without a material keep their own slot
                        if (out.materials.size() == fileMaterials) {
                            MeshMaterialInfo info;
                            info.name = "Default";
                            out.materials.push_back(std::move(info));
                        }
                        mat = (int)fileMaterials;
                    }
                }
                // Reversed with the z flip, unless a mirrored node transform reversed it already.
                const size_t o1 = mirrored ? 1 : 2, o2 = mirrored ? 2 : 1;
                for (size_t i = 0; i + 2 < I.size(); i += 3) {
                    if (I[i] >= nv || I[i + 1] >= nv || I[i + 2] >= nv) continue;
                    out.indices.push_back(base + I[i]);
                    out.indices.push_back(base + I[i + o1]);
                    out.indices.push_back(base + I[i + o2]);
                    out.triPart.push_back(part);
                    out.triMaterial.push_back((u16)mat);
                    missingUvs.push_back(T.empty());
                }
                if (N.empty()) {  // flat-ish normals from faces
                    for (size_t i = 0; i + 2 < I.size(); i += 3) {
                        if (I[i] >= nv || I[i + 1] >= nv || I[i + 2] >= nv) continue;
                        MeshVertex &a = out.vertices[base + I[i]], &b = out.vertices[base + I[i + o1]], &c = out.vertices[base + I[i + o2]];
                        float3 n = Cross(b.pos - a.pos, c.pos - a.pos);
                        a.normal = a.normal + n; b.normal = b.normal + n; c.normal = c.normal + n;
                    }
                    for (size_t i = base; i < out.vertices.size(); ++i) out.vertices[i].normal = Normalize(out.vertices[i].normal);
                }
            }
        }
        for (auto& c : node["children"].Elements()) visit(c.I(), world, depth + 1);
    };
    int scene = g.doc["scene"].I(0);
    if (g.doc["scenes"].Size() > (size_t)scene) {
        for (auto& n : g.doc["scenes"].At(scene)["nodes"].Elements()) visit(n.I(), M4::Identity(), 0);
    } else {
        for (size_t i = 0; i < g.doc["nodes"].Size(); ++i) visit((int)i, M4::Identity(), 0);
    }
    if (!g.error.empty()) return fail(g.error);
    if (out.indices.empty()) return fail("aucun triangle");
    if (uvSet > 0 && !found) return fail(MissingUvSet(out, uvSet));
    out.uvSet = uvSet;
    if (!without.empty()) notes.push_back("premier canal UV gardé pour " + without);
    if (out.color0.size() != out.vertices.size()) {
        out.color0.clear();
        if (out.colorComponents) out.colorComponents = -1;
    }
    out.hasUvs = RepairPartialUvs(out, missingUvs);
    if (out.materials.empty()) out.triMaterial.clear();
    NormalizeMesh(out);
    out.importNotes = std::move(notes);
    for (const auto& text : out.importNotes) Log("[glTF] %s: %s", out.name.c_str(), text.c_str());
    return true;
}

std::string MissingUvSet(const MeshData& m, int uvSet) {
    std::string sets;
    for (size_t i = 0; i < m.uvSets.size(); ++i)
        sets += (i ? ", " : "") + std::to_string(i) + (m.uvSets[i].empty() ? "" : " " + m.uvSets[i]);
    return "canal UV " + std::to_string(uvSet) + " absent" + (sets.empty() ? " (aucun canal UV)" : " (canaux du fichier : " + sets + ")");
}

// A damaged file reports an error: the callers draw the interface and have no handler of their own.
bool LoadMesh(const std::string& path, MeshData& out, std::string* error, int uvSet) try {
    std::string ext = PathUtf8(Utf8Path(path).extension());
    for (auto& c : ext) c = (char)tolower((unsigned char)c);
    if (ext == ".gltf" || ext == ".glb") return LoadGltf(path, out, error, uvSet);
    if (ext == ".fbx") return LoadFbx(path, out, error, uvSet);
    if (!LoadObj(path, out, error)) return false;
    if (out.hasUvs) out.uvSets = {"vt"};
    if (uvSet <= 0) return true;
    if (error) *error = MissingUvSet(out, uvSet);
    return false;
} catch (const std::exception& e) {
    out = MeshData{};
    if (error) *error = std::string("fichier endommagé (") + e.what() + ")";
    return false;
}

}  // namespace sx
