//@category Surfaces PBR
//@name Niveaux d'un masque
//@outputs R valeur
//@input Source
//@halo 0
//@param component enum 0 "Rouge|Vert|Bleu|Alpha|Luminance" "Composante"
//@param inLow float 0 -4 4 "Entrée basse"
//@param inHigh float 1 -4 4 "Entrée haute"
//@param gamma float 1 0.05 20 "Gamma"
//@param outLow float 0 -4 4 "Sortie basse"
//@param outHigh float 1 -4 4 "Sortie haute"
//@param limit bool 1 "Limiter entre 0 et 1"
#include "surface_common.hlsli"
float4 Effect(EffectContext ctx)
{
    float span = inHigh - inLow;
    float t = saturate((sxPick(Input(0, ctx.px), component) - inLow) / (abs(span) < 1e-6 ? 1e-6 : span));
    float v = lerp(outLow, outHigh, pow(t, 1 / gamma));
    return float4((limit ? saturate(v) : v).xxx, 1);
}
