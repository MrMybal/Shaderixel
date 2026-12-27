//@category Surfaces PBR
//@name Égaliser (seuil = surface)
//@outputs R rang de la valeur : un seuil à 0,3 couvre 30 % de la surface
//@input Source
//@halo full
//@passes 3
//@param component enum 4 "Rouge|Vert|Bleu|Alpha|Luminance" "Composante"
// Rank of each value in the whole image, 0..1: half of the surface is under 0.5, a tenth under 0.1.
// Pass 0 keeps the value and finds the extremes, pass 1 writes the cumulative histogram (1024 entries) in the
// first pixels, pass 2 looks the value up. Both statistics read the same 256 x 256 jittered grid.
#include "surface_common.hlsli"
static const int kSide = 256, kBins = 1024;

int2 sampleAt(int i, int j, float2 size)
{
    float2 jitter = float2(sxHash(int2(i, j), int2(kSide, kSide), 5u), sxHash(int2(i, j), int2(kSide, kSide), 9u));
    return min(int2((float2(i, j) + jitter) / kSide * size), int2(size) - 1);
}
float value(int2 p) { return sxPick(Input(0, p), component); }
int2 slot(int k, float2 size) { return int2(k % int(size.x), k / int(size.x)); }

float4 Effect(EffectContext ctx)
{
    int index = ctx.px.x + ctx.px.y * int(ctx.size.x);
    if (ctx.pass == 0)
    {
        if (index > 0) return float4(0, 0, 0, 1);
        float lo = 1e9, hi = -1e9;
        for (int j = 0; j < kSide; ++j) for (int i = 0; i < kSide; ++i)
        {
            float v = value(sampleAt(i, j, ctx.size));
            lo = min(lo, v);
            hi = max(hi, v);
        }
        return float4(lo, hi, 0, 1);
    }
    if (ctx.pass == 1)
    {
        if (index >= kBins) return float4(0, 0, 0, 1);
        float2 range = Prev(int2(0, 0)).rg;
        float limit = lerp(range.x, range.y, index / float(kBins - 1));
        float under = 0;
        for (int j = 0; j < kSide; ++j) for (int i = 0; i < kSide; ++i)
        {
            float v = value(sampleAt(i, j, ctx.size));
            under += v < limit ? 1 : v == limit ? .5 : 0;
        }
        return float4(under / (kSide * kSide), range, 1);
    }
    float2 range = Prev(int2(0, 0)).gb;
    if (range.y - range.x < 1e-6) return float4(.5, .5, .5, 1);
    float t = saturate((value(ctx.px) - range.x) / (range.y - range.x)) * (kBins - 1);
    int k = min(int(t), kBins - 2);
    float rank = lerp(Prev(slot(k, ctx.size)).r, Prev(slot(k + 1, ctx.size)).r, t - k);
    return float4(saturate(rank).xxx, 1);
}
