//@category Surfaces PBR
//@name Composante vers canal
//@outputs RVB valeur du canal
//@input Source
//@halo 0
//@param component enum 0 "Rouge|Vert|Bleu|Alpha|Luminance|Couleur" "Composante"
//@param low float 0 0 1 "Valeur à 0"
//@param high float 1 0 1 "Valeur à 1"
//@param invert bool 0 "Inverser"
//@param data bool 1 "Donnée (pas une couleur)"
// Writes a value of a node into a material channel: the exported map holds exactly low + (high - low) * value.
#include "surface_common.hlsli"
float4 Effect(EffectContext ctx)
{
    float4 c = Input(0, ctx.px);
    float3 v = component == 5 ? c.rgb : sxPick(c, component).xxx;
    if (component != 5 || data)
    {
        v = saturate(v);
        if (invert) v = 1 - v;
        v = low + (high - low) * v;
    }
    return float4(data ? SrgbToLinear(saturate(v)) : max(v, 0), 1);
}
