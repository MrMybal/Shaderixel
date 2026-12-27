//@category Surfaces PBR
//@name Cellules, moellons et craquelures
//@outputs R hauteur, V cellule (1) ou joint (0), B identité. Second jeu : R distance au bord, V grain, B seconde identité
//@generator
//@param tileCm float2 200 200 0.01 1000000 "Taille de la matière (cm)"
//@param depthMm float 12 0.001 100000 "Profondeur du relief (mm)"
//@param sizeCm float 18 0.01 10000 "Taille des cellules (cm)"
//@param stretch float 1 0.1 10 "Largeur / hauteur"
//@param jointMm float 12 0 1000 "Joint (mm)"
//@param irregular float 0.8 0 1 "Irrégularité"
//@param bevelMm float 12 0 1000 "Arrondi du bord (mm)"
//@param edgeMm float 2 0 100 "Bords irréguliers (mm)"
//@param edgeSizeCm float 2 0.05 100 "Taille des irrégularités (cm)"
//@param jointDepth float 0.8 0 1 "Creux du joint"
//@param variation float 0.3 0 1 "Hauteurs inégales"
//@param grainMm float 1 0 1000 "Grain (mm)"
//@param grainSizeCm float 0.8 0.01 100 "Taille du grain (cm)"
//@param seed int 12 0 4096 "Graine"
//@param packing enum 0 "Hauteur, élément, identité|Bord, grain, seconde identité" "Sorties R, V, B"
#include "surface_common.hlsli"

float4 Effect(EffectContext ctx)
{
    int2 cells = sxCells(tileCm, float2(sizeCm * stretch, sizeCm));
    // Two rows at least: with a single cell the borders would meet themselves.
    cells = max(cells, int2(2, 2));
    float2 size = tileCm / float2(cells);
    float2 p = ctx.uv * float2(cells);
    int2 base = int2(floor(p));
    float2 texelCm = tileCm * ctx.texel;
    float aa = max(texelCm.x, texelCm.y);
    int2 best = base;
    float2 toBest = 0;
    float near = 1e9;
    for (int j = -1; j <= 1; ++j) for (int i = -1; i <= 1; ++i)
    {
        int2 c = base + int2(i, j);
        float2 site = float2(c) + .5 + (float2(sxHash(c, cells, uint(seed) + 11u), sxHash(c, cells, uint(seed) + 23u)) - .5) * irregular;
        float2 d = (site - p) * size;
        float q = dot(d, d);
        if (q < near) { near = q; best = c; toBest = d; }
    }
    // Exact distance to the border: the closest bisector with a neighbour.
    float border = 1e9;
    for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x)
    {
        if (x == 0 && y == 0) continue;
        int2 c = best + int2(x, y);
        float2 site = float2(c) + .5 + (float2(sxHash(c, cells, uint(seed) + 11u), sxHash(c, cells, uint(seed) + 23u)) - .5) * irregular;
        float2 d = (site - p) * size, away = d - toBest;
        float len = length(away);
        if (len > 1e-5) border = min(border, dot(.5 * (toBest + d), away / len));
    }
    float edge = (sxFbm(ctx.uv, sxCells(tileCm, edgeSizeCm.xx), 4, .55, 0, uint(seed) + 41u, ctx.texel) - .5) * .2 * edgeMm;
    float grain = sxFbm(ctx.uv, sxCells(tileCm, grainSizeCm.xx), 5, .6, 0, uint(seed) + 53u, ctx.texel);
    float inside = border - .05 * jointMm + edge;
    float mask = jointMm <= 0 ? 1 : saturate(inside / aa + .5);
    float id = sxHash(best, cells, uint(seed) + 3u), id2 = sxHash(best, cells, uint(seed) + 71u);
    if (packing == 1) return float4(saturate(inside / max(.5 * min(size.x, size.y), 1e-4)), grain, id2, 1);
    float share = saturate(grainMm / max(depthMm, 1e-4));
    float face = 1 - .6 * variation * id - share * (1 - grain);
    float joint = saturate(1 - jointDepth) * (1 - .5 * share) + .5 * share * (grain - .5);
    return float4(saturate(lerp(joint, max(face, joint), mask * sxBevel(inside, bevelMm * .1))), mask, id, 1);
}
