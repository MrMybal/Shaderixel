// Canvas-level operations: image size, canvas size, crop, rotate, flip.
#include "doc/ShapePaths.h"
#include "render/Renderer.h"
#include "render/Dispatch.h"
#include "render/SeamCarve.h"

#include <cmath>
#include <set>

namespace sx {

namespace {
struct ResampleRoot {
    u32 dw, dh, sw, sh;
    float4 m;
    float2 t;
    u32 interp, flags;
    float4 outside;
};
}  // namespace

namespace {
// What the document keeps as coordinates, not as pixels (texts, shapes, smart objects, paths, guides, artboards, trims),
// follows an operation on the whole canvas. `h` maps the new pixels to the old ones, as for the pixels (3x3, row by row).
// A text or a shape that cannot be described any more (a text turned or mirrored...) keeps its pixels and becomes a
// pixel layer: drawn again from its old description, it would jump back.
class CanvasMap {
public:
    CanvasMap(const float h[9], u32 newW, u32 newH) : width(newW), height(newH) {
        const double a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], g = h[5], p = h[6], q = h[7], r = h[8];
        const double inv[9] = {e * r - g * q, c * q - b * r, b * g - c * e, g * p - d * r, a * r - c * p, c * d - a * g, d * q - e * p, b * p - a * q, a * e - b * d};
        const double det = a * inv[0] + b * inv[3] + c * inv[6];
        valid = std::abs(det) > 1e-12 && std::abs(inv[8]) > 1e-12;
        if (!valid) return;
        for (int i = 0; i < 9; ++i) f[i] = inv[i] / inv[8];
        affine = std::abs(f[6]) < 1e-9 && std::abs(f[7]) < 1e-9;
        const double x = std::hypot(f[0], f[3]), y = std::hypot(f[1], f[4]);
        scale = (float)std::sqrt(std::max(1e-12, std::abs(f[0] * f[4] - f[1] * f[3])));
        const double tiny = 1e-5 * scale;
        straight = affine && std::abs(f[1]) < tiny && std::abs(f[3]) < tiny;
        swapped = affine && std::abs(f[0]) < tiny && std::abs(f[4]) < tiny;
        upright = straight && f[0] > 0 && f[4] > 0;
        // (3 %: the sizes are whole pixels, a small image never keeps its ratio exactly)
        uniform = affine && std::abs(x - y) < 0.03 * scale && std::abs(f[0] - f[4]) < 0.03 * scale && std::abs(f[1] + f[3]) < 0.03 * scale;
        angle = (float)(std::atan2(f[3], f[0]) * 57.29577951308232);
    }

