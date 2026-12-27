//@category Surfaces PBR
//@name Coulures verticales
//@outputs R coulure, V présence, B identité
//@generator
//@param tileCm float2 200 200 0.01 1000000 "Taille de la matière (cm)"
//@param widthCm float 3 0.05 1000 "Largeur (cm)"
//@param lengthCm float 60 0.1 10000 "Longueur (cm)"
//@param density float 0.45 0 1 "Densité"
//@param wobble float 0.35 0 1 "Ondulation"
//@param fade float 0.7 0 1 "Fondu vers le bas"
//@param seed int 12 0 4096 "Graine"
#include "surface_common.hlsli"

float4 Effect(EffectContext ctx)
{
    int2 cells = sxCells(tileCm, float2(widthCm * 2, lengthCm));
    float2 texelCm = tileCm * ctx.texel;
    float v = 0, idBest = 0;
    for (int layer = 0; layer < 3; ++layer)
    {
        uint salt = uint(seed) + 131u * uint(layer);
        float2 uv = ctx.uv;
        uv.x += (sxFbm(ctx.uv, sxCells(tileCm, float2(widthCm * 8, lengthCm * .5)), 3, .5, 0, salt + 5u, ctx.texel) - .5) * wobble * 4 * widthCm / tileCm.x;
        float2 p = uv * float2(cells);
        int column = int(floor(p.x));
        for (int i = -1; i <= 1; ++i)
        {
            int c = column + i;
            float start = sxHash(int2(c, 0), int2(cells.x, 1), salt + 7u);
            float y = p.y - start;
            int run = int(floor(y));
            float along = y - run;
            int2 cell = int2(c, run);
            if (sxHash(cell, cells, salt + 11u) > density) continue;
            float width = widthCm * lerp(.25, 1, sxHash(cell, cells, salt + 17u));
            float reach = lerp(.35, 1, sxHash(cell, cells, salt + 19u));
            float x = abs(p.x - (c + .3 + .4 * sxHash(cell, cells, salt + 13u))) * tileCm.x / cells.x;
            float t = along / reach;
            if (t >= 1) continue;
            float side = .5 * width * (1 - .55 * t);
            float body = saturate((side - x) / max(.35 * width, texelCm.x) + .5);
            float s = body * lerp(1, 1 - t, fade) * smoothstep(0, .04, along) * smoothstep(1, .9, t);
            s *= lerp(.45, 1, sxHash(cell, cells, salt + 23u));
            if (s > v) { v = s; idBest = sxHash(cell, cells, salt + 29u); }
        }
    }
    return float4(v, v > 0 ? 1 : 0, idBest, 1);
}
