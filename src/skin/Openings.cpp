// Where the eyes and the mouth open on the model.
#include "skin/Skin.h"

#include <array>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace sx::skin {

namespace {
struct Box { float3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f}; };
void Add(Box& b, float3 p) {
    b.low = {std::min(b.low.x, p.x), std::min(b.low.y, p.y), std::min(b.low.z, p.z)};
    b.high = {std::max(b.high.x, p.x), std::max(b.high.y, p.y), std::max(b.high.z, p.z)};
}

using Edge = std::pair<float3, float3>;
constexpr float kStep = .03f;  // cm between two points of a rim

void Finish(Opening& o, const std::vector<Edge>& edges) {
    std::set<std::array<int, 3>> kept;
    Box box;
    for (const auto& [a, b] : edges) {
        const int n = std::max(1, int(std::ceil(Length(b - a) / kStep)));
        for (int i = 0; i <= n; ++i) {
            const float3 p = a + (b - a) * (float(i) / n);
            Add(box, p);
            if (kept.insert(std::array{int(std::floor(p.x / kStep)), int(std::floor(p.y / kStep)), int(std::floor(p.z / kStep))}).second) o.rim.push_back(p);
        }
    }
    o.center = (box.low + box.high) * .5f;
    o.size = box.high - box.low;
}

// Rim of an area of the texture, between its texels and the skin beside them.
void FinishTexels(const Surface& s, Opening& o, const std::vector<u8>& in) {
    std::vector<Edge> edges;
    for (u32 i : o.inside) {
        const int x = int(i % s.w), y = int(i / s.w);
        for (auto [u, v] : {std::pair{x + 1, y}, {x - 1, y}, {x, y + 1}, {x, y - 1}}) {
            if (u < 0 || v < 0 || u >= s.w || v >= s.h) continue;
            const size_t j = size_t(v) * s.w + u;
            if (s.Has(j) && !in[j]) { const float3 p = (s.Position(i) + s.Position(j)) * .5f; edges.push_back({p, p}); }
        }
    }
    Finish(o, edges);
}

std::vector<Opening> Painted(const Surface& s, const Image& mask, bool eyes) {
    std::vector<u8> in(s.tri.size());
    for (int y = 0; y < s.h; ++y) for (int x = 0; x < s.w; ++x) {
        const size_t i = size_t(y) * s.w + x;
        in[i] = s.Has(i) && mask.Sample1((x + .5f) * mask.w / s.w, (y + .5f) * mask.h / s.h) > .5f;
    }
    std::vector<Opening> out;
    for (int side = 0; side < (eyes ? 2 : 1); ++side) {
        Opening o{eyes ? side ? "eye_left" : "eye_right" : "mouth", "painted"};
        for (size_t i = 0; i < in.size(); ++i) if (in[i] && (!eyes || (s.Position(i).x > 0) == bool(side))) o.inside.push_back(u32(i));
        if (o.inside.empty()) continue;
        FinishTexels(s, o, in);
        if (!o.rim.empty()) out.push_back(std::move(o));
    }
    return out;
}
}  // namespace