    void Apply(DocState& s) const {
        if (!valid) return;
        for (Layer& l : s.layers) {
            if (l.kind == LayerKind::Text && !Text(l.text)) l.kind = LayerKind::Pixel;
            if (l.kind == LayerKind::Shape && !Shape(l.shape)) l.kind = LayerKind::Pixel;
            if (l.kind == LayerKind::Smart) for (float2& c : l.smartCorners) c = At(c);
            if (l.artboard && affine && (straight || swapped)) l.board = Box(l.board);
        }
        if (uniform && scale != 1) {  // sizes of the shared text styles, in pixels
            for (auto& c : s.charStyles) { c.size *= scale; c.baseline *= scale; }
            for (auto& p : s.paraStyles) { p.spaceBefore *= scale; p.indentLeft *= scale; p.indentFirst *= scale; }
        }
        for (auto& path : s.paths) Path(path.subpaths);
        for (auto& comp : s.comps) for (auto& e : comp.entries) for (float2& c : e.corners) c = At(c);
        for (auto& frame : s.animFrames) for (auto& e : frame.entries) for (float2& c : e.corners) c = At(c);
        if (straight || swapped) {
            std::vector<float> x, y;
            for (float g : s.guidesX) (straight ? x : y).push_back(straight ? At({g, 0}).x : At({g, 0}).y);
            for (float g : s.guidesY) (straight ? y : x).push_back(straight ? At({0, g}).y : At({0, g}).x);
            std::erase_if(x, [&](float g) { return g < 0 || g > (float)width; });
            std::erase_if(y, [&](float g) { return g < 0 || g > (float)height; });
            s.guidesX = std::move(x);
            s.guidesY = std::move(y);
            for (Trim& t : s.trimSheet.trims) {
                t.r = Box(t.r).Clipped((int)width, (int)height);
                if (swapped) std::swap(t.tileX, t.tileY);
            }
            std::erase_if(s.trimSheet.trims, [](const Trim& t) { return t.r.Empty(); });
            if (s.activeTrim >= (int)s.trimSheet.trims.size()) s.activeTrim = -1;
        }
    }

private:
    float2 At(float2 p) const {
        const double w = affine ? 1.0 : f[6] * p.x + f[7] * p.y + f[8], safe = std::abs(w) < 1e-9 ? 1e-9 : w;
        return {(float)((f[0] * p.x + f[1] * p.y + f[2]) / safe), (float)((f[3] * p.x + f[4] * p.y + f[5]) / safe)};
    }
    Rect Box(const Rect& r) const {
        const float2 p = At({(float)r.x0, (float)r.y0}), q = At({(float)r.x1, (float)r.y1});
        return {(int)std::lround(std::min(p.x, q.x)), (int)std::lround(std::min(p.y, q.y)), (int)std::lround(std::max(p.x, q.x)), (int)std::lround(std::max(p.y, q.y))};
    }
    bool Text(TextStyle& t) const {
        if (!upright || !uniform) return false;
        t.pos = At(t.pos);
        t.size *= scale;
        for (float2& p : t.path) p = At(p);
        t.pathOffset *= scale;
        return true;
    }
    // Frame of a shape or of one of its components: rectangle, rotation around its center, corner radius.
    bool Frame(int type, float4& r, float& radius, float& rotation) const {
        const float2 p = At({r.x, r.y}), q = At({r.z, r.w});
        if (type == 2) {  // line: its two ends
            if (!affine) return false;
            r = {p.x, p.y, q.x, q.y};
            return true;
        }
        const bool square = rotation == 0 && (upright || ((straight || swapped) && (type == 0 || type == 1)));
        if (square) {
            r = {std::min(p.x, q.x), std::min(p.y, q.y), std::max(p.x, q.x), std::max(p.y, q.y)};
        } else if (uniform) {
            const float2 c = At({(r.x + r.z) * 0.5f, (r.y + r.w) * 0.5f});
            const float2 half = {std::abs(r.z - r.x) * 0.5f * scale, std::abs(r.w - r.y) * 0.5f * scale};
            r = {c.x - half.x, c.y - half.y, c.x + half.x, c.y + half.y};
            rotation += angle;
        } else {
            return false;
        }
        if (type == 0) radius *= scale;  // (a ratio for the star)
        return true;
    }
    bool Shape(ShapeStyle& s) const {
        ShapeStyle out = s;
        if (!Frame(out.type, out.rect, out.radius, out.rotation)) return false;
        for (ShapePart& p : out.parts) if (!Frame(p.type, p.rect, p.radius, p.rotation)) return false;
        out.strokeWidth *= scale;
        s = std::move(out);
        return true;
    }
    void Path(std::vector<SubPath>& subs) const {
        for (auto& sub : subs) for (auto& a : sub.pts) { a.p = At(a.p); a.in = At(a.in); a.out = At(a.out); }
    }

    double f[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};  // old pixels -> new pixels
    u32 width, height;
    float scale = 1, angle = 0;
    bool valid = false, affine = false, straight = false, swapped = false, upright = false, uniform = false;
};
}  // namespace

