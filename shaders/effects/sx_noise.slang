//@category Surfaces PBR
//@name Bruit en centimètres
//@outputs R bruit de 0 à 1
//@generator
//@param tileCm float2 200 200 0.01 1000000 "Taille de la matière (cm)"
//@param sizeCm float 20 0.01 100000 "Taille des formes (cm)"
//@param stretch float 1 0.02 50 "Largeur / hauteur"
//@param octaves int 5 1 10 "Octaves"
//@param gain float 0.55 0.05 0.95 "Persistance"
//@param ridge float 0 0 1 "Crêtes"
//@param contrast float 1.6 0.1 16 "Contraste"
//@param seed int 12 0 4096 "Graine"
#include "surface_common.hlsli"

float4 Effect(EffectContext ctx)
{
    float n = sxFbm(ctx.uv, sxCells(tileCm, float2(sizeCm * stretch, sizeCm)), octaves, gain, ridge, uint(seed), ctx.texel);
    return float4(saturate((n - .5) * contrast + .5).xxx, 1);
}
