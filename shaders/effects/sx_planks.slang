//@category Surfaces PBR
//@name Planches et veinage
//@outputs R hauteur, V planche (1) ou écart (0), B identité. Second jeu : R distance au bord, V veinage, B seconde identité
//@generator
//@param tileCm float2 200 200 0.01 1000000 "Taille de la matière (cm)"
//@param depthMm float 6 0.001 100000 "Profondeur du relief (mm)"
//@group Pose
//@param vertical bool 0 "Planches verticales"
//@param widthCm float 14 0.1 1000 "Largeur (cm)"
//@param lengthCm float 200 0.1 10000 "Longueur (cm)"
//@param gapMm float 3 0 200 "Écart (mm)"
//@param bevelMm float 2 0 200 "Arrondi du bord (mm)"
//@param seed int 12 0 4096 "Graine"
//@group Veinage
//@param grainMm float 0.8 0 1000 "Relief du veinage (mm)"
//@param ringCm float 1.6 0.05 100 "Écart des veines (cm)"
//@param stretch float 14 1 100 "Allongement"
//@param figure float 0.6 0 1 "Ondulation"
//@param knots float 0.35 0 1 "Nœuds"
//@group Relief
//@param variation float 0.25 0 1 "Hauteurs inégales"
//@param packing enum 0 "Hauteur, élément, identité|Bord, veinage, seconde identité" "Sorties R, V, B"
#include "surface_common.hlsli"

float4 Effect(EffectContext ctx)
{
    float2 uv = vertical ? ctx.uv.yx : ctx.uv, tile = vertical ? tileCm.yx : tileCm, texel = vertical ? ctx.texel.yx : ctx.texel;
    float2 pos = uv * tile;
    float aa = max(tile.x * texel.x, tile.y * texel.y);
    int rows = max(1, int(round(tile.y / widthCm))), columns = max(1, int(round(tile.x / lengthCm)));
    float h = tile.y / rows, w = tile.x / columns;
    int row = clamp(int(floor(pos.y / h)), 0, rows - 1);
    float shift = sxHash1(row, rows, uint(seed) + 7u) * w;
    int k = int(floor((pos.x - shift) / w));
    int2 cell = int2(k, row), cells = int2(columns, rows);
    float id = sxHash(cell, cells, uint(seed) + 3u), id2 = sxHash(cell, cells, uint(seed) + 71u);
    float2 local = float2(pos.x - shift - k * w, pos.y - row * h);
    float2 side = min(local, float2(w, h) - local) - .05 * gapMm;
    float inside = min(side.x, side.y);
    float mask = gapMm <= 0 ? 1 : saturate(inside / aa + .5);

    // Growth rings cut lengthwise: stretched, wavy bands. Each plank has its own offset; the noise under them repeats.
    uint own = uint(seed) + sxMix(uint(row * 977 + sxWrap(k, columns))) % 4096u;
    int2 wave = sxCells(tile, float2(ringCm * stretch, ringCm * 2.5));
    float bend = (sxFbm(uv, wave, 3, .5, 0, own + 5u, texel) - .5) * 4 * figure;
    float2 knotCell = float2(w * .5, h);
    float2 kp = float2(local.x / knotCell.x, 0);
    int spot = int(floor(kp.x));
    float knot = 0;
    for (int i = -1; i <= 1; ++i)
    {
        int s = spot + i;
        if (s < 0 || s > 1) continue;
        float chance = sxHash1(s + 2 * k, 2 * columns, own + 17u);
        if (chance > knots) continue;
        float2 c = float2((s + .25 + .5 * sxHash1(s, 97, own + 19u)) * knotCell.x, (.25 + .5 * sxHash1(s, 97, own + 23u)) * h);
        float size = ringCm * (.35 + .7 * sxHash1(s, 97, own + 31u));
        float2 d = (local - c) / float2(size * 1.8, size);
        knot += exp(-dot(d, d));
    }
    float bandPx = ringCm / aa;
    float rings = local.y / ringCm + bend + 2.6 * knot + id * 7;
    float band = .5 + .5 * sin(6.2831853 * rings);
    float fibre = sxFbm(uv, sxCells(tile, float2(ringCm * stretch * .4, ringCm * .12)), 4, .6, 0, own + 37u, texel);
    float grain = saturate(lerp(.5, lerp(band * band, fibre, .45), saturate(bandPx * .5 - .5)) - .35 * saturate(knot * knot * 1.4));
    if (packing == 1) return float4(saturate(inside / max(.5 * min(w, h), 1e-4)), grain, id2, 1);
    float share = saturate(grainMm / max(depthMm, 1e-4));
    float face = 1 - .5 * variation * id - share * (1 - grain);
    return float4(saturate(face * mask * sxBevel(inside, bevelMm * .1)), mask, id, 1);
}
