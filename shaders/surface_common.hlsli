// Shared by the physical surface nodes (sx_*). Sizes are in centimetres or millimetres of the real material:
// the engine fills `tileCm` (width and height covered by the texture) and `depthMm` (depth of the relief from
// black to white) from the recipe. Every pattern repeats exactly over the tile.
#ifndef SX_SURFACE_COMMON
#define SX_SURFACE_COMMON

uint sxMix(uint v)
{
    v = v * 747796405u + 2891336453u;
    v = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    return (v >> 22u) ^ v;
}

// Position in the period, also for negative cells: Vulkan leaves the remainder of a negative number undefined.
int sxWrap(int cell, int period)
{
    int rest = abs(cell) % period;
    return cell < 0 && rest > 0 ? period - rest : rest;
}
int2 sxWrap(int2 cell, int2 period) { return int2(sxWrap(cell.x, period.x), sxWrap(cell.y, period.y)); }

// 0..1, the same on every graphics card.
float sxHash(int2 cell, int2 period, uint salt)
{
    cell = sxWrap(cell, period);
    return float(sxMix(uint(cell.x) + sxMix(uint(cell.y) + sxMix(salt))) & 0xffffffu) / 16777216.0;
}

float sxHash1(int i, int period, uint salt) { return sxHash(int2(i, 0), int2(max(period, 1), 1), salt); }

// How many cells of this size fit in the tile (a whole number, so that it repeats).
int2 sxCells(float2 tile, float2 cell) { return max(int2(1, 1), int2(round(tile / max(cell, 1e-4)))); }

float sxValue(float2 uv, int2 cells, uint salt)
{
    float2 p = uv * float2(cells);
    int2 i = int2(floor(p));
    float2 f = p - floor(p);
    f = f * f * f * (f * (f * 6 - 15) + 10);
    return lerp(lerp(sxHash(i, cells, salt), sxHash(i + int2(1, 0), cells, salt), f.x),
                lerp(sxHash(i + int2(0, 1), cells, salt), sxHash(i + int2(1, 1), cells, salt), f.x), f.y);
}

// Octaves narrower than two pixels fade out (no aliasing, whatever the resolution). 0..1, mean 0.5.
float sxFbm(float2 uv, int2 cells, int octaves, float gain, float ridge, uint salt, float2 texel)
{
    float sum = 0, total = 0, a = 1, weight = 1;
    for (int k = 0; k < octaves; ++k)
    {
        float px = 1.0 / max(float(cells.x) * texel.x, float(cells.y) * texel.y);
        float seen = saturate(px - 1.0);
        if (seen <= 0 && k > 0) break;
        float n = sxValue(uv + 0.137 * k, cells, salt + uint(k) * 101u);
        float r = 1 - abs(2 * n - 1);
        sum += a * lerp(0.5, lerp(n, r * r * weight, ridge), seen);
        total += a;
        weight = saturate(r * 1.65);
        a *= gain;
        cells *= 2;
    }
    return sum / max(total, 1e-6);
}

// Rounded profile of an element: 0 at its edge, 1 once `bevel` inside.
float sxBevel(float inside, float bevel)
{
    float t = 1 - saturate(inside / max(bevel, 1e-5));
    return sqrt(saturate(1 - t * t));
}

// Distance inside a rectangle from the distances to its sides (negative outside), corners rounded by `radius`.
float sxCorner(float2 d, float radius)
{
    float2 q = max(radius - d, 0);
    return (q.x > 0 && q.y > 0) ? radius - length(q) : min(d.x, d.y);
}

float sxPick(float4 c, int component)
{
    return component == 0 ? c.r : component == 1 ? c.g : component == 2 ? c.b : component == 3 ? c.a : Luma(c.rgb);
}

#endif
