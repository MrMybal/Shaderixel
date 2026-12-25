// Insertion points of the text tool: each character is drawn between its own two carets, whatever the layout.
#include "io/TextRaster.h"

#include <cmath>
#include <cstdio>

using namespace sx;

namespace {
int failures = 0;

// Colors one character at a time and looks where its pixels are.
void Check(TextStyle t, const char* what) {
    const std::vector<u32> cps = Utf8Codepoints(t.content);
    CharStyle red;
    red.id = 1;
    red.color = {1, 0, 0, 1};
    std::vector<CharStyle> chars{red};
    const TextStyleTable table{&chars, nullptr};
    for (int i = 0; i < (int)cps.size(); ++i) {
        if (cps[i] == ' ' || cps[i] == '\n') continue;
        t.runs = {{i, i + 1, 1}};
        const auto carets = TextCarets(t, &table);
        std::vector<float> rgba;
        Rect r;
        if (carets.size() != cps.size() + 1 || !RasterizeText(t, 1600, 1200, rgba, r, &table) || r.Empty()) {
            printf("FAIL %s: %zu carets for %zu characters\n", what, carets.size(), cps.size());
            ++failures;
            return;
        }
        double x = 0, y = 0, n = 0;
        for (int py = 0; py < r.Height(); ++py)
            for (int px = 0; px < r.Width(); ++px) {
                const float* c = &rgba[((size_t)py * r.Width() + px) * 4];
                const double w = c[3] * std::max(0.0f, c[0] - c[1]);
                x += w * (r.x0 + px + 0.5); y += w * (r.y0 + py + 0.5); n += w;
            }
        if (n < 1) { printf("FAIL %s: character %d not drawn\n", what, i); ++failures; return; }
        const float2 p{(float)(x / n), (float)(y / n)};
        // Side of each caret (> 0: toward the end of the text), and height at the center of the glyph (0 top, 1 bottom).
        auto side = [&](const TextCaret& c) {
            const float2 v = c.bottom - c.top, d = p - c.mid;
            return (d.x * v.y - d.y * v.x) / Length(v);
        };
        // A vertical warp can tilt the carets. Measuring from the left caret alone
        // would count part of a wide glyph's advance as height.
        const float2 top = (carets[i].top + carets[i + 1].top) * 0.5f;
        const float2 bottom = (carets[i].bottom + carets[i + 1].bottom) * 0.5f;
        const float2 v = bottom - top, d = p - top;
        const float before = side(carets[i]), after = side(carets[i + 1]), along = (d.x * v.x + d.y * v.y) / (v.x * v.x + v.y * v.y);
        if (before < -1 || after > 1 || along < 0.2f || along > 0.95f) {
            printf("FAIL %s: character %d at %.1f %.1f, sides %.1f %.1f, height %.2f\n", what, i, p.x, p.y, before, after, along);
            ++failures;
            return;
        }
    }
    printf("ok %s\n", what);
}
}  // namespace

int TextCaretTests() {
    TextStyle t;
    t.content = "HÉNH\nMO HW";
    t.size = 80;
    t.pos = {700, 450};
    for (int align = 0; align < 3; ++align) {
        t.align = align;
        Check(t, align == 0 ? "left" : align == 1 ? "center" : "right");
    }
    t.align = 0;
    for (int warp = 1; warp <= 12; ++warp)
        for (bool vertical : {false, true})
            for (float bend : {-0.4f, 0.4f}) {
                TextStyle w = t;
                w.warp = warp;
                w.warpVertical = vertical;
                w.warpBend = bend;
                w.warpH = 0.2f;
                w.warpV = -0.15f;
                char name[64];
                snprintf(name, sizeof(name), "warp %d%s %.1f", warp, vertical ? " vertical" : "", bend);
                Check(w, name);
            }
    TextStyle p = t;
    p.content = "HMNO HMNO";
    p.size = 50;
    for (int i = 0; i <= 60; ++i) p.path.push_back({800 - 350 * std::cos(i * 3.14159f / 60), 800 - 350 * std::sin(i * 3.14159f / 60)});
    p.pathOffset = 200;
    Check(p, "path");
    p.pathFlip = true;
    Check(p, "path, other side");
    // An empty text still has its caret; the conversions of indexes agree.
    t.content.clear();
    if (TextCarets(t).size() != 1) { printf("FAIL empty text\n"); ++failures; }
    const std::string s = "aé€😀b";
    for (int i = 0; i <= Utf8Length(s); ++i)
        if (Utf8CodepointIndex(s, Utf8ByteOffset(s, i)) != i) { printf("FAIL index %d\n", i); ++failures; }
    printf(failures ? "%d failure(s)\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
