#include "doc/History.h"
#include "core/Deflate.h"

#include <stb_image.h>

namespace sx {

namespace {
constexpr size_t kMaxEntries = 300;
constexpr size_t kKeepOnGpu = 2;           // the latest steps always stay on the GPU (instant undo)

u64 TextureBytes(const gpu::TexturePtr& t) {
    if (!t) return 0;
    return t->Sparse() ? t->MappedBytes() : (u64)t->Width() * t->Height() * gpu::BytesPerPixel(t->GetFormat());
}

// Compressions of steps dropped before the end: waiting for them here would freeze the interface.
std::vector<std::future<std::pair<History::CpuPixels, History::CpuPixels>>>& Retired() {
    static std::vector<std::future<std::pair<History::CpuPixels, History::CpuPixels>>> list;
    return list;
}

// Pixels grouped by byte position (all first bytes, all second bytes...): half floats compress far better.
std::vector<u8> Shuffle(const std::vector<u8>& in, u32 bpp) {
    std::vector<u8> out(in.size());
    const size_t n = bpp ? in.size() / bpp : 0;
    for (u32 b = 0; b < bpp; ++b)
        for (size_t i = 0; i < n; ++i) out[b * n + i] = in[i * bpp + b];
    return out;
}

std::vector<u8> Unshuffle(const std::vector<u8>& in, u32 bpp) {
    std::vector<u8> out(in.size());
    const size_t n = bpp ? in.size() / bpp : 0;
    for (u32 b = 0; b < bpp; ++b)
        for (size_t i = 0; i < n; ++i) out[i * bpp + b] = in[b * n + i];
    return out;
}
}  // namespace

u64 (*History::Gesture)() = nullptr;
bool (*History::UserActing)() = nullptr;
std::function<void(History&, const DocState&)> History::BeforeState;

void History::BeginGroup() {
    if (groupDepth++ != externalDepth) return;
    if (externalDepth && !(UserActing && UserActing())) return;  // part of the assistant's group
    // The same drag continues: its steps stay one.
    const u64 gesture = Gesture ? Gesture() : 0;
    if (gesture && cursor == entries.size() && cursor && entries.back().gesture == gesture && entries.back().group) {
        currentGroup = entries.back().group;
        return;
    }
    currentGroup = ++groupCounter;
}

void History::EndGroup() {
    if (groupDepth <= externalDepth) return;  // no matching BeginGroup
    if (--groupDepth == externalDepth) currentGroup = externalDepth ? externalGroup : 0;
}

void History::BeginExternalGroup() {
    if (groupDepth != externalDepth) return;
    if (!externalDepth) externalGroup = ++groupCounter;
    ++externalDepth;
    ++groupDepth;
    currentGroup = externalGroup;
}

bool History::EndExternalGroup() {
    if (!externalDepth) return false;
    --externalDepth;
    --groupDepth;
    if (!externalDepth && !groupDepth) currentGroup = 0;
    return true;
}

void History::Retire(Entry& e) {
    if (e.packing.valid()) Retired().push_back(std::move(e.packing));
}

// Textures a step brings in (new surfaces, or new pixels under an existing id: resize, crop, snapshot
// restore) are owned (memory-wise) by it.
u64 History::StateBytes(const Entry& e) {
    u64 bytes = 0;
    for (auto& [id, s] : e.after.surfaces) {
        auto it = e.before.surfaces.find(id);
        if (it == e.before.surfaces.end() || it->second.tex != s.tex) bytes += TextureBytes(s.tex);
    }
    return bytes;
}

HistoryLimits& History::Limits() {
    static HistoryLimits limits;
    return limits;
}

History::CpuPixels History::Pack(const gpu::Readback& rb) {
    CpuPixels c;
    c.w = rb.width;
    c.h = rb.height;
    c.format = rb.format;
    c.rawSize = rb.data.size();
    // Compressed in chunks (each: raw size, compressed size, zlib stream): the decoder takes int sizes.
    const std::vector<u8> sh = Shuffle(rb.data, gpu::BytesPerPixel(rb.format));
    constexpr size_t kChunk = 256u << 20;
    for (size_t off = 0; off < sh.size(); off += kChunk) {
        const u32 raw = (u32)std::min(kChunk, sh.size() - off);
        const std::vector<u8> z = deflate::ZlibCompress(sh.data() + off, raw, 1);
        const u32 zs = (u32)z.size();
        const size_t at = c.z.size();
        c.z.resize(at + 8 + z.size());
        memcpy(&c.z[at], &raw, 4);
        memcpy(&c.z[at + 4], &zs, 4);
        memcpy(&c.z[at + 8], z.data(), z.size());
    }
    return c;
}

gpu::TexturePtr History::Unpack(const CpuPixels& c, gpu::CommandContext& ctx) {
    std::vector<u8> raw(c.rawSize);
    size_t in = 0, out = 0;
    while (in + 8 <= c.z.size() && out < raw.size()) {
        u32 rs, zs;
        memcpy(&rs, &c.z[in], 4);
        memcpy(&zs, &c.z[in + 4], 4);
        if (in + 8 + zs > c.z.size() || out + rs > raw.size()) return nullptr;
        const int got = stbi_zlib_decode_buffer((char*)raw.data() + out, (int)rs, (const char*)c.z.data() + in + 8, (int)zs);
        if (got != (int)rs) return nullptr;
        in += 8 + zs;
        out += rs;
    }
    if (out != raw.size()) return nullptr;
    raw = Unshuffle(raw, gpu::BytesPerPixel(c.format));
    auto t = gpu::Dev().CreateTexture(c.w, c.h, c.format, "UndoPixels");
    if (!t) return nullptr;
    ctx.Upload(t.get(), raw.data(), c.w * gpu::BytesPerPixel(c.format));
    return t;
}

void History::Push(Entry&& e) {
    e.group = externalDepth && groupDepth == externalDepth && UserActing && UserActing() ? 0 : currentGroup;
    if (Gesture) e.gesture = Gesture();
    ++revision;
    // Drop the redo branch.
    while (entries.size() > cursor) {
        Account(entries.back(), -1);
        Retire(entries.back());
        entries.pop_back();
    }
    const auto isState = [](const Entry& x) { return !x.paint && !x.color && !x.custom; };
    if (e.gesture && !entries.empty() && isState(e)) {
        Entry& last = entries.back();
        if (isState(last) && last.gesture == e.gesture && last.group == e.group && last.label == e.label) {
            Account(last, -1);
            last.after = std::move(e.after);
            last.bytes = StateBytes(last);
            Account(last, 1);
            return;
        }
    }
    Account(e, 1);
    entries.push_back(std::move(e));
    // Trim oldest entries (whole groups).
    const HistoryLimits& lim = Limits();
    while (entries.size() > 1 && (entries.size() > kMaxEntries || gpuBytes > lim.gpuMax || ramBytes > lim.ramMax)) {
        u32 g = entries.front().group;
        if (g && g == currentGroup) break;  // never the start of the group being recorded (one step for every layer)
        do {
            Account(entries.front(), -1);
            Retire(entries.front());
            entries.erase(entries.begin());
        } while (g && entries.size() > 1 && entries.front().group == g);
    }
    cursor = entries.size();
}

void History::Account(const Entry& e, int sign) {
    const u64 gpu = e.bytes, ram = e.cpuBefore.z.size() + e.cpuAfter.z.size();
    if (sign > 0) {
        gpuBytes += gpu;
        ramBytes += ram;
    } else {
        gpuBytes -= std::min(gpuBytes, gpu);
        ramBytes -= std::min(ramBytes, ram);
    }
}

void History::PushState(const std::string& label, const DocState& before, const DocState& after) {
    if (BeforeState) BeforeState(*this, before);
    Entry e;
    e.label = label;
    e.before = before;
    e.after = after;
    e.bytes = StateBytes(e);
    Push(std::move(e));
}

void History::PushColorSettings(const std::string& label, const ColorSettings& before, const ColorSettings& after) {
    Entry e;
    e.label = label;
    e.color = true;
    e.colorBefore = before;
    e.colorAfter = after;
    Push(std::move(e));
}

void History::PushCustom(const std::string& label, std::function<void(bool undo)> apply) {
    Entry e;
    e.label = label;
    e.custom = std::move(apply);
    Push(std::move(e));
}

void History::PushPaint(const std::string& label, Id surface, const Rect& r, gpu::TexturePtr before, gpu::TexturePtr after, gpu::ReadbackPtr tiles) {
    Entry e;
    e.label = label;
    e.paint = true;
    e.surface = surface;
    e.rect = r;
    e.tiles = std::move(tiles);
    e.bytes = TextureBytes(before) + TextureBytes(after);
    e.pixelsBefore = std::move(before);
    e.pixelsAfter = std::move(after);
    Push(std::move(e));
}

void History::CompactTiles(Entry& e, gpu::CommandContext& ctx) {
    const auto rb = std::move(e.tiles);
    constexpr u32 tile = 64;
    const int w = e.rect.Width(), h = e.rect.Height();
    if (rb->format != gpu::Format::R32F || rb->width != ((u32)w+63)/64 || rb->height != ((u32)h+63)/64 ||
        rb->data.size() != (size_t)rb->width * rb->height * sizeof(float)) return;
    std::vector<Rect> regions;
    for (u32 y = 0; y < rb->height; ++y)
        for (u32 x = 0; x < rb->width; ++x) {
            float touched;
            memcpy(&touched, rb->data.data() + ((size_t)y*rb->width+x)*sizeof(float), sizeof(float));
            if (touched > 0) regions.push_back({(int)x*64, (int)y*64, std::min((int)(x+1)*64, w), std::min((int)(y+1)*64, h)});
        }
    if (regions.empty()) {
        Account(e, -1);
        e.pixelsBefore.reset();
        e.pixelsAfter.reset();
        e.bytes = 0;
        return;
    }
    const u32 cols = std::clamp((u32)std::ceil(std::sqrt((double)regions.size())), ((u32)regions.size()+rb->height-1)/rb->height, rb->width);
    const u32 rows = ((u32)regions.size()+cols-1)/cols;
    if ((u64)cols*rows*tile*tile >= (u64)w*h || rows > rb->height) return;
    auto pack = [&](const gpu::TexturePtr& src) {
        auto dest = gpu::Dev().CreateTexture(cols*tile, rows*tile, src->GetFormat(), "UndoTiles");
        if (dest) for (size_t i = 0; i < regions.size(); ++i)
            ctx.CopyRegion(dest.get(), (u32)(i%cols)*tile, (u32)(i/cols)*tile, src.get(), regions[i]);
        return dest;
    };
    auto before = pack(e.pixelsBefore), after = pack(e.pixelsAfter);
    if (!before || !after) return;
    Account(e, -1);
    e.tileRects = std::move(regions);
    e.packCols = cols;
    e.pixelsBefore = std::move(before);
    e.pixelsAfter = std::move(after);
    e.bytes = TextureBytes(e.pixelsBefore) + TextureBytes(e.pixelsAfter);
    Account(e, 1);
}

void History::Maintain(gpu::CommandContext& ctx) {
    std::erase_if(Retired(), [](auto& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
    if (!entries.empty()) {
        Entry& e = entries[refresh++ % entries.size()];
        if (!e.paint && !e.color && !e.custom) {
            Account(e, -1);
            e.bytes = StateBytes(e);
            Account(e, 1);
        }
    }
    for (Entry& e : entries)
        if (e.tiles && e.tiles->ready) CompactTiles(e, ctx);
    // Older paint steps beyond the GPU budget: read back, compressed in the background, then their GPU copies freed.
    int started = 0;
    // GPU bytes that stay once the transfers in flight are done.
    u64 staying = gpuBytes;
    for (const Entry& e : entries)
        if (e.offload == Offload::Reading || e.offload == Offload::Packing) staying -= std::min(staying, e.bytes);
    for (size_t i = 0; i < entries.size(); ++i) {
        Entry& e = entries[i];
        if (!e.paint || e.tiles || (!e.bytes && e.offload == Offload::Gpu)) continue;
        if (e.offload == Offload::Reading && (!e.rbBefore || e.rbBefore->ready) && (!e.rbAfter || e.rbAfter->ready)) {
            auto rbB = e.rbBefore, rbA = e.rbAfter;
            e.packing = std::async(std::launch::async, [rbB, rbA] {
                std::pair<CpuPixels, CpuPixels> out;
                if (rbB) out.first = Pack(*rbB);
                if (rbA) out.second = Pack(*rbA);
                return out;
            });
            e.offload = Offload::Packing;
        } else if (e.offload == Offload::Packing && e.packing.valid() && e.packing.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            Account(e, -1);
            auto packed = e.packing.get();
            e.cpuBefore = std::move(packed.first);
            e.cpuAfter = std::move(packed.second);
            e.pixelsBefore.reset();
            e.pixelsAfter.reset();
            e.rbBefore.reset();
            e.rbAfter.reset();
            e.bytes = 0;
            e.offload = Offload::Cpu;
            Account(e, 1);
        } else if (e.offload == Offload::Gpu && staying > Limits().gpuTarget && i + kKeepOnGpu < entries.size() && started < 2) {
            staying -= std::min(staying, e.bytes);
            if (e.pixelsBefore) e.rbBefore = ctx.ReadbackTexture(e.pixelsBefore.get());
            if (e.pixelsAfter) e.rbAfter = ctx.ReadbackTexture(e.pixelsAfter.get());
            e.offload = Offload::Reading;
            ++started;
        }
    }
}

void History::ApplyPaint(Document& doc, gpu::CommandContext& ctx, const Entry& e, gpu::Texture* pixels) {
    Surface* s = doc.GetSurface(e.surface);
    if (!s || !pixels) return;
    if (e.packCols) {
        for (size_t i = 0; i < e.tileRects.size(); ++i) {
            const Rect& dst = e.tileRects[i];
            const int x = (int)(i % e.packCols)*64, y = (int)(i / e.packCols)*64;
            ctx.CopyRegion(s->tex.get(), e.rect.x0 + dst.x0, e.rect.y0 + dst.y0, pixels, {x, y, x + dst.Width(), y + dst.Height()});
        }
    } else {
        ctx.CopyRegion(s->tex.get(), e.rect.x0, e.rect.y0, pixels, {0, 0, e.rect.Width(), e.rect.Height()});
    }
    doc.TouchSurface(e.surface, &e.rect);
}

// The pixels of a step: on the GPU, or uploaded back from system memory.
static gpu::TexturePtr StepPixels(const gpu::TexturePtr& gpuCopy, const History::CpuPixels& cpu, gpu::CommandContext& ctx) {
    if (gpuCopy) return gpuCopy;
    if (!cpu.z.empty()) return History::Unpack(cpu, ctx);
    return nullptr;
}

void History::UndoOne(Document& doc, gpu::CommandContext& ctx) {
    Entry& e = entries[--cursor];
    if (e.custom) {
        e.custom(true);
    } else if (e.color) {
        doc.iccProfile = e.colorBefore.icc;
        doc.cmykProfile = e.colorBefore.cmyk;
        doc.colorMode = e.colorBefore.mode;
    } else if (e.paint) {
        gpu::TexturePtr t = StepPixels(e.pixelsBefore, e.cpuBefore, ctx);
        ApplyPaint(doc, ctx, e, t.get());
    } else {
        doc.S() = e.before;
        doc.InvalidateSurfaces();
        doc.SyncGraph();
    }
}

void History::RedoOne(Document& doc, gpu::CommandContext& ctx) {
    Entry& e = entries[cursor++];
    if (e.custom) {
        e.custom(false);
    } else if (e.color) {
        doc.iccProfile = e.colorAfter.icc;
        doc.cmykProfile = e.colorAfter.cmyk;
        doc.colorMode = e.colorAfter.mode;
    } else if (e.paint) {
        gpu::TexturePtr t = StepPixels(e.pixelsAfter, e.cpuAfter, ctx);
        ApplyPaint(doc, ctx, e, t.get());
    } else {
        doc.S() = e.after;
        doc.InvalidateSurfaces();
        doc.SyncGraph();
    }
}

void History::Undo(Document& doc, gpu::CommandContext& ctx) {
    if (!CanUndo()) return;
    ++revision;
    u32 g = entries[cursor - 1].group;
    UndoOne(doc, ctx);
    while (g && cursor > 0 && entries[cursor - 1].group == g) UndoOne(doc, ctx);
    doc.dirty = true;
}

void History::Redo(Document& doc, gpu::CommandContext& ctx) {
    if (!CanRedo()) return;
    ++revision;
    u32 g = entries[cursor].group;
    RedoOne(doc, ctx);
    while (g && cursor < entries.size() && entries[cursor].group == g) RedoOne(doc, ctx);
    doc.dirty = true;
}

}  // namespace sx
