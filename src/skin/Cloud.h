#pragma once
// Values averaged in space, not in the texture: both sides of a seam read the same ones.
#include "skin/Surface.h"

#include <array>
#include <functional>

namespace sx::skin {

template <int N>
class Cloud {
public:
    using Value = std::array<float, N>;  // the last one is the weight

    // Adds up the texels falling in small cubes. sample(i, value) fills weighted values, or returns false.
    struct Points { float cell = 0; std::vector<float3> pos; std::vector<Value> value; };
    static Points Gather(const Surface& s, float cell, const std::function<bool(size_t, Value&)>& sample) {
        constexpr size_t parts = 64;
        const size_t count = s.tri.size(), step = (count + parts - 1) / parts;
        struct Part { Table table; std::vector<float3> pos; std::vector<Value> value; };
        std::vector<Part> all(parts);
        Parallel(parts, 1, [&](size_t a, size_t b) {
            for (size_t p = a; p < b; ++p) for (size_t i = p * step; i < std::min(count, (p + 1) * step); ++i) {
                Value v;
                if (!s.Has(i) || !sample(i, v) || !(v[N - 1] > 0)) continue;
                const float3 at = s.Position(i);
                Add(all[p].table, all[p].pos, all[p].value, Key(at * (1 / cell)), at * v[N - 1], v);
            }
        });
        Table table;
        Points out;
        out.cell = cell;
        for (auto& p : all) for (size_t k = 0; k < p.pos.size(); ++k) Add(table, out.pos, out.value, p.table.keys[k], p.pos[k], p.value[k]);
        for (size_t k = 0; k < out.pos.size(); ++k) out.pos[k] = out.pos[k] * (1 / out.value[k][N - 1]);
        return out;
    }

    // One value per node of a grid of step `size`, read back between its eight nodes.
    Cloud(const Points& points, float size) : scale(1 / size) {
        for (size_t k = 0; k < points.pos.size(); ++k) {
            int cell[3];
            float f[3];
            Split(points.pos[k], cell, f);
            for (int n = 0; n < 8; ++n) {
                const float w = Weight(f, n);
                if (w <= 0) continue;
                Value v = points.value[k];
                for (float& x : v) x *= w;
                const size_t at = table.Find(Pack(cell[0] + (n & 1), cell[1] + (n >> 1 & 1), cell[2] + (n >> 2)), true);
                if (at == nodes.size()) nodes.push_back(v);
                else for (int j = 0; j < N; ++j) nodes[at][j] += v[j];
            }
        }
    }
    Value At(float3 p) const {
        Value out{};
        int cell[3];
        float f[3];
        Split(p, cell, f);
        for (int n = 0; n < 8; ++n) {
            const float w = Weight(f, n);
            const size_t at = w > 0 ? const_cast<Table&>(table).Find(Pack(cell[0] + (n & 1), cell[1] + (n >> 1 & 1), cell[2] + (n >> 2)), false) : ~size_t(0);
            if (at != ~size_t(0)) for (int j = 0; j < N; ++j) out[j] += nodes[at][j] * w;
        }
        return out;
    }

private:
    struct Table {
        std::vector<u64> keys;     // in order of arrival
        std::vector<u32> slots;    // open addressing, index + 1
        size_t Find(u64 key, bool insert) {
            if (slots.empty() || (insert && keys.size() * 2 >= slots.size())) {
                if (!insert) return ~size_t(0);
                slots.assign(std::max<size_t>(1024, slots.size() * 4), 0);
                for (size_t k = 0; k < keys.size(); ++k) { size_t i = Hash(keys[k]) & (slots.size() - 1); while (slots[i]) i = (i + 1) & (slots.size() - 1); slots[i] = u32(k + 1); }
            }
            for (size_t i = Hash(key) & (slots.size() - 1);; i = (i + 1) & (slots.size() - 1)) {
                if (!slots[i]) {
                    if (!insert) return ~size_t(0);
                    keys.push_back(key);
                    slots[i] = u32(keys.size());
                    return keys.size() - 1;
                }
                if (keys[slots[i] - 1] == key) return slots[i] - 1;
            }
        }
        static size_t Hash(u64 x) { x ^= x >> 31; x *= 0x9E3779B97F4A7C15ull; x ^= x >> 29; return size_t(x); }
    };
    static u64 Pack(int x, int y, int z) { return u64(x + (1 << 20)) << 42 | u64(y + (1 << 20)) << 21 | u64(z + (1 << 20)); }
    static u64 Key(float3 p) { return Pack(int(std::floor(p.x)), int(std::floor(p.y)), int(std::floor(p.z))); }
    static void Add(Table& table, std::vector<float3>& pos, std::vector<Value>& value, u64 key, float3 p, const Value& v) {
        const size_t at = table.Find(key, true);
        if (at == pos.size()) { pos.push_back(p); value.push_back(v); return; }
        pos[at] = pos[at] + p;
        for (int j = 0; j < N; ++j) value[at][j] += v[j];
    }
    void Split(float3 p, int* cell, float* f) const {
        const float q[3] = {p.x * scale, p.y * scale, p.z * scale};
        for (int k = 0; k < 3; ++k) { const float lower = std::floor(q[k]); cell[k] = int(lower); f[k] = q[k] - lower; f[k] = f[k] * f[k] * (3 - 2 * f[k]); }
    }
    static float Weight(const float* f, int n) { return (n & 1 ? f[0] : 1 - f[0]) * (n & 2 ? f[1] : 1 - f[1]) * (n & 4 ? f[2] : 1 - f[2]); }

    float scale;
    Table table;
    std::vector<Value> nodes;
};

}  // namespace sx::skin
