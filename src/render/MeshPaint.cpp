#include <cfloat>
// Mesh viewport rendering, UV bake and projection painting.
#include "render/Renderer.h"
#include "render/MeshPaint.h"
#include "render/PathTracer.h"

#include <chrono>

#include <stb_image.h>
#include "render/Dispatch.h"

#include <cstring>

namespace sx {

void MeshScene::UpdateCamera(float aspect) {
    pitch = std::clamp(pitch, -1.5695f, 1.5695f);  // top / bottom views reachable
    distance = std::clamp(distance, 0.2f, 50.0f);
    camPos = target + float3{std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw)} * distance;
    Mat4 view = Mat4::LookAtLH(camPos, target, {0, 1, 0});
    const float hh = OrthoHalfHeight();
    Mat4 proj = ortho ? Mat4::OrthoLH(hh * std::max(aspect, 0.01f), hh, kOrthoNear, kOrthoFar) : Mat4::PerspectiveLH(fov, std::max(aspect, 0.01f), kNear, kFar);
    viewProj = proj * view;
}

void MeshScene::SetStudio(const std::string& studio) {
    // Fix the key in world space at the current camera angle. Following the
    // camera would replace the specified yaw and pitch with the headlight.
    lightFollow=false;
    lights.clear();
    lightYaw=std::remainder(yaw+(studio=="grazing"?1.43f:studio=="rim"?2.45f:.68f),6.2831853f);
    lightPitch=studio=="grazing"?.14f:.68f;
    sunIntensity=lightIntensity=studio=="rim"?3.6f:2.4f;
    lights.push_back({true,false,yaw-.85f,.25f,{.88f,.94f,1},studio=="softbox"?1.32f:.64f});
    if (studio!="neutral") lights.push_back({true,false,yaw-2.36f,.5f,{1,.84f,.72f},1.6f});
    if (studio=="softbox") lights.push_back({true,false,yaw+.05f,1.12f,{1,.98f,.95f},.92f});
}

float3 MeshScene::KeyLightDir() const {
    return lightFollow ? Normalize(camPos - target + float3{0.6f, 1.2f, 0.0f})
                       : Normalize(float3{std::cos(lightPitch) * std::sin(lightYaw), std::sin(lightPitch), -std::cos(lightPitch) * std::cos(lightYaw)});
}

float3 MeshScene::LightDir(const MeshLight& l) const {
    // Same angles as the camera orbit: follow = offset from the camera's yaw / pitch.
    const float y = l.yaw + (l.follow ? yaw : 0.0f), p = std::clamp(l.pitch, -1.55f, 1.55f);
    return Normalize(float3{std::cos(p) * std::sin(y), std::sin(p), -std::cos(p) * std::cos(y)});
}

namespace {
const gpu::GraphicsPipeline* MeshPipeline(const char* file, const gpu::GraphicsDesc& desc) {
    static std::unordered_map<std::string, gpu::GraphicsPipelinePtr> cache;
    static std::unordered_map<std::string, u64> cacheGen;
    std::string key = file;
    u64 gen = gpu::Shaders().FileGeneration();
    auto it = cache.find(key);
    if (it != cache.end() && cacheGen[key] == gen) return it->second.get();
    auto prog = gpu::Shaders().CompileGraphicsNow(file, gpu::Shaders().File(file));
    if (prog->state.load() != gpu::Program::State::Ready) return nullptr;
    auto p = gpu::Dev().CreateGraphicsPipeline(prog->vs.data(), prog->vs.size(), prog->ps.data(), prog->ps.size(), desc);
    cache[key] = p;
    cacheGen[key] = gen;
    return p.get();
}

struct ViewCB {
    float vp[16];
    float4 camPos, lightDir;
    u32 flags;
    float envIntensity, envRotation, viewMode;
    float exposure;
    u32 tonemap;
    float2 bumpScale;
    float lightVP[16];
    float4 lightCol, shadow;
    u32 opts[4];
    float4 xDir[kMaxMeshLights], xCol[kMaxMeshLights];  // extra lights
    float4 pom;
    float4 decals[kMaxDecals * 7];  // origin, normal, U, V, material, optional map tiles, POM
    float4 iceParams, iceTint, finish, relief, scatter, optics, absorption, skin;
};
// Reject a UV tile only when its entire world-space box is outside a brush frustum plane.
Rect BrushUvBounds(const MeshScene& s, const float4* dabs, size_t count, u32 flags, float extent, u32 viewWidth, u32 viewHeight) {
    const Rect full{0,0,(int)s.bakedW,(int)s.bakedH};
    const auto& rb = s.brushTileBounds;
    if (!rb || !rb->ready || rb->data.size() != (size_t)rb->width*rb->height*sizeof(float4) ||
        !count || (flags & (256u | 2048u))) return full;
    if (!viewWidth || !viewHeight) return full;
    const float w = (float)viewWidth, h = (float)viewHeight;
    float x0 = w, y0 = h, x1 = 0, y1 = 0;
    const bool decal = (flags & 4u) != 0;
    for (size_t i = 0; i < (decal ? 1 : count); ++i) {
        const auto& d = dabs[i];
        const float radius = decal ? std::hypot(std::max(1.f,d.z), std::max(1.f,d.w)) + 1 : std::max(d.z,0.5f)*extent + 1;
        x0 = std::min(x0,d.x-radius); x1 = std::max(x1,d.x+radius);
        y0 = std::min(y0,d.y-radius); y1 = std::max(y1,d.y+radius);
    }
    float limits[] = {2*x0/w-1, 2*x1/w-1, 1-2*y1/h, 1-2*y0/h};
    float4 planes[4];
    for (int i=0; i<4; ++i) {
        const auto& a = s.viewProj.m[i/2];
        const auto& b = s.viewProj.m[3];
        const float sign = i%2 ? -1.f : 1.f, v = limits[i];
        planes[i] = {(a[0]-v*b[0])*sign,(a[1]-v*b[1])*sign,(a[2]-v*b[2])*sign,(a[3]-v*b[3])*sign};
    }
    auto visible = [&](float3 center, float3 half) {
        for (const auto& p : planes) {
            const float radius = std::abs(p.x)*half.x + std::abs(p.y)*half.y + std::abs(p.z)*half.z;
            if (p.x*center.x + p.y*center.y + p.z*center.z + p.w + radius < -1e-5f) return false;
        }
        return true;
    };
    Rect region{};
    for (u32 y=0; y<rb->height; ++y) for (u32 x=0; x<rb->width/2; ++x) {
        float4 box[2];
        memcpy(box, rb->data.data()+((size_t)y*rb->width+x*2)*sizeof(float4),sizeof(box));
        if (!box[0].w) continue;
        float3 lo{box[0].x,box[0].y,box[0].z}, hi{box[1].x,box[1].y,box[1].z};
        float3 center=(hi+lo)*0.5f, half=(hi-lo)*0.5f;
        if (!visible(center,half)) {
            if (!(flags & (16u|64u|128u))) continue;
            if (flags & 16u) center.x = -center.x;
            if (flags & 64u) center.y = -center.y;
            if (flags & 128u) center.z = -center.z;
            if (!visible(center,half)) continue;
        }
        region.Merge({(int)x*64,(int)y*64,std::min((int)(x+1)*64,full.x1),std::min((int)(y+1)*64,full.y1)});
    }
    return region;
}

float4 StrokeChannelColor(const std::vector<float4>& colors, size_t slot) {
    return colors.empty() ? float4{1, 1, 1, 1} : colors[std::min(slot, colors.size() - 1)];
}

std::vector<Rect> WorldBrushRegions(const MeshScene& scene, const float4* dabs, size_t count) {
    const Rect full{0, 0, (int)scene.bakedW, (int)scene.bakedH};
    const auto& rb = scene.brushTileBounds;
    if (!rb || !rb->ready || rb->width % 2 || rb->data.size() != (size_t)rb->width * rb->height * sizeof(float4)) return {full};
    struct Box {
        float3 lo{FLT_MAX,FLT_MAX,FLT_MAX}, hi{-FLT_MAX,-FLT_MAX,-FLT_MAX};
        void Include(float4 d, float padding = 0) {
            const float r = std::max(d.w,1e-5f) + padding;
            lo = {std::min(lo.x,d.x-r),std::min(lo.y,d.y-r),std::min(lo.z,d.z-r)};
            hi = {std::max(hi.x,d.x+r),std::max(hi.y,d.y+r),std::max(hi.z,d.z+r)};
        }
        bool Overlaps(const float4 (&tile)[2]) const {
            return tile[0].x <= hi.x && tile[1].x >= lo.x && tile[0].y <= hi.y &&
                   tile[1].y >= lo.y && tile[0].z <= hi.z && tile[1].z >= lo.z;
        }
    } all;
    float largest = 0;
    for (size_t i = 0; i < count; ++i) {
        all.Include(dabs[i]);
        largest = std::max(largest,dabs[i].w);
    }
    // A single world box fills the gaps between drops on separate parts of the model.
    // Group nearby drops into coarse cells, so each tile tests a short list of conservative boxes.
    const float cellSize = std::max(largest * 4,0.0625f);
    std::map<std::array<int,3>,Box> cells;
    for (size_t i = 0; i < count; ++i) {
        const auto d = dabs[i];
        const std::array<int,3> key{(int)std::floor(d.x/cellSize),(int)std::floor(d.y/cellSize),(int)std::floor(d.z/cellSize)};
        cells[key].Include(d,1e-6f);
    }
    std::vector<Box> groups;
    if (cells.size() > 1 && cells.size() <= 64) {
        groups.reserve(cells.size());
        for (const auto& [key,box] : cells) groups.push_back(box);
    }
    std::vector<Rect> regions;
    std::vector<size_t> previousRow, currentRow;
    Rect bounds;
    const u32 columns = rb->width / 2;
    for (u32 y = 0; y < rb->height; ++y) {
        int first = -1;
        size_t above = 0;
        currentRow.clear();
        for (u32 x = 0; x <= columns; ++x) {
            bool overlaps = false;
            if (x < columns) {
                float4 box[2];
                memcpy(box, rb->data.data() + ((size_t)y * rb->width + 2*x) * sizeof(float4), sizeof(box));
                overlaps = box[0].w && all.Overlaps(box) &&
                           (groups.empty() || std::any_of(groups.begin(),groups.end(),[&](const Box& group) { return group.Overlaps(box); }));
            }
            if (overlaps && first < 0) first = (int)x;
            if (overlaps || first < 0) continue;
            Rect row{first * 64, (int)y * 64, std::min((int)x * 64, full.x1), std::min((int)(y+1) * 64, full.y1)};
            bounds.Merge(row);
            while (above < previousRow.size() && regions[previousRow[above]].x0 < row.x0) ++above;
            if (above < previousRow.size() && regions[previousRow[above]].x0 == row.x0 && regions[previousRow[above]].x1 == row.x1) {
                regions[previousRow[above]].y1 = row.y1;
                currentRow.push_back(previousRow[above]);
            } else {
                currentRow.push_back(regions.size());
                regions.push_back(row);
            }
            first = -1;
        }
        previousRow.swap(currentRow);
    }
    if (regions.size() > 64) return {bounds}; // limit dispatch overhead on highly fragmented layouts
    return regions;
}

struct BrushRootM {
    u32 dw, dh, vw, vh, count;
    float hardness, opacity;
    u32 mode, flags;
    float facingMin;
    float zNear, zFar;
    u32 originX, originY;
    // the camera's depth range (orthographic: near < 0), see MeshScene::UpdateCamera
};
}  // namespace

