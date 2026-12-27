//@category Surfaces PBR
//@name Occlusion physique du relief
//@outputs R occlusion, 1 = dégagé
//@input Hauteur
//@halo full
//@param tileCm float2 200 200 0.01 1000000 "Taille de la matière (cm)"
//@param depthMm float 12 0 100000 "Profondeur du relief (mm)"
//@param component enum 0 "Rouge|Vert|Bleu|Alpha|Luminance" "Composante"
//@param radiusMm float 40 0.01 10000 "Rayon (mm)"
//@param strength float 1 0 4 "Force"
//@param directions int 8 4 16 "Directions"
//@param steps int 6 2 16 "Pas"
// Share of the sky seen from the bottom of the relief: horizons at their real slope (depth in mm, distance in mm).
#include "surface_common.hlsli"
float at(float2 uv) { return sxPick(InputUV(0, frac(uv)), component); }
float4 Effect(EffectContext ctx)
{
    float h = sxPick(Input(0, ctx.px), component);
    float2 tileMm = tileCm * 10;
    float texelMm = max(tileMm.x * ctx.texel.x, tileMm.y * ctx.texel.y);
    float reach = max(radiusMm, 1.5 * texelMm);
    float turn = Hash12(float2(ctx.px & 63)) * 6.2831853, sum = 0;
    for (int d = 0; d < directions; ++d)
    {
        float angle = turn / directions + 6.2831853 * d / directions;
        float2 way = float2(cos(angle), sin(angle));
        float horizon = 0;
        for (int s = 1; s <= steps; ++s)
        {
            float mm = max(reach * pow(s / float(steps), 1.7), texelMm * s);
            float rise = (at(ctx.uv + way * mm / tileMm) - h) * depthMm;
            float fall = saturate(1.25 - mm / reach);
            horizon = max(horizon, rise / sqrt(rise * rise + mm * mm + 1e-9) * fall);
        }
        sum += horizon * horizon * lerp(1, 1 / max(horizon, 1e-3), .5);
    }
    return float4(saturate(1 - strength * sum / directions).xxx, 1);
}
