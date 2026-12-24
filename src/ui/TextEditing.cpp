// Text typed on the image: caret, selection, keyboard and mouse of the Text tool.
#include "ui/App.h"
#include "ui/Theme.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <iterator>

namespace sx {

namespace {
enum TextStep { kType = 1, kErase, kPaste };

int CharClass(u32 c) {
    if (c == ' ' || c == '\n' || c == '\t' || c == 0xA0 || c == 0x202F || c == 0x3000) return 0;
    return c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ? 1 : 2;
}

int WordLeft(const std::vector<u32>& s, int i) {
    while (i > 0 && CharClass(s[i - 1]) == 0) --i;
    if (i > 0) for (const int k = CharClass(s[i - 1]); i > 0 && CharClass(s[i - 1]) == k;) --i;
    return i;
}

int WordRight(const std::vector<u32>& s, int i) {
    const int n = (int)s.size();
    if (i < n) for (const int k = CharClass(s[i]); k && i < n && CharClass(s[i]) == k;) ++i;
    while (i < n && CharClass(s[i]) == 0) ++i;
    return i;
}

// A point seen from a caret: across the line (x, toward the end of the text) and along the caret (y), from its middle.
float2 FromCaret(const TextCaret& c, float2 p, float& half) {
    const float2 v = c.bottom - c.top, d = p - c.mid;
    const float h = std::max(Length(v), 1e-3f);
    half = h * 0.5f;
    return {(d.x * v.y - d.y * v.x) / h, (d.x * v.x + d.y * v.y) / h};
}

int NearestCaret(const std::vector<TextCaret>& carets, float2 p) {
    int best = 0;
    float score = 1e30f;
    for (int i = 0; i < (int)carets.size(); ++i) {
        float half;
        const float2 d = FromCaret(carets[i], p, half);
        const float s = std::max(0.0f, std::abs(d.y) - half) * 1000 + std::abs(d.x);  // the line first
        if (s < score) { score = s; best = i; }
    }
    return best;
}

bool OnText(const std::vector<TextCaret>& carets, float2 p, float margin) {
    int line = -1;
    bool before = false, after = false;
    for (const auto& c : carets) {
        if (c.line != line) { line = c.line; before = after = false; }
        float half;
        const float2 d = FromCaret(c, p, half);
        if (std::abs(d.y) > half * 1.25f + margin) continue;
        before |= d.x <= margin;
        after |= d.x >= -margin;
        if (before && after) return true;
    }
    return false;
}

// What the keyboard or the clipboard gives: line breaks kept, other control characters dropped.
std::string CleanInput(const char* s) {
    std::string out;
    for (; s && *s; ++s) {
        if (*s == '\t') out += "    ";
        else if (*s == '\r') { if (s[1] != '\n') out += '\n'; }
        else if ((unsigned char)*s >= 32 || *s == '\n') out += *s;
    }
    return out;
}
}  // namespace

// Runs, paragraph styles and layer name follow an edit of the text (common prefix and suffix).
void App::TextContentChanged(Layer& l, const std::string& old) {
    TextStyle& t = l.text;
    size_t pre = 0;
    while (pre < old.size() && pre < t.content.size() && old[pre] == t.content[pre]) ++pre;
    while (pre > 0 && pre < std::max(old.size(), t.content.size()) &&
           (((unsigned char)(pre < old.size() ? old[pre] : 0) & 0xC0) == 0x80 || ((unsigned char)(pre < t.content.size() ? t.content[pre] : 0) & 0xC0) == 0x80)) --pre;
    const int preCp = Utf8CodepointIndex(old, (int)pre), delta = Utf8Length(t.content) - Utf8Length(old);
    for (auto& r : t.runs) {
        if (r.start >= preCp) r.start = std::max(preCp, r.start + delta);
        if (r.end > preCp) r.end = std::max(preCp, r.end + delta);
    }
    std::erase_if(t.runs, [](const TextRun& r) { return r.end <= r.start; });
    // Paragraph styles (one per paragraph): those added or removed by the edit are inserted / erased after the paragraph
    // where it starts (new ones inherit its style).
    const auto breaks = [](const std::string& s, size_t to) { return (int)std::count(s.begin(), s.begin() + to, '\n'); };
    const int added = breaks(t.content, t.content.size()) - breaks(old, old.size());
    const size_t para = (size_t)breaks(old, pre);
    auto& ps = t.paraStyles;
    if (added > 0 && para < ps.size()) {
        const Id inherit = ps[para];
        ps.insert(ps.begin() + para + 1, (size_t)added, inherit);
    } else if (added < 0 && para + 1 < ps.size()) {
        ps.erase(ps.begin() + para + 1, ps.begin() + std::min(ps.size(), para + 1 + (size_t)-added));
    }
    // Layer name: first line, at most 32 bytes cut on a UTF-8 character boundary.
    size_t cut = std::min<size_t>(t.content.find('\n'), 32);
    if (cut < t.content.size())
        while (cut > 0 && ((unsigned char)t.content[cut] & 0xC0) == 0x80) --cut;
    const std::string first = t.content.substr(0, cut);
    if (!first.empty()) l.name = first;
}

// ------------------------------------------------------------------ session

DocView* App::TextEditView() {
    if (textEdit.layer)
        for (auto& d : docs) if (d->uid == textEdit.view) return d.get();
    return nullptr;
}

Layer* App::TextEditLayer(DocView& v) {
    if (!textEdit.layer || textEdit.view != v.uid) return nullptr;
    Layer* l = v.doc->FindLayer(textEdit.layer);
    return l && l->kind == LayerKind::Text ? l : nullptr;
}

const std::vector<TextCaret>& App::PlacedCarets(DocView& v, const Layer& l) {
    const Document& d = *v.doc;
    const TextStyleTable table{&d.S().charStyles, &d.S().paraStyles};
    float2 quad[4];
    const bool moved = TextQuad(d, l, quad);
    Hasher h;
    h.Pod(v.uid);
    h.Pod(l.id);
    h.Pod(l.text.Hash());
    h.Pod(table.Hash());
    if (moved) h.Bytes(quad, sizeof(quad));
    if (textCaretKey == h.h) return textCarets;
    textCaretKey = h.h;
    textCarets = TextCarets(l.text, &table);
    if (moved) {
        const float2 ax = (quad[1] - quad[0]) * (1.0f / d.Width()), ay = (quad[3] - quad[0]) * (1.0f / d.Height());
        for (auto& c : textCarets) {
            c.top = quad[0] + ax * c.top.x + ay * c.top.y;
            c.mid = quad[0] + ax * c.mid.x + ay * c.mid.y;
            c.bottom = quad[0] + ax * c.bottom.x + ay * c.bottom.y;
        }
    }
    return textCarets;
}

Layer* App::TextAt(DocView& v, float2 p) {
    Document& d = *v.doc;
    const float margin = 6 * dpi / v.zoom;
    auto on = [&](const Layer& l) {
        if (l.kind != LayerKind::Text) return false;
        for (const Layer* q = &l; q; q = q->parent ? d.FindLayer(q->parent) : nullptr) if (!q->visible) return false;
        return OnText(PlacedCarets(v, l), p, margin);
    };
    if (Layer* l = d.ActiveLayer(); l && on(*l)) return l;
    auto& layers = d.S().layers;
    for (auto it = layers.rbegin(); it != layers.rend(); ++it) if (on(*it)) return &*it;
    return nullptr;
}

void App::BeginTextEdit(DocView& v, Id layer, int anchor, int caret) {
    if (textEdit.layer != layer || textEdit.view != v.uid) EndTextEdit();
    auto& s = v.doc->S();
    ChooseTool(Tool::Text);
    s.activeLayer = layer;
    s.activeNode = 0;
    s.editMask = false;
    s.layerSel.clear();
    textEdit.view = v.uid;
    textEdit.layer = layer;
    textEdit.anchor = anchor;
    textEdit.caret = caret;
    textEdit.goal = NAN;
    textEdit.blink = ImGui::GetTime();
    // A step pushed by anything else (a slider, a style, an assistant) comes after the text typed so far.
    History::BeforeState = [this](History& h, const DocState& before) {
        DocView* view = TextEditView();
        if (!view || &view->history != &h || (!textEdit.pending && !textEdit.created)) return;
        const DocState from = std::move(textEdit.before);
        const char* label = textEdit.created ? "Nouveau texte" : "Modifier le texte";
        textEdit.pending = textEdit.created = false;
        h.PushState(label, from, before);
    };
    FocusPanel("Propriétés");
}

void App::NewTextAt(DocView& v, float2 p) {
    Document& d = *v.doc;
    TextStyle s = textDefaults;
    s.content.clear();
    s.color = fg;
    s.pos = {std::round(p.x), std::round(p.y)};
    // The line around the point clicked, like the cursor.
    if (const auto line = TextCarets(s); !line.empty()) s.pos.y = std::round(p.y - (line[0].bottom.y - line[0].top.y) * 0.5f);
    // Click on the active path: the text follows it.
    if (VectorPath* vp = ActivePath(d)) {
        auto polys = FlattenPath(*vp, 0.5f);
        if (!polys.empty() && polys[0].size() >= 2) {
            const auto& pl = polys[0];
            float best = 1e30f, at = 0, acc = 0;
            for (size_t i = 1; i < pl.size(); ++i) {
                float2 a = pl[i - 1], b = pl[i], ab = b - a;
                float len = Length(ab);
                float tt = len > 0 ? std::clamp(((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / (len * len), 0.0f, 1.0f) : 0.0f;
                float dd = Length(p - (a + ab * tt));
                if (dd < best) { best = dd; at = acc + len * tt; }
                acc += len;
            }
            if (best * v.zoom < 10.0f) {
                s.path = pl;
                s.pathOffset = at;
                Status("Texte sur le tracé « " + vp->name + " » (Propriétés : décalage, côté)");
            }
        }
    }
    DocState before = d.S();
    const bool dirty = d.dirty;
    const Id id = d.AddTextLayer(s).id;
    d.dirty = dirty;  // nothing typed yet
    BeginTextEdit(v, id, 0, 0);
    textEdit.before = std::move(before);
    textEdit.created = textEdit.fresh = true;
}

// The text typed since the last step becomes one.
void App::FlushTextEdit() {
    DocView* v = TextEditView();
    if (!v || !textEdit.pending) return;
    const Layer* l = TextEditLayer(*v);
    if (textEdit.created && l && l->text.content.empty()) return;
    const DocState from = std::move(textEdit.before);
    const char* label = textEdit.created ? "Nouveau texte" : "Modifier le texte";
    textEdit.pending = textEdit.created = false;
    v->history.PushState(label, from, v->doc->S());
}

void App::EndTextEdit() {
    if (!textEdit.layer) return;
    if (DocView* v = TextEditView()) {
        FlushTextEdit();
        Document& d = *v->doc;
        const Layer* l = TextEditLayer(*v);
        if (l && l->text.content.empty() && textEdit.fresh) {
            // A click without any text leaves nothing behind.
            const Id id = l->id, back = textEdit.created ? textEdit.before.activeLayer : 0;
            const bool selected = d.S().activeLayer == id;
            if (textEdit.created) d.RemoveLayer(id);
            else {
                Edit e(d, v->history, "Supprimer le texte vide");
                d.RemoveLayer(id);
                e.Commit();
            }
            if (selected && back && d.FindLayer(back)) d.S().activeLayer = back;
        }
    }
    textEdit = {};
}

void App::TextEditReplace(DocView& v, Layer& l, int a, int b, const std::string& with, int step) {
    if (a == b && with.empty()) return;
    const std::string old = l.text.content;
    const int from = Utf8ByteOffset(old, a), to = Utf8ByteOffset(old, b);
    // One step per word, and per kind of change.
    const bool newWord = step == kType && from > 0 && old[from - 1] == ' ' && with != " ";
    if (textEdit.step != step || newWord || step == kPaste) FlushTextEdit();
    textEdit.step = step;
    if (!textEdit.pending) {
        if (!textEdit.created) textEdit.before = v.doc->S();
        textEdit.pending = true;
    }
    l.text.content = old.substr(0, from) + with + old.substr(to);
    TextContentChanged(l, old);
    textEdit.caret = textEdit.anchor = a + Utf8Length(with);
    textEdit.goal = NAN;
    textEdit.changed = textEdit.blink = ImGui::GetTime();
    v.doc->dirty = true;
}

// After an undo or a redo: the caret goes where the text changed.
void App::TextEditRestored(const std::string& old) {
    DocView* v = TextEditView();
    const Layer* l = v ? TextEditLayer(*v) : nullptr;
    if (!l) { textEdit = {}; return; }
    const std::string& now = l->text.content;
    if (now == old) return;
    const auto a = Utf8Codepoints(old), b = Utf8Codepoints(now);
    size_t same = 0;
    while (same < a.size() && same < b.size() && a[a.size() - 1 - same] == b[b.size() - 1 - same]) ++same;
    textEdit.caret = textEdit.anchor = (int)(b.size() - same);
    textEdit.step = 0;
    textEdit.blink = ImGui::GetTime();
}

// ------------------------------------------------------------------ keyboard

// 0: the keyboard is not for the text, 1: taken, 2: a shortcut of the application.
int App::TextEditKeys() {
    if (!textEdit.layer) return 0;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    ImGuiIO& io = g.IO;
    textEdit.keyboard = false;
    DocView* v = Active();
    Layer* l = v ? TextEditLayer(*v) : nullptr;
    if (!l || tool != Tool::Text || v->doc->S().activeLayer != l->id || v->doc->Mode() != DocMode::Layers || l->locked || xf.active ||
        canvasShownFrame < ImGui::GetFrameCount() - 2) {
        EndTextEdit();
        return 0;
    }
    const auto s = Utf8Codepoints(l->text.content);
    const int n = (int)s.size();
    int& caret = textEdit.caret;
    int& anchor = textEdit.anchor;
    caret = std::clamp(caret, 0, n);
    anchor = std::clamp(anchor, 0, n);
    if (textEdit.pending && ImGui::GetTime() - textEdit.changed > 1.0) FlushTextEdit();
    // A field of a panel or a menu has the keyboard.
    if (g.ActiveId && g.InputTextState.ID == g.ActiveId) return 0;
    if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return 0;
    textEdit.keyboard = true;
    g.PlatformImeData.WantTextInput = g.PlatformImeData.WantVisible = true;

    const bool ctrl = io.KeyCtrl && !io.KeyAlt, shift = io.KeyShift;
    auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
    if (ctrl)
        for (ImGuiKey k : {ImGuiKey_S, ImGuiKey_N, ImGuiKey_O, ImGuiKey_W, ImGuiKey_E, ImGuiKey_0, ImGuiKey_1})
            if (ImGui::IsKeyPressed(k, false)) { EndTextEdit(); return 2; }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || (ctrl && pressed(ImGuiKey_Enter)) || pressed(ImGuiKey_KeypadEnter)) {
        EndTextEdit();
        io.InputQueueCharacters.resize(0);
        return 1;
    }
    auto from = [&] { return std::min(caret, anchor); };
    auto to = [&] { return std::max(caret, anchor); };
    auto go = [&](int at, bool keepGoal = false) {
        FlushTextEdit();
        textEdit.step = 0;
        caret = std::clamp(at, 0, n);
        if (!shift) anchor = caret;
        if (!keepGoal) textEdit.goal = NAN;
        textEdit.blink = ImGui::GetTime();
    };
    auto line = [&](int dir) {
        const auto carets = PlacedCarets(*v, *l);
        if (caret >= (int)carets.size()) return;
        const int want = carets[caret].line + dir;
        if (std::isnan(textEdit.goal)) textEdit.goal = carets[caret].top.x;
        int best = dir < 0 ? 0 : n;
        float gap = 1e30f;
        for (int i = 0; i < (int)carets.size(); ++i)
            if (const float d = std::abs(carets[i].top.x - textEdit.goal); carets[i].line == want && d < gap) { gap = d; best = i; }
        go(best, true);
    };
    int start = caret, end = caret;
    while (start > 0 && s[start - 1] != '\n') --start;
    while (end < n && s[end] != '\n') ++end;

    if (ctrl && pressed(ImGuiKey_Z)) { shift ? Redo() : Undo(); return 1; }
    if (ctrl && pressed(ImGuiKey_Y)) { Redo(); return 1; }
    if (ctrl && pressed(ImGuiKey_A)) { go(n); anchor = 0; }
    else if (pressed(ImGuiKey_LeftArrow)) go(!shift && caret != anchor ? from() : ctrl ? WordLeft(s, caret) : caret - 1);
    else if (pressed(ImGuiKey_RightArrow)) go(!shift && caret != anchor ? to() : ctrl ? WordRight(s, caret) : caret + 1);
    else if (pressed(ImGuiKey_UpArrow)) line(-1);
    else if (pressed(ImGuiKey_DownArrow)) line(1);
    else if (pressed(ImGuiKey_Home)) go(ctrl ? 0 : start);
    else if (pressed(ImGuiKey_End)) go(ctrl ? n : end);
    if (ctrl && caret != anchor && (pressed(ImGuiKey_C) || pressed(ImGuiKey_X))) {
        const auto& c = l->text.content;
        const int a = Utf8ByteOffset(c, from()), b = Utf8ByteOffset(c, to());
        ImGui::SetClipboardText(c.substr(a, b - a).c_str());
        if (ImGui::IsKeyPressed(ImGuiKey_X)) TextEditReplace(*v, *l, from(), to(), "", kErase);
    }
    if (ctrl && pressed(ImGuiKey_V)) TextEditReplace(*v, *l, from(), to(), CleanInput(ImGui::GetClipboardText()), kPaste);
    if (pressed(ImGuiKey_Backspace)) {
        const int a = caret != anchor ? from() : ctrl ? WordLeft(s, caret) : std::max(0, caret - 1);
        TextEditReplace(*v, *l, a, to(), "", kErase);
    } else if (pressed(ImGuiKey_Delete)) {
        const int b = caret != anchor ? to() : ctrl ? WordRight(s, caret) : std::min(n, caret + 1);
        TextEditReplace(*v, *l, from(), b, "", kErase);
    }
    // Characters (AltGr = Ctrl + Alt), then the line break: the queue holds what was typed before the key.
    std::string typed;
    if (!io.KeyCtrl || io.KeyAlt)
        for (ImWchar c : io.InputQueueCharacters)
            if (c >= 32 && c != 127 && (c < 0xE000 || c > 0xF8FF)) {
                char utf8[5];
                typed.append(utf8, (size_t)ImTextCharToUtf8(utf8, c));
            }
    io.InputQueueCharacters.resize(0);
    if (!typed.empty()) TextEditReplace(*v, *l, from(), to(), typed, kType);
    if (!ctrl && pressed(ImGuiKey_Enter)) TextEditReplace(*v, *l, from(), to(), "\n", kType);

    // Selection of the text styles panel.
    textSelStart = from();
    textSelEnd = to();
    textSelLayer = l->id;
    return 1;
}

// ------------------------------------------------------------------ mouse and drawing

void App::TextToolInput(DocView& v, ImVec2 canvasMin, bool hovered) {
    const float2 p = ScreenToDoc(v, canvasMin, ImGui::GetIO().MousePos);
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    if (textEdit.selecting) {
        const Layer* l = TextEditLayer(v);
        if (!l || !ImGui::IsMouseDown(0)) textEdit.selecting = false;
        else if (ImGui::IsMouseDragging(0)) {
            textEdit.caret = NearestCaret(PlacedCarets(v, *l), p);
            textEdit.blink = ImGui::GetTime();
        }
        return;
    }
    if (!hovered || !ImGui::IsMouseClicked(0)) return;
    const bool editing = TextEditLayer(v) != nullptr;
    Layer* l = TextAt(v, p);
    if (!l) {
        // Outside: the text is validated; the next click starts another one.
        EndTextEdit();
        if (!editing) NewTextAt(v, Snap(v, p));
        return;
    }
    if (l->locked) { Status("Ce calque de texte est verrouillé"); return; }
    const Id id = l->id;
    const int at = NearestCaret(PlacedCarets(v, *l), p), clicks = ImGui::GetMouseClickedCount(0);
    FlushTextEdit();
    textEdit.step = 0;
    int a = at, b = at;
    const auto s = Utf8Codepoints(l->text.content);
    if (clicks == 2) {
        const int n = (int)s.size();
        const int k = at < n ? CharClass(s[at]) : -1;
        const int kind = k > 0 ? k : at > 0 ? CharClass(s[at - 1]) : k;
        while (a > 0 && CharClass(s[a - 1]) == kind && s[a - 1] != '\n') --a;
        while (b < n && CharClass(s[b]) == kind && s[b] != '\n') ++b;
    } else if (clicks >= 3) {
        while (a > 0 && s[a - 1] != '\n') --a;
        while (b < (int)s.size() && s[b] != '\n') ++b;
    } else if (ImGui::GetIO().KeyShift && textEdit.layer == id) {
        a = textEdit.anchor;
    }
    BeginTextEdit(v, id, a, b);
    textEdit.selecting = true;
}

void App::TextEditOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl) {
    const Layer* l = TextEditLayer(v);
    auto screen = [&](float2 p) { return ImVec2(canvasMin.x + v.pan.x + p.x * v.zoom, canvasMin.y + v.pan.y + p.y * v.zoom); };
    if (!l) return;
    const auto& carets = PlacedCarets(v, *l);
    if (carets.empty()) return;
    const int n = (int)carets.size() - 1, a = std::clamp(std::min(textEdit.caret, textEdit.anchor), 0, n),
              b = std::clamp(std::max(textEdit.caret, textEdit.anchor), 0, n);
    const ImU32 fill = (cyui::palette().info & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 110);
    for (int i = a; i < b; ++i) {
        const TextCaret& c = carets[i];
        TextCaret e = carets[i + 1];
        if (e.line != c.line) {  // a selected line break
            const float2 h = c.bottom - c.top, w = float2{h.y, -h.x} * 0.2f;
            e = {c.top + w, c.mid + w, c.bottom + w, c.line};
        }
        dl->AddQuadFilled(screen(c.top), screen(e.top), screen(e.mid), screen(c.mid), fill);
        dl->AddQuadFilled(screen(c.mid), screen(e.mid), screen(e.bottom), screen(c.bottom), fill);
    }
    const TextCaret& c = carets[std::clamp(textEdit.caret, 0, n)];
    const ImVec2 top = screen(c.top), bottom = screen(c.bottom);
    if (std::fmod(ImGui::GetTime() - textEdit.blink, 1.06) < 0.6) {
        const ImVec2 line[] = {top, screen(c.mid), bottom};
        dl->AddPolyline(line, 3, IM_COL32(0, 0, 0, 200), 0, 3 * dpi);
        dl->AddPolyline(line, 3, IM_COL32_WHITE, 0, 1.4f * dpi);
    }
    if (textEdit.keyboard) {
        // Window of the input methods (Asian languages, emoji panel): at the caret.
        auto& ime = ImGui::GetCurrentContext()->PlatformImeData;
        ime.InputPos = ImVec2(std::min(top.x, bottom.x), std::min(top.y, bottom.y));
        ime.InputLineHeight = std::abs(bottom.y - top.y);
        ime.ViewportId = ImGui::GetWindowViewport()->ID;
    }
}

}  // namespace sx
