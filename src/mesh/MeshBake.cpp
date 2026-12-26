// CPU bakers (see MeshBake.h): smart mask maps and the high-to-low baker.
#include "mesh/MeshBake.h"
#include "core/Memory.h"
#include <array>
#include "mesh/SurfaceAnalysis.h"
#include "mesh/SurfaceStudio.h"
#include "mesh/MaterialTransfer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <future>
#include <thread>
#include <unordered_map>

namespace sx {

namespace {

float3 Min3(float3 a, float3 b) { return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)}; }
float3 Max3(float3 a, float3 b) { return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}; }
float Comp(float3 v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; }

struct Hit {
    float t = 0;
    u32 tri = 0;
    float u = 0, v = 0;  // barycentrics of vertices 1 and 2
};

// Bounding volume hierarchy over the triangles (median split).
struct Bvh {
    struct Node {
        float3 mn, mx;
        int left = -1, start = 0, count = 0;  // leaf when count > 0
    };
    std::vector<Node> nodes;
    std::vector<u32> tris;
    const std::vector<float3>* P = nullptr;
    const std::vector<u32>* I = nullptr;

    void Build(const std::vector<float3>& pos, const std::vector<u32>& idx) {
        P = &pos;
        I = &idx;
        const size_t n = idx.size() / 3;
        tris.reserve(n);
        std::vector<float3> cen(n);
        for (size_t t = 0; t < n; ++t) {
            cen[t] = (pos[idx[t * 3]] + pos[idx[t * 3 + 1]] + pos[idx[t * 3 + 2]]) * (1.0f / 3.0f);
            // (a position that is not a number would be a hit for every ray)
            if (std::isfinite(cen[t].x) && std::isfinite(cen[t].y) && std::isfinite(cen[t].z)) tris.push_back((u32)t);
        }
        nodes.reserve(n * 2 + 1);
        nodes.push_back({});
        if (!tris.empty()) Split(0, 0, (int)tris.size(), cen);
    }
    void Bounds(Node& nd, int s, int c) {
        nd.mn = {1e30f, 1e30f, 1e30f};
        nd.mx = {-1e30f, -1e30f, -1e30f};
        for (int i = s; i < s + c; ++i)
            for (int k = 0; k < 3; ++k) {
                float3 p = (*P)[(*I)[tris[i] * 3 + k]];
                nd.mn = Min3(nd.mn, p);
                nd.mx = Max3(nd.mx, p);
            }
    }
    void Split(int ni, int s, int c, std::vector<float3>& cen) {
        Bounds(nodes[ni], s, c);
        if (c <= 4) { nodes[ni].start = s; nodes[ni].count = c; return; }
        float3 cmn{1e30f, 1e30f, 1e30f}, cmx{-1e30f, -1e30f, -1e30f};
        for (int i = s; i < s + c; ++i) { cmn = Min3(cmn, cen[tris[i]]); cmx = Max3(cmx, cen[tris[i]]); }
        float3 e = cmx - cmn;
        int axis = e.x > e.y && e.x > e.z ? 0 : e.y > e.z ? 1 : 2;
        int mid = s + c / 2;
        std::nth_element(tris.begin() + s, tris.begin() + mid, tris.begin() + s + c,
                         [&](u32 a, u32 b) { return Comp(cen[a], axis) < Comp(cen[b], axis); });
        int l = (int)nodes.size();
        nodes.push_back({});
        nodes.push_back({});
        nodes[ni].left = l;
        Split(l, s, mid - s, cen);
        Split(l + 1, mid, s + c - mid, cen);
    }
    static bool Box(const Node& nd, float3 o, float3 inv, float tmax) {
        float t0 = 0, t1 = tmax;
        for (int k = 0; k < 3; ++k) {
            float a = (Comp(nd.mn, k) - Comp(o, k)) * Comp(inv, k), b = (Comp(nd.mx, k) - Comp(o, k)) * Comp(inv, k);
            if (a > b) std::swap(a, b);
            t0 = std::max(t0, a);
            t1 = std::min(t1, b);
            if (t0 > t1) return false;
        }
        return true;
    }
    bool Tri(u32 t, float3 o, float3 d, float tmax, Hit& h) const {
        float3 a = (*P)[(*I)[t * 3]], b = (*P)[(*I)[t * 3 + 1]], c = (*P)[(*I)[t * 3 + 2]];
        float3 e1 = b - a, e2 = c - a, pv = Cross(d, e2);
        float det = Dot(e1, pv);
        if (std::fabs(det) < 1e-12f) return false;
        float inv = 1.0f / det;
        float3 tv = o - a;
        float u = Dot(tv, pv) * inv;
        if (u < 0 || u > 1) return false;
        float3 qv = Cross(tv, e1);
        float v = Dot(d, qv) * inv;
        if (v < 0 || u + v > 1) return false;
        float th = Dot(e2, qv) * inv;
        if (th <= 1e-5f || th >= tmax) return false;
        h = {th, t, u, v};
        return true;
    }
    // Nearest hit (h.t = tmax when nothing).
    bool Trace(float3 o, float3 d, float tmax, Hit* out = nullptr, const std::vector<int>* groups = nullptr, int required = -1, bool exclude = false) const {
        if (nodes.empty() || tris.empty()) return false;
        float3 inv{1.0f / (std::fabs(d.x) > 1e-12f ? d.x : 1e-12f), 1.0f / (std::fabs(d.y) > 1e-12f ? d.y : 1e-12f), 1.0f / (std::fabs(d.z) > 1e-12f ? d.z : 1e-12f)};
        int stack[64];
        int sp = 0;
        stack[sp++] = 0;
        Hit best;
        best.t = tmax;
        bool any = false;
        while (sp) {
            const Node& nd = nodes[stack[--sp]];
            if (!Box(nd, o, inv, best.t)) continue;
            if (nd.count) {
                for (int i = nd.start; i < nd.start + nd.count; ++i) {
                    if (groups && (((*groups)[tris[i]] == required) == exclude)) continue;
                    Hit h;
                    if (Tri(tris[i], o, d, best.t, h)) { best = h; any = true; }
                }
            } else if (sp < 62) {
                stack[sp++] = nd.left;
                stack[sp++] = nd.left + 1;
            }
        }
        if (out) *out = best;
        return any;
    }
    float Distance(float3 o, float3 d, float tmax, const std::vector<int>* groups = nullptr, int group = -1) const {
        Hit h;
        return Trace(o, d, tmax, &h, groups, group) ? h.t : tmax;
    }
};

u64 Key3(float3 v) {
    auto q = [](float f) { return (u64)(u32)(i32)std::lround(f * 100000.0f) & 0x1FFFFF; };
    return q(v.x) | (q(v.y) << 21) | (q(v.z) << 42);
}

float SegmentDistance(float3 p, float3 a, float3 b) {
    float3 ab = b - a, ap = p - a;
    float t = std::clamp(Dot(ap, ab) / std::max(Dot(ab, ab), 1e-12f), 0.0f, 1.0f);
    return Length(ap - ab * t);
}

float Hash(u32 x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return (x & 0xFFFFFF) / 16777216.0f;
}

// A mesh ready for the bakers: welded positions, BVH, outward face normals, sharp edges, smooth curvature.
struct Analyzed {
    const MeshData* m = nullptr;
    std::vector<float3> P;
    std::vector<u32> W;
    std::vector<float3> faceN;
    std::vector<float> vcurv;
    Bvh bvh;
    struct Seg { float3 a, b; u32 first=~0u,second=~0u; };
    std::vector<Seg> convex, concave;
    struct Grid {
        std::unordered_map<u64, std::vector<u32>> cells;
        static u64 Key(int x, int y, int z) { return ((u64)(u32)(x + 100000) << 42) ^ ((u64)(u32)(y + 100000) << 21) ^ (u64)(u32)(z + 100000); }
    } gConvex, gConcave;
    float R = 0.1f;

