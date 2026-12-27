//@category Surfaces PBR
//@name Ardoises et tuiles
//@outputs R hauteur, V ardoise (1) ou écart (0), B identité. Second jeu : R distance au bord, V grain, B seconde identité
//@generator
//@param tileCm float2 200 200 0.01 1000000 "Taille de la matière (cm)"
//@param depthMm float 12 0.001 100000 "Profondeur du relief (mm)"
//@group Pose
//@param shape enum 0 "Droite|Écaille|Ogive|Coins coupés" "Forme du bas"
//@param widthCm float 22 0.1 1000 "Largeur (cm)"
//@param exposedCm float 12 0.1 1000 "Pureau (cm)"
//@param gapMm float 3 0 200 "Écart (mm)"
//@param widthVariation float 0.15 0 1 "Largeurs irrégulières"
//@param slip float 0.08 0 1 "Poses inégales"
//@param seed int 12 0 4096 "Graine"
//@group Relief
//@param thickness float 0.6 0 1 "Épaisseur"
//@param variation float 0.2 0 1 "Hauteurs inégales"
//@param edgeMm float 1.5 0 100 "Bords irréguliers (mm)"
//@param edgeSizeCm float 2 0.1 100 "Taille des irrégularités (cm)"
//@param grainMm float 0.6 0 1000 "Grain (mm)"
//@param grainSizeCm float 3 0.01 100 "Taille du grain (cm)"
//@param packing enum 0 "Hauteur, élément, identité|Bord, grain, seconde identité" "Sorties R, V, B"
#include "surface_common.hlsli"

float4 Effect(EffectContext ctx)
{
    float2 pos = ctx.uv * tileCm;
    float2 texelCm = tileCm * ctx.texel;
    float aa = max(texelCm.x, texelCm.y);
    int rows = max(1, int(round(tileCm.y / exposedCm / 2))) * 2;
    int columns = max(1, int(round(tileCm.x / widthCm)));
    float w = tileCm.x / columns, h = tileCm.y / rows;
    float edge = (sxFbm(ctx.uv, sxCells(tileCm, edgeSizeCm.xx), 4, .55, 0, uint(seed) + 41u, ctx.texel) - .5) * .2 * edgeMm;
    float grain = sxFbm(ctx.uv, sxCells(tileCm, float2(grainSizeCm * .5, grainSizeCm * 2)), 5, .55, .2, uint(seed) + 53u, ctx.texel);
    int base = int(floor(pos.y / h));
    // From the course on top (its tails hang the lowest) down to the one beneath: the first that covers wins.
    float height = 0, mask = 0, id = 0, id2 = 0, side = 0;
    int2 cells = int2(columns, rows);
    for (int j = base - 1; j <= base + 1; ++j)
    {
        int r = sxWrap(j, rows);
        float shift = (r & 1) ? .5 * w : 0;
        int k = int(floor((pos.x - shift) / w));
        for (int turn = 0; turn < 2; ++turn)
        {
            float a = (k + (sxHash(int2(k, r), cells, uint(seed) + 11u) - .5) * .6 * widthVariation) * w + shift;
            float b = (k + 1 + (sxHash(int2(k + 1, r), cells, uint(seed) + 11u) - .5) * .6 * widthVariation) * w + shift;
            if (pos.x < a) { --k; continue; }
            if (pos.x >= b) { ++k; continue; }
            break;
        }
        float left = (k + (sxHash(int2(k, r), cells, uint(seed) + 11u) - .5) * .6 * widthVariation) * w + shift;
        float right = (k + 1 + (sxHash(int2(k + 1, r), cells, uint(seed) + 11u) - .5) * .6 * widthVariation) * w + shift;
        float n = sxHash(int2(k, r), cells, uint(seed) + 3u), m = sxHash(int2(k, r), cells, uint(seed) + 71u);
        float tail = (j + 1) * h + (m - .5) * slip * h;  // lower edge of this course
        float x = (pos.x - .5 * (left + right)) / max(.5 * (right - left), 1e-4);
        float cut = shape == 1 ? .5 * h * (1 - sqrt(saturate(1 - x * x))) :
                    shape == 2 ? .6 * h * x * x * abs(x) : shape == 3 ? max(0, abs(x) - .6) * 1.2 * h : 0;
        float below = tail - cut - pos.y + edge;
        float lateral = min(pos.x - left, right - pos.x) - .05 * gapMm + .5 * edge;
        float inside = min(below, lateral);
        if (below <= -.5 * aa) continue;
        // Raised at its tail, sliding under the next course at its head.
        float up = saturate(1 - (tail - pos.y) / (2 * h));
        float share = saturate(grainMm / max(depthMm, 1e-4));
        float z = saturate(1 - thickness * (1 - up) - .4 * variation * n * up - share * (1 - grain));
        float cover = saturate(inside / aa + .5);
        height = lerp(saturate(z - .5 * thickness), z, cover);
        mask = cover;
        id = n;
        id2 = m;
        side = saturate(inside / max(.5 * min(w, h), 1e-4));
        break;
    }
    return packing == 1 ? float4(side, grain, id2, 1) : float4(height, mask, id, 1);
}
