//@category Surfaces PBR
//@name Arêtes, creux et pente du relief
//@outputs R arêtes, V creux, B pente
//@input Hauteur
//@halo full
//@param tileCm float2 200 200 0.01 1000000 "Taille de la matière (cm)"
//@param depthMm float 12 0 100000 "Profondeur du relief (mm)"
//@param component enum 0 "Rouge|Vert|Bleu|Alpha|Luminance" "Composante"
//@param radiusMm float 6 0.01 10000 "Rayon (mm)"
//@param edges float 1 0 16 "Force des arêtes"
//@param cavities float 1 0 16 "Force des creux"
// Red: raised edges (wear). Green: hollows (dirt). Blue: slope, 1 at 45 degrees and more.
#include "surface_common.hlsli"
float at(float2 uv) { return sxPick(InputUV(0, frac(uv)), component); }
float4 Effect(EffectContext ctx)
{
    float h = sxPick(Input(0, ctx.px), component);
    float2 tileMm = tileCm * 10;
    float texelMm = max(tileMm.x * ctx.texel.x, tileMm.y * ctx.texel.y);
    float reach = max(radiusMm, texelMm), mean = 0, total = 0;
    for (int ring = 1; ring <= 3; ++ring) for (int i = 0; i < 12; ++i)
    {
        float angle = 6.2831853 * (i + .33 * ring) / 12, w = 1.0 / ring;
        mean += w * at(ctx.uv + float2(cos(angle), sin(angle)) * reach * ring / 3 / tileMm);
        total += w;
    }
    float over = (h - mean / total) * depthMm / reach;
    float2 step = max(texelMm.xx, .15 * reach) / tileMm;
    float2 slope = float2(at(ctx.uv + float2(step.x, 0)) - at(ctx.uv - float2(step.x, 0)),
                          at(ctx.uv + float2(0, step.y)) - at(ctx.uv - float2(0, step.y))) * depthMm / (2 * step * tileMm);
    return float4(saturate(over * 4 * edges), saturate(-over * 4 * cavities), saturate(length(slope)), 1);
}