    void Build(const MeshData& mesh, float sharpAngle, float edgeWidth, bool surfaceOnly = false, bool trace = true) {
        m = &mesh;
        const auto& V = mesh.vertices;
        const auto& I = mesh.indices;
        const size_t nt = I.size() / 3;
        std::unordered_map<u64, u32> weld;
        W.resize(I.size());
        for (size_t i = 0; i < I.size(); ++i) {
            auto [it, added] = weld.emplace(Key3(V[I[i]].pos), (u32)P.size());
            if (added) P.push_back(V[I[i]].pos);
            W[i] = it->second;
        }
        faceN.resize(nt);
        for (size_t t = 0; t < nt; ++t) {
            faceN[t] = Normalize(Cross(P[W[t * 3 + 1]] - P[W[t * 3]], P[W[t * 3 + 2]] - P[W[t * 3]]));
            // Outward like the model's normals, whatever the winding of the file.
            float3 vnSum = V[I[t * 3]].normal + V[I[t * 3 + 1]].normal + V[I[t * 3 + 2]].normal;
            if (Dot(faceN[t], vnSum) < 0) faceN[t] = faceN[t] * -1.0f;
        }
        if (trace) bvh.Build(P, W);
        if (surfaceOnly) return; // UV analysis and reprojection need no curvature grids.
        std::unordered_map<u64, std::vector<u32>> edgeTris;
        for (size_t t = 0; t < nt; ++t) {
            // A flat triangle (a corner in the middle of a side) has no direction of its own: not a side of an edge.
            const float3 e1 = P[W[t * 3 + 1]] - P[W[t * 3]], e2 = P[W[t * 3 + 2]] - P[W[t * 3]];
            const float longest = std::max({Dot(e1, e1), Dot(e2, e2), Dot(e2 - e1, e2 - e1)});
            if (!(Length(Cross(e1, e2)) > 1e-6f * longest)) continue;
            for (int k = 0; k < 3; ++k) {
                u32 a = W[t * 3 + k], b = W[t * 3 + (k + 1) % 3];
                if (a > b) std::swap(a, b);
                edgeTris[((u64)a << 32) | b].push_back((u32)t);
            }
        }
        const float sharpCos = std::cos(sharpAngle * 0.0174533f);
        std::vector<u8> sharpVertex(P.size(), 0);
        std::vector<float3> vn(P.size());
        std::vector<std::vector<u32>> nbr(P.size());
        for (size_t t = 0; t < nt; ++t) {
            float area = Length(Cross(P[W[t * 3 + 1]] - P[W[t * 3]], P[W[t * 3 + 2]] - P[W[t * 3]]));
            for (int k = 0; k < 3; ++k) vn[W[t * 3 + k]] = vn[W[t * 3 + k]] + faceN[t] * area;
        }
        for (auto& [key, list] : edgeTris) {
            u32 a = (u32)(key >> 32), b = (u32)(key & 0xFFFFFFFF);
            nbr[a].push_back(b);
            nbr[b].push_back(a);
            if (list.size() < 2) continue;  // open border
            const u32 t0 = list[0], t1 = list[1];
            if (Dot(faceN[t0], faceN[t1]) > sharpCos) continue;
            // Convex when the other face's center is behind the first face's plane.
            float3 c1 = (P[W[t1 * 3]] + P[W[t1 * 3 + 1]] + P[W[t1 * 3 + 2]]) * (1.0f / 3.0f);
            float side = Dot(c1 - P[a], faceN[t0]);
            (side < 0 ? convex : concave).push_back({P[a], P[b]});
            sharpVertex[a] = sharpVertex[b] = 1;
        }
        vcurv.assign(P.size(), 0.0f);
        for (size_t i = 0; i < P.size(); ++i) {
            if (sharpVertex[i] || nbr[i].empty()) continue;
            float3 n = Normalize(vn[i]);
            float s = 0;
            for (u32 j : nbr[i]) s += Dot(n, Normalize(P[j] - P[i]));
            vcurv[i] = -s / nbr[i].size();  // > 0 convex
        }
        R = std::max(edgeWidth, 1e-3f);
        BuildGrid(convex, gConvex);
        BuildGrid(concave, gConcave);
    }
    void BuildGrid(const std::vector<Seg>& segs, Grid& g) {
        for (u32 i = 0; i < segs.size(); ++i) {
            // Long edges are walked in pieces: one box around a diagonal would hold far more cells than it touches.
            const int pieces = std::max(1, (int)std::ceil(Length(segs[i].b - segs[i].a) / (8 * R)));
            for (int piece = 0; piece < pieces; ++piece) {
            const float3 pa = segs[i].a + (segs[i].b - segs[i].a) * ((float)piece / pieces);
            const float3 pb = segs[i].a + (segs[i].b - segs[i].a) * ((float)(piece + 1) / pieces);
            float3 mn = Min3(pa, pb) - float3{R, R, R}, mx = Max3(pa, pb) + float3{R, R, R};
            int x0 = (int)std::floor(mn.x / R), x1 = (int)std::floor(mx.x / R), y0 = (int)std::floor(mn.y / R), y1 = (int)std::floor(mx.y / R);
            int z0 = (int)std::floor(mn.z / R), z1 = (int)std::floor(mx.z / R);
            for (int x = x0; x <= x1; ++x)
                for (int y = y0; y <= y1; ++y)
                    for (int z = z0; z <= z1; ++z) {
                        auto& cell = g.cells[Grid::Key(x, y, z)];
                        if (cell.empty() || cell.back() != i) cell.push_back(i);
                    }
            }
        }
    }
    float Proximity(const Grid& g, const std::vector<Seg>& segs, float3 p, u32 patch=~0u) const {
        auto it = g.cells.find(Grid::Key((int)std::floor(p.x / R), (int)std::floor(p.y / R), (int)std::floor(p.z / R)));
        if (it == g.cells.end()) return 0.0f;
        float d = R;
        for (u32 i : it->second) if (patch==~0u || segs[i].first==patch || segs[i].second==patch)
            d = std::min(d, SegmentDistance(p, segs[i].a, segs[i].b));
        return 1.0f - d / R;
    }
    // Smooth curvature at a point of triangle t (barycentrics w).
    float Curv(u32 t, float w0, float w1, float w2) const { return vcurv[W[t * 3]] * w0 + vcurv[W[t * 3 + 1]] * w1 + vcurv[W[t * 3 + 2]] * w2; }
    float Convex(float3 p, float curv) const { return std::max(Proximity(gConvex, convex, p), std::clamp(curv * 3.0f, 0.0f, 1.0f)); }
    float Concave(float3 p, float curv) const { return std::max(Proximity(gConcave, concave, p), std::clamp(-curv * 3.0f, 0.0f, 1.0f)); }
    // Interpolated vertex normal, kept on the outer side of the face.
    float3 Normal(u32 t, float w0, float w1, float w2) const {
        const auto& V = m->vertices;
        const auto& I = m->indices;
        float3 n = Normalize(V[I[t * 3]].normal * w0 + V[I[t * 3 + 1]].normal * w1 + V[I[t * 3 + 2]].normal * w2);
        return Dot(n, faceN[t]) < 0.2f ? faceN[t] : n;
    }
};

struct Dirs {
    std::vector<float3> d;
    explicit Dirs(int n) {
        // Hemisphere directions (cosine-weighted, Fibonacci), turned per texel.
        n = std::max(4, n);
        for (int i = 0; i < n; ++i) {
            float u = (i + 0.5f) / n, phi = i * 2.3999632f;
            float r = std::sqrt(u), z = std::sqrt(1 - u);
            d.push_back({r * std::cos(phi), r * std::sin(phi), z});
        }
    }
};

// Occlusion (1 = open) and thickness (1 = thick) at p (normal n) against the analyzed mesh.
void OcclusionThickness(const Analyzed& A, const Dirs& dirs, float3 p, float3 n, u32 seed, float aoDist, float& ao, float& thick,
                        const std::vector<int>* groups = nullptr, int group = -1) {
    float3 t = Normalize(Cross(std::fabs(n.y) < 0.9f ? float3{0, 1, 0} : float3{1, 0, 0}, n));
    float3 b = Cross(n, t);
    const float rot = Hash(seed) * 6.2831853f, cr = std::cos(rot), sr = std::sin(rot);
    float occl = 0, th = 0;
    int nth = 0;
    const float3 o0 = p + n * 0.002f, o1 = p - n * 0.002f;
    const int nr = (int)dirs.d.size();
    for (int k = 0; k < nr; ++k) {
        float3 d = dirs.d[k];
        float dx = d.x * cr - d.y * sr, dy = d.x * sr + d.y * cr;
        float3 w = t * dx + b * dy + n * d.z;
        float hit = A.bvh.Distance(o0, w, aoDist, groups, group);
        if (hit < aoDist) occl += 1.0f - hit / aoDist;
        if (k % 3 == 0) {
            float3 wi = t * dx * 0.5f + b * dy * 0.5f - n * d.z;
            th += std::min(A.bvh.Distance(o1, Normalize(wi), 1.0f, groups, group), 1.0f);
            ++nth;
        }
    }
    ao = 1.0f - occl / nr;
    thick = std::clamp(th / std::max(nth, 1) * 2.0f, 0.0f, 1.0f);
}

// Texels covered by the low poly's UVs.
struct Texel {
    u32 idx;
    u32 tri;
    float w0, w1, w2;
    float3 p, n;
};

// Texels are heavy: large maps are worked by bands of rows, with the same result.
constexpr int kBandRows = 512, kMaxSide = 16384;
bool BakeSize(int w, int h) { return w >= 1 && h >= 1 && w <= kMaxSide && h <= kMaxSide; }

template<class Fn>
void VisitUv(const Analyzed& A,int W,int H,std::vector<u8>& filled,std::vector<u8>* overlaps,Fn emit,bool normals=true,int firstRow=0,int lastRow=INT_MAX) {
    const auto& V = A.m->vertices;
    const auto& I = A.m->indices;
    if (filled.size() != (size_t)W * H) filled.assign((size_t)W * H, 0);  // kept from one band of rows to the next
    // With normals (the bakes): every triangle takes the texels it covers, then the margin around it only fills what is
    // left empty. In one pass, the first of two neighbours took a band of the other one.
    const int passes = normals && !overlaps ? 2 : 1;
    for (int pass = 0; pass < passes; ++pass)
    for (size_t t = 0; t < I.size() / 3; ++t) {
        float2 uv[3];
        for (int k = 0; k < 3; ++k) uv[k] = {V[I[t * 3 + k]].uv.x * W, V[I[t * 3 + k]].uv.y * H};
        const float area = (uv[1].x - uv[0].x) * (uv[2].y - uv[0].y) - (uv[1].y - uv[0].y) * (uv[2].x - uv[0].x);
        if (!(std::fabs(area) >= 1e-9f)) continue;
        int x0 = std::max(0, (int)std::floor(std::min({uv[0].x, uv[1].x, uv[2].x}))), x1 = std::min(W - 1, (int)std::ceil(std::max({uv[0].x, uv[1].x, uv[2].x})));
        int y0 = std::max(firstRow, (int)std::floor(std::min({uv[0].y, uv[1].y, uv[2].y}))), y1 = std::min(std::min(H - 1, lastRow), (int)std::ceil(std::max({uv[0].y, uv[1].y, uv[2].y})));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                if (pass && filled[(size_t)y * W + x]) continue;
                const float px = x + 0.5f, py = y + 0.5f;
                float w0 = ((uv[1].x - px) * (uv[2].y - py) - (uv[1].y - py) * (uv[2].x - px)) / area;
                float w1 = ((uv[2].x - px) * (uv[0].y - py) - (uv[2].y - py) * (uv[0].x - px)) / area;
                float w2 = 1 - w0 - w1;
                // Bake with a margin, but diagnose only centers strictly inside BOTH
                // triangles. The third edge by subtraction loses precision on small
                // bevels and made the reported overlaps depend on triangle order.
                bool interior = false;
                if (overlaps) {
                    auto edge = [&](int a, int b) {
                        return float(((double(uv[a].x) - px) * (double(uv[b].y) - py) -
                                      (double(uv[a].y) - py) * (double(uv[b].x) - px)) / area);
                    };
                    w0 = edge(1,2); w1 = edge(2,0); w2 = edge(0,1);
                    float minimum = std::min({w0,w1,w2});
                    if (minimum < 0) continue;
                    interior = minimum > 0;
                } else {
                    float margin=pass?-.02f:-.00001f;
                    if (std::min({w0,w1,w2})<margin) continue;
                }
                const size_t idx = (size_t)y * W + x;
                if (filled[idx]) {
                    if (interior) {
                        if (filled[idx] == 2) (*overlaps)[idx] = 1;
                        filled[idx] = 2;
                    }
                    continue;
                }
                w0 = std::max(w0, 0.0f), w1 = std::max(w1, 0.0f), w2 = std::max(w2, 0.0f);
                const float sum = w0 + w1 + w2;
                w0 /= sum, w1 /= sum, w2 /= sum;
                Texel tx;
                tx.idx = (u32)idx;
                tx.tri = (u32)t;
                tx.w0 = w0, tx.w1 = w1, tx.w2 = w2;
                tx.p = V[I[t * 3]].pos * w0 + V[I[t * 3 + 1]].pos * w1 + V[I[t * 3 + 2]].pos * w2;
                if (normals) tx.n = A.Normal((u32)t, w0, w1, w2);
                emit(tx);
                filled[idx] = interior ? 2 : 1;
            }
    }
}

