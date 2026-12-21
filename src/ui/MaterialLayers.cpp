// Material layers (Substance Painter style). A material layer is one fill layer
// per PBR channel group (base color, roughness, metal, height, emissive), all
// tagged with the same material id and sharing ONE mask: painting the mask (in
// 2D or on the 3D model) applies every channel of the material at once.
#include "ui/App.h"
#include "ui/Lang.h"
#include "ui/Theme.h"
#include "render/MeshPaint.h"

#include <imgui_internal.h>
#include <imgui_stdlib.h>

namespace sx {

namespace {
// Channels a material layer can drive (normal / occlusion stay per-channel layers).
const PbrChannel kMatChannels[] = {PbrChannel::BaseColor, PbrChannel::Roughness, PbrChannel::Metallic, PbrChannel::Height, PbrChannel::Emissive,
    PbrChannel::Opacity, PbrChannel::User0, PbrChannel::User1, PbrChannel::User2, PbrChannel::User3};

bool IsColorChannel(PbrChannel c) { return c == PbrChannel::BaseColor || c == PbrChannel::Emissive; }

struct MatPreset {
    const char* name;
    float3 color;  // sRGB
    float rough, metal, height;
    bool hasColor = true, hasRough = true, hasMetal = true, hasHeight = false;
};

const std::vector<MatPreset>& Presets() {
    static const std::vector<MatPreset> p = {
        {"Peinture rouge", {0.70f, 0.08f, 0.06f}, 0.35f, 0.0f, 0.5f},
        {"Plastique blanc", {0.86f, 0.86f, 0.84f}, 0.42f, 0.0f, 0.5f},
        {"Caoutchouc", {0.05f, 0.05f, 0.05f}, 0.92f, 0.0f, 0.5f},
        {"Bois", {0.46f, 0.29f, 0.15f}, 0.72f, 0.0f, 0.5f},
        {"Or", {1.00f, 0.78f, 0.34f}, 0.25f, 1.0f, 0.5f},
        {"Cuivre", {0.95f, 0.64f, 0.54f}, 0.32f, 1.0f, 0.5f},
        {"Chrome", {0.92f, 0.92f, 0.94f}, 0.06f, 1.0f, 0.5f},
        {"Fer brut", {0.56f, 0.57f, 0.58f}, 0.55f, 1.0f, 0.5f},
        {"Rouille", {0.45f, 0.20f, 0.08f}, 0.88f, 0.15f, 0.56f, true, true, true, true},
        {"Boue", {0.25f, 0.18f, 0.11f}, 0.95f, 0.0f, 0.6f, true, true, true, true},
        {"Gravure (hauteur)", {0, 0, 0}, 0.6f, 0.0f, 0.3f, false, false, false, true},
        {"Relief (hauteur)", {0, 0, 0}, 0.6f, 0.0f, 0.75f, false, false, false, true},
        {"Brillance", {0, 0, 0}, 0.08f, 0.0f, 0.5f, false, true, false, false},
    };
    return p;
}

float4 ChannelValue(PbrChannel c, float3 color, float v) {
    if (IsColorChannel(c)) return {SrgbToLinear(color.x), SrgbToLinear(color.y), SrgbToLinear(color.z), 1};
    float l = SrgbToLinear(v);  // data channels hold visual gray levels (see CreatePbrChannels)
    return {l, l, l, 1};
}
}  // namespace

int MaterialPresetCount() { return (int)Presets().size(); }
const char* MaterialPresetName(int i) { return Presets()[std::clamp(i, 0, (int)Presets().size() - 1)].name; }
void MaterialPresetValues(int i, float3& color, float& rough, float& metal, float& height, bool& hasColor, bool& hasRough, bool& hasMetal, bool& hasHeight) {
    const MatPreset& p = Presets()[std::clamp(i, 0, (int)Presets().size() - 1)];
    color = p.color;
    rough = p.rough;
    metal = p.metal;
    height = p.height;
    hasColor = p.hasColor;
    hasRough = p.hasRough;
    hasMetal = p.hasMetal;
    hasHeight = p.hasHeight;
}

namespace {
// Layer l is inside group g (directly or through 3D folders).
bool Inside(Document& d, const Layer& l, Id g) {
    Id p = l.parent;
    for (int guard = 0; p && guard < 64; ++guard) {
        if (p == g) return true;
        const Layer* pl = d.FindLayer(p);
        p = pl ? pl->parent : 0;
    }
    return false;
}
}  // namespace

std::vector<Id> App::MaterialIds(Document& d) {
    // Top-down stacking order. Layers do not all drive the same channels: the order of each
    // channel group (base color first) is merged, a layer missing from one group placed by its neighbors.
    std::vector<Id> ids;
    auto has = [&](Id m) { return std::find(ids.begin(), ids.end(), m) != ids.end(); };
    static const PbrChannel order[] = {PbrChannel::BaseColor, PbrChannel::Roughness, PbrChannel::Metallic, PbrChannel::Height,
                                       PbrChannel::Normal, PbrChannel::Emissive, PbrChannel::Occlusion};
    for (PbrChannel c : order) {
        const Id g = FindChannelGroup(d, c);
        if (!g) continue;
        std::vector<Id> in;  // top-down in this group
        for (int i = (int)d.S().layers.size() - 1; i >= 0; --i) {
            const Layer& l = d.S().layers[i];
            if (l.material && Inside(d, l, g) && std::find(in.begin(), in.end(), l.material) == in.end()) in.push_back(l.material);
        }
        for (size_t k = 0; k < in.size(); ++k) {
            if (has(in[k])) continue;
            size_t at = ids.size();
            bool placed = false;
            for (size_t j = k; j-- > 0;)  // after the nearest layer above it that is already placed
                if (auto it = std::find(ids.begin(), ids.end(), in[j]); it != ids.end()) { at = (size_t)(it - ids.begin()) + 1; placed = true; break; }
            if (!placed)
                for (size_t j = k + 1; j < in.size(); ++j)  // else before the nearest one below it
                    if (auto it = std::find(ids.begin(), ids.end(), in[j]); it != ids.end()) { at = (size_t)(it - ids.begin()); break; }
            ids.insert(ids.begin() + at, in[k]);
        }
    }
    for (int i = (int)d.S().layers.size() - 1; i >= 0; --i) {
        Id m = d.S().layers[i].material;
        if (m && !has(m)) ids.push_back(m);
    }
    return ids;
}

Layer* App::MaterialChannelLayer(Document& d, Id material, PbrChannel c) {
    Id g = FindChannelGroup(d, c);
    for (auto& l : d.S().layers)
        if (l.material == material && Inside(d, l, g)) return &l;
    return nullptr;
}

// ------------------------------------------------------------------ 3D folders
// A folder is a group layer in every channel group (same material id, shared mask) holding the
// channel layers of its 3D layers: visibility, opacity, blending and a (smart) mask for all of them.

bool App::IsFolder3D(Document& d, Id material) {
    const Layer* l = material ? AnyMaterialLayer(d, material) : nullptr;
    return l && l->kind == LayerKind::Group;
}

Id App::Folder3DOf(Document& d, Id material) {
    const Layer* l = material ? AnyMaterialLayer(d, material) : nullptr;
    const Layer* p = l && l->parent ? d.FindLayer(l->parent) : nullptr;
    return p && p->kind == LayerKind::Group && p->material ? p->material : 0;
}

int App::Folder3DDepth(Document& d, Id material) {
    int depth = 0;
    for (Id f = Folder3DOf(d, material); f && depth < 16; f = Folder3DOf(d, f)) ++depth;
    return depth;
}

Id App::NewLayerParent3D(Document& d, PbrChannel c, Id material) {
    const Id root = FindChannelGroup(d, c);
    if (!root) return 0;
    Layer* active = material ? AnyMaterialLayer(d, material) : nullptr;
    if (!active) active = d.ActiveLayer();
    if (!active || !active->material) return root;
    Id folder = active->kind == LayerKind::Group ? active->material : Folder3DOf(d, active->material);
    // A newly enabled channel may lack the selected folder. Reproduce its hierarchy and share its masks.
    std::vector<Layer> missing;
    Id parent = root;
    for (; folder && missing.size() < 64; folder = Folder3DOf(d, folder)) {
        if (Layer* group = MaterialChannelLayer(d, folder, c)) { parent = group->id; break; }
        Layer* group = AnyMaterialLayer(d, folder);
        if (!group) break;
        missing.push_back(*group);
    }
    for (auto it = missing.rbegin(); it != missing.rend(); ++it) {
        it->id = d.NewId();
        it->parent = parent;
        d.S().layers.insert(d.S().layers.begin() + d.LayerIndex(parent), *it);
        parent = it->id;
    }
    return parent;
}

Id App::CreateFolder3D(DocView& v, Id wrap, const std::string& requestedName, const std::vector<Rect>& regions, bool fromSelection, const std::string& textureSet) {
    // New folder around the 3D layer `wrap` (or empty, on top).
    Document& d = *v.doc;
    if (d.Mode() != DocMode::Layers) return 0;
    Edit e(d, v.history, "Nouveau dossier 3D");
    const Id folder = d.NewId();
    const Id mask = d.CreateSurface({1, 1, 1, 1});
    int count = 1;
    for (Id m : MaterialIds(d)) count += IsFolder3D(d, m) ? 1 : 0;
    const std::string name = requestedName.empty() ? "Dossier " + std::to_string(count) : requestedName;
    if (!regions.empty()) {
        gpu::Texture* texture = d.GetSurface(mask)->tex.get();
        d.CancelPendingClear(mask);
        v.renderer.FillTexture(*ctx, texture, {});
        for (const Rect& region : regions) v.renderer.FillTexture(*ctx, texture, {1,1,1,1}, region);
        d.TouchSurface(mask);
    } else if (fromSelection) v.renderer.SelectionToMask(d, *ctx, mask, false);
    for (int ci = 0; ci < (int)PbrChannel::Count; ++ci) {
        const Id g = FindChannelGroup(d, (PbrChannel)ci);
        if (!g) continue;
        Layer f;
        f.id = d.NewId();
        f.kind = LayerKind::Group;
        f.name = name;
        f.material = folder;
        f.textureSet = textureSet;
        f.mask = mask;
        f.passThrough = false;
        auto& L = d.S().layers;
        if (Layer* member = wrap ? MaterialChannelLayer(d, wrap, (PbrChannel)ci) : nullptr) {
            // The folder takes the member's place; the member becomes its child.
            f.parent = member->parent;
            const Id mid = member->id;
            member->parent = f.id;
            L.insert(L.begin() + d.LayerIndex(mid) + 1, f);
        } else {
            f.parent = g;
            L.insert(L.begin() + d.LayerIndex(g), f);  // top of the channel group
        }
    }
    d.SyncGraph();
    e.Commit();
    SelectMaterial(d, folder);
    return folder;
}

void App::MoveIntoFolder3D(DocView& v, Id material, Id folder) {
    // Every channel layer of `material` becomes the bottom child of the folder's group in the same channel.
    Document& d = *v.doc;
    Edit e(d, v.history, "Entrer dans le dossier");
    for (int ci = 0; ci < (int)PbrChannel::Count; ++ci) {
        Layer* ml = MaterialChannelLayer(d, material, (PbrChannel)ci);
        Layer* fl = MaterialChannelLayer(d, folder, (PbrChannel)ci);
        if (!ml || !fl) continue;
        const Id mid = ml->id, fid = fl->id;
        auto& L = d.S().layers;
        const int s = d.BlockStart(mid), i = d.LayerIndex(mid);
        std::vector<Layer> block(L.begin() + s, L.begin() + i + 1);
        L.erase(L.begin() + s, L.begin() + i + 1);
        block.back().parent = fid;
        const int at = d.BlockStart(fid);
        L.insert(L.begin() + at, block.begin(), block.end());
    }
    d.SyncGraph();
    e.Commit();
}

void App::MoveOutOfFolder3D(DocView& v, Id material) {
    // Just under its folder, in the folder's parent.
    Document& d = *v.doc;
    Edit e(d, v.history, "Sortir du dossier");
    for (int ci = 0; ci < (int)PbrChannel::Count; ++ci) {
        Layer* ml = MaterialChannelLayer(d, material, (PbrChannel)ci);
        Layer* fl = ml ? d.FindLayer(ml->parent) : nullptr;
        if (!ml || !fl || fl->kind != LayerKind::Group || !fl->material) continue;
        const Id mid = ml->id, fid = fl->id, outer = fl->parent;
        auto& L = d.S().layers;
        const int s = d.BlockStart(mid), i = d.LayerIndex(mid);
        std::vector<Layer> block(L.begin() + s, L.begin() + i + 1);
        L.erase(L.begin() + s, L.begin() + i + 1);
        block.back().parent = outer;
        const int at = d.BlockStart(fid);
        L.insert(L.begin() + at, block.begin(), block.end());
    }
    d.SyncGraph();
    e.Commit();
}

void App::UngroupFolder3D(DocView& v, Id folder) {
    // The folder's layers go back to its parent, in place; the folder itself is removed.
    Document& d = *v.doc;
    Edit e(d, v.history, "Dégrouper le dossier");
    std::vector<Id> groups;
    for (auto& l : d.S().layers)
        if (l.material == folder && l.kind == LayerKind::Group) groups.push_back(l.id);
    for (Id gid : groups) {
        Layer* g = d.FindLayer(gid);
        if (!g) continue;
        const Id outer = g->parent;
        for (auto& l : d.S().layers)
            if (l.parent == gid) l.parent = outer;
        auto& L = d.S().layers;
        L.erase(L.begin() + d.LayerIndex(gid));
    }
    d.SyncGraph();
    e.Commit();
    materialSel = 0;
}

Layer* App::AnyMaterialLayer(Document& d, Id material) {
    for (auto& l : d.S().layers)
        if (l.material == material) return &l;
    return nullptr;
}

// Fill layer of `material` in channel group `c` (created on top of the group).
Layer* App::AddMaterialChannel(Document& d, Id material, PbrChannel c, const std::string& name, Id mask, float4 value, float opacity) {
    // The supplied name may point into the layer vector (enabling a channel from its properties).
    const std::string layerName = name;
    Id g = NewLayerParent3D(d, c, material);
    auto solid = Effects().Find("solid_color");
    if (!g || !solid) return nullptr;
    Layer f;
    f.id = d.NewId();
    f.kind = LayerKind::Fill;
    f.name = layerName;
    f.parent = g;
    f.material = material;
    f.mask = mask;
    f.opacity = opacity;
    f.effect.effectId = "solid_color";
    f.effect.params = solid->DefaultParams();
    f.effect.params[0] = value;
    auto& L = d.S().layers;
    int gi = d.LayerIndex(g);
    L.insert(L.begin() + gi, f);  // just under the group entry = top of its children
    return &L[gi];
}

void App::AddMaterialLayer(DocView& v, int preset) {
    Document& d = *v.doc;
    if (d.Mode() != DocMode::Layers) { Status("Les matériaux utilisent le mode calques"); return; }
    if (d.kind != 1 && !FindChannelGroup(d, PbrChannel::Roughness)) CreatePbrChannels(v);
    const MatPreset& p = Presets()[std::clamp(preset, 0, (int)Presets().size() - 1)];
    Edit e(d, v.history, "Nouveau matériau");
    Id material = d.NewId();
    Id mask = d.CreateSurface({0, 0, 0, 1});  // black: nothing until painted (like a Substance fill + black mask)
    Layer* first = nullptr;
    for (PbrChannel c : kMatChannels) {
        bool on = c == PbrChannel::BaseColor ? p.hasColor : c == PbrChannel::Roughness ? p.hasRough : c == PbrChannel::Metallic ? p.hasMetal
                  : c == PbrChannel::Height ? p.hasHeight : false;
        if (!on) continue;
        float val = c == PbrChannel::Roughness ? p.rough : c == PbrChannel::Metallic ? p.metal : p.height;
        Layer* l = AddMaterialChannel(d, material, c, p.name, mask, ChannelValue(c, p.color, val), 1.0f);
        if (l && !first) first = l;
    }
    if (Layer* l = AnyMaterialLayer(d, material)) {
        d.S().activeLayer = l->id;
        d.S().editMask = true;  // brushes paint the shared mask
    }
    d.SyncGraph();
    e.Commit();
    materialSel = material;
    Status(std::string("Matériau « ") + p.name + " » : peignez-le sur le modèle ou le canevas (masque partagé)");
}

Id App::AddMaterialLayerValues(DocView& v, const std::string& name, const float3* color, const float* rough, const float* metal, const float* height,
                                bool fullMask) {
    Document& d = *v.doc;
    if (d.Mode() != DocMode::Layers) return 0;
    if (d.kind != 1 && !FindChannelGroup(d, PbrChannel::Roughness)) CreatePbrChannels(v);
    Edit e(d, v.history, "Nouveau matériau");
    Id material = d.NewId();
    Id mask = d.CreateSurface(fullMask ? float4{1, 1, 1, 1} : float4{0, 0, 0, 1});
    for (PbrChannel c : kMatChannels) {
        const bool on = c == PbrChannel::BaseColor ? color != nullptr : c == PbrChannel::Roughness ? rough != nullptr : c == PbrChannel::Metallic ? metal != nullptr
                        : c == PbrChannel::Height ? height != nullptr : false;
        if (!on) continue;
        float val = c == PbrChannel::Roughness ? *rough : c == PbrChannel::Metallic ? *metal : c == PbrChannel::Height ? *height : 0.0f;
        AddMaterialChannel(d, material, c, name, mask, ChannelValue(c, color ? *color : float3{0, 0, 0}, val), 1.0f);
    }
    if (Layer* l = AnyMaterialLayer(d, material)) {
        d.S().activeLayer = l->id;
        d.S().editMask = true;
    }
    d.SyncGraph();
    e.Commit();
    materialSel = material;
    return material;
}

void App::SelectMaterial(Document& d, Id material) {
    materialSel = material;
    if (Layer* l = AnyMaterialLayer(d, material)) {
        d.S().activeLayer = l->id;
        d.S().editMask = l->mask != 0;
    }
}

void App::ApplyPaint3DLayout() {
    // Center split: 3D view on the left, the document (UV texture) on the right.
    ImGuiWindow* cw = ImGui::FindWindowByName("Canevas");
    ImGuiDockNode* node = cw ? cw->DockNode : nullptr;
    if (!node) return;
    ImGuiID left = 0, right = 0;
    ImGui::DockBuilderSplitNode(node->ID, ImGuiDir_Left, 0.56f, &left, &right);
    ImGui::DockBuilderDockWindow("Vue 3D", left);
    ImGui::DockBuilderDockWindow("Canevas", right);
    ImGuiDockNode* root = node;
    while (root->ParentNode) root = root->ParentNode;
    ImGui::DockBuilderFinish(root->ID);
}

void App::DrawMaterialPanel() {
    if (!ImGui::Begin("Matériaux", PanelFlag("Matériaux"))) { ImGui::End(); return; }
    PopOutCorner("Matériaux");
    DocView* v = Active();
    if (!v) { ImGui::TextDisabled("Aucun document"); ImGui::End(); return; }
    Document& d = *v->doc;
    if (d.Mode() != DocMode::Layers) { ImGui::TextDisabled("Les matériaux utilisent le mode calques."); ImGui::End(); return; }

    // Workspace: 3D view next to the UV texture, mesh.
    if (ImGui::Button("Espace peinture 3D")) {
        paint3DLayoutRequest = true;
        if (!v->mesh) AttachMesh(*v, MakeSphere());
    }
    ui::HelpTooltip("Vue 3D à gauche, texture (UV) à droite ; peignez sur le modèle.");
    ImGui::SameLine();
    if (!FindChannelGroup(d, PbrChannel::Roughness) && ImGui::Button("Créer les canaux PBR")) CreatePbrChannels(*v);

    // Shelf: presets.
    ImGui::SeparatorText("Nouveau matériau");
    const float fs = ImGui::GetFontSize();
    const float sw = 74 * dpi;
    int cols = std::max(1, (int)((ImGui::GetContentRegionAvail().x + 6 * dpi) / (sw + 6 * dpi)));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < (int)Presets().size(); ++i) {
        const MatPreset& p = Presets()[i];
        if (i % cols) ImGui::SameLine(0, 6 * dpi);
        ImGui::PushID(i);
        ImVec2 a = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##preset", ImVec2(sw, sw + fs * 1.3f))) AddMaterialLayer(*v, i);
        bool hov = ImGui::IsItemHovered();
        // Shaded ball: base color, highlight by roughness, metal tint.
        ImVec2 c(a.x + sw * 0.5f, a.y + sw * 0.5f);
        float r = sw * 0.42f;
        float3 base = p.hasColor ? p.color : float3{0.5f, 0.5f, 0.5f};
        for (int k = 12; k >= 1; --k) {
            float t = k / 12.0f;
            float shade = 0.35f + 0.65f * (1.0f - t * t);
            ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(base.x * shade, base.y * shade, base.z * shade, 1));
            dl->AddCircleFilled(ImVec2(c.x - r * 0.18f * (1 - t), c.y - r * 0.18f * (1 - t)), r * t, col, 32);
        }
        float spec = (1.0f - p.rough) * (p.metal > 0.5f ? 0.9f : 0.6f);
        dl->AddCircleFilled(ImVec2(c.x - r * 0.35f, c.y - r * 0.35f), r * (0.08f + 0.3f * p.rough), IM_COL32(255, 255, 255, (int)(spec * 200)), 20);
        if (p.hasHeight && !p.hasColor) dl->AddCircle(c, r * 0.6f, IM_COL32(220, 220, 230, 160), 24, 2.0f);
        if (hov) dl->AddCircle(c, r + 2, cyui::palette().accent, 32, 2.0f);
        ImVec4 clip(a.x, a.y, a.x + sw, a.y + sw + fs * 1.3f);
        const char* shownName = TrC(p.name);
        ImVec2 ts = ImGui::CalcTextSize(shownName);
        dl->AddText(nullptr, 0, ImVec2(a.x + std::max(0.0f, (sw - ts.x) * 0.5f), a.y + sw), ImGui::GetColorU32(ImGuiCol_Text), shownName, nullptr, 0, &clip);
        if (hov) {
            // The material on a lit sphere, larger.
            char info[160];
            snprintf(info, sizeof(info), "%s %.2f   %s %.2f%s\n%s", TrC("Rugosité"), p.rough, TrC("Métal"), p.metal, p.hasHeight ? TrC("  + hauteur") : "",
                     TrC("Clic : nouveau calque de matériau (masque noir, à peindre)"));
            const float4 col = p.hasColor ? float4{p.color.x, p.color.y, p.color.z, 1} : float4{0.6f, 0.6f, 0.6f, 1};
            gpu::Texture* ball = v->renderer.MaterialBall(*ctx, (u32)(300 * dpi), col, p.rough, p.metal, float4{0, 0, 0, 1}, p.hasHeight ? 0.7f : 0.5f,
                                                          p.hasHeight, 1);
            if (ball) BigPreviewTooltip(ball, Tr(p.name), info, false);
            else ImGui::SetTooltip("%s\n%s", TrC(p.name), info);
        }
        ImGui::PopID();
    }

    // Material layer stack (top first).
    ImGui::SeparatorText("Calques de matériau");
    std::vector<Id> mats = MaterialIds(d);
    if (mats.empty()) ImGui::TextDisabled("Aucun : choisissez un matériau ci-dessus.");
    if (Layer* al = d.ActiveLayer(); al && al->material) materialSel = al->material;
    Id remove = 0;
    for (Id m : mats) {
        Layer* any = AnyMaterialLayer(d, m);
        if (!any) continue;
        ImGui::PushID((int)m);
        bool sel = materialSel == m;
        bool vis = any->visible;
        if (ImGui::Checkbox("##vis", &vis)) {
            Edit e(d, v->history, "Visibilité du matériau");
            for (auto& l : d.S().layers) if (l.material == m) l.visible = vis;
            d.SyncGraph();
            e.Commit();
        }
        ImGui::SameLine();
        // Swatch of the base color (or gray).
        Layer* bc = MaterialChannelLayer(d, m, PbrChannel::BaseColor);
        float4 col = bc && !bc->effect.params.empty() ? bc->effect.params[0] : float4{0.4f, 0.4f, 0.4f, 1};
        ImVec2 sp = ImGui::GetCursorScreenPos();
        float hh = ImGui::GetFrameHeight();
        dl->AddRectFilled(sp, ImVec2(sp.x + hh, sp.y + hh),
                          ImGui::ColorConvertFloat4ToU32(ImVec4(LinearToSrgb(col.x), LinearToSrgb(col.y), LinearToSrgb(col.z), 1)), 3);
        ImGui::Dummy(ImVec2(hh, hh));
        ImGui::SameLine();
        if (ImGui::Selectable(any->name.c_str(), sel, 0, ImVec2(0, hh))) SelectMaterial(d, m);
        if (ImGui::BeginPopupContextItem("##ctx")) {
            if (ImGui::MenuItem("Supprimer le matériau")) remove = m;
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (remove) {
        Edit e(d, v->history, "Supprimer le matériau");
        std::vector<Id> ids;
        for (auto& l : d.S().layers) if (l.material == remove) ids.push_back(l.id);
        for (Id id : ids) d.RemoveLayer(id);
        e.Commit();
        materialSel = 0;
    }

    // Properties of the selected material: one row per channel.
    Layer* any = materialSel ? AnyMaterialLayer(d, materialSel) : nullptr;
    if (any) {
        ImGui::SeparatorText("Propriétés du matériau");
        bool changed = false;
        std::string name = any->name;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputText("##mname", &name)) {
            for (auto& l : d.S().layers) if (l.material == materialSel) l.name = name;
            changed = true;
        }
        float opacity = any->opacity * 100.0f;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::SliderFloat("##mop", &opacity, 0, 100, "Opacité %.0f %%")) {
            for (auto& l : d.S().layers) if (l.material == materialSel) l.opacity = opacity / 100.0f;
            changed = true;
        }
        if (any->effect.effectId.starts_with("Character_")) {
            if (EffectParamsUI(any->effect, "characterDNA", "DNA")) {
                auto def = Effects().Find(any->effect.effectId);
                for (auto& layer : d.S().layers) {
                    if (!def || layer.material!=materialSel || layer.effect.effectId!=def->id) continue;
                    for (size_t i=0; i<def->params.size(); ++i)
                        if (def->params[i].group=="DNA" && i<any->effect.params.size() && i<layer.effect.params.size())
                            layer.effect.params[i]=any->effect.params[i];
                }
                changed = true;
            }
        } else for (PbrChannel c : kMatChannels) {
            ImGui::PushID((int)c);
            Layer* l = MaterialChannelLayer(d, materialSel, c);
            bool on = l != nullptr;
            if (ImGui::Checkbox(PbrChannelName(c), &on)) {
                Edit e(d, v->history, "Canal du matériau");
                if (on) AddMaterialChannel(d, materialSel, c, any->name, any->mask, ChannelValue(c, {0.5f, 0.5f, 0.5f}, 0.5f), any->opacity);
                else if (l) d.RemoveLayer(l->id);
                d.SyncGraph();
                e.Commit();
                l = MaterialChannelLayer(d, materialSel, c);
                any = AnyMaterialLayer(d, materialSel);
            }
            if (l && !l->effect.params.empty()) {
                ImGui::SameLine(150 * dpi);
                ImGui::SetNextItemWidth(-FLT_MIN);
                float4& p = l->effect.params[0];
                if (IsColorChannel(c)) {
                    float s[3] = {LinearToSrgb(p.x), LinearToSrgb(p.y), LinearToSrgb(p.z)};
                    if (ImGui::ColorEdit3("##val", s)) {
                        p = {SrgbToLinear(s[0]), SrgbToLinear(s[1]), SrgbToLinear(s[2]), 1};
                        changed = true;
                    }
                } else {
                    float g = LinearToSrgb(p.x);
                    if (ImGui::SliderFloat("##val", &g, 0, 1, "%.2f")) {
                        float lin = SrgbToLinear(g);
                        p = {lin, lin, lin, 1};
                        changed = true;
                    }
                }
            }
            ImGui::PopID();
            if (!any) break;
        }
        if (any && any->mask) {
            ImGui::TextDisabled("Masque partagé : peindre en blanc applique le matériau.");
            if (ImGui::SmallButton("Remplir tout"))
                v->renderer.FillSelection(d, *ctx, &v->history, any->mask, 0, {1, 1, 1, 1}, 1.0f, "Remplir le masque", nullptr, nullptr, false);
            ImGui::SameLine();
            if (ImGui::SmallButton("Vider"))
                v->renderer.FillSelection(d, *ctx, &v->history, any->mask, 0, {0, 0, 0, 1}, 1.0f, "Vider le masque", nullptr, nullptr, false);
            ImGui::SameLine();
            if (ImGui::SmallButton("Peindre le masque")) SelectMaterial(d, materialSel);
        }
        if (changed) {
            d.SyncGraph();
            if (materialEditBefore && materialEditDoc != &d) FinishMaterialEdit();
            if (!materialEditBefore) { materialEditBefore = frameBefore; materialEditDoc = &d; }
        }
    }
    ImGui::End();
}

// Pushed to the document the change was made in: another tab can be active by now.
void App::FinishMaterialEdit() {
    if (!materialEditBefore) return;
    for (auto& view : docs)
        if (view->doc.get() == materialEditDoc) {
            view->history.PushState("Modifier le matériau", *materialEditBefore, view->doc->S());
            view->doc->dirty = true;
        }
    materialEditBefore.reset();
    materialEditDoc = nullptr;
}

}  // namespace sx