Rect MeshBrushRegion(const MeshScene& scene, const float4* dabs, size_t count, u32 viewW, u32 viewH) {
    return BrushUvBounds(scene, dabs, count, 0, 1.0f, viewW, viewH);
}

bool Renderer::MeshPrepare(Document& doc, gpu::CommandContext& ctx, MeshScene& s) {
    if (!s.vb || s.gpuDirty) {
        s.repeatMaterialUV = MaterialUVs(s.data).outside;
        s.vb = gpu::Dev().CreateBuffer(ctx, s.data.vertices.data(), s.data.vertices.size() * sizeof(MeshVertex), "MeshVB");
        s.ib = gpu::Dev().CreateBuffer(ctx, s.data.indices.data(), s.data.indices.size() * sizeof(u32), "MeshIB");
        s.gpuDirty = false;
        s.bakedW = 0;
    }
    const u32 W = doc.Width(), H = doc.Height();
    if (s.bakedW == W && s.bakedH == H && s.posMap) return true;
    gpu::GraphicsDesc gd;
    gd.colorFormats = {gpu::Format::RGBA32F, gpu::Format::RGBA32F};
    gd.useDepth = false;
    auto* bake = MeshPipeline("mesh_bake.slang", gd);
    auto* dilate = Kernel("mesh_dilate.slang");
    if (!bake || !dilate) return false;
    s.posMap = gpu::Dev().CreateTexture(W, H, gpu::Format::RGBA32F, "PosMap", gpu::UsageRenderTarget);
    s.nrmMap = gpu::Dev().CreateTexture(W, H, gpu::Format::RGBA32F, "NrmMap", gpu::UsageRenderTarget);
    // The dilation scratch is only needed for this bake. The backend retires it after the submitted commands.
    auto tmpPos = gpu::Dev().CreateTexture(W, H, gpu::Format::RGBA32F, "PosTmp");
    auto tmpNrm = gpu::Dev().CreateTexture(W, H, gpu::Format::RGBA32F, "NrmTmp");
    if (!s.posMap || !s.nrmMap || !tmpPos || !tmpNrm) {
        s.posMap.reset();
        s.nrmMap.reset();
        return false;
    }
    gpu::DrawDesc d;
    d.pipeline = bake;
    d.rt[0] = s.posMap.get();
    d.rt[1] = s.nrmMap.get();
    d.clearColor = true;
    d.clearValue = {0, 0, 0, 0};
    d.vertices = s.vb.get();
    d.indices = s.ib.get();
    d.count = (u32)s.data.indices.size();
    ctx.Draw(d);
    // Dilate islands by 6 texels (ping-pong) to cover seams.
    for (int i = 0; i < 6; ++i) {
        gpu::Texture *srcP = (i & 1) ? tmpPos.get() : s.posMap.get(), *srcN = (i & 1) ? tmpNrm.get() : s.nrmMap.get();
        gpu::Texture *dstP = (i & 1) ? s.posMap.get() : tmpPos.get(), *dstN = (i & 1) ? s.nrmMap.get() : tmpNrm.get();
        gpu::DispatchDesc k;
        k.pipeline = dilate;
        k.srv[0] = srcP;
        k.srv[1] = srcN;
        k.uav[0] = dstP;
        k.uav[1] = dstN;
        u32 size[2] = {W, H};
        memcpy(k.constants, size, 8);
        k.numConstants = 2;
        Dispatch2D(ctx, k, W, H);
    }
    s.brushTileBounds.reset();
    if (const auto* bounds = Kernel("mesh_tile_bounds.slang")) {
        const u32 columns = (W + 63) / 64, rows = (H + 63) / 64;
        auto texture = gpu::Dev().CreateTexture(columns * 2, rows, gpu::Format::RGBA32F, "BrushTileBounds");
        if (texture) {
            gpu::DispatchDesc tiles;
            tiles.pipeline = bounds;
            tiles.srv[0] = s.posMap.get();
            tiles.uav[0] = texture.get();
            Dispatch2D(ctx, tiles, columns * 8, rows * 8);
            s.brushTileBounds = ctx.ReadbackTexture(texture.get());
        }
    }
    s.bakedW = W;
    s.bakedH = H;
    return true;
}

gpu::TexturePtr Renderer::BakeNormal(gpu::CommandContext& ctx, gpu::Texture* normal, gpu::Texture* height, u32 w, u32 h,
                                     float linearMapDepth, bool repeatUVs, float2 strength) {
    auto* k = Kernel("bake_normal.slang");
    if (!k) return nullptr;
    auto out = gpu::Dev().CreateTexture(w, h, gpu::Format::RGBA16F, "BakedNormal");
    struct { u32 w, h, flags; float strengthX, strengthY, pad[3]; } root = {w, h, (normal ? 1u : 0u) | (height ? 2u : 0u), strength.x, strength.y, {}};
    if (linearMapDepth > 0) { root.flags |= 4u; root.strengthX = root.strengthY = linearMapDepth; }
    if (repeatUVs) root.flags |= 8u;
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.srv[0] = normal;
    d.srv[1] = height;
    d.uav[0] = out.get();
    SetConstants(d, root);
    Dispatch2D(ctx, d, w, h);
    return out;
}