std::vector<Texel> RasterUv(const Analyzed& A, int W, int H, std::vector<u8>& filled, std::vector<u8>* overlaps = nullptr, int firstRow = 0, int lastRow = INT_MAX) {
    std::vector<Texel> texels;
    VisitUv(A,W,H,filled,overlaps,[&](const Texel& tx){texels.push_back(tx);},true,firstRow,lastRow);
    return texels;
}

// Per-vertex tangent frames from the UVs (accumulated per triangle, like MikkTSpace without the splits).
void Tangents(const MeshData& m, std::vector<float3>& T, std::vector<float3>& B) {
    const auto& V = m.vertices;
    const auto& I = m.indices;
    T.assign(V.size(), {});
    B.assign(V.size(), {});
    for (size_t t = 0; t + 2 < I.size(); t += 3) {
        const MeshVertex &a = V[I[t]], &b = V[I[t + 1]], &c = V[I[t + 2]];
        float3 e1 = b.pos - a.pos, e2 = c.pos - a.pos;
        float du1 = b.uv.x - a.uv.x, dv1 = b.uv.y - a.uv.y, du2 = c.uv.x - a.uv.x, dv2 = c.uv.y - a.uv.y;
        float det = du1 * dv2 - du2 * dv1;
        if (std::fabs(det) < 1e-12f) continue;
        float r = 1.0f / det;
        float3 tt = (e1 * dv2 - e2 * dv1) * r, bb = (e2 * du1 - e1 * du2) * r;
        for (int k = 0; k < 3; ++k) {
            T[I[t + k]] = T[I[t + k]] + tt;
            B[I[t + k]] = B[I[t + k]] + bb;
        }
    }
}

void Dilate(std::vector<float>& img, int channels, int S, std::vector<u8> filled, int passes) {
    // Only the rim of the islands grows: each pass looks at the empty texels next to the last filled ones.
    std::vector<u32> rim, next;
    std::vector<u8> queued(filled.size(), 0);
    auto queueAround = [&](u32 at, std::vector<u32>& list) {
        const int x = int(at % S), y = int(at / S);
        for (int yy = std::max(0, y - 1); yy <= std::min(S - 1, y + 1); ++yy)
            for (int xx = std::max(0, x - 1); xx <= std::min(S - 1, x + 1); ++xx) {
                const size_t n = (size_t)yy * S + xx;
                if (!filled[n] && !queued[n]) { queued[n] = 1; list.push_back((u32)n); }
            }
    };
    if (passes > 0)
        for (size_t i = 0; i < filled.size(); ++i) if (filled[i]) queueAround((u32)i, rim);
    for (int pass = 0; pass < passes && !rim.empty(); ++pass) {
        for (const u32 idx : rim) {
                const int x = int(idx % S), y = int(idx / S);
                float acc[4] = {};
                int c = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        int xx = x + dx, yy = y + dy;
                        if (xx < 0 || yy < 0 || xx >= S || yy >= S || !filled[(size_t)yy * S + xx]) continue;
                        for (int k = 0; k < channels; ++k) acc[k] += img[((size_t)yy * S + xx) * channels + k];
                        ++c;
                    }
                for (int k = 0; k < channels; ++k) img[(size_t)idx * channels + k] = acc[k] / c;
        }
        for (const u32 idx : rim) filled[idx] = 1;
        next.clear();
        for (const u32 idx : rim) queueAround(idx, next);
        rim.swap(next);
    }
}

void Denoise3x3(std::vector<float>& img, int channels, int k, int S, const std::vector<u8>& filled, const std::vector<Texel>& texels) {
    std::vector<float> src(img);
    for (const Texel& tx : texels) {
        const int x = (int)(tx.idx % S), y = (int)(tx.idx / S);
        float acc = 0;
        int c = 0;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                int xx = x + dx, yy = y + dy;
                if (xx < 0 || yy < 0 || xx >= S || yy >= S || !filled[(size_t)yy * S + xx]) continue;
                acc += src[((size_t)yy * S + xx) * channels + k];
                ++c;
            }
        if (c) img[(size_t)tx.idx * channels + k] = acc / c;
    }
}

