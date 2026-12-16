// Coordinates are clamped to texel centres individually at both levels.
// Coarser levels are stacked vertically, next to the full-resolution tile.
float4 TileLevel(float2 origin, float2 uv, float extent, float size, float2 invAtlas)
{
    float2 mip = size >= extent ? float2(0,0) : float2(extent, extent - 2.0 * size);
    float2 pixel = clamp(uv * size, 0.5, size - 0.5);
    return gDecalAtlas.SampleLevel(sLinearClamp, (origin + mip + pixel) * invAtlas, 0);
}

float4 DecalMap(float tile, float cols, float2 uv, float2 invAtlas, float extent, float lod)
{
    float row = floor(tile / cols);
    float2 origin = float2(1.5 * (tile - cols * row), row) * extent;
    float level = clamp(lod, 0.0, log2(extent));
    float size = round(extent * exp2(-floor(level)));
    float4 a = TileLevel(origin, uv, extent, size, invAtlas);
    if (frac(level) < 0.001 || size <= 1.0) return a;
    return lerp(a, TileLevel(origin, uv, extent, size * 0.5, invAtlas), frac(level));
}

float MaterialHeight(float2 uv)
{
    if (!(gFlags & 512)) return Data(gHeight, uv, 0.5).r;
    return (gFlags & 1024) ? gHeight.SampleLevel(sLinearWrap, uv, 0).r : gHeight.SampleLevel(sLinearClamp, uv, 0).r;
}

float2 PomUV(float2 uv, float3 eye, float2 dx, float2 dy, float3 px, float3 py,
             float4 settings, float cols, float2 span, float extent, out float visibility, out float travel)
{
    travel = 0;
    visibility = 1;
    float scale = settings.x, minSteps = settings.y, maxSteps = settings.z;
    float2 textureSize = float2(extent, extent);
    float lastMip = log2(extent);
    if (settings.w < 0) {
        uint sw, sh;
        gHeight.GetDimensions(sw, sh);
        textureSize = float2(sw, sh);
        lastMip = 0.0;
    }
    // The same partial derivatives work for mesh UVs and a decal projector.
    // Reconstruct the UV frame before doing any divergent texture fetches.
    float det = dx.x * dy.y - dx.y * dy.x;
    float3 tangent = (px * dy.y - py * dx.y) * sign(det);
    float3 bitangent = (py * dx.x - px * dy.x) * sign(det);
    float3 plane = cross(px, py);
    float3 lengths = float3(dot(tangent,tangent), dot(bitangent,bitangent), dot(plane,plane));
    if (min(lengths.x, min(lengths.y, lengths.z)) < 1e-28 || scale <= 0.0) return uv;
    float3 view = float3(dot(tangent, eye), dot(bitangent, eye), abs(dot(plane, eye))) * rsqrt(lengths);
    float cosine = saturate(view.z);
    float2 ray = view.xy * (scale * smoothstep(0.01, 0.095, cosine) / max(cosine, 0.095));
    float excursion = length(ray);
    ray *= min(1.0, 0.125 / max(excursion, 1e-6));
    float footprint = max(length(dx), length(dy));
    float pixels = length(ray) / max(footprint, 1e-6);
    float metric = sqrt(length(plane)/max(abs(det),1e-14));
    float pathScale = metric * scale * smoothstep(.01,.095,cosine)/max(cosine,.095);
    if (pixels <= 0.25) {
        float h = settings.w < 0 ? MaterialHeight(uv) : DecalMap(settings.w,cols,uv,span,extent,0).r;
        travel = (.5-h)*pathScale;
        #ifdef SX_RAY_HIT
        return uv;
#else
        if (gRelief.w<=0) return uv;
#endif
    }
    ray *= smoothstep(0.25, 1.25, pixels);
    // Centre the relief on middle grey. Bound the ray before traversal so a
    // projected decal cannot sample a neighbouring atlas cell or wrap its UVs.
    float2 room = max(min(uv, 1.0 - uv) - footprint * 0.5, 0.0);
    float2 guard = room / max(abs(ray) * 0.5, 1e-6);
    if (settings.w >= 0 || !(gFlags & 1024)) ray *= saturate(min(guard.x, guard.y));
    // Use the same height footprint for the entire ray. When the budget would
    // skip texels, filter the height field rather than skipping narrow crests.
    float traceTexels = length(ray * textureSize);
    float pixelTexels = max(length(dx * textureSize), length(dy * textureSize));
    float filterWidth = max(1.0, max(pixelTexels, 1.5 * traceTexels / maxSteps));
    float traceMip = min(lastMip, log2(filterWidth));
    int steps = (int)ceil(clamp(1.5 * traceTexels / filterWidth, minSteps, maxSteps));
    float invSteps = rcp((float)steps);
    float2 start = uv + 0.5 * ray;
    float lo = 0.0, hi = 1.0;
    float below = 0.0, above = 1.0;
    [loop] for (int k = 0; k <= steps; ++k)
    {
        float t = (float)k * invSteps;
        float2 at = start - ray * t;
        float h = settings.w < 0 ? MaterialHeight(at) : DecalMap(settings.w, cols, at, span, extent, traceMip).r;
        float delta = t + h - 1.0;
        if (delta >= 0.0 || k == steps) { hi = t; above = delta; break; }
        lo = t;
        below = delta;
    }
    // Safeguarded secant for steep edges, with bisection if the bracket stalls.
    // Terminate when either the contact residual or projected interval is tiny.
    [loop] for (int r = 0; r < 5; ++r)
    {
        if (hi - lo <= 0.04 / max(pixels, 1.0) || min(-below, above) < 1e-5) break;
        float ratio = clamp(-below / max(above - below, 1e-7), 0.15, 0.85);
        float mid = lerp(lo, hi, (r & 1) == 0 ? ratio : 0.5);
        float2 at = start - ray * mid;
        float h = settings.w < 0 ? MaterialHeight(at) : DecalMap(settings.w, cols, at, span, extent, traceMip).r;
        float delta = mid + h - 1.0;
        if (delta < 0.0) { lo = mid; below = delta; }
        else { hi = mid; above = delta; }
    }
    float hit = lerp(lo, hi, saturate(-below / max(above - below, 1e-7)));
    float2 contact = start-ray*hit;
    travel = (hit-.5)*pathScale;
#ifndef SX_RAY_HIT
    if (gRelief.w>0 && hit>0.001) {
        float3 l = normalize(gLightDir.xyz);
        float3 light = float3(dot(tangent,l),dot(bitangent,l),dot(plane,l)*sign(dot(plane,eye))) * rsqrt(lengths);
        if (light.z>0.05) {
            float2 slope = light.xy*scale/light.z;
            float obstruction = 0;
            int taps=int(clamp(ceil(length(slope*textureSize)*hit/filterWidth),6.0,min(maxSteps,48.0)));
            [loop] for (int j=1;j<=taps;++j) {
                float u=float(j)/taps;
                float rise=hit*u*(.42+.58*u);
                float2 at = contact + slope*rise;
                if ((settings.w>=0 || !(gFlags&1024)) && (any(at<0) || any(at>1))) break;
                float h = settings.w<0 ? MaterialHeight(at) : DecalMap(settings.w,cols,at,span,extent,traceMip).r;
                float bias=.002+.003*min(filterWidth,3.0);
                obstruction=max(obstruction,(h-(1-hit+rise)-bias)/(.008+.22*rise));
                if (obstruction>=1) break;
            }
            visibility = 1-gRelief.w*saturate(obstruction)*smoothstep(0.05,0.18,light.z);
        }
    }
#endif
    return contact;
}
