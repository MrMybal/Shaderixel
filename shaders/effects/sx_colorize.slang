//@category Surfaces PBR
//@name Coloriser un masque
//@outputs RVB couleur linéaire
//@input Valeur
//@input Identité (facultatif)
//@halo 0
//@param component enum 0 "Rouge|Vert|Bleu|Alpha|Luminance" "Composante"
//@param colorA color 0.05 0.045 0.04 1 "Couleur à 0"
//@param colorB color 0.22 0.2 0.18 1 "Couleur au milieu"
//@param colorC color 0.45 0.42 0.38 1 "Couleur à 1"
//@param middle float 0.5 0.01 0.99 "Position du milieu"
//@param idComponent enum 2 "Rouge|Vert|Bleu|Alpha|Luminance" "Composante de l'identité"
//@param hueVariation float 0 0 1 "Teinte par élément"
//@param saturationVariation float 0 0 1 "Saturation par élément"
//@param valueVariation float 0 0 1 "Clarté par élément"
#include "surface_common.hlsli"
float4 Effect(EffectContext ctx)
{
    float v = saturate(sxPick(Input(0, ctx.px), component));
    float3 c = v < middle ? lerp(colorA.rgb, colorB.rgb, v / middle) : lerp(colorB.rgb, colorC.rgb, (v - middle) / (1 - middle));
    if (HasInput(1))
    {
        float id = sxPick(Input(1, ctx.px), idComponent);
        uint key = uint(round(saturate(id) * 65535));
        float3 r = float3(sxHash(int2(key, 0), int2(65536, 3), 7u), sxHash(int2(key, 1), int2(65536, 3), 7u), sxHash(int2(key, 2), int2(65536, 3), 7u)) - .5;
        float3 hsv = RGBToHSV(max(c, 0));
        hsv.x = frac(hsv.x + r.x * .25 * hueVariation + 1);
        hsv.y = saturate(hsv.y * (1 + 1.6 * r.y * saturationVariation));
        c = HSVToRGB(hsv) * (1 + 1.6 * r.z * valueVariation);
    }
    return float4(max(c, 0), 1);
}