gpu::Texture* Renderer::MeshRender(gpu::CommandContext& ctx, MeshScene& s, const MeshMaterial& material, u32 w, u32 h,
                                   bool parallax, bool fixedTime) {
    if (!s.vb || w == 0 || h == 0) return nullptr;
    // Linear HDR target; the post-process (exposure, bloom, tone curve...) makes the display image.
    if (!s.color || s.color->Width() != w || s.color->Height() != h) {
        s.color = gpu::Dev().CreateTexture(w, h, gpu::Format::RGBA16F, "MeshView", gpu::UsageRenderTarget);
        s.depth = gpu::Dev().CreateTexture(w, h, gpu::Format::D32F, "MeshDepth");
    }
    if (!s.color || !s.depth) return nullptr;
    gpu::GraphicsDesc gd;
    gd.colorFormats = {gpu::Format::RGBA16F};
    auto* p = MeshPipeline("mesh_view.slang", gd);
    if (!p) return nullptr;
    s.UpdateCamera((float)w / h);
    ViewCB cb = {};
    memcpy(cb.vp, s.viewProj.m, sizeof(cb.vp));
    cb.camPos = {s.ShadingEye().x, s.ShadingEye().y, s.ShadingEye().z, 1};
    // Key light: attached to the camera, or fixed in the scene (yaw / pitch).
    float3 l = s.KeyLightDir();
    cb.lightDir = {l.x, l.y, l.z, 0};
    u32 nx = 0;
    for (const MeshLight& x : s.lights) {
        if (!x.on || x.intensity <= 0 || nx >= (u32)kMaxMeshLights) continue;
        const float3 d = s.LightDir(x), c = x.color * x.intensity;
        cb.xDir[nx] = {d.x, d.y, d.z, 0};
        cb.xCol[nx] = {c.x, c.y, c.z, 0};
        ++nx;
    }
    cb.opts[2] = nx;
    cb.flags = 0;
    if (!s.envPixels.empty()) {
        // Half floats: filterable on every GPU (32-bit float filtering is optional in Vulkan: blocky reflections).
        s.envAtlas = gpu::Dev().CreateTexture(s.envW, s.envH, gpu::Format::RGBA16F, "Environment");
        if (s.envAtlas) {
            auto half = [](float f) -> u16 {
                f = std::clamp(f, -65504.0f, 65504.0f);
                u32 x;
                memcpy(&x, &f, 4);
                const u32 sign = (x >> 16) & 0x8000u;
                const int e = (int)((x >> 23) & 0xFF) - 127 + 15;
                u32 m = x & 0x7FFFFFu;
                if (e <= 0) {
                    if (e < -10) return (u16)sign;
                    m = (m | 0x800000u) >> (1 - e);
                    return (u16)(sign | ((m + 0x1000u) >> 13));
                }
                const u32 r = sign | ((u32)e << 10) | (m >> 13);
                return (u16)(r + ((m >> 12) & 1u));  // rounding (may carry into the exponent: fine)
            };
            std::vector<u16> h(s.envPixels.size() * 4);
            for (size_t i = 0; i < s.envPixels.size(); ++i) {
                h[i * 4] = half(s.envPixels[i].x);
                h[i * 4 + 1] = half(s.envPixels[i].y);
                h[i * 4 + 2] = half(s.envPixels[i].z);
                h[i * 4 + 3] = half(1.0f);
            }
            ctx.Upload(s.envAtlas.get(), h.data(), s.envW * 8);
        }
        s.envPixels.clear();
    }
    if (s.envAtlas) cb.flags |= 128;
    cb.envIntensity = s.envIntensity;
    cb.envRotation = s.envRotation;
    cb.viewMode = (float)s.viewChannel;
    cb.exposure = 0;
    cb.tonemap = 0;
    const float li = s.envAtlas ? s.sunIntensity : s.lightIntensity;
    cb.lightCol = {1.0f * li, 0.97f * li, 0.92f * li, 0};
    cb.opts[0] = 4;  // HDR output
    const bool quality = s.quality >= 1 && s.viewChannel == 0;
    // Shadow map of the key light (orthographic, around the model).
    if (quality && li > 0 && s.shadowStrength > 0) {
        gpu::GraphicsDesc sd;
        sd.colorFormats = {};
        auto* sp = MeshPipeline("mesh_shadow.slang", sd);
        const u32 S = 2048;
        if (!s.shadowMap) s.shadowMap = gpu::Dev().CreateTexture(S, S, gpu::Format::D32F, "MeshShadow");
        if (sp && s.shadowMap) {
            const float3 c = (s.data.boundsMin + s.data.boundsMax) * 0.5f;
            const float r = std::max(Length(s.data.boundsMax - s.data.boundsMin) * 0.5f, 0.01f) * 1.05f;
            // With the ground shadow, the map also covers the ground around the model (long shadows of a low light).
            const float cover = s.groundShadow ? r * std::clamp(1.0f + 0.8f / std::max(std::fabs(l.y), 0.15f), 1.0f, 4.0f) : r;
            Mat4 view = Mat4::LookAtLH(c + l * (cover * 3.0f), c, std::fabs(l.y) > 0.98f ? float3{0, 0, 1} : float3{0, 1, 0});
            Mat4 ortho = Mat4::Identity();
            const float zn = cover * 1.0f, zf = cover * 5.0f;
            ortho.m[0][0] = 1.0f / cover;
            ortho.m[1][1] = 1.0f / cover;
            ortho.m[2][2] = 1.0f / (zf - zn);
            ortho.m[2][3] = -zn / (zf - zn);
            Mat4 lvp = ortho * view;
            memcpy(cb.lightVP, lvp.m, sizeof(cb.lightVP));
            gpu::DrawDesc dd;
            dd.pipeline = sp;
            dd.depth = s.shadowMap.get();
            dd.clearDepth = true;
            auto cast = [&](const MeshMaterial& m) {
                dd.srv[0] = m.tex[(int)PbrChannel::Opacity];
                const struct { Mat4 vp; u32 hasOpacity, pad[3]; } shadowView{lvp, dd.srv[0] ? 1u : 0u, {}};
                dd.cbData = &shadowView;
                dd.cbSize = sizeof(shadowView);
                dd.vertices = s.vb.get();
                dd.indices = m.previewIndices ? m.previewIndices : s.ib.get();
                dd.count = m.previewIndices ? m.previewCount : (u32)s.data.indices.size();
                ctx.Draw(dd);
                dd.clearDepth = false;
            };
            cast(material);
            if (material.context) for (const auto& m : *material.context) cast(m);
            cb.opts[0] |= 1;
            cb.shadow = {s.shadowStrength, 0.0015f, 1.0f / S, 0};
        }
    }
    if (quality && s.maps && s.aoStrength > 0) {
        cb.opts[0] |= 2;
        cb.opts[1] = (u32)std::lround(std::clamp(s.aoStrength, 0.0f, 1.0f) * 1000);
    }
    bool sky = false;
    if (s.envAtlas && s.envBackground && s.viewChannel == 0) {
        if (auto* k = Kernel("mesh_sky.slang")) {
            // Camera basis (left-handed look-at) scaled by the frustum half extents.
            float3 fwd = Normalize(s.target - s.camPos);
            float3 right = Normalize(Cross(float3{0, 1, 0}, fwd));
            float3 up = Cross(fwd, right);
            float ty = std::tan(s.fov * 0.5f), tx = ty * (float)w / h;
            struct { float4 right, up, fwd; float rotation; float pad[3]; } scb = {
                {right.x * tx, right.y * tx, right.z * tx, 0}, {up.x * ty, up.y * ty, up.z * ty, 0}, {fwd.x, fwd.y, fwd.z, 0}, s.envRotation, {}};
            struct { u32 w, h; float blur, intensity; u32 hdr; } root = {w, h, s.envBlur, s.envIntensity, 1};
            gpu::DispatchDesc sd;
            sd.pipeline = k;
            sd.srv[0] = s.envAtlas.get();
            sd.uav[0] = s.color.get();
            sd.cbData = &scb;
            sd.cbSize = sizeof(scb);
            SetConstants(sd, root);
            Dispatch2D(ctx, sd, w, h);
            sky = true;
        }
    }
    const u32 sceneFlags = cb.flags;
    bool firstDraw = true;
    auto drawMaterial = [&](const MeshMaterial& material) {
    cb.flags = sceneFlags;
    gpu::DrawDesc d;
    d.pipeline = p;
    for (int c = 0; c <= (int)PbrChannel::Height; ++c) {
        d.srv[c] = material.tex[c];
        if (material.tex[c]) cb.flags |= 1u << c;
    }
    cb.pom = material.sceneRelief ? s.pomParams : float4{};
    cb.bumpScale = material.bumpScale;
    if (s.repeatMaterialUV) cb.flags |= 1024u;
    if (!parallax) cb.flags |= 2048u; // Keep height-derived normals for A/B renders.
    if (s.pomHeight && cb.pom.x > 0) {
        d.srv[6] = material.pomHeight ? material.pomHeight : s.pomHeight.get();
        cb.flags |= 64u | 512u;
    }
    const int extra = s.viewChannel >= 12 && s.viewChannel <= 16 ? s.viewChannel - 12 : 0;
    d.srv[10] = material.tex[(int)PbrChannel::Opacity + extra];
    if (s.decalAtlas && !s.decalParams.empty()) {
        d.srv[11] = s.decalAtlas.get();
        cb.opts[3] = std::min(u32(s.decalParams.size() / 7), kMaxDecals);
        std::copy_n(s.decalParams.begin(), cb.opts[3] * 7, cb.decals);
    }
    if (material.sceneRelief && s.opticsFlags && s.opticsMap && (!s.viewChannel || s.viewChannel==19)) {
        d.srv[12]=s.opticsMap.get();
        cb.flags|=8192u;
    }
    cb.finish=material.finish;
    cb.relief=material.relief;
    cb.scatter=material.scatter;
    cb.skin=material.skin;
    cb.optics=material.optics;
    cb.absorption=material.absorption;
    cb.iceParams=material.iceParams;
    cb.iceTint=material.iceTint;
    if (material.iceMask && (s.viewChannel==0 || s.viewChannel==17 || s.viewChannel==19)) {
        // Opaque profile: the data alpha must never reach the cutout test.
        d.srv[10] = material.iceMask;
        cb.flags |= 4096u;
    } else if (d.srv[10]) cb.flags |= 256u;
    d.srv[7] = s.envAtlas.get();
    d.srv[8] = s.maps.get();
    d.srv[9] = (cb.opts[0] & 1) ? s.shadowMap.get() : nullptr;
    if (s.viewChannel >= 8 && s.viewChannel <= 11) d.srv[5] = s.maps.get();  // baked maps shown in place of the occlusion slot
    d.rt[0] = s.color.get();
    d.depth = s.depth.get();
    d.clearColor = !sky && firstDraw;
    d.clearDepth = firstDraw;
    firstDraw = false;
    // Background: linear value of the former display gray.
    d.clearValue = {0, 0, 0, 0};  // alpha 0: background (post_final shows the usual gray)
    if (s.viewChannel != 0) d.clearValue = {0.09f, 0.095f, 0.11f, 1};
    d.cbData = &cb;
    d.cbSize = sizeof(cb);
    d.vertices = s.vb.get();
    d.indices = material.previewIndices ? material.previewIndices : s.ib.get();
    d.count = material.previewIndices ? material.previewCount : (u32)s.data.indices.size();
    ctx.Draw(d);
    };
    drawMaterial(material);
    if (material.context) for (const auto& m : *material.context) drawMaterial(m);
    if (quality && s.ssao > 0 && !s.ortho) {  // the occlusion reconstructs perspective depth
        // Screen-space ambient occlusion (shaders/mesh_ssao.slang): occlusion from the depth, then blurred into the color.
        if (auto* ak = Kernel("mesh_ssao.slang")) {
            if (!s.aoTex || s.aoTex->Width() != w || s.aoTex->Height() != h) s.aoTex = gpu::Dev().CreateTexture(w, h, gpu::Format::RGBA16F, "MeshSsao");
            const float radius = std::max(Length(s.data.boundsMax - s.data.boundsMin) * 0.5f, 0.01f) * 0.15f;
            struct { u32 w, h, pass; float tanY, aspect, radius, strength, bias; } root = {w, h, 0, std::tan(s.fov * 0.5f), (float)w / h, radius,
                                                                                         std::clamp(s.ssao, 0.0f, 2.0f), 0.08f};
            gpu::DispatchDesc a0;
            a0.pipeline = ak;
            a0.srv[0] = s.depth.get();
            a0.uav[0] = s.aoTex.get();
            SetConstants(a0, root);
            Dispatch2D(ctx, a0, w, h);
            root.pass = 1;
            gpu::DispatchDesc a1;
            a1.pipeline = ak;
            a1.srv[0] = s.depth.get();
            a1.srv[1] = s.aoTex.get();
            a1.uav[0] = s.color.get();
            SetConstants(a1, root);
            Dispatch2D(ctx, a1, w, h);
        }
    }
    if (quality && s.groundShadow) {
        // Ground under the model: key light shadow and contact shadow on the background (shaders/mesh_ground.slang).
        if (auto* gk = Kernel("mesh_ground.slang")) {
            float3 fwd = Normalize(s.target - s.camPos);
            float3 right = Normalize(Cross(float3{0, 1, 0}, fwd));
            float3 up = Cross(fwd, right);
            const float ty = s.ortho ? s.OrthoHalfHeight() : std::tan(s.fov * 0.5f), tx = ty * (float)w / h;
            const float3 c = (s.data.boundsMin + s.data.boundsMax) * 0.5f, half = (s.data.boundsMax - s.data.boundsMin) * 0.5f;
            const bool hasShadow = (cb.opts[0] & 1) != 0;
            struct {
                float4 camPos, right, up, fwd, plane, foot;
                float lightVP[16];
                float4 shadow;
                u32 size[4];
            } gcb = {{s.camPos.x, s.camPos.y, s.camPos.z, 0}, {right.x * tx, right.y * tx, right.z * tx, 0}, {up.x * ty, up.y * ty, up.z * ty, 0},
                     {fwd.x, fwd.y, fwd.z, 0}, {s.data.boundsMin.y, std::max(half.x, half.z) * 4.0f, c.x, c.z},
                     {std::max(half.x, 1e-3f) * 1.1f, std::max(half.z, 1e-3f) * 1.1f, 0.45f, hasShadow ? s.shadowStrength * 0.8f : 0.0f}, {},
                     {0.004f, 0, 0, 0}, {w, h, s.ortho ? 1u : 0u, 0}};
            memcpy(gcb.lightVP, cb.lightVP, sizeof(gcb.lightVP));
            gpu::DispatchDesc gd2;
            gd2.pipeline = gk;
            gd2.srv[0] = s.depth.get();
            gd2.srv[1] = hasShadow ? s.shadowMap.get() : nullptr;
            gd2.uav[0] = s.color.get();
            gd2.cbData = &gcb;
            gd2.cbSize = sizeof(gcb);
            Dispatch2D(ctx, gd2, w, h);
        }
    }
    // Channel views are display values: copied as they are.
    static const auto t0 = std::chrono::steady_clock::now();
    const float time = std::chrono::duration<float>(std::chrono::steady_clock::now() - t0).count();
    gpu::Texture* out = s.postChain.Run(ctx, s.color.get(), false, s.viewChannel != 0, s.post, fixedTime ? 0.f : time);
    return out ? out : s.color.get();
}