bool Renderer::ResampleCanvas(Document& doc, gpu::CommandContext& ctx, History& hist, u32 newW, u32 newH, const float m[6], int interp,
                              const std::string& label) {
    if (newW == 0 || newH == 0 || newW > 16384 || newH > 16384) return false;
    auto* k = Kernel("resample.slang");
    if (!k) return false;
    DocState before = doc.S();
    DocState& s = doc.S();
    std::set<Id> masks;
    for (auto& l : s.layers) if (l.mask) masks.insert(l.mask);
    for (auto& [id, surf] : s.surfaces) {
        if (!surf.tex) continue;
        auto fmt = surf.tex->GetFormat();
        auto tex = gpu::Dev().CreateTexture(newW, newH, fmt, "Surface");
        if (!tex) { doc.S() = before; return false; }  // out of video memory: every layer keeps its size
        gpu::DispatchDesc d;
        d.pipeline = k;
        d.srv[0] = surf.tex.get();
        d.uav[0] = tex.get();
        float4 outside = masks.count(id) ? float4{1, 1, 1, 1} : float4{0, 0, 0, 0};
        SetConstants(d, ResampleRoot{newW, newH, surf.tex->Width(), surf.tex->Height(), {m[0], m[1], m[3], m[4]}, {m[2], m[5]}, (u32)interp, 0u, outside});
        Dispatch2D(ctx, d, newW, newH);
        surf.tex = tex;
    }
    const float whole[9] = {m[0], m[1], m[2], m[3], m[4], m[5], 0, 0, 1};
    CanvasMap(whole, newW, newH).Apply(s);
    s.width = newW;
    s.height = newH;
    doc.InvalidateSurfaces();
    doc.SyncGraph();
    hist.PushState(label, before, doc.S());
    return true;
}

bool Renderer::ResampleCanvasPerspective(Document& doc, gpu::CommandContext& ctx, History& hist, u32 newW, u32 newH, const float h[9], int interp,
                                         const std::string& label) {
    if (newW == 0 || newH == 0 || newW > 16384 || newH > 16384) return false;
    auto* k = Kernel("resample_persp.slang");
    if (!k) return false;
    struct PerspRoot {
        u32 dw, dh, sw, sh;
        float h0[3];
        u32 interp;
        float h1[3];
        u32 pad0;
        float h2[3];
        u32 pad1;
    };
    DocState before = doc.S();
    DocState& s = doc.S();
    std::set<Id> masks;
    for (auto& l : s.layers) if (l.mask) masks.insert(l.mask);
    if (s.selection) masks.insert(s.selection);
    for (auto& [id, surf] : s.surfaces) {
        if (!surf.tex) continue;
        auto tex = gpu::Dev().CreateTexture(newW, newH, surf.tex->GetFormat(), "Surface");
        if (!tex) { doc.S() = before; return false; }
        gpu::DispatchDesc d;
        d.pipeline = k;
        d.srv[0] = surf.tex.get();
        d.uav[0] = tex.get();
        PerspRoot r{newW, newH, surf.tex->Width(), surf.tex->Height(), {h[0], h[1], h[2]}, (u32)interp | (masks.count(id) && id != s.selection ? 256u : 0u),
                    {h[3], h[4], h[5]}, 0, {h[6], h[7], h[8]}, 0};
        SetConstants(d, r);
        Dispatch2D(ctx, d, newW, newH);
        surf.tex = tex;
    }
    CanvasMap(h, newW, newH).Apply(s);
    s.width = newW;
    s.height = newH;
    doc.InvalidateSurfaces();
    doc.SyncGraph();
    hist.PushState(label, before, doc.S());
    return true;
}

void Renderer::WarpPerspective(gpu::CommandContext& ctx, gpu::Texture* src, gpu::Texture* dst, const float h[9], float4 srcRect, float2 tiles, float opacity) {
    auto* k = Kernel("warp_persp.slang");
    if (!k || !src || !dst) return;
    struct Params {
        float4 h0, h1, h2, rect;
        float2 tiles;
        float opacity, pad;
    } p{{h[0], h[1], h[2], 0}, {h[3], h[4], h[5], 0}, {h[6], h[7], h[8], 0}, srcRect, tiles, opacity, 0};
    struct { u32 dw, dh, sw, sh; } root = {dst->Width(), dst->Height(), src->Width(), src->Height()};
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.srv[0] = src;
    d.uav[0] = dst;
    SetConstants(d, root);
    d.cbData = &p;
    d.cbSize = sizeof(p);
    Dispatch2D(ctx, d, dst->Width(), dst->Height());
}

