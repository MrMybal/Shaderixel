//@category Surfaces PBR
//@name Couverture, éclats et écaillage
//@outputs R couvert, V bordure, B profondeur dans la zone couverte
//@input Champ égalisé
//@halo full
//@param coverage float 0.3 0 1 "Surface couverte"
//@param softness float 0.02 0 1 "Transition"
//@param edge float 0.06 0 1 "Bordure"
//@param invert bool 0 "Inverser"
//@param component enum 0 "Rouge|Vert|Bleu|Alpha|Luminance" "Composante"
// Behind an equalized field, `coverage` is exactly the share of the surface that is covered.
// Red: covered. Green: border of the covered areas. Blue: depth inside them.
#include "surface_common.hlsli"
float4 Effect(EffectContext ctx)
{
    float v = sxPick(Input(0, ctx.px), component);
    if (invert) v = 1 - v;
    float2 slope = .5 * float2(sxPick(Input(0, ctx.px + int2(1, 0)), component) - sxPick(Input(0, ctx.px - int2(1, 0)), component),
                               sxPick(Input(0, ctx.px + int2(0, 1)), component) - sxPick(Input(0, ctx.px - int2(0, 1)), component));
    float w = max(.5 * softness, max(length(slope) * .5, 1e-5));
    float d = coverage - v;
    float covered = coverage <= 0 ? 0 : coverage >= 1 ? 1 : saturate(.5 + .5 * d / w);
    float border = edge <= 0 || coverage <= 0 || coverage >= 1 ? 0 : saturate(1 - abs(d) / edge);
    return float4(covered, border * border * (3 - 2 * border), saturate(d / max(coverage, 1e-5)), 1);
}