namespace {
// Inverse of a 4x4 row-major matrix (Gauss-Jordan); false when singular.
bool Inverse4(const float m[16], float out[16]) {
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c) {
        int p = c;
        for (int r = c + 1; r < 4; ++r) if (std::abs(a[r][c]) > std::abs(a[p][c])) p = r;
        if (std::abs(a[p][c]) < 1e-12) return false;
        if (p != c) for (int k = 0; k < 8; ++k) std::swap(a[p][k], a[c][k]);
        const double inv = 1.0 / a[c][c];
        for (int k = 0; k < 8; ++k) a[c][k] *= inv;
        for (int r = 0; r < 4; ++r)
            if (r != c && a[r][c] != 0.0) {
                const double f = a[r][c];
                for (int k = 0; k < 8; ++k) a[r][k] -= f * a[c][k];
            }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[r * 4 + c] = (float)a[r][c + 4];
    return true;
}
}  // namespace

bool Renderer::MeshDabFrames(gpu::CommandContext& ctx, MeshScene& s, const std::vector<float4>& dabs) {
    // Projection along the average normal: each dab's point, normal and disc axes (mesh_dab_frame.slang).
    auto* k = Kernel("mesh_dab_frame.slang");
    if (!k || !s.depth || dabs.empty()) return false;
    Ensure(meshFrames, 1024, 4, gpu::Format::RGBA32F, "MeshDabFrames");
    struct FrameCB {
        float inv[16];
        float4 camPos, camRight, camUp;
        float4 dabs[1024];
    };
    static FrameCB cb;
    if (!Inverse4(s.viewProj.m[0], cb.inv)) return false;
    const float3 fwd = Normalize(s.target - s.camPos);
    float3 right = Normalize(Cross(float3{0, 1, 0}, fwd));
    if (Length(Cross(float3{0, 1, 0}, fwd)) < 1e-4f) right = {1, 0, 0};
    const float3 up = Cross(fwd, right);
    cb.camPos = {s.camPos.x, s.camPos.y, s.camPos.z, 1};
    cb.camRight = {right.x, right.y, right.z, 0};
    cb.camUp = {up.x, up.y, up.z, 0};
    const u32 count = (u32)std::min<size_t>(1024, dabs.size());
    for (u32 i = 0; i < count; ++i) cb.dabs[i] = dabs[i];
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.srv[0] = s.depth.get();
    d.uav[0] = meshFrames.get();
    struct Root { u32 count, vw, vh, pad; } root{count, s.depth->Width(), s.depth->Height(), 0};
    memcpy(d.constants, &root, sizeof(root));
    d.numConstants = sizeof(root) / 4;
    d.cbData = &cb;
    d.cbSize = offsetof(FrameCB, dabs) + count * sizeof(float4);
    d.threadsX = count;
    d.threadsY = 1;
    ctx.Dispatch(d);
    return true;
}