std::vector<Opening> FindOpenings(const Surface& s, bool eyes, bool mouth, const Image& eyeMask, const Image& mouthMask) {
    std::vector<Opening> out;
    auto append = [&](std::vector<Opening> more) { for (auto& o : more) out.push_back(std::move(o)); };
    if (eyes && eyeMask) { append(Painted(s, eyeMask, true)); eyes = false; }
    if (mouth && mouthMask) { append(Painted(s, mouthMask, false)); mouth = false; }
    if (!eyes && !mouth) return out;
    if (!s.face) throw std::runtime_error("Trouver les yeux et la bouche demande origin, le point entre les deux yeux");

    const float front = FaceZone(s, "nose").center.y;
    auto side = [&](float3 p) -> const char* {
        if (p.y < front - 7) return nullptr;
        if (std::abs(p.x) > 1.2f && std::abs(p.x) < 6.4f && std::abs(p.z) < 2.6f) return p.x > 0 ? "eye_left" : "eye_right";
        return std::abs(p.x) < 4.5f && p.z < -5.8f && p.z > -10 ? "mouth" : nullptr;
    };
    auto fits = [&](const Opening& o) {
        const char* name = side(o.center);
        if (!name || o.name != name) return false;
        const bool eye = o.name != "mouth";
        return eye ? eyes && std::abs(o.center.x) > 2 && o.size.x > 1.2f && o.size.x < 4.5f && o.size.z < 3 : mouth && std::abs(o.center.x) < 1.5f && o.size.x > 2 && o.size.x < 9 && o.size.z < 4;
    };
    std::set<std::string> found;
    auto keep = [&](Opening o) { if (fits(o) && found.insert(o.name).second) out.push_back(std::move(o)); };

    // 1. Free edges of the skin.
    const auto& index = s.mesh.indices;
    struct Use { u32 a, b, tri; int count = 0; };
    std::unordered_map<u64, Use> uses;
    std::vector<float> lengths;
    for (u32 t = 0; t < s.painted.size(); ++t) if (s.painted[t]) for (int k = 0; k < 3; ++k) {
        const u32 a = s.weld[index[t * 3 + k]], b = s.weld[index[t * 3 + (k + 1) % 3]];
        if (a == b) continue;
        auto& use = uses[u64(std::min(a, b)) << 32 | std::max(a, b)];
        if (!use.count++) {
            use = {a, b, t, 1};
            if (const char* name = side(s.mesh.vertices[a].pos); name && *name == 'e') lengths.push_back(Length(s.mesh.vertices[a].pos - s.mesh.vertices[b].pos));
        }
    }
    std::vector<std::pair<u32, u32>> free;
    for (const auto& [key, use] : uses) if (use.count == 1) free.push_back({std::min(use.a, use.b), std::max(use.a, use.b)});
    std::ranges::sort(free);
    std::unordered_map<u32, u32> parent;
    auto root = [&](u32 v) { while (parent[v] != v) v = parent[v] = parent[parent[v]]; return v; };
    for (auto [a, b] : free) { parent.try_emplace(a, a); parent.try_emplace(b, b); parent[std::max(root(a), root(b))] = std::min(root(a), root(b)); }
    std::map<u32, std::vector<Edge>> loops;
    for (auto [a, b] : free) loops[root(a)].push_back({s.mesh.vertices[a].pos, s.mesh.vertices[b].pos});
    for (const auto& [id, edges] : loops) {
        Opening o{"", "edges"};
        Finish(o, edges);
        if (const char* name = side(o.center)) { o.name = name; keep(std::move(o)); }
    }

    // 2. An eye closed by a polygon: large triangles with every corner on the rim, none inside, and a fold all around.
    if (eyes && found.size() < 2 && !lengths.empty()) {
        const float spacing = float(Median(lengths));
        auto corner = [&](u32 t, int k) { return s.weld[index[t * 3 + k]]; };
        auto place = [&](u32 v) { return s.mesh.vertices[v].pos; };
        struct Side { u32 tri[2]{~0u, ~0u}; float length = 0, angle = 0; };
        using Pair = std::pair<u32, u32>;
        std::map<Pair, Side> sides;  // of every triangle around the eyes
        std::unordered_map<u32, float3> facing;
        std::vector<std::pair<float, u32>> seeds;
        for (u32 t = 0; t < s.painted.size(); ++t) {
            if (!s.painted[t]) continue;
            const float3 a = place(corner(t, 0)), b = place(corner(t, 1)), c = place(corner(t, 2));
            const char* where = side((a + b + c) * (1.f / 3));
            if (!where || *where != 'e') continue;
            facing[t] = Normalize(Cross(b - a, c - a));
            float longest = 0;
            for (int k = 0; k < 3; ++k) {
                const u32 u = corner(t, k), v = corner(t, (k + 1) % 3);
                auto& e = sides[{std::min(u, v), std::max(u, v)}];
                (e.tri[0] == ~0u ? e.tri[0] : e.tri[1]) = t;
                longest = std::max(longest, e.length = Length(place(u) - place(v)));
            }
            if (longest > 3 * spacing) seeds.push_back({-longest, t});
        }
        for (auto& [key, e] : sides) if (e.tri[1] != ~0u) e.angle = std::acos(std::clamp(Dot(facing[e.tri[0]], facing[e.tri[1]]), -1.f, 1.f)) * 57.29578f;
        std::ranges::sort(seeds);
        std::set<u32> tried;
        std::map<std::string, std::pair<float, std::vector<u32>>> best;
        for (auto [unused, seed] : seeds) {
            if (tried.count(seed)) continue;
            // Grows over the longest and flattest sides first, and remembers the state with the sharpest fold around it.
            std::set<u32> in, corners;
            std::map<Pair, float> front;  // side to its priority
            std::vector<u32> order;
            float folds = 0, around = 0, score = 0;
            size_t kept = 0;
            for (u32 t = seed; order.size() < 160;) {
                in.insert(t); order.push_back(t);
                for (int k = 0; k < 3; ++k) {
                    const u32 u = corner(t, k), v = corner(t, (k + 1) % 3);
                    const Pair key{std::min(u, v), std::max(u, v)};
                    const auto& e = sides[key];
                    corners.insert(u);
                    if (front.erase(key)) { folds -= e.length * e.angle; around -= e.length; }
                    else { front[key] = e.length * std::max(.02f, 1 - e.angle / 30); folds += e.length * e.angle; around += e.length; }
                }
                if (order.size() > corners.size()) break;  // closed around a point: this is a patch of skin
                if (order.size() >= 12 && folds / around > score) { score = folds / around; kept = order.size(); }
                const Side* next = nullptr;
                float most = -1;
                for (const auto& [key, value] : front) if (const auto& e = sides[key]; e.tri[1] != ~0u && value > most) { most = value; next = &e; }
                if (!next) break;
                t = in.count(next->tri[0]) ? next->tri[1] : next->tri[0];
            }
            if (score < 15) continue;
            order.resize(kept);
            // Gives back the ends that ran out over flat skin.
            for (bool changed = true; changed && order.size() > 12;) {
                changed = false;
                const std::set<u32> now(order.begin(), order.end());
                std::map<Pair, int> uses;
                for (u32 t : order) for (int k = 0; k < 3; ++k) { const u32 u = corner(t, k), v = corner(t, (k + 1) % 3); ++uses[{std::min(u, v), std::max(u, v)}]; }
                folds = around = 0;
                for (const auto& [key, n] : uses) if (n == 1) { folds += sides[key].length * sides[key].angle; around += sides[key].length; }
                for (size_t i = order.size(); i-- > 0 && !changed;) {
                    float f = folds, a = around;
                    int shared = 0;
                    for (int k = 0; k < 3; ++k) {
                        const u32 u = corner(order[i], k), v = corner(order[i], (k + 1) % 3);
                        const Pair key{std::min(u, v), std::max(u, v)};
                        const auto& e = sides[key];
                        const float sign = uses[key] == 1 ? -1.f : 1.f;
                        shared += uses[key] > 1;
                        f += sign * e.length * e.angle; a += sign * e.length;
                    }
                    if (shared == 1 && f / a > folds / around) { order.erase(order.begin() + i); changed = true; }
                }
            }
            Box box;
            for (u32 t : order) { tried.insert(t); for (int k = 0; k < 3; ++k) Add(box, place(corner(t, k))); }
            const float3 center = (box.low + box.high) * .5f, size = box.high - box.low;
            const char* name = side(center);
            if (!name || *name != 'e' || size.x < 1.2f || size.x > 4.5f || size.x < 1.2f * size.z) continue;
            if (auto& b = best[name]; score > b.first) b = {score, order};
        }
        for (const auto& [name, entry] : best) {
            const std::set<u32> cap(entry.second.begin(), entry.second.end());
            std::vector<Edge> edges;
            for (const auto& [key, e] : sides) if (cap.count(e.tri[0]) != cap.count(e.tri[1])) edges.push_back({place(key.first), place(key.second)});
            Opening o{name, "cap"};
            Finish(o, edges);
            for (size_t i = 0; i < s.tri.size(); ++i) if (s.Has(i) && cap.count(s.tri[i])) o.inside.push_back(u32(i));
            keep(std::move(o));
        }
    }

    // 3. Closed lips: the skin that looks away from the front, or stands behind the other lip.
    if (mouth) {
        std::vector<u8> hidden(s.tri.size());
        Rows(s.h, [&](int y) {
            for (size_t i = size_t(y) * s.w; i < size_t(y + 1) * s.w; ++i) {
                if (!s.Has(i)) continue;
                const float3 p = s.Position(i);
                const char* where = side(p);
                if (!where || *where != 'm') continue;
                const float3 n = s.Normal(i);
                float3 hit, normal;
                hidden[i] = n.y < .03f || s.rays.Ray(p + n * .004f, {0, 1, 0}, 3, &hit, &normal);
            }
        });
        std::vector<int> labels;
        const int count = Components(hidden, s.w, s.h, labels);
        std::vector<Box> boxes(count + 1);
        for (size_t i = 0; i < labels.size(); ++i) if (labels[i]) Add(boxes[labels[i]], s.Position(i));
        int best = 0;
        float width = 2;
        for (int l = 1; l <= count; ++l) {
            const float3 size = boxes[l].high - boxes[l].low;
            if (size.x > width && std::abs(boxes[l].low.x + boxes[l].high.x) < 3) { width = size.x; best = l; }
        }
        const auto known = std::ranges::find_if(out, [](const Opening& o) { return o.name == "mouth"; });
        if (best && known == out.end()) {
            Opening o{"mouth", "contact"};
            for (size_t i = 0; i < labels.size(); ++i) if ((hidden[i] = labels[i] == best)) o.inside.push_back(u32(i));
            FinishTexels(s, o, hidden);
            keep(std::move(o));
        } else if (best) {
            for (size_t i = 0; i < labels.size(); ++i) if (labels[i] == best) known->inside.push_back(u32(i));
        }
    }
    return out;
}

Image RimDistance(const Surface& s, const Opening& o, float reach) {
    Image out(s.w, s.h, 1, reach);
    const float3 low = o.center - o.size * .5f - float3{reach, reach, reach}, high = o.center + o.size * .5f + float3{reach, reach, reach};
    Rows(s.h, [&](int y) {
        for (size_t i = size_t(y) * s.w; i < size_t(y + 1) * s.w; ++i) {
            if (!s.Has(i)) continue;
            const float3 p = s.Position(i);
            if (p.x < low.x || p.y < low.y || p.z < low.z || p.x > high.x || p.y > high.y || p.z > high.z) continue;
            float best = reach * reach;
            for (const float3& r : o.rim) { const float3 d = p - r; best = std::min(best, Dot(d, d)); }
            out.v[i] = std::sqrt(best);
        }
    });
    for (u32 i : o.inside) out.v[i] = -std::abs(out.v[i]);
    return out;
}

}  // namespace sx::skin
