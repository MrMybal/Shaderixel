//@category Surfaces PBR
//@name Maçonnerie
//@outputs R hauteur, V brique (1) ou joint (0), B identité de la brique. Second jeu : R distance au bord, V grain, B seconde identité
//@generator
//@param tileCm float2 200 200 0.01 1000000 "Taille de la matière (cm)"
//@param depthMm float 12 0.001 100000 "Profondeur du relief (mm)"
//@group Appareil
//@param bond enum 0 "Panneresse|Boutisse|Anglais|Flamand|Américain|Empilé|Tiers décalé" "Appareil"
//@param lengthCm float 22 0.1 1000 "Longueur (cm)"
//@param heightCm float 6.5 0.1 1000 "Hauteur (cm)"
//@param jointMm float 10 0 500 "Joint (mm)"
//@param lengthVariation float 0 0 1 "Longueurs irrégulières"
//@param courseVariation float 0 0 1 "Assises irrégulières"
//@param seed int 12 0 4096 "Graine"
//@group Arêtes
//@param edgeMm float 1.5 0 100 "Arêtes irrégulières (mm)"
//@param edgeSizeCm float 2 0.1 100 "Taille des irrégularités (cm)"
//@param cornerMm float 4 0 200 "Coins arrondis (mm)"
//@param bevelMm float 3 0 200 "Arrondi du bord (mm)"
//@group Relief
//@param jointDepth float 0.75 0 1 "Creux du joint"
//@param variation float 0.25 0 1 "Hauteurs inégales"
//@param tilt float 0.15 0 1 "Éléments inclinés"
//@param grainMm float 0.8 0 1000 "Grain (mm)"
//@param grainSizeCm float 0.6 0.01 100 "Taille du grain (cm)"
//@param packing enum 0 "Hauteur, élément, identité|Bord, grain, seconde identité" "Sorties R, V, B"
#include "surface_common.hlsli"

// Cuts of a course: x of the cut k (cm). `units` per repetition of the course pattern, `split` = first unit's share.
float cutAt(int k, int repeats, int units, float period, float split, float shift, int row, int rows, float shortest)
{
    int rep = int(floor(float(k) / units)), sub = k - rep * units;
    int count = max(1, repeats * units);
    float jitter = (sxHash(int2(k, row), int2(count, rows), uint(seed) + 11u) - .5) * .7 * lengthVariation * shortest;
    return (rep + (sub ? split : 0)) * period + shift + jitter;
}
float courseAt(int j, int rows, float h)
{
    return (j + (sxHash1(j, rows, uint(seed) + 29u) - .5) * .7 * courseVariation) * h;
}

float4 Effect(EffectContext ctx)
{
    float2 pos = ctx.uv * tileCm;
    float2 texelCm = tileCm * ctx.texel;
    float aa = max(texelCm.x, texelCm.y);
    int multiple = bond == 4 ? 6 : bond == 5 ? 1 : bond == 6 ? 3 : 2;
    int rows = max(1, int(round(tileCm.y / heightCm / multiple))) * multiple;
    float h = tileCm.y / rows;
    int row = int(floor(pos.y / h));
    if (pos.y < courseAt(row, rows, h)) --row;
    else if (pos.y >= courseAt(row + 1, rows, h)) ++row;
    float top = courseAt(row, rows, h), bottom = courseAt(row + 1, rows, h);
    int r = sxWrap(row, rows);

    // The course: whole units, headers (half units) or both in turn.
    bool headers = bond == 1 || (bond == 2 && (r & 1)) || (bond == 4 && r % 6 == 5);
    bool mixed = bond == 3;
    float unit = headers ? .5 * lengthCm : mixed ? 1.5 * lengthCm : lengthCm;
    int units = mixed ? 2 : 1;
    int stretchers = max(1, int(round(tileCm.x / lengthCm)));
    int repeats = headers ? 2 * stretchers : mixed ? max(1, int(round(tileCm.x / unit))) : stretchers;
    float period = tileCm.x / repeats;
    float split = mixed ? 2.0 / 3.0 : 1;
    float shift = 0;
    if (bond == 0 || bond == 1 || bond == 3) shift = (r & 1) ? .5 * period : 0;
    if (bond == 2) shift = (r & 1) ? .5 * period : 0;
    if (bond == 4) shift = headers ? .5 * period : ((r % 6) & 1) ? .5 * period : 0;
    if (bond == 6) shift = (r % 3) * period / 3;
    float shortest = mixed ? period / 3 : period;
    float local = (pos.x - shift) / period;
    int k = int(floor(local)) * units;
    if (mixed && local - floor(local) >= split) ++k;
    if (pos.x < cutAt(k, repeats, units, period, split, shift, r, rows, shortest)) --k;
    else if (pos.x >= cutAt(k + 1, repeats, units, period, split, shift, r, rows, shortest)) ++k;
    float left = cutAt(k, repeats, units, period, split, shift, r, rows, shortest);
    float right = cutAt(k + 1, repeats, units, period, split, shift, r, rows, shortest);

    int2 cell = int2(k, r), cells = int2(repeats * units, rows);
    float id = sxHash(cell, cells, uint(seed) + 3u), id2 = sxHash(cell, cells, uint(seed) + 71u);
    int2 edgeCells = sxCells(tileCm, edgeSizeCm.xx);
    float edge = (sxFbm(ctx.uv, edgeCells, 4, .55, 0, uint(seed) + 41u, ctx.texel) - .5) * 2 * edgeMm * .1;
    float2 side = float2(min(pos.x - left, right - pos.x), min(pos.y - top, bottom - pos.y)) - .05 * jointMm;
    float inside = sxCorner(side, max(cornerMm * .1, 1e-4)) + edge;
    float mask = jointMm <= 0 && edgeMm <= 0 ? 1 : saturate(inside / aa + .5);

    int2 grainCells = sxCells(tileCm, grainSizeCm.xx);
    float grain = sxFbm(ctx.uv, grainCells, 5, .6, 0, uint(seed) + 53u, ctx.texel);
    if (packing == 1) return float4(saturate(inside / max(.5 * min(right - left, bottom - top), 1e-4)), grain, id2, 1);

    float2 center = float2(pos.x - .5 * (left + right), pos.y - .5 * (top + bottom)) / max(float2(right - left, bottom - top), 1e-4);
    float2 lean = float2(id2, sxHash(cell, cells, uint(seed) + 89u)) - .5;
    float grainShare = saturate(grainMm / max(depthMm, 1e-4));
    float face = 1 - .5 * variation * id - .5 * tilt * (.5 + dot(center, lean)) - grainShare * (1 - grain);
    float joint = saturate(1 - jointDepth) * (1 - .5 * grainShare) + .5 * grainShare * (grain - .5);
    return float4(saturate(lerp(joint, max(face, joint), mask * sxBevel(inside, bevelMm * .1))), mask, id, 1);
}