gpu::ReadbackPtr Renderer::MeshCursorFrame(gpu::CommandContext& ctx, MeshScene& s, float2 p, float r) {
    // The frame of one dab at the cursor (row 0..3 of column 0), for the oriented brush outline.
    if (!MeshDabFrames(ctx, s, {float4{p.x, p.y, r, 1}})) return nullptr;
    const Rect col{0, 0, 1, 4};
    return ctx.ReadbackTexture(meshFrames.get(), &col);
}

gpu::Texture* Renderer::MaterialBall(gpu::CommandContext& ctx, u32 size, float4 base, float rough, float metal, float4 emissive,
                                     float height, bool heightOn, int slot) {
    auto* k = Kernel("material_ball.slang");
    if (!k || !size) return nullptr;
    gpu::TexturePtr& ball = materialBall[std::clamp(slot, 0, 1)];
    Ensure(ball, size, size, gpu::Format::RGBA8, "MaterialBall");
    struct Root {
        u32 w, h;
        float r, g, b, rough, metal, er, eg, eb, height, heightOn;
    } root{size, size, base.x, base.y, base.z, rough, metal, emissive.x, emissive.y, emissive.z, height, heightOn ? 1.0f : 0.0f};
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.uav[0] = ball.get();
    memcpy(d.constants, &root, sizeof(root));
    d.numConstants = sizeof(root) / 4;
    Dispatch2D(ctx, d, size, size);
    return ball.get();
}

gpu::Texture* Renderer::MeshUvCursor(gpu::CommandContext& ctx, MeshScene& s, u32 docW, u32 docH, float2 p, float r, float hardness,
                                     float angle, float4 color, bool alongNormal) {
    auto* k = Kernel("mesh_uv_cursor.slang");
    if (!k || !s.depth || !s.posMap || !s.nrmMap || s.bakedW != docW || s.bakedH != docH) return nullptr;
    if (alongNormal && !MeshDabFrames(ctx, s, {float4{p.x, p.y, r, 1}})) alongNormal = false;
    Ensure(meshUvCursor, docW, docH, gpu::Format::RGBA8, "MeshUvCursor");
    struct FrameCB { Mat4 vp; float4 cam; float4 color; };
    static FrameCB cb;
    cb.vp = s.viewProj;
    cb.cam = {s.camPos.x, s.camPos.y, s.camPos.z, 1};
    cb.color = color;
    const bool tip = meshTipOn && meshTipAtlas;
    struct Root {
        u32 dw, dh, vw, vh;
        float cx, cy, r, hardness;
        u32 flags;
        float facing, zn, zf, extent, variants, c, s;
    } root{docW, docH, s.depth->Width(), s.depth->Height(), p.x, p.y, r, hardness, (alongNormal ? 1u : 0u) | (tip ? 2u : 0u),
           std::clamp(meshFacingMin, -0.5f, 0.95f), s.ortho ? MeshScene::kOrthoNear : MeshScene::kNear,
           s.ortho ? MeshScene::kOrthoFar : MeshScene::kFar, meshTipExtent, (float)meshTipVariants, std::cos(angle), std::sin(angle)};
    static_assert(sizeof(Root) <= sizeof(gpu::DispatchDesc::constants), "root constants");
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.srv[0] = s.posMap.get();
    d.srv[1] = s.nrmMap.get();
    d.srv[2] = s.depth.get();
    d.srv[3] = alongNormal ? meshFrames.get() : nullptr;
    d.srv[4] = tip ? meshTipAtlas.get() : nullptr;
    d.uav[0] = meshUvCursor.get();
    memcpy(d.constants, &root, sizeof(root));
    d.numConstants = sizeof(root) / 4;
    d.cbData = &cb;
    d.cbSize = sizeof(cb);
    Dispatch2D(ctx, d, docW, docH);
    return meshUvCursor.get();
}

gpu::Texture* Renderer::MeshViewCursor(gpu::CommandContext& ctx, MeshScene& s, u32 docW, u32 docH, float2 center, float r,
                                       float hardness, float4 color) {
    auto* k = Kernel("mesh_view_cursor.slang");
    if (!k || !s.depth || !s.posMap || !s.nrmMap || s.bakedW != docW || s.bakedH != docH) return nullptr;
    const u32 W = s.depth->Width(), H = s.depth->Height();
    Ensure(meshViewCursor, W, H, gpu::Format::RGBA8, "MeshViewCursor");
    struct FrameCB { Mat4 vp; float4 cam; float4 color; };
    static FrameCB cb;
    cb.vp = s.viewProj;
    cb.cam = {s.camPos.x, s.camPos.y, s.camPos.z, 1};
    cb.color = color;
    const int x0 = (int)std::floor(center.x - r - 1), y0 = (int)std::floor(center.y - r - 1);
    const u32 bw = (u32)std::clamp((int)std::ceil(2 * r + 3), 1, 4096), bh = bw;
    struct Root {
        u32 vw, vh, dw, dh;
        int bx, by;
        u32 bw, bh;
        float cx, cy, r, hardness;
        u32 pass;
        float zn, zf, pad;
    } root{W, H, docW, docH, x0, y0, bw, bh, center.x, center.y, r, hardness, 0, s.ortho ? MeshScene::kOrthoNear : MeshScene::kNear,
           s.ortho ? MeshScene::kOrthoFar : MeshScene::kFar, 0};
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.srv[0] = s.posMap.get();
    d.srv[1] = s.nrmMap.get();
    d.srv[2] = s.depth.get();
    d.uav[0] = meshViewCursor.get();
    memcpy(d.constants, &root, sizeof(root));
    d.numConstants = sizeof(root) / 4;
    d.cbData = &cb;
    d.cbSize = sizeof(cb);
    Dispatch2D(ctx, d, W, H);
    root.pass = 1;
    memcpy(d.constants, &root, sizeof(root));
    Dispatch2D(ctx, d, bw, bh);
    return meshViewCursor.get();
}

gpu::Texture* Renderer::MeshCursorPreview(gpu::CommandContext& ctx, MeshScene& s, float2 p, float r, float hardness, float angle,
                                          float4 colorSrgb, bool alongNormal) {
    auto* k = Kernel("mesh_cursor_preview.slang");
    if (!k || !s.depth) return nullptr;
    const u32 W = s.depth->Width(), H = s.depth->Height();
    if (alongNormal && !MeshDabFrames(ctx, s, {float4{p.x, p.y, r, 1}})) alongNormal = false;
    Ensure(meshCursorPreview, W, H, gpu::Format::RGBA8, "MeshCursorPreview");
    struct FrameCB { float inv[16]; float4 color; };
    static FrameCB cb;
    if (!Inverse4(s.viewProj.m[0], cb.inv)) alongNormal = false;
    cb.color = colorSrgb;
    const bool tip = meshTipOn && meshTipAtlas;
    struct Root {
        u32 w, h;
        float cx, cy, r, hardness;
        u32 flags;
        float extent, variants, c, s, pad;
    } root{W, H, p.x, p.y, r, hardness, (alongNormal ? 1u : 0u) | (tip ? 2u : 0u), meshTipExtent, (float)meshTipVariants,
           std::cos(angle), std::sin(angle), 0};
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.srv[0] = s.depth.get();
    d.srv[1] = alongNormal ? meshFrames.get() : nullptr;
    d.srv[2] = tip ? meshTipAtlas.get() : nullptr;
    d.uav[0] = meshCursorPreview.get();
    memcpy(d.constants, &root, sizeof(root));
    d.numConstants = sizeof(root) / 4;
    d.cbData = &cb;
    d.cbSize = sizeof(cb);
    Dispatch2D(ctx, d, W, H);
    return meshCursorPreview.get();
}