gpu::TexturePtr Renderer::ScaleTexture(gpu::CommandContext& ctx, gpu::Texture* src, const Rect& srcRect, u32 w, u32 h) {
    auto* k = Kernel("resample.slang");
    if (!k || !src || !w || !h || srcRect.Empty()) return nullptr;
    auto dst = gpu::Dev().CreateTexture(w, h, src->GetFormat(), "Scaled");
    if (!dst) return nullptr;
    const float sx = (float)srcRect.Width() / w, sy = (float)srcRect.Height() / h;
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.srv[0] = src;
    d.uav[0] = dst.get();
    SetConstants(d, ResampleRoot{w, h, src->Width(), src->Height(), {sx, 0, 0, sy}, {(float)srcRect.x0, (float)srcRect.y0}, 2u, 0u, float4{0, 0, 0, 0}});
    Dispatch2D(ctx, d, w, h);
    return dst;
}

bool Renderer::CarveCanvas(Document& doc, gpu::CommandContext& ctx, History& hist, u32 newW, u32 newH, const SeamCarveResult& r,
                           const std::string& label) {
    if (newW == 0 || newH == 0 || newW > 16384 || newH > 16384 || r.newW == 0 || r.newH == 0) return false;
    if (r.mapX.size() < (size_t)r.newW * r.h || r.mapY.size() < (size_t)r.newW * r.newH) return false;
    auto* k = Kernel("carve.slang");
    if (!k) return false;
    auto mapX = gpu::Dev().CreateTexture(r.newW, r.h, gpu::Format::R32F, "CarveMapX");
    auto mapY = gpu::Dev().CreateTexture(r.newW, r.newH, gpu::Format::R32F, "CarveMapY");
    if (!mapX || !mapY) return false;
    ctx.Upload(mapX.get(), r.mapX.data(), r.newW * sizeof(float));
    ctx.Upload(mapY.get(), r.mapY.data(), r.newW * sizeof(float));
    struct CarveRoot {
        u32 dw, dh, sw, sh;
        u32 mxw, mxh, myw, myh;
        float2 red;
        u32 pad[2];
    };
    DocState before = doc.S();
    DocState& s = doc.S();
    for (auto& [id, surf] : s.surfaces) {
        if (!surf.tex) continue;
        auto tex = gpu::Dev().CreateTexture(newW, newH, surf.tex->GetFormat(), "Surface");
        if (!tex) { doc.S() = before; return false; }
        gpu::DispatchDesc d;
        d.pipeline = k;
        d.srv[0] = surf.tex.get();
        d.srv[1] = mapX.get();
        d.srv[2] = mapY.get();
        d.uav[0] = tex.get();
        SetConstants(d, CarveRoot{newW, newH, surf.tex->Width(), surf.tex->Height(), r.newW, r.h, r.newW, r.newH, {(float)r.w, (float)r.h}, {0, 0}});
        Dispatch2D(ctx, d, newW, newH);
        surf.tex = tex;
    }
    // Seams are no regular change: texts and shapes keep the pixels just computed, the rest follows the proportions.
    for (Layer& l : s.layers) if (l.kind == LayerKind::Text || l.kind == LayerKind::Shape) l.kind = LayerKind::Pixel;
    const float ratio[9] = {(float)s.width / newW, 0, 0, 0, (float)s.height / newH, 0, 0, 0, 1};
    CanvasMap(ratio, newW, newH).Apply(s);
    s.width = newW;
    s.height = newH;
    doc.InvalidateSurfaces();
    doc.SyncGraph();
    hist.PushState(label, before, doc.S());
    return true;
}

namespace {
struct ShapeCB {
    float4 rect, fill, stroke;
    u32 w, h, type, flags;
    float radius, strokeWidth, rotation;
    i32 sides;
    u32 partCount, pad[3];
    float4 partRect[8], partParam[8], partOp[8];
    float4 sdfBox;  // custom shape: distance field over [x, y] .. [x + z, y + w] (frame coordinates around its center)
};
}  // namespace