template <class F>
void ParallelFor(size_t n, std::atomic<float>* progress, std::atomic<bool>* cancel, float from, float to, F&& f) {
    std::atomic<size_t> next{0}, done{0};
    auto work = [&] {
        const size_t chunk = 256;
        for (;;) {
            if (cancel && cancel->load()) return;
            size_t s0 = next.fetch_add(chunk);
            if (s0 >= n) return;
            size_t s1 = std::min(n, s0 + chunk);
            for (size_t i = s0; i < s1; ++i) f(i);
            size_t d = done.fetch_add(s1 - s0) + (s1 - s0);
            if (progress) progress->store(from + (to - from) * (float)d / n);
        }
    };
    const unsigned nth = std::max(1u, std::min(32u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (unsigned i = 0; i < nth; ++i) pool.emplace_back(work);
    for (auto& th : pool) th.join();
}

// Every covered texel once, on all the cores. Same result as VisitUv: a texel only depends on its own triangle.
template<class Fn>
void VisitUvParallel(const Analyzed& A, int W, int H, Fn emit) {
    std::vector<u8> filled;
    std::vector<Texel> texels;
    for (int row = 0; row < H; row += kBandRows) {
        texels.clear();
        VisitUv(A, W, H, filled, nullptr, [&](const Texel& tx) { texels.push_back(tx); }, false, row, row + kBandRows - 1);
        ParallelFor(texels.size(), nullptr, nullptr, 0, 1, [&](size_t i) { emit(texels[i]); });
    }
}

}  // namespace

struct MeshRaycaster::Impl {
    std::vector<float3> positions, normals;
    std::vector<u32> indices;
    Bvh bvh;
};

void MeshRaycaster::Build(const MeshData& m) {
    auto data = std::make_shared<Impl>();
    data->indices = m.indices;
    data->positions.reserve(m.vertices.size());
    data->normals.reserve(m.vertices.size());
    for (const auto& v : m.vertices) {
        data->positions.push_back(v.pos);
        data->normals.push_back(v.normal);
    }
    data->bvh.Build(data->positions, data->indices);
    impl = std::move(data);
}

bool MeshRaycaster::Ray(float3 o, float3 d, float tmax, float3* pos, float3* normal, float* tOut,
                        u32* triangle, float3* weights) const {
    Hit h;
    if (!impl || !impl->bvh.Trace(o, d, tmax, &h)) return false;
    const float3 bary{1 - h.u - h.v, h.u, h.v};
    if (triangle) *triangle = h.tri;
    if (weights) *weights = bary;
    if (pos) *pos = o + d * h.t;
    if (normal) {
        const auto* i = &impl->indices[h.tri * 3];
        const auto& n = impl->normals;
        float3 v = n[i[0]] * bary.x + n[i[1]] * bary.y + n[i[2]] * bary.z;
        const auto& p = impl->positions;
        float3 face = Normalize(Cross(p[i[1]] - p[i[0]], p[i[2]] - p[i[0]]));
        if (Dot(face, n[i[0]] + n[i[1]] + n[i[2]]) < 0) face = face * -1;
        v = Normalize(v);
        *normal = Dot(v, face) < 0.2f ? face : v;
    }
    if (tOut) *tOut = h.t;
    return true;
}

void TransformToMeshSpace(MeshData& m, const MeshData& ref) {
    // m: p_m = (orig - cm) * sm  ->  ref: p_r = (orig - cr) * sr
    const float k = ref.srcScale / std::max(m.srcScale, 1e-12f);
    for (auto& v : m.vertices) {
        float3 orig = v.pos * (1.0f / std::max(m.srcScale, 1e-12f)) + m.srcCenter;
        v.pos = (orig - ref.srcCenter) * ref.srcScale;
    }
    (void)k;
    m.srcCenter = ref.srcCenter;
    m.srcScale = ref.srcScale;
    m.boundsMin = {1e30f, 1e30f, 1e30f};
    m.boundsMax = {-1e30f, -1e30f, -1e30f};
    for (auto& v : m.vertices) {
        m.boundsMin = Min3(m.boundsMin, v.pos);
        m.boundsMax = Max3(m.boundsMax, v.pos);
    }
}

static std::string MatchMeshes(const MeshData& low, const MeshData* high, const MeshData* cage, bool match,
                               std::vector<int>& lowParts, std::vector<int>& highParts) {
    if (low.indices.empty()) { return "maillage vide"; }
    if (high && high->indices.empty()) high = nullptr;
    if (cage && (cage->indices.size() != low.indices.size() || cage->indices.empty() ||
                 std::any_of(cage->indices.begin(), cage->indices.end(), [&](u32 i) { return i >= cage->vertices.size(); }))) {
        return "La cage doit avoir les mêmes triangles dans le même ordre que le modèle basse définition";
    }
    if (cage) {
        // UV seams and hard normals may split a vertex differently in each file.
        // All corners sharing a low vertex must still identify one cage position.
        std::vector<u32> first(low.vertices.size(), ~0u);
        for (size_t i = 0; i < low.indices.size(); ++i) {
            u32& previous = first[low.indices[i]];
            const u32 vertex = cage->indices[i];
            if (previous != ~0u && Length(cage->vertices[previous].pos-cage->vertices[vertex].pos)>1e-5f) {
                return "L’ordre ou la topologie des triangles de la cage diffère du modèle";
            }
            previous = vertex;
        }
    }
    if (high && match) {
        std::unordered_map<std::string, int> ids;
        auto assign = [&](const MeshData& m, std::vector<int>& parts) {
            std::vector<int> names;
            auto key = [&](std::string name) {
                for (char& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
                for (const char* suffix : {"_high", "_low"})
                    if (name.ends_with(suffix)) { name.resize(name.size() - strlen(suffix)); break; }
                return ids.emplace(name, (int)ids.size()).first->second;
            };
            const int fallback = key(m.name);
            for (const auto& name : m.partNames) names.push_back(key(name));
            parts.assign(m.indices.size() / 3, fallback);
            for (size_t t = 0; t < std::min(parts.size(), m.triPart.size()); ++t)
                if (m.triPart[t] < names.size()) parts[t] = names[m.triPart[t]];
        };
        assign(low, lowParts);
        assign(*high, highParts);
    }
    return {};
}

BakeResult BakeMeshes(const MeshData& low, const MeshData* high, const BakeOptions& o, std::atomic<float>* progress, std::atomic<bool>* cancel, const MeshData* cage) {
    BakeResult out;
    const int S = std::clamp(o.size, 64, 8192);
    if (high && high->indices.empty()) high = nullptr;
    std::vector<int> lowParts, highParts;
    out.error = MatchMeshes(low, high, cage, o.matchByName, lowParts, highParts);
    if (!out.error.empty()) return out;
    // Edges and curvature: minutes on a sculpted model, only for the maps that show them.
    const bool curved = o.maps || o.curvature;
    Analyzed L;
    L.Build(low, o.sharpAngle, o.edgeWidth, !curved);
    Analyzed H;
    if (high) H.Build(*high, o.sharpAngle, o.edgeWidth, !curved);
    const Analyzed& D = high ? H : L;  // the detail
    std::vector<u8> filled;
    std::vector<Texel> texels = RasterUv(L, S, S, filled);
    if (texels.empty()) { out.error = "pas de coordonnées UV"; return out; }
    out.texels = texels.size();
    if (progress) progress->store(0.02f);
    std::vector<float3> TV, BV;
    if (o.normal) Tangents(low, TV, BV);
    const size_t N = (size_t)S * S;
    if (o.maps) out.maps.assign(N * 4, 0.0f);
    if (o.normal) out.normal.assign(N * 3, 0.5f);
    if (o.ao) out.ao.assign(N, 1.0f);
    if (o.curvature) out.curvature.assign(N, 0.5f);
    if (o.thickness) out.thickness.assign(N, 1.0f);
    if (o.height) out.height.assign(N, 0.5f);
    if (o.position) out.position.assign(N * 3, 0.0f);
    if (o.worldNormal) out.worldNormal.assign(N * 3, 0.5f);
    // Color ID: a group per triangle of the detail model (parts, materials or UV islands), a color per group.
    std::vector<u32> lowGroup, highGroup;
    auto groups = [&](const Analyzed& A, std::vector<u32>& g) {
        const MeshData& m = *A.m;
        const size_t n = m.indices.size() / 3;
        g.assign(n, 0);
        if (o.id == 1) {
            for (size_t t = 0; t < n; ++t) g[t] = t < m.triMaterial.size() ? m.triMaterial[t] : 0;
            return;
        }
        std::vector<u32> parent(n);
        for (size_t t = 0; t < n; ++t) parent[t] = (u32)t;
        auto find = [&](u32 x) { while (parent[x] != x) x = parent[x] = parent[parent[x]]; return x; };
        std::unordered_map<u64, u32> first;
        for (size_t t = 0; t < n; ++t)
            for (int k = 0; k < 3; ++k) {
                // Parts: shared welded positions; islands: shared position and UV.
                const u32 vi = m.indices[t * 3 + k];
                u64 key = (u64)A.W[t * 3 + k];
                if (o.id == 2) {
                    const float2 uv = m.vertices[vi].uv;
                    key = key * 1000003ull ^ ((u64)(u32)std::lround(uv.x * 65536.0f) << 20) ^ (u64)(u32)std::lround(uv.y * 65536.0f);
                }
                auto [it, added] = first.emplace(key, (u32)t);
                if (!added) {
                    u32 a = find(it->second), b = find((u32)t);
                    if (a != b) parent[b] = a;
                }
            }
        for (size_t t = 0; t < n; ++t) g[t] = find((u32)t);
    };
    if (o.id >= 0) {
        out.id.assign(N * 3, 0.0f);
        groups(L, lowGroup);
        if (high) groups(H, highGroup);
    }
    const float3 bmin = low.boundsMin, bext = Max3(low.boundsMax - low.boundsMin, float3{1e-6f, 1e-6f, 1e-6f});
    const Dirs dirs(o.aoRays);
    std::atomic<size_t> misses{0};
    const float span = std::max(o.front + o.back, 1e-5f);
    const auto& LV = low.vertices;
    const auto& LI = low.indices;
    ParallelFor(texels.size(), progress, cancel, 0.02f, 0.95f, [&](size_t i) {
        const Texel& tx = texels[i];
        float3 p = tx.p, n = tx.n;
        float offset = 0;
        u32 dtri = tx.tri;
        float dw0 = tx.w0, dw1 = tx.w1, dw2 = tx.w2;
        if (high) {
            // Ray from the cage (above the low surface) down to `back` below it: the first high poly surface.
            float3 origin = tx.p + tx.n * o.front;
            float3 direction = tx.n * -1.0f;
            float reach = span;
            if (cage) {
                const u32* ci = &cage->indices[tx.tri * 3];
                const auto& cv = cage->vertices;
                origin = cv[ci[0]].pos * tx.w0 + cv[ci[1]].pos * tx.w1 + cv[ci[2]].pos * tx.w2;
                const float dist = Length(tx.p - origin);
                if (dist > 1e-6f) direction = (tx.p - origin) * (1.0f / dist);
                reach = dist + o.back;
            }
            Hit h;
            if (H.bvh.Trace(origin, direction, reach, &h, highParts.empty() ? nullptr : &highParts,
                            lowParts.empty() ? -1 : lowParts[tx.tri])) {
                p = origin + direction * h.t;
                dtri = h.tri;
                dw0 = 1 - h.u - h.v, dw1 = h.u, dw2 = h.v;
                n = H.Normal(dtri, dw0, dw1, dw2);
                offset = Dot(p - tx.p, tx.n);
            } else {
                misses.fetch_add(1);
                dtri = ~0u;
            }
        }
        const bool onDetail = !high || dtri != ~0u;
        const Analyzed& A = onDetail ? D : L;
        if (!onDetail) { dtri = tx.tri; dw0 = tx.w0, dw1 = tx.w1, dw2 = tx.w2; }
        float ao = 1, th = 1;
        const auto& detailParts = onDetail ? highParts : lowParts;
        if (o.maps || o.ao || o.thickness) OcclusionThickness(A, dirs, p, n, tx.idx, o.aoDistance, ao, th,
                           detailParts.empty() ? nullptr : &detailParts, detailParts.empty() ? -1 : detailParts[dtri]);
        const float curv = curved ? A.Curv(dtri, dw0, dw1, dw2) : 0;
        const float cv = curved ? A.Convex(p, curv) : 0, cc = curved ? A.Concave(p, curv) : 0;
        if (o.maps) {
            float* m4 = &out.maps[(size_t)tx.idx * 4];
            m4[0] = ao, m4[1] = cv, m4[2] = cc, m4[3] = th;
        }
        if (o.ao) out.ao[tx.idx] = ao;
        if (o.curvature) out.curvature[tx.idx] = std::clamp(0.5f + 0.5f * (cv - cc), 0.0f, 1.0f);
        if (o.thickness) out.thickness[tx.idx] = th;
        if (o.height) out.height[tx.idx] = std::clamp(0.5f + offset / (2.0f * std::max({1e-6f, o.front, o.back})), 0.0f, 1.0f);
        if (o.position) {
            float3 q = p - bmin;
            out.position[(size_t)tx.idx * 3] = q.x / bext.x;
            out.position[(size_t)tx.idx * 3 + 1] = q.y / bext.y;
            out.position[(size_t)tx.idx * 3 + 2] = q.z / bext.z;
        }
        if (o.worldNormal)
            for (int k = 0; k < 3; ++k) out.worldNormal[(size_t)tx.idx * 3 + k] = Comp(n, k) * 0.5f + 0.5f;
        if (o.id >= 0) {
            // Group of the triangle hit (detail) -> a saturated color from its hash.
            const std::vector<u32>& g = onDetail && high ? highGroup : lowGroup;
            const u32 grp = dtri < g.size() ? g[dtri] : 0;
            const float hue = Hash(grp * 2654435761u + 17u);
            for (int k = 0; k < 3; ++k) {
                const float c = std::fabs(std::fmod(hue * 6.0f + (k == 0 ? 0.0f : k == 1 ? 4.0f : 2.0f), 6.0f) - 3.0f) - 1.0f;
                out.id[(size_t)tx.idx * 3 + k] = std::clamp(c, 0.0f, 1.0f) * 0.85f + 0.1f * Hash(grp + 99u * (k + 1));
            }
        }
        if (o.normal) {
            // Tangent frame of the low poly at the texel (X = +U, Y = +V = image down: DirectX / Unreal convention).
            const u32 a = LI[tx.tri * 3], b = LI[tx.tri * 3 + 1], c = LI[tx.tri * 3 + 2];
            float3 T = TV[a] * tx.w0 + TV[b] * tx.w1 + TV[c] * tx.w2, B = BV[a] * tx.w0 + BV[b] * tx.w1 + BV[c] * tx.w2;
            const float3 ln = tx.n;
            T = Normalize(T - ln * Dot(ln, T));
            B = B - ln * Dot(ln, B);
            B = Normalize(B - T * Dot(T, B));
            float3 ts{Dot(n, T), Dot(n, B), Dot(n, ln)};
            ts = Normalize(ts);
            float* px = &out.normal[(size_t)tx.idx * 3];
            px[0] = ts.x * 0.5f + 0.5f, px[1] = ts.y * 0.5f + 0.5f, px[2] = ts.z * 0.5f + 0.5f;
        }
        (void)LV;
    });
    if (cancel && cancel->load()) { out.error = "annulé"; return out; }
    out.misses = misses.load();
    // Ray noise of the occlusion, then padding past the islands.
    if (o.maps) Denoise3x3(out.maps, 4, 0, S, filled, texels);
    if (o.ao) Denoise3x3(out.ao, 1, 0, S, filled, texels);
    const int pad = std::max(o.padding, 2);
    {
        std::vector<std::future<void>> maps;  // independent images
        auto dilate = [&](bool wanted, std::vector<float>& img, int channels) {
            if (wanted) maps.push_back(std::async(std::launch::async, [&img, channels, S, &filled, pad] { Dilate(img, channels, S, filled, pad); }));
        };
        dilate(o.maps, out.maps, 4);
        dilate(o.normal, out.normal, 3);
        dilate(o.ao, out.ao, 1);
        dilate(o.curvature, out.curvature, 1);
        dilate(o.thickness, out.thickness, 1);
        dilate(o.height, out.height, 1);
        dilate(o.position, out.position, 3);
        dilate(o.worldNormal, out.worldNormal, 3);
        dilate(o.id >= 0, out.id, 3);
        for (auto& m : maps) m.get();
    }
    // Far from the layout: neutral values (open, thick) in the smart mask maps.
    if (o.maps) {
        for (size_t i = 0; i < N; ++i)
            if (out.maps[i * 4] == 0 && out.maps[i * 4 + 3] == 0 && !filled[i]) out.maps[i * 4] = 1.0f, out.maps[i * 4 + 3] = 1.0f;
    }
    out.size = S;
    out.ok = true;
    if (progress) progress->store(1.0f);
    return out;
}

MeshMaps BakeMeshMaps(const MeshData& mesh, const MeshMapsOptions& o, std::atomic<float>* progress, std::atomic<bool>* cancel) {
    BakeOptions b;
    b.size = o.size;
    b.aoRays = o.aoRays;
    b.aoDistance = o.aoDistance;
    b.edgeWidth = o.edgeWidth;
    b.sharpAngle = o.sharpAngle;
    b.normal = b.ao = b.curvature = b.thickness = b.height = b.position = b.worldNormal = false;
    b.padding = 8;
    BakeResult r = BakeMeshes(mesh, nullptr, b, progress, cancel);
    MeshMaps m;
    m.ok = r.ok;
    m.error = r.error;
    m.size = r.size;
    m.rgba = std::move(r.maps);
    return m;
}

namespace {
struct Basis {
    float3 t, b, n;
    float3 Decode(float3 v) const { return t*v.x + b*v.y + n*v.z; }
    float3 Encode(float3 v) const { return Normalize({Dot(v,t),Dot(v,b),Dot(v,n)}); }
};
Basis Frame(const MeshData& m, const std::vector<float3>& ts, const std::vector<float3>& bs,
            u32 tri, float u, float v, float3 n) {
    auto interpolate = [&](const std::vector<float3>& vals) {
        auto i = &m.indices[3*tri];
        return vals[i[0]]*(1-u-v)+vals[i[1]]*u+vals[i[2]]*v;
    };
    float3 t = interpolate(ts);
    t = Normalize(t - n*Dot(n,t));
    if (Length(t)<.5f) t = Normalize(Cross(std::abs(n.y)<.9f ? float3{0,1,0} : float3{1,0,0},n));
    float3 b = Cross(n,t);
    return {t, b*(Dot(b,interpolate(bs))<0 ? -1.f : 1.f),n};
}
bool ColorRole(const TransferMap& image) { return image.role=="baseColor" || image.role=="emissive"; }
const std::array<float,256>& LinearTable() {
    static const auto table=[]{std::array<float,256> t{};for (int i=0;i<256;++i) t[i]=SrgbToLinear(i/255.f);return t;}();
    return table;
}
void FetchTransfer(const TransferMap& image, float2 uv, bool wrap, float amount, float* val) {
    const bool color=ColorRole(image);
    const auto& linear=LinearTable();
    if (wrap) uv={uv.x-std::floor(uv.x),uv.y-std::floor(uv.y)};
    float x=uv.x*image.w-.5f, y=uv.y*image.h-.5f;
    int ix=int(std::floor(x)), iy=int(std::floor(y));
    x-=ix; y-=iy;
    auto at=[wrap](int i,int n){return wrap?(i%n+n)%n:std::clamp(i,0,n-1);};
    for (int j=0;j<2;++j) for (int i=0;i<2;++i) {
        float weight=(i?x:1-x)*(j?y:1-y)*amount;
        auto p=&image.rgba[4*(size_t(at(iy+j,image.h))*image.w+at(ix+i,image.w))];
        for (int k=0;k<4;++k) val[k]+=weight*(color && k<3 ? linear[p[k]] : p[k]/255.f);
    }
}
// The same for a color of 16 bits per channel, kept in 16 bits.
void SampleDeep(const TransferMap& image, float2 uv, u16* output) {
    float x=uv.x*image.w-.5f, y=uv.y*image.h-.5f, val[4]={};
    const int ix=int(std::floor(x)), iy=int(std::floor(y));
    x-=ix; y-=iy;
    for (int j=0;j<2;++j) for (int i=0;i<2;++i) {
        const float weight=(i?x:1-x)*(j?y:1-y);
        auto p=&image.deep[4*(size_t(std::clamp(iy+j,0,image.h-1))*image.w+std::clamp(ix+i,0,image.w-1))];
        for (int k=0;k<4;++k) val[k]+=weight*(k<3 ? SrgbToLinear(p[k]/65535.f) : p[k]/65535.f);
    }
    for (int k=0;k<4;++k) output[k]=u16(.5f+65535*std::clamp(k<3 ? LinearToSrgb(val[k]) : val[k],0.f,1.f));
}
// Smaller copies of a repeated map. An atlas often holds many repeats on few texels, which plain filtering turns into noise.
std::vector<TransferMap> TransferMips(const TransferMap& image) {
    std::vector<TransferMap> mips;
    const bool color=ColorRole(image);
    const auto& linear=LinearTable();
    for (const TransferMap* src=&image;src->w>1 || src->h>1;src=&mips.back()) {
        TransferMap next{image.role,std::max(1,src->w/2),std::max(1,src->h/2),{}};
        next.rgba.resize(size_t(next.w)*next.h*4);
        ParallelFor(next.h,nullptr,nullptr,0,1,[&](size_t y) {
            const int y0=int(y*src->h/next.h), y1=std::max(y0+1,int((y+1)*src->h/next.h));
            for (int x=0;x<next.w;++x) {
                const int x0=int(size_t(x)*src->w/next.w), x1=std::max(x0+1,int(size_t(x+1)*src->w/next.w));
                float sum[4]={};
                for (int j=y0;j<y1;++j) for (int i=x0;i<x1;++i) {
                    auto p=&src->rgba[4*(size_t(j)*src->w+i)];
                    for (int k=0;k<4;++k) sum[k]+=color && k<3 ? linear[p[k]] : p[k]/255.f;
                }
                auto out=&next.rgba[4*(y*next.w+x)];
                const float n=1.f/((y1-y0)*(x1-x0));
                for (int k=0;k<4;++k) out[k]=u8(.5f+255*std::clamp(color && k<3 ? LinearToSrgb(sum[k]*n) : sum[k]*n,0.f,1.f));
            }
        });
        mips.reserve(16);  // src points into it
        mips.push_back(std::move(next));
    }
    return mips;
}
void SampleTransfer(const TransferMap& image, float2 uv, u8* output, const Basis& from, const Basis& to,
                    const TransferUse* use = nullptr, bool wrap = false,
                    const std::vector<TransferMap>* mips = nullptr, float level = 0) {
    const bool color=ColorRole(image);
    float val[4]={};
    if (mips && level>0 && !mips->empty()) {
        level=std::min(level,float(mips->size()));
        const int low=int(level);
        const float part=level-low;
        FetchTransfer(low?(*mips)[low-1]:image,uv,wrap,1-part,val);
        if (part>0) FetchTransfer((*mips)[low],uv,wrap,part,val);
    } else FetchTransfer(image,uv,wrap,1,val);
    if (image.role=="normal") {
        float3 n{val[0]*2-1,val[1]*2-1,val[2]*2-1};
        if (use) {  // a mirrored texture also mirrors its tangent axes
            n.x*=use->gain[0]*(use->scale.x<0?-1:1);
            n.y*=use->gain[1]*(use->scale.y<0?-1:1);
        }
        float3 v=to.Encode(from.Decode(n));
        val[0]=v.x*.5f+.5f; val[1]=v.y*.5f+.5f; val[2]=v.z*.5f+.5f;
    } else if (use) for (int k=0;k<4;++k) val[k]*=use->gain[k];
    for (int k=0;k<4;++k) output[k]=u8(.5f+255*std::clamp(color && k<3 ? LinearToSrgb(val[k]) : val[k],0.f,1.f));
}
}

// Route exposed water down the mesh, sharing welded vertices across UV seams.
// Each face contributes projected rainfall area. A strict height ordering keeps
// the accumulation acyclic and leaves water in local minima.
static std::vector<float> Runoff(const Analyzed& model,float3 up,bool pools) {
    const auto& p=model.P;
    const auto& w=model.W;
    const size_t n=p.size();
    std::vector<float> height(n),slope(n),water(n),area(n);
    std::vector<u32> down(n),order(n);
    for (u32 i=0;i<n;++i) { order[i]=down[i]=i; height[i]=Dot(p[i],up); }
    for (size_t t=0;t<model.faceN.size();++t) {
        auto a=w[3*t],b=w[3*t+1],c=w[3*t+2];
        float patch=Length(Cross(p[b]-p[a],p[c]-p[a]))/6;
        float exposure=std::max(0.f,Dot(model.faceN[t],up));
        if (exposure>0 && model.bvh.Trace((p[a]+p[b]+p[c])*(1.f/3)+up*2e-5f,up,1e5f))
            exposure=0;
        for (u32 i:{a,b,c}) {
            area[i]+=patch; water[i]+=patch*exposure;
            for (u32 j:{a,b,c}) if (height[i]>height[j]+1e-6f) {
                float gradient=(height[i]-height[j])/std::max(Length(p[i]-p[j]),1e-6f);
                if (gradient>slope[i]) { slope[i]=gradient;down[i]=j; }
            }
        }
    }
    std::sort(order.begin(),order.end(),[&](u32 i,u32 j){return height[i]==height[j]?i<j:height[i]>height[j];});
    for (u32 i:order) {
        if (down[i]!=i) water[down[i]]+=water[i]*.98f;
        float amount=water[i]/std::max(area[i],1e-10f);
        water[i]=(1-std::exp(-amount*2))*(pools?1-.94f*slope[i]:.25f+.75f*slope[i]);
    }
    return water;
}

form::Analysis form::Analyze(const MeshData& mesh) {
    Analysis a;
    if (mesh.indices.empty()) return a;
    Analyzed model;
    model.Build(mesh,0,0,true,false);
    a.corners=std::move(model.W);
    std::vector<Line> probes;
    Classify(mesh,model.P,model.faceN,a,probes);
    // A rib resting on a panel often has no vertices in common with it.
    // Probe candidate boundary/crease spans against a different connected
    // shell. Two points must agree, so a corner grazing a plate is ignored.
    std::vector<int> parent(model.P.size());
    for (int i=0;i<int(parent.size());++i) parent[i]=i;
    auto find=[&](int i) {
        while (parent[i]!=i) {parent[i]=parent[parent[i]]; i=parent[i];}
        return i;
    };
    for (size_t t=0;t<a.corners.size()/3;++t) {
        int root=find(a.corners[t*3]);
        for (int k=1;k<3;++k) parent[find(a.corners[t*3+k])]=root;
    }
    std::vector<int> shell(model.faceN.size());
    for (u32 t=0;t<shell.size();++t) shell[t]=find(a.corners[t*3]);
    if (std::all_of(shell.begin(),shell.end(),[&](int i){return i==shell.front();})) return a;
    model.bvh.Build(model.P,a.corners);
    constexpr float tolerance=.0025f;
    for (auto& probe:probes) {
        float3 edge=probe.b-probe.a;
        if (Length(edge)<tolerance*2) continue;
        float3 axis=Normalize(Cross(edge,model.faceN[probe.first]));
        auto check=[&](float fraction,Hit& hit) {
            float3 p=probe.a+edge*fraction;
            return model.bvh.Trace(p-axis*tolerance,axis,2*tolerance,&hit,&shell,shell[probe.first],true)
                && std::abs(Dot(model.faceN[hit.tri],axis))>.65f;
        };
        Hit h1,h2;
        if (!check(.24f,h1) || !check(.76f,h2) || shell[h1.tri]!=shell[h2.tri] ||
            Dot(model.faceN[h1.tri],model.faceN[h2.tri])<.9f) continue;
        probe.second=h1.tri;
        probe.flags=Joint|Assembly|Weld;
        probe.interfaceEdge=true;
        probe.proximity=true;
        a.lines.push_back(probe);
    }

    return a;
}

std::vector<u8> studio::Bake(const MeshData& m,const form::Analysis& a,int size,int group,const Json& config,int height) {
    if (!height) height=size;
    if (!BakeSize(size,height) || a.corners.size()!=m.indices.size() || a.corners.empty()) return {};
    Field field(m,a,group,config);
    Analyzed model; model.m=&m;
    std::vector<u8> pixels(size_t(size)*height*4);
    VisitUvParallel(model,size,height,[&](const Texel& tx) {
        auto pos=tx.p;
        if (group==45 || group==46) {
            // A continuous tangent displacement softens the regular paths
            // of a triangulated grid without introducing a UV seam.
            const auto vi=m.indices.data()+tx.tri*3;
            float3 n=Normalize(m.vertices[vi[0]].normal*tx.w0+m.vertices[vi[1]].normal*tx.w1+m.vertices[vi[2]].normal*tx.w2);
            float s=float(field.seed);
            float3 delta={std::sin(16*pos.y+24*pos.z+s),std::sin(23*pos.x-18*pos.z+s),std::sin(21*pos.y-17*pos.x-s)};
            pos=pos+(delta-n*Dot(delta,n))*.006f;
        }
        auto c=field.Sample(a,tx.tri,pos,{tx.w0,tx.w1,tx.w2});
        auto dst=pixels.data()+4*size_t(tx.idx);
        for (float v:{c.x,c.y,c.z,c.w}) *dst++=u8(255*std::clamp(v,0.f,1.f)+.5f);
    });
    return pixels;
}

std::vector<u8> form::Bake(const MeshData& mesh,const Analysis& a,int size,int group,float scale,u32 seed,int height) {
    if (!height) height=size;
    if (!BakeSize(size,height) || a.corners.size()!=mesh.indices.size() || a.corners.empty()) return {};
    Analyzed model;
    model.m=&mesh;
    model.R=.03f;
    Analyzed::Grid grid[3];
    std::vector<Analyzed::Seg> lines[3];
    if (group==27) {
        for (auto& edge:a.lines) for (int k=0;k<3;++k)
            if (edge.flags&(1<<k)) lines[k].push_back({edge.a,edge.b,a.patchOf[edge.first],a.patchOf[edge.second]});
        for (int k=0;k<3;++k) model.BuildGrid(lines[k],grid[k]);
    }
    std::vector<u8> pixels(size_t(size)*height*4);
    VisitUvParallel(model,size,height,[&](const Texel& tx) {
        auto dst=&pixels[4*size_t(tx.idx)];
        auto byte=[](float v){return u8(255*std::clamp(v,0.f,1.f)+.5f);};
        auto t=tx.tri;
        if (group==27) {
            for (int k=0;k<3;++k)
                dst[k]=(a.tags[t]&(1<<k)) ? 255 : byte(model.Proximity(grid[k],lines[k],tx.p,a.patchOf[t]));
        } else if (group==30) {
            if (a.patchOf[t]==~0u) return;
            auto p=Panels(a.patches[a.patchOf[t]],tx.p,scale,seed);
            dst[0]=byte(p.x); dst[1]=byte(p.y);
        } else {
            auto i=a.corners[3*t],j=a.corners[3*t+1],k=a.corners[3*t+2];
            float3 f=a.fibers[i];
            auto orient=[&](float3 v){return Dot(v,f)<0 ? v*(-1.f):v;};
            float3 v=Normalize(f*tx.w0+orient(a.fibers[j])*tx.w1+orient(a.fibers[k])*tx.w2);
            dst[0]=byte(.5f+.5f*v.x); dst[1]=byte(.5f+.5f*v.y); dst[2]=byte(.5f+.5f*v.z);
            dst[3]=byte(.5f+.5f*(a.bend[i]*tx.w0+a.bend[j]*tx.w1+a.bend[k]*tx.w2));
        }
    });
    return pixels;
}

std::vector<u8> BakeSelection(const MeshData& mesh, int size, int type, int index, float3 direction, float edgeRadius, int height) {
    if (!height) height = size;
    if (mesh.indices.empty() || !BakeSize(size, height)) return {};
    Analyzed model;
    // A coarse acceleration grid keeps thin wear bands on long edges queryable.
    model.Build(mesh,25,std::max(.03f,edgeRadius),type!=22);
    std::vector<u8> filled;
    std::vector<u8> pixels(size_t(size)*height*4,0);
    std::vector<float> flow;
    if (type==23 || type==24) flow=Runoff(model,Normalize(direction),type==24);
    for (int row=0;row<height;row+=kBandRows) {
    const auto texels=RasterUv(model,size,height,filled,nullptr,row,row+kBandRows-1);
    ParallelFor(texels.size(),nullptr,nullptr,0,1,[&](size_t i) {
        const auto& x=texels[i];
        float v=0;
        if (!flow.empty()) {
            const auto* w=&model.W[x.tri*3];
            v=x.w0*flow[w[0]]+x.w1*flow[w[1]]+x.w2*flow[w[2]];
        } else if (type==22) {
            const float distance=(1-model.Convex(x.p,0))*model.R;
            v=1-distance/std::max(edgeRadius,1e-8f);
        } else if (type==14) {
            auto sample=[&](int corner) {
                u32 k=mesh.indices[3*x.tri+corner];
                if (k>=mesh.color0.size() || index<0 || index>=mesh.colorComponents) return 0.f;
                const auto c=mesh.color0[k];
                return index==0 ? c.x : index==1 ? c.y : index==2 ? c.z : c.w;
            };
            v=x.w0*sample(0)+x.w1*sample(1)+x.w2*sample(2);
        } else if (type==15) v=(x.tri<mesh.triPart.size()?mesh.triPart[x.tri]:0)==u32(index);
        else if (type==16) v=(x.tri<mesh.triMaterial.size()?mesh.triMaterial[x.tri]:0)==index;
        else {
            // Trace towards the source, with a small cone for soft shelter boundaries.
            const float3 a=std::abs(direction.y)<.9f ? float3{0,1,0}:float3{1,0,0};
            const float3 t=Cross(direction,a)*.075f, b=Cross(direction,t);
            for (float3 ray : {direction,direction+t,direction-t,direction+b,direction-b})
                if (!model.bvh.Trace(x.p+ray*2e-5f,ray,1e5f)) v+=.2f;
        }
        auto* pixel=pixels.data()+4*size_t(x.idx);
        pixel[0]=pixel[1]=pixel[2]=u8(.5f+255*std::clamp(v,0.f,1.f));
        pixel[3]=255;
    });
    }
    return pixels;
}

int MaterialTile(const MeshData& source,u32 triangle) {
    auto uv=[&](int i){return source.vertices[source.indices[3*triangle+i]].uv;};
    auto center=(uv(0)+uv(1)+uv(2))*(1.f/3);
    if (!(center.x>=0 && center.x<10 && center.y<=1 && center.y>-99)) return -1;
    int x=int(std::floor(center.x)),y=int(std::floor(1-center.y));
    for (int i=0;i<3;i++) {
        auto p=uv(i);
        if (p.x<x-1e-5f || p.x>x+1.00001f || p.y+y<-.00001f || p.y+y>1.00001f) return -1;
    }
    return (triangle<source.triMaterial.size()?int(source.triMaterial[triangle])*1000:0)+10*y+x;
}

std::vector<int> MaterialTiles(const MeshData& source,const std::vector<bool>& repeat) {
    std::vector<int> tiles(source.indices.size()/3);
    for (u32 t=0;t<tiles.size();++t) {
        const size_t slot=t<source.triMaterial.size()?source.triMaterial[t]:0;
        tiles[t]=slot<repeat.size() && repeat[slot]?int(slot)*1000+kRepeatTile:MaterialTile(source,t);
    }
    return tiles;
}

std::vector<SourceSlot> DescribeSlots(const MeshData& source) {
    std::vector<SourceSlot> slots(std::max<size_t>(1,source.materials.size()));
    for (size_t i=0;i<source.materials.size();++i) slots[i].name=source.materials[i].name;
    for (u32 t=0;t<source.indices.size()/3;++t) {
        const size_t index=t<source.triMaterial.size()?source.triMaterial[t]:0;
        if (index>=slots.size()) slots.resize(index+1);
        auto& s=slots[index];
        float2 lo{INFINITY,INFINITY},hi{-INFINITY,-INFINITY};
        for (int i=0;i<3;++i) {
            const auto uv=source.vertices[source.indices[3*t+i]].uv;
            s.invalid|=!std::isfinite(uv.x) || !std::isfinite(uv.y);
            lo={std::min(lo.x,uv.x),std::min(lo.y,uv.y)};
            hi={std::max(hi.x,uv.x),std::max(hi.y,uv.y)};
        }
        constexpr float e=1e-5f;
        s.crossing+=std::floor(lo.x+e)<std::floor(hi.x-e) || std::floor(lo.y+e)<std::floor(hi.y-e);
        s.outside+=lo.x<-e || lo.y<-e || hi.x>1+e || hi.y>1+e;
        if (!s.triangles++) { s.low=lo; s.high=hi; }
        s.low={std::min(lo.x,s.low.x),std::min(lo.y,s.low.y)};
        s.high={std::max(hi.x,s.high.x),std::max(hi.y,s.high.y)};
    }
    return slots;
}

TransferResult TransferMaterial(const MeshData& low, const MeshData* high, const MeshData* cage,
                                const std::vector<TransferMap>& maps, const TransferSettings& o, std::atomic<bool>* cancel) {
    TransferResult out;
    std::vector<int> lowParts,highParts;
    out.error=MatchMeshes(low,high,cage,o.matchByName,lowParts,highParts);
    if (!out.error.empty()) return out;
    const int W=o.size, H=o.height?o.height:o.size;
    if (std::min(W,H)<16 || std::max(W,H)>kMaxSide || !low.hasUvs || (high && (!high->hasUvs || high->indices.empty()))) {
        out.error="Maillage avec UV requis, résolution de 16 à 16384"; return out;
    }
    const size_t total=size_t(W)*H;
    const bool deep=o.reference && maps.size()==1 && !maps.front().deep.empty();
    out.error=MissingMemory(double(total)*(4*maps.size()*(deep?2:1)+4+2+(o.previous?4:0)+8)+double(W)*std::min(H,kBandRows)*sizeof(Texel));
    if (!out.error.empty()) return out;
    bool normal=false;
    std::vector<int> tiles;
    if (o.tiles && high) {
        if (o.tiles->size()!=high->indices.size()/3) { out.error="Tuiles source incompatibles"; return out; }
        tiles=*o.tiles;
    }
    auto valid=[&](const TransferMap& m){return m.w>0 && m.h>0 && (deep?m.deep.size():0)+m.rgba.size()==size_t(m.w)*m.h*4;};
    for (auto& map:maps) {
        if (high && !map.tiles.empty()) {
            if (tiles.empty()) for (u32 t=0;t<high->indices.size()/3;t++) tiles.push_back(MaterialTile(*high,t));
            for (auto& [key,texture]:map.tiles) if (!texture || texture->role!=map.role || !valid(*texture)) {
                out.error="Tuile source invalide";return out;
            }
            for (int key:tiles) if (key<0 || !map.tiles.count(key)) {
                out.error="Tuile source manquante ou UV traversant une tuile";return out;
            }
        } else if ((!high && !o.reference) || !valid(map)) {
            out.error="Carte source invalide"; return out;
        }
        normal |= map.role=="normal";
        out.maps.push_back({map.role,W,H,std::vector<u8>(deep?0:total*4)});
        if (deep) out.maps.back().deep.resize(total*4);
    }
    for (size_t t=0;t<low.indices.size();t+=3) {
        auto uv=[&](int i){return low.vertices[low.indices[t+i]].uv;};
        auto a=uv(0),b=uv(1),c=uv(2);
        auto outside=[](float2 v){return v.x<0||v.y<0||v.x>1||v.y>1;};
        if (outside(a)||outside(b)||outside(c)) ++out.outside;
        if (std::abs((b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x))<1e-12f) ++out.degenerate;
    }
    if (o.reference && (maps.size()!=1 || maps.front().role!="baseColor" || high || o.fov<=0)) {
        out.error="Une image de référence couleur est requise"; return out;
    }
    if (o.reference && o.camera && (!(o.camera->focal>0) || maps.front().w!=o.camera->w || maps.front().h!=o.camera->h)) {
        out.error="La référence doit avoir la taille de la photo calée"; return out;
    }
    const float3 forward=Normalize(o.target-o.eye);
    const float3 right=Normalize(Cross({0,1,0},forward)), up=Cross(forward,right);
    const float lens=.5f/std::tan(o.fov*.5f);
    Analyzed L,D;
    L.Build(low,25,.06f,true);
    if (high) D.Build(*high,25,.06f,true);
    if (o.previous) {
        const auto& prev=*o.previous;
        if (!prev.hasUvs || prev.indices.size()!=low.indices.size() || prev.srcScale<=0 || low.srcScale<=0) {
            out.error="Comparaison impossible, même topologie et mêmes UV requis";
            return out;
        }
        // Keep file units. Mesh normalization would otherwise hide uniform scaling.
        out.density.resize(total*4);
        for (size_t t=0;t<low.indices.size();t+=3) {
            for (int j=0;j<3;++j) {
                auto d=prev.vertices[prev.indices[t+j]].uv-low.vertices[low.indices[t+j]].uv;
                if (!(std::abs(d.x)<1e-6f && std::abs(d.y)<1e-6f)) {
                    out.error="Correspondance UV perdue à la face "+std::to_string(t/3);
                    return out;
                }
            }
            auto basis=[&](const MeshData& m) {
                auto pos=[&](int i) {return m.vertices[m.indices[t+i]].pos;};
                auto a=pos(1)-pos(0), b=pos(2)-pos(0);
                double l=Length(a), area=Length(Cross(a,b));
                double scale=m.srcScale;
                if (!(l>0 && area>0)) return std::array<double,3>{};
                return std::array<double,3>{l/scale,Dot(a,b)/(l*scale),area/(l*scale)};
            };
            auto a=basis(prev), b=basis(low);
            float density=0,ratio=0;
            if (a[0]>0 && b[0]>0 && a[2]>0 && b[2]>0) {
                // In-plane deformation J = B*inverse(A). Singular value ratio
                // catches directional stretching even if the area did not change.
                double xx=b[0]/a[0], xy=(b[1]-xx*a[1])/a[2], yy=b[2]/a[2];
                double det=xx*yy, trace=xx*xx+xy*xy+yy*yy;
                density=float(1/std::sqrt(det));
                ratio=float(.5*(trace+std::sqrt(std::max(0.,trace*trace-4*det*det)))/det);
                if (!std::isfinite(density) || !std::isfinite(ratio)) density=ratio=0;
            }
            out.densityRatio.push_back(density);
            out.stretchRatio.push_back(ratio);
        }
    }
    std::vector<u8> filled,overlap(total);
    out.diagnostic.resize(total*4);
    for (size_t i=3;i<out.diagnostic.size();i+=4) out.diagnostic[i]=255;
    std::vector<float3> lt,lb,ht,hb;
    if (normal) { Tangents(low,lt,lb); Tangents(*high,ht,hb); }
    // Repeated maps: smaller copies, and the UV density of each triangle to choose between them.
    std::map<const TransferMap*,std::vector<TransferMap>> mips;
    std::vector<float> lowDensity,highDensity;
    if (high) for (auto& map:maps) for (auto& [key,image]:map.tiles)
        if (key%1000==kRepeatTile && !mips.count(image.get())) mips[image.get()]=TransferMips(*image);
    if (!mips.empty()) {
        auto density=[](const MeshData& m) {
            std::vector<float> d(m.indices.size()/3);
            for (size_t t=0;t<d.size();++t) {
                const auto &a=m.vertices[m.indices[3*t]],&b=m.vertices[m.indices[3*t+1]],&c=m.vertices[m.indices[3*t+2]];
                const float area=Length(Cross(b.pos-a.pos,c.pos-a.pos));
                const float uv=std::abs((b.uv.x-a.uv.x)*(c.uv.y-a.uv.y)-(b.uv.y-a.uv.y)*(c.uv.x-a.uv.x));
                if (area>0) d[t]=std::sqrt(uv/area);
            }
            return d;
        };
        lowDensity=density(low); highDensity=density(*high);
    }
    std::atomic<int> reduced{0};
    // A new unwrap of the same model: each triangle is its own source. Rays would mix parts which touch each other.
    out.sameGeometry=high && !cage && high->indices.size()==low.indices.size();
    for (size_t i=0;out.sameGeometry && i<low.indices.size();++i) {
        const auto d=high->vertices[high->indices[i]].pos-low.vertices[low.indices[i]].pos;
        out.sameGeometry=std::abs(d.x)<2e-5f && std::abs(d.y)<2e-5f && std::abs(d.z)<2e-5f;
    }
    std::vector<u64> edge;  // triangle and texel, for the padding
    for (int row=0;row<H && !(cancel && cancel->load());row+=kBandRows) {
    const auto texels=RasterUv(L,W,H,filled,&overlap,row,row+kBandRows-1);
    out.covered+=int(texels.size());
    ParallelFor(texels.size(),nullptr,cancel,0,1,[&](size_t i){
        const auto& x=texels[i];
        u8* color=&out.diagnostic[4*size_t(x.idx)];
        color[2]=overlap[x.idx]*255;
        if (o.previous) {
            auto* p=&out.density[4*size_t(x.idx)];
            float ratio=out.densityRatio[x.tri];
            float change=ratio>0?std::clamp(std::log2(ratio),-1.f,1.f):0.f;
            p[0]=ratio>0?u8(128-127*change):255;
            p[1]=ratio>0?u8(128*(1-std::abs(change))):0;
            p[2]=ratio>0?u8(128+127*change):255;
            p[3]=255;
        }
        if (o.reference) {
            const float3 eye=o.camera?o.camera->eye:o.eye, ray=x.p-eye;
            const float distance=Length(ray), z=Dot(ray,o.camera?o.camera->forward:forward);
            if (z<=1e-5f || Dot(ray,x.n)>=-o.minDot*distance) { color[0]=255; return; }
            const auto& image=maps.front();
            float2 uv{.5f+lens*Dot(ray,right)*image.h/(z*image.w),.5f-lens*Dot(ray,up)/z};
            if (o.camera) { o.camera->Project(x.p,uv); uv={uv.x/image.w,uv.y/image.h}; }
            if (uv.x<0 || uv.x>1 || uv.y<0 || uv.y>1 ||
                L.bvh.Trace(eye,ray*(1.f/distance),distance-std::max(2e-5f,distance*2e-6f))) {
                color[0]=255; return;
            }
            if (deep) SampleDeep(image,uv,&out.maps.front().deep[4*size_t(x.idx)]);
            else SampleTransfer(image,uv,&out.maps.front().rgba[4*size_t(x.idx)],{},{});
            color[1]=255;
            return;
        }
        if (!high) { color[1]=255; return; }
        float3 axis=x.n;
        float front=o.front;
        if (cage) {
            auto pos=[&](int k){return cage->vertices[cage->indices[3*x.tri+k]].pos;};
            float3 offset=pos(0)*x.w0+pos(1)*x.w1+pos(2)*x.w2-x.p;
            front=Length(offset);
            if (front>1e-5f) axis=offset*(1.f/front);
            if (Dot(axis,x.n)<=0) { color[0]=255; return; }
        }
        Hit best;
        float distance=1e30f;
        float3 n{};
        float2 uv{};
        for (float sign:{1.f,-1.f}) {
            float3 dir=axis*sign;
            Hit hit;
            constexpr float eps=3e-5f;
            float limit=sign>0 ? front : o.back;
            if (out.sameGeometry) {
                if (sign<0) break;
                hit.t=eps; hit.tri=x.tri; hit.u=x.w1; hit.v=x.w2;
            } else if (!D.bvh.Trace(x.p-dir*eps,dir,limit+eps*1.01f,&hit,
                             highParts.empty()?nullptr:&highParts,lowParts.empty()?-1:lowParts[x.tri])) continue;
            float dist=std::abs(hit.t-eps);
            if (dist>=distance || dist>limit+1e-6f) continue;
            float3 hn=D.Normal(hit.tri,1-hit.u-hit.v,hit.u,hit.v);
            if (!out.sameGeometry && Dot(x.n,hn)<o.minDot) continue;
            auto at=[&](int k){return high->vertices[high->indices[3*hit.tri+k]].uv;};
            auto a=at(0), b=at(1), c=at(2);
            float2 tc{a.x+(b.x-a.x)*hit.u+(c.x-a.x)*hit.v,a.y+(b.y-a.y)*hit.u+(c.y-a.y)*hit.v};
            const bool repeats=!tiles.empty() && tiles[hit.tri]%1000==kRepeatTile;
            if (!tiles.empty() && !repeats) {
                const int tile=tiles[hit.tri]%1000;
                tc.x-=tile%10;tc.y+=tile/10;
            }
            if (repeats) { if (!std::isfinite(tc.x) || !std::isfinite(tc.y)) continue; }
            else if (!(tc.x>=-1e-5f&&tc.y>=-1e-5f&&tc.x<=1.00001f&&tc.y<=1.00001f)) continue;
            distance=dist; best=hit; n=hn; uv=tc;
        }
        if (distance==1e30f) { color[0]=255; return; }
        color[1]=255;
        Basis from{},to{};
        if (normal) {
            from=Frame(*high,ht,hb,best.tri,best.u,best.v,n);
            to=Frame(low,lt,lb,x.tri,x.w1,x.w2,x.n);
        }
        bool coarse=false;
        for (size_t k=0;k<maps.size();++k) {
            const auto& map=maps[k];
            if (map.tiles.empty()) { SampleTransfer(map,uv,&out.maps[k].rgba[4*size_t(x.idx)],from,to); continue; }
            const int key=tiles[best.tri];
            const auto& src=*map.tiles.at(key);
            const auto use=map.uses.find(key);
            const TransferUse* read=use==map.uses.end()?nullptr:&use->second;
            const bool wrap=key%1000==kRepeatTile;
            float2 tc=uv;
            float level=0;
            if (wrap) {
                const float2 scale=read?read->scale:float2{1,1}, offset=read?read->offset:float2{};
                tc={uv.x*scale.x+offset.x,uv.y*scale.y+offset.y};
                const float target=lowDensity[x.tri]*std::sqrt(float(W)*H);
                const float source=highDensity[best.tri]*std::sqrt(std::abs(scale.x*scale.y)*src.w*src.h);
                if (target>0 && source>target) level=std::log2(source/target);
                coarse|=level>=1 && src.w>1;
            }
            SampleTransfer(src,tc,&out.maps[k].rgba[4*size_t(x.idx)],from,to,read,wrap,wrap?&mips.at(&src):nullptr,level);
        }
        if (coarse) reduced.fetch_add(1,std::memory_order_relaxed);
    });
    for (const auto& x:texels) if (out.diagnostic[4*size_t(x.idx)]) ++out.missed;
        else if (o.padding && !maps.empty()) edge.push_back(u64(x.tri)<<32|x.idx);
    // Only texels beside an empty one can spread. The rows of this band are final, the next ones may still be filled.
    std::erase_if(edge,[&](u64 e) {
        const int x=int(u32(e)%W),y=int(u32(e)/W);
        if (y+1>=row+kBandRows && y+1<H) return false;
        for (int j=std::max(0,y-1);j<=std::min(H-1,y+1);++j) for (int i=std::max(0,x-1);i<=std::min(W-1,x+1);++i)
            if (!filled[size_t(j)*W+i]) return false;
        return true;
    });
    }
    out.overlaps=int(std::count(overlap.begin(),overlap.end(),u8(1)));
    out.reduced=reduced;
    // Propagate valid edge texels only into padding, leaving misses measurable and untouched.
    // In the order of the triangles, whatever the bands.
    std::ranges::sort(edge);
    std::vector<u32> frontier;
    for (u64 e:edge) frontier.push_back(u32(e));
    for (int step=0;step<o.padding && !frontier.empty();++step) {
        std::vector<u32> next;
        for (u32 idx:frontier) {
            int x=idx%W,y=idx/W;
            for (int j=std::max(0,y-1);j<=std::min(H-1,y+1);++j)
                for (int i=std::max(0,x-1);i<=std::min(W-1,x+1);++i) {
                    const size_t dst=size_t(j)*W+i;
                    if (filled[dst]) continue;
                    filled[dst]=1;
                    for (auto& map:out.maps) {
                        if (deep) std::memcpy(&map.deep[4*dst],&map.deep[4*size_t(idx)],8);
                        else std::memcpy(&map.rgba[4*dst],&map.rgba[4*size_t(idx)],4);
                    }
                    next.push_back(u32(dst));
                }
        }
        frontier.swap(next);
    }
    if (cancel && cancel->load()) out.error="Annulé";
    return out;
}

}  // namespace sx