void Renderer::MeshStrokeDabs(Document& doc, gpu::CommandContext& ctx, MeshScene& s, const std::vector<Dab>& dabs, const BrushSettings& b,
                              float4 color, bool erase, u32 extraFlags, gpu::Texture* decal, const std::vector<float4>* dabEx,
                              const ParticleDeposit* particles, std::vector<Rect>* dispatchedRegions) {
    if (!strokeSurface || dabs.empty() || !s.posMap || (!s.depth && !(extraFlags & 256u))) {
        Log("MeshStrokeDabs skipped: stroke=%u dabs=%zu pos=%d depth=%d", strokeSurface, dabs.size(), (int)(bool)s.posMap, (int)(bool)s.depth);
        return;
    }
    Surface* sf = doc.GetSurface(strokeSurface);
    auto* k = Kernel("mesh_brush.slang");
    if (!sf || !k) { Log("MeshStrokeDabs: kernel unavailable"); return; }
    const u32 W = sf->tex->Width(), H = sf->tex->Height();
    Surface* sel = doc.Selection();
    struct PaintCB {
        float vp[16];
        float4 camPos, color, tip, stencil, stencil2, stencil3, clip;
        float4 dabs[1024];
        float4 dabsEx[1024];
    };
    static PaintCB cb;
    memcpy(cb.vp, s.viewProj.m, sizeof(cb.vp));
    cb.camPos = {s.ShadingEye().x, s.ShadingEye().y, s.ShadingEye().z, 1};
    cb.color = color;
    if (particles) {
        extraFlags |= 4096u;
        cb.stencil = particles->impact;
        cb.stencil2 = {particles->strength.x, particles->strength.y, 0, 0};
    }
    // Programmable tip: shapes from the atlas (not for decals).
    const bool useTip = meshTipOn && meshTipAtlas && !(extraFlags & (4u | 256u));
    if (useTip) extraFlags |= 32u;
    cb.tip = {meshTipExtent, (float)meshTipVariants, 0, 0};
    const bool useStencil = meshStencilOn && meshStencilTex && !(extraFlags & (4u | 256u));
    if (useStencil) {
        extraFlags |= 512u;
        cb.stencil = meshStencil;
        cb.stencil2 = meshStencil2;
        cb.stencil3 = meshStencil3;
        decal = meshStencilTex;
    }
    const u32 sym = meshSymmetry == 1 ? 16u : meshSymmetry == 2 ? 64u : meshSymmetry == 3 ? 128u : 0u;
    if (!(extraFlags & (4u | 256u))) extraFlags |= sym;
    if (!meshClip.Empty()) {  // painting limited to one material's tile
        extraFlags |= 1024u;
        cb.clip = {(float)meshClip.x0, (float)meshClip.y0, (float)meshClip.x1, (float)meshClip.y1};
    }
    // Projection along the average normal (the brush, not decals or simulations; no symmetry, no stencil).
    const bool normalMode = meshNormalMode && !(extraFlags & (4u | 256u));
    if (normalMode) extraFlags = (extraFlags & ~(16u | 64u | 128u | 512u)) | 2048u;
    Rect touched;
    for (size_t start = 0; start < dabs.size(); start += 1024) {
        size_t count = std::min<size_t>(1024, dabs.size() - start);
        for (size_t i = 0; i < count; ++i) {
            cb.dabs[i] = {dabs[start + i].x, dabs[start + i].y, dabs[start + i].radius, dabs[start + i].alpha};
            cb.dabsEx[i] = dabEx && start + i < dabEx->size() ? (*dabEx)[start + i] : float4{1, 0, 0, 0};
        }
        if (normalMode && !(extraFlags & 2u)) {
            std::vector<float4> screen(cb.dabs, cb.dabs + count);
            if (!MeshDabFrames(ctx, s, screen)) continue;
        }
        gpu::DispatchDesc d;
        d.pipeline = k;
        d.srv[0] = strokePre.get();
        d.srv[1] = s.posMap.get();
        d.srv[2] = s.nrmMap.get();
        d.srv[3] = s.depth.get();
        d.srv[4] = sel ? sel->tex.get() : nullptr;
        d.srv[5] = decal;
        d.srv[6] = useTip ? meshTipAtlas.get() : nullptr;
        d.srv[7] = normalMode ? meshFrames.get() : nullptr;
        d.uav[0] = sf->tex.get();
        d.uav[1] = strokeMask.get();
        d.uav[2] = particles ? particleImpacts.get() : nullptr;
        const u32 viewW = s.depth ? s.depth->Width() : 0, viewH = s.depth ? s.depth->Height() : 0;
        BrushRootM root = {W, H, viewW, viewH, (u32)count, b.hardness, b.opacity, erase ? 1u : 0u, (sel ? 1u : 0u) | extraFlags,
                           std::clamp(meshFacingMin, -0.5f, 0.95f), s.ortho ? MeshScene::kOrthoNear : MeshScene::kNear,
                           s.ortho ? MeshScene::kOrthoFar : MeshScene::kFar};
        d.cbData = &cb;
        d.cbSize = (useTip || (extraFlags & 256u)) ? offsetof(PaintCB, dabsEx) + count * sizeof(float4) : offsetof(PaintCB, dabs) + count * sizeof(float4);
        const auto dispatch = [&](Rect bounds) {
            if (!meshClip.Empty()) {
                bounds.x0 = std::max(bounds.x0, meshClip.x0); bounds.y0 = std::max(bounds.y0, meshClip.y0);
                bounds.x1 = std::min(bounds.x1, meshClip.x1); bounds.y1 = std::min(bounds.y1, meshClip.y1);
            }
            if (bounds.Empty()) return;
            root.originX = (u32)bounds.x0;
            root.originY = (u32)bounds.y0;
            SetConstants(d, root);
            d.uavRect[0] = d.uavRect[1] = d.uavRect[2] = bounds;
            Dispatch2D(ctx, d, bounds.Width(), bounds.Height());
            if (dispatchedRegions) dispatchedRegions->push_back(bounds);
            touched.Merge(bounds);
        };
        if (extraFlags & 256u) {
            for (const Rect bounds : WorldBrushRegions(s, cb.dabs, count)) dispatch(bounds);
        } else {
            dispatch(BrushUvBounds(s, cb.dabs, count, extraFlags, useTip ? std::max(meshTipExtent, 1.0f)*1.415f : 1.0f, viewW, viewH));
        }
    }
    if (!touched.Empty()) {
        PreserveDisabledPaint(ctx,strokeSurface,sf->tex.get(),strokePre.get(),touched);
        strokeRect.Merge(touched);
        TrackMeshStrokeCoverage();
        doc.TouchSurface(strokeSurface, &touched);
    }
}

bool Renderer::BeginParticlePaint(Document& doc, gpu::CommandContext& ctx, const std::vector<Id>& surfaces) {
    if (!BeginStrokeMulti(doc, ctx, surfaces)) return false;
    auto* kernel = Kernel("clear_r.slang");
    particleImpacts = gpu::Dev().CreateTexture(doc.Width(), doc.Height(), gpu::Format::R32F, "ParticleImpacts");
    if (!kernel || !particleImpacts) {
        CancelParticlePaint(doc, ctx);
        return false;
    }
    gpu::DispatchDesc clear;
    clear.pipeline = kernel;
    clear.uav[0] = particleImpacts.get();
    struct { u32 width, height; float value; } root{doc.Width(), doc.Height(), 0};
    SetConstants(clear, root);
    Dispatch2D(ctx, clear, doc.Width(), doc.Height());
    return true;
}