void Renderer::RenderShape(Document& doc, gpu::CommandContext& ctx, Id surface, const ShapeStyle& s) {
    Surface* sf = doc.GetSurface(surface);
    auto* k = Kernel("shape.slang");
    if (!sf || !k) return;
    auto lin = [](float4 c) { return float4{SrgbToLinear(c.x), SrgbToLinear(c.y), SrgbToLinear(c.z), c.w}; };
    ShapeCB cb;
    cb.rect = s.rect;
    cb.fill = lin(s.fill);
    cb.stroke = lin(s.stroke);
    cb.w = sf->tex->Width();
    cb.h = sf->tex->Height();
    cb.type = (u32)s.type;
    cb.flags = (s.fillOn ? 1u : 0u) | (s.strokeOn ? 2u : 0u);
    cb.radius = s.type == 4 ? s.radius : s.radius;
    cb.strokeWidth = s.strokeWidth;
    cb.rotation = s.rotation * 3.14159265f / 180.0f;
    cb.sides = s.sides;
    cb.partCount = (u32)std::min<size_t>(s.parts.size(), 8);
    for (u32 i = 0; i < cb.partCount; ++i) {
        const ShapePart& p = s.parts[i];
        cb.partRect[i] = p.rect;
        cb.partParam[i] = {(float)p.type, p.radius, (float)p.sides, p.rotation * 3.14159265f / 180.0f};
        cb.partOp[i] = {(float)p.op, 0, 0, 0};
    }
    gpu::DispatchDesc d;
    d.pipeline = k;
    d.uav[0] = sf->tex.get();
    if (s.type == 5 && !s.custom.empty()) {
        // Custom outline: signed distance field computed on the CPU (cached per surface).
        const float bw = std::max(1.0f, std::abs(s.rect.z - s.rect.x)), bh = std::max(1.0f, std::abs(s.rect.w - s.rect.y));
        const float margin = s.strokeWidth + 4;
        u64 key = s.CustomHash();
        for (u64 part : {(u64)(bw * 16), (u64)(bh * 16), (u64)(margin * 64)}) key = (key ^ part) * 1099511628211ull;
        for (auto it = shapeSdf.begin(); it != shapeSdf.end();) it = doc.GetSurface(it->first) ? std::next(it) : shapeSdf.erase(it);
        auto& cache = shapeSdf[surface];
        if (cache.key != key || !cache.tex) {
            std::vector<float> field;
            int tw = 0, th = 0;
            float scale = 1;
            ShapeDistanceField(s.custom, bw, bh, margin, 1024, field, tw, th, scale);
            cache.tex = gpu::Dev().CreateTexture((u32)tw, (u32)th, gpu::Format::R32F, "ShapeSDF");
            ctx.Upload(cache.tex.get(), field.data(), (u32)tw * sizeof(float));
            cache.key = key;
            cache.box = {-bw * 0.5f - margin, -bh * 0.5f - margin, tw / scale, th / scale};
        }
        d.srv[0] = cache.tex.get();
        cb.sdfBox = cache.box;
    }
    {
        // Only the shape's (rotated) extent receives non-zero pixels.
        Rect all;
        auto add = [&](const float4& r) {
            float cx = (r.x + r.z) * 0.5f, cy = (r.y + r.w) * 0.5f;
            float rad = 0.5f * std::sqrt((r.z - r.x) * (r.z - r.x) + (r.w - r.y) * (r.w - r.y)) + s.strokeWidth + 4;
            all.Merge({(int)std::floor(cx - rad), (int)std::floor(cy - rad), (int)std::ceil(cx + rad), (int)std::ceil(cy + rad)});
        };
        add(s.rect);
        for (u32 i = 0; i < cb.partCount; ++i) if (s.parts[i].op == 0 || s.parts[i].op == 3) add(s.parts[i].rect);
        d.uavRect[0] = all;
    }
    d.cbData = &cb;
    d.cbSize = sizeof(cb);
    Dispatch2D(ctx, d, cb.w, cb.h);
    doc.TouchSurface(surface);
}

}  // namespace sx
