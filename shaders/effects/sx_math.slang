//@category Surfaces PBR
//@name Calcul entre deux masques
//@outputs R résultat
//@input A
//@input B
//@halo 0
//@param operation enum 0 "Ajouter|Soustraire|Multiplier|Minimum|Maximum|Écran|Superposer|Différence|Moyenne pondérée|Détail" "Opération"
//@param componentA enum 0 "Rouge|Vert|Bleu|Alpha|Luminance" "Composante de A"
//@param componentB enum 0 "Rouge|Vert|Bleu|Alpha|Luminance" "Composante de B"
//@param amount float 1 -4 4 "Force de B"
//@param limit bool 1 "Limiter entre 0 et 1"
#include "surface_common.hlsli"
float4 Effect(EffectContext ctx)
{
    float a = sxPick(Input(0, ctx.px), componentA), b = sxPick(Input(1, ctx.px), componentB), v = a;
    switch (operation)
    {
        case 0: v = a + b * amount; break;
        case 1: v = a - b * amount; break;
        case 2: v = lerp(a, a * b, amount); break;
        case 3: v = lerp(a, min(a, b), amount); break;
        case 4: v = lerp(a, max(a, b), amount); break;
        case 5: v = 1 - (1 - a) * (1 - saturate(b * amount)); break;
        case 6: v = lerp(a, a < .5 ? 2 * a * b : 1 - 2 * (1 - a) * (1 - b), amount); break;
        case 7: v = lerp(a, abs(a - b), amount); break;
        case 8: v = lerp(a, b, saturate(amount)); break;
        case 9: v = a + (b - .5) * amount; break;  // B around its middle: adds relief without raising the mean
    }
    return float4((limit ? saturate(v) : v).xxx, 1);
}