void Renderer::ParticleDabs(Document& doc, gpu::CommandContext& ctx, MeshScene& s, const std::vector<float4>& dabs,
                            const std::vector<float4>& extra, const BrushSettings& brush, const std::vector<ParticleDeposit>& values) {
    if (!strokeSurface || dabs.empty() || !particleImpacts || values.size() != strokeSlots.size() + 1) return;
    std::vector<Dab> converted;
    converted.reserve(dabs.size());
    for (const auto& d : dabs) converted.push_back({d.x, d.y, d.z, d.w});
    const auto* resolve = strokeSlots.empty() ? nullptr : Kernel("mesh_particle_composite.slang");
    std::vector<Rect> regions;
    MeshStrokeDabs(doc, ctx, s, converted, brush, values[0].trail, false, 256u, nullptr, &extra, &values[0], resolve ? &regions : nullptr);
    if (resolve) {
        Rect touched;
        for (const Rect& rect : regions) touched.Merge(rect);
        if (touched.Empty()) return;
        constexpr size_t channelsPerPass = 4;
        const auto* sel = doc.Selection();
        for (size_t start = 0; start < strokeSlots.size(); start += channelsPerPass) {
            struct Channel { float4 trail, impact, strength; };
            Channel materials[channelsPerPass]{};
            std::array<Id,channelsPerPass> surfaces{};
            std::array<gpu::Texture*,channelsPerPass> original{};
            gpu::DispatchDesc dispatch;
            dispatch.pipeline = resolve;
            dispatch.srv[0] = strokeMask.get();
            dispatch.srv[1] = particleImpacts.get();
            dispatch.srv[2] = sel ? sel->tex.get() : nullptr;
            u32 count = 0;
            for (size_t slot = start; slot < std::min(start + channelsPerPass, strokeSlots.size()); ++slot) {
                const auto& entry = strokeSlots[slot];
                const auto* surface = doc.GetSurface(entry.surface);
                if (!surface || !surface->tex) continue;
                const auto& value = values[slot+1];
                materials[count] = {value.trail,value.impact,{value.strength.x,value.strength.y,0,0}};
                surfaces[count] = entry.surface;
                original[count] = entry.pre.get();
                dispatch.srv[3+count] = original[count];
                dispatch.uav[count] = surface->tex.get();
                ++count;
            }
            if (!count) continue;
            dispatch.cbData = materials;
            dispatch.cbSize = sizeof(materials);
            for (const Rect& rect : regions) {
                struct { u32 x, y, w, h, channels, selected; float opacity; } root{
                    (u32)rect.x0,(u32)rect.y0,(u32)rect.Width(),(u32)rect.Height(),count,sel ? 1u : 0u,brush.opacity};
                SetConstants(dispatch,root);
                for (u32 i = 0; i < count; ++i) dispatch.uavRect[i] = rect;
                Dispatch2D(ctx,dispatch,root.w,root.h);
            }
            for (u32 i = 0; i < count; ++i) {
                PreserveDisabledPaint(ctx,surfaces[i],dispatch.uav[i],original[i],touched);
                doc.TouchSurface(surfaces[i],&touched);
            }
        }
        return;
    }
    for (size_t i = 0; i < strokeSlots.size(); ++i) {
        auto& slot = strokeSlots[i];
        std::swap(strokeSurface, slot.surface);
        std::swap(strokePre, slot.pre);
        MeshStrokeDabs(doc, ctx, s, converted, brush, values[i+1].trail, false, 256u | 2u, nullptr, &extra, &values[i+1]);
        std::swap(strokeSurface, slot.surface);
        std::swap(strokePre, slot.pre);
    }
}

void Renderer::CancelParticlePaint(Document& doc, gpu::CommandContext& ctx, bool restorePixels) {
    const auto restore = [&](Id id, gpu::Texture* before) {
        auto* surface = doc.GetSurface(id);
        if (!surface || !surface->tex || !before || strokeRect.Empty()) return;
        ctx.CopyRegion(surface->tex.get(), strokeRect.x0, strokeRect.y0, before, strokeRect);
        doc.TouchSurface(id, &strokeRect);
    };
    if (restorePixels) {
        restore(strokeSurface, strokePre.get());
        for (const auto& slot : strokeSlots) restore(slot.surface, slot.pre.get());
    }
    strokeSlots.clear();
    strokeSurface = 0;
    strokeRect = {};
    meshCoverage = false;
    meshTileReadback.reset();
    particleImpacts.reset();
}

bool Renderer::BeginStrokeMulti(Document& doc, gpu::CommandContext& ctx, const std::vector<Id>& surfaces) {
    strokeSlots.clear();
    if (surfaces.empty() || !BeginStroke(doc, ctx, surfaces[0])) return false;  // runs the pending clears of every layer
    for (size_t i = 1; i < surfaces.size(); ++i) {
        Surface* s = doc.GetSurface(surfaces[i]);
        StrokeSlot slot;
        slot.surface = surfaces[i];
        if (s && s->tex)
            slot.pre = gpu::Dev().CreateTexture(s->tex->Width(), s->tex->Height(), s->tex->GetFormat(), "StrokePreSlot");
        if (!slot.pre) {
            strokeSurface = 0;
            strokeSlots.clear();
            return false;
        }
        ctx.CopyTexture(slot.pre.get(), s->tex.get());
        strokeSlots.push_back(std::move(slot));
    }
    return true;
}

void Renderer::MeshStrokeDabsMulti(Document& doc, gpu::CommandContext& ctx, MeshScene& s, const std::vector<Dab>& dabs, const BrushSettings& b,
                                   const std::vector<float4>& colors, bool erase, const std::vector<float4>* dabEx) {
    if (!strokeSurface) return;
    // First layer: accumulates the coverage; the others composite with it (symmetry is added by MeshStrokeDabs).
    const u32 sym = 0;
    MeshStrokeDabs(doc, ctx, s, dabs, b, StrokeChannelColor(colors, 0), erase, sym, nullptr, dabEx);
    for (size_t i = 0; i < strokeSlots.size(); ++i) {
        std::swap(strokeSurface, strokeSlots[i].surface);
        std::swap(strokePre, strokeSlots[i].pre);
        MeshStrokeDabs(doc, ctx, s, dabs, b, StrokeChannelColor(colors, i + 1), erase, 2u | sym, nullptr, dabEx);
        std::swap(strokeSurface, strokeSlots[i].surface);
        std::swap(strokePre, strokeSlots[i].pre);
    }
}

void Renderer::MeshWorldDabsMulti(Document& doc, gpu::CommandContext& ctx, MeshScene& s, const std::vector<float4>& dabs, const std::vector<float4>& ex,
                                  const BrushSettings& b, const std::vector<float4>& colors, bool erase) {
    if (!strokeSurface || dabs.empty()) return;
    // The dab array carries (x, y, z, radius); the extra one (alpha, normal).
    std::vector<Dab> d(dabs.size());
    for (size_t i = 0; i < dabs.size(); ++i) d[i] = {dabs[i].x, dabs[i].y, dabs[i].z, dabs[i].w};
    MeshStrokeDabs(doc, ctx, s, d, b, StrokeChannelColor(colors, 0), erase, 256u, nullptr, &ex);
    for (size_t i = 0; i < strokeSlots.size(); ++i) {
        std::swap(strokeSurface, strokeSlots[i].surface);
        std::swap(strokePre, strokeSlots[i].pre);
        MeshStrokeDabs(doc, ctx, s, d, b, StrokeChannelColor(colors, i + 1), erase, 256u | 2u, nullptr, &ex);
        std::swap(strokeSurface, strokeSlots[i].surface);
        std::swap(strokePre, strokeSlots[i].pre);
    }
}

void Renderer::MeshDecalMulti(Document& doc, gpu::CommandContext& ctx, MeshScene& s, gpu::Texture* image, float2 center, float2 halfSize,
                              float rotation, float opacity, const std::vector<float4>& colors, bool firstUsesImageColor) {
    if (!strokeSurface || !image) return;
    // The decal rides in the dab constants: [0] center + half size, [1] cos, sin, opacity.
    std::vector<Dab> d = {{center.x, center.y, halfSize.x, halfSize.y}, {std::cos(rotation), std::sin(rotation), opacity, 0}};
    BrushSettings b;
    b.hardness = 1;
    b.opacity = 1;
    MeshStrokeDabs(doc, ctx, s, d, b, StrokeChannelColor(colors, 0), false, 4u | (firstUsesImageColor ? 8u : 0u), image);
    for (size_t i = 0; i < strokeSlots.size(); ++i) {
        std::swap(strokeSurface, strokeSlots[i].surface);
        std::swap(strokePre, strokeSlots[i].pre);
        MeshStrokeDabs(doc, ctx, s, d, b, StrokeChannelColor(colors, i + 1), false, 4u | 2u, image);
        std::swap(strokeSurface, strokeSlots[i].surface);
        std::swap(strokePre, strokeSlots[i].pre);
    }
}

