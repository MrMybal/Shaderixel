//@category Surfaces PBR
//@name Mélange par masque
//@outputs RVB mélange
//@input Fond
//@input Couche
//@input Masque
//@halo 0
//@param component enum 0 "Rouge|Vert|Bleu|Alpha|Luminance" "Composante du masque"
//@param opacity float 1 0 1 "Opacité"
//@param invert bool 0 "Inverser le masque"
#include "surface_common.hlsli"
float4 Effect(EffectContext ctx)
{
    float m = saturate(sxPick(Input(2, ctx.px), component));
    return lerp(Input(0, ctx.px), Input(1, ctx.px), (invert ? 1 - m : m) * opacity);
}