void Renderer::EndStrokeMulti(Document& doc, gpu::CommandContext& ctx, History& hist, const std::string& label) {
    ReadStrokeTiles(ctx);
    hist.BeginGroup();
    for (auto& slot : strokeSlots) {
        std::swap(strokeSurface, slot.surface);
        std::swap(strokePre, slot.pre);
        SaveStrokePixels(doc, ctx, hist, label);
        std::swap(strokeSurface, slot.surface);
        std::swap(strokePre, slot.pre);
    }
    EndStroke(doc, ctx, hist, label);
    hist.EndGroup();
    strokeSlots.clear();
}

bool Renderer::MeshGenerate(Document& doc, gpu::CommandContext& ctx, MeshScene& s, Id surface, const MeshGenParams& p) {
    Surface* sf = doc.GetSurface(surface);
    auto* k = Kernel("mesh_generator.slang");
    if (!sf || !k || !s.posMap || !s.nrmMap) return false;
    const u32 W = sf->tex->Width(), H = sf->tex->Height();
    if (s.posMap->Width() != W || s.posMap->Height() != H) return false;
    struct Root {
        u32 w, h, type, flags;
        float amount, contrast, noise, noiseScale, seed, blur, pad[2];
    } root = {W, H, (u32)p.type, (p.invert ? 1u : 0u) | (s.maps ? 2u : 0u) | (p.sourceAlpha ? 4u : 0u) | (p.edits ? 8u : 0u) | (p.raw ? 16u : 0u) | (p.sourceValue ? 32u : 0u), p.amount, p.contrast, p.noise, p.noiseScale, p.seed, p.streakLength, {p.detailScale, p.detailMix}};
    struct Gen {
        float4 dir, bmin, bmax, anchor;
    } gen = {{p.dir.x, p.dir.y, p.dir.z, p.dir.w}, {s.data.boundsMin.x, s.data.boundsMin.y, s.data.boundsMin.z, 0}, {s.data.boundsMax.x, s.data.boundsMax.y, s.data.boundsMax.z, 0},
             {(float)p.anchorMode, p.anchorRadius * (float)W / 2048.0f, 0, 0}};
    if (p.type == 8 && !p.source) return false;
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.srv[0] = s.posMap.get();
    d.srv[1] = s.nrmMap.get();
    d.srv[2] = s.maps.get();
    d.srv[3] = p.source;
    d.srv[4] = p.edits;
    d.uav[0] = sf->tex.get();
    memcpy(d.constants, &root, sizeof(root));
    d.numConstants = sizeof(root) / 4;
    d.cbData = &gen;
    d.cbSize = sizeof(gen);
    Dispatch2D(ctx, d, W, H);
    doc.TouchSurface(surface);
    return true;
}

bool Renderer::MeshProject(Document& doc, gpu::CommandContext& ctx, MeshScene& s, Id surface, gpu::Texture* image, const MeshProjectParams& p) {
    Surface* sf = doc.GetSurface(surface);
    auto* k = Kernel("mesh_triplanar.slang");
    if (!sf || !k || !image || !s.posMap || !s.nrmMap) return false;
    const u32 W = sf->tex->Width(), H = sf->tex->Height();
    if (s.posMap->Width() != W || s.posMap->Height() != H) return false;
    struct Root {
        u32 w, h, mode;
        float scale, rotation, sharpness, lo, hi, ox, oy, contrast;
        u32 invert;
    } root = {W, H, (u32)p.mode, p.scale, p.rotation, p.sharpness, p.lo, p.hi, p.offsetX, p.offsetY, p.contrast, p.invert ? 1u : 0u};
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.srv[0] = s.posMap.get();
    d.srv[1] = s.nrmMap.get();
    d.srv[2] = image;
    d.cbData = p.frame;
    d.cbSize = sizeof(p.frame);
    d.uav[0] = sf->tex.get();
    SetConstants(d, root);
    Dispatch2D(ctx, d, W, H);
    doc.CancelPendingClear(surface);
    doc.TouchSurface(surface);
    return true;
}

bool LoadEnvironment(MeshScene& s, const std::string& path, std::string* error) {
    int w = 0, h = 0, comp = 0;
    float* src = nullptr;
    std::vector<float> builtin;
    if (!path.empty() && path[0] == '*') {
        // Built-in environment (also used by the ray-traced view and the render tab).
        auto env = MakeProceduralEnvironment(path);
        if (!env) { if (error) *error = "environnement inconnu"; return false; }
        w = env->width;
        h = env->height;
        builtin.resize((size_t)w * h * 3);
        for (size_t i = 0; i < (size_t)w * h; ++i) {
            builtin[i * 3] = env->pixels[i].x;
            builtin[i * 3 + 1] = env->pixels[i].y;
            builtin[i * 3 + 2] = env->pixels[i].z;
        }
        src = builtin.data();
    } else {
        FILE* f = nullptr;
        if (_wfopen_s(&f, Widen(path).c_str(), L"rb") != 0 || !f) { if (error) *error = "fichier introuvable"; return false; }
        src = stbi_loadf_from_file(f, &w, &h, &comp, 3);
        fclose(f);
        if (!src) { if (error) *error = "image illisible"; return false; }
    }
    // Resample to 1024 x 512 (bilinear, wrapping horizontally), then box-downsample 5 times.
    const int W = 1024, H = 512, levels = 6;
    auto at = [&](int x, int y) {
        x = ((x % w) + w) % w;
        y = std::clamp(y, 0, h - 1);
        const float* p = &src[((size_t)y * w + x) * 3];
        return float4{p[0], p[1], p[2], 1};
    };
    std::vector<std::vector<float4>> lv(levels);
    lv[0].resize((size_t)W * H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            float fx = (x + 0.5f) * w / W - 0.5f, fy = (y + 0.5f) * h / H - 0.5f;
            int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy);
            float tx = fx - x0, ty = fy - y0;
            float4 a = at(x0, y0), b = at(x0 + 1, y0), c = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
            auto mix = [](float4 p, float4 q, float t) { return float4{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, p.z + (q.z - p.z) * t, 1}; };
            lv[0][(size_t)y * W + x] = mix(mix(a, b, tx), mix(c, d, tx), ty);
        }
    if (builtin.empty()) stbi_image_free(src);
    for (int k = 1; k < levels; ++k) {
        int pw = W >> (k - 1), ph = H >> (k - 1), cw = W >> k, ch = H >> k;
        lv[k].resize((size_t)cw * ch);
        // 2x2 box + a light 3-tap blur so rough levels stay smooth.
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) {
                float4 sum = {};
                for (int dy = -1; dy <= 2; ++dy)
                    for (int dx = -1; dx <= 2; ++dx) {
                        int sx = ((2 * x + dx) % pw + pw) % pw, sy = std::clamp(2 * y + dy, 0, ph - 1);
                        float wgt = (dx == -1 || dx == 2 ? 0.5f : 1.0f) * (dy == -1 || dy == 2 ? 0.5f : 1.0f);
                        const float4& p = lv[k - 1][(size_t)sy * pw + sx];
                        sum.x += p.x * wgt; sum.y += p.y * wgt; sum.z += p.z * wgt;
                    }
                lv[k][(size_t)y * cw + x] = {sum.x / 9.0f, sum.y / 9.0f, sum.z / 9.0f, 1};
            }
    }
    s.envW = W;
    s.envH = 0;
    for (int k = 0; k < levels; ++k) s.envH += H >> k;
    s.envPixels.assign((size_t)s.envW * s.envH, float4{0, 0, 0, 1});
    u32 y0 = 0;
    for (int k = 0; k < levels; ++k) {
        int cw = W >> k, ch = H >> k;
        for (int y = 0; y < ch; ++y) memcpy(&s.envPixels[(size_t)(y0 + y) * W], &lv[k][(size_t)y * cw], cw * sizeof(float4));
        y0 += ch;
    }
    s.envName = PathUtf8(Utf8Path(path).filename());
    for (auto& [id, label] : ProceduralEnvironments()) if (id == path) s.envName = label;
    s.envPath = path;
    return true;
}

}  // namespace sx
