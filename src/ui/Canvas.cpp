// Canvas viewport, toolbar and painting tools.
#include "ui/App.h"
#include "ui/AiSchema.h"
#include "doc/Brushes.h"
#include "ui/Theme.h"
#include "ui/Lang.h"

#include <imgui_internal.h>
#include <unordered_set>

namespace sx {

namespace {
struct ToolInfo { Tool tool; const char* id; int icon; const char* name; const char* key; };
const ToolInfo kToolInfo[] = {
    {Tool::Move, "move", ui::IconMove, "Déplacement", "V"},
    {Tool::LayerTransform, "layer_transform", ui::IconTransform, "Transformation de calque (déplacer, rotation, échelle, pivot)", "A"},
    {Tool::Trim, "trim", ui::IconTrim, "Trim sheet (bandes et tuiles de la texture)", ""},
    {Tool::RectSelect, "rect_select", ui::IconRectSel, "Rectangle de sélection", "M"},
    {Tool::EllipseSelect, "ellipse_select", ui::IconEllipseSel, "Ellipse de sélection", "M"},
    {Tool::Lasso, "lasso", ui::IconLasso, "Lasso", "L"},
    {Tool::PolyLasso, "poly_lasso", ui::IconPolyLasso, "Lasso polygonal", "L"},
    {Tool::MagneticLasso, "magnetic_lasso", ui::IconLasso, "Lasso magnétique", "L"},
    {Tool::Patch, "patch", ui::IconHeal, "Pièce", "J"},
    {Tool::ContentMove, "content_move", ui::IconMove, "Déplacement basé sur le contenu", "J"},
    {Tool::RedEye, "red_eye", ui::IconPicker, "Yeux rouges", "J"},
    {Tool::MagicEraser, "magic_eraser", ui::IconEraser, "Gomme magique", "E"},
    {Tool::BackgroundEraser, "background_eraser", ui::IconEraser, "Gomme d'arrière-plan", "E"},
    {Tool::HistoryBrush, "history_brush", ui::IconBrush, "Forme d'historique", "Y"},
    {Tool::PatternStamp, "pattern_stamp", ui::IconStamp, "Tampon de motif", "S"},
    {Tool::Wand, "wand", ui::IconWand, "Baguette magique", "W"},
    {Tool::QuickSelect, "quick_select", ui::IconQuickSelect, "Sélection rapide", "W"},
    {Tool::Pen, "pen", ui::IconPen, "Plume", "P"},
    {Tool::Brush, "brush", ui::IconBrush, "Pinceau", "B"},
    {Tool::Eraser, "eraser", ui::IconEraser, "Gomme", "E"},
    {Tool::Clone, "clone", ui::IconStamp, "Tampon de duplication", "S"},
    {Tool::Heal, "heal", ui::IconHeal, "Correcteur", "J"},
    {Tool::Gradient, "gradient", ui::IconGradient, "Dégradé", "G"},
    {Tool::Bucket, "bucket", ui::IconBucket, "Pot de peinture", "G / K"},
    {Tool::Blur, "blur", ui::IconDrop, "Goutte (flou)", "R"},
    {Tool::Sharpen, "sharpen", ui::IconSharpen, "Netteté", "R"},
    {Tool::Smudge, "smudge", ui::IconFinger, "Doigt", "R"},
    {Tool::Dodge, "dodge", ui::IconDodge, "Densité -", "O"},
    {Tool::Burn, "burn", ui::IconBurn, "Densité +", "O"},
    {Tool::Sponge, "sponge", ui::IconSponge, "Éponge", "O"},
    {Tool::Liquify, "liquify", ui::IconLiquify, "Fluidité", "R"},
    {Tool::Picker, "picker", ui::IconPicker, "Pipette", "I"},
    {Tool::Hand, "hand", ui::IconHand, "Main", "H / Espace"},
    {Tool::Zoom, "zoom", ui::IconZoom, "Zoom", "Z"},
    {Tool::Crop, "crop", ui::IconCrop, "Recadrage", "C"},
    {Tool::Text, "text", ui::IconText, "Texte", "T"},
    {Tool::Shape, "shape", ui::IconShape, "Forme", "U"},
    {Tool::Projection, "projection", ui::IconStamp, "Projection (décalque 3D)", "P"},
    {Tool::PolyFill, "poly_fill", ui::IconPolyFill, "Remplissage par polygone (3D)", "-"},
    {Tool::Particles, "particles", ui::IconParticles, "Simulation de peinture (particules 3D : coulures, poussière, éclaboussures...)", "-"},
    {Tool::Fluid, "fluid", ui::IconFluid, "Peinture liquide (coulures PBR : couleur, rugosité, métal, relief ; gravité)", "-"},
    {Tool::Plugin, "plugin", ui::IconWand, "Outil de plugin", "-"},
    {Tool::SpotHeal, "spot_heal", ui::IconHeal, "Correcteur localisé (peignez sur le défaut : il est reconstruit d'après les alentours)", "J"},
    {Tool::ColorReplace, "color_replace", ui::IconBrush, "Remplacement de couleur (la couleur de premier plan sur les tons proches, luminosité gardée)", "B"},
    {Tool::Ruler, "ruler", ui::IconPicker, "Règle (mesure, redresser)", "I"},
    {Tool::Mixer, "mixer", ui::IconBrush, "Pinceau mélangeur (la peinture se mêle aux couleurs de la toile)", "B"},
    {Tool::SurfaceMask, "surface_mask", ui::IconMask, "Masque rapide de surface", "Q"},
    {Tool::SurfacePath, "surface_path", ui::IconPen, "Tracé de surface", "-"},
};
static_assert(std::size(kToolInfo) == static_cast<size_t>(Tool::Count));

// Toolbar slots; tools sharing a slot appear in a flyout (right-click).
const std::vector<std::vector<Tool>> kGroups = {
    {Tool::Move},
    {Tool::LayerTransform},
    {Tool::RectSelect, Tool::EllipseSelect},
    {Tool::Lasso, Tool::PolyLasso, Tool::MagneticLasso},
    {Tool::QuickSelect, Tool::Wand},
    {Tool::Crop, Tool::Trim},
    {Tool::Brush, Tool::Mixer, Tool::ColorReplace, Tool::HistoryBrush},
    {Tool::Projection},
    {Tool::PolyFill},
    {Tool::Particles},
    {Tool::Fluid},
    {Tool::Eraser, Tool::BackgroundEraser, Tool::MagicEraser},
    {Tool::Clone, Tool::PatternStamp},
    {Tool::SpotHeal, Tool::Heal, Tool::Patch, Tool::ContentMove, Tool::RedEye},
    {Tool::Text},
    {Tool::Pen},
    {Tool::Shape},
    {Tool::Gradient, Tool::Bucket},
    {Tool::Blur, Tool::Sharpen, Tool::Smudge, Tool::Liquify},
    {Tool::Dodge, Tool::Burn, Tool::Sponge},
    {Tool::Picker, Tool::Ruler},
    {Tool::Hand},
    {Tool::Zoom},
};

const ToolInfo& Info(Tool t) {
    for (auto& i : kToolInfo) if (i.tool == t) return i;
    return kToolInfo[0];
}
}  // namespace

void App::ChooseTool(Tool t) {
    if (xf.active && xf.view) TransformCommit(*xf.view);
    if (t != Tool::Text) EndTextEdit();
    tool = t;
}

void App::RegisterToolApi() {
    using namespace ai;
    auto visit = [this](auto emit) {
        for (const auto& entry : kToolInfo) {
            if (entry.tool == Tool::Plugin) continue;
            const auto t = entry.tool;
            const bool mesh = t == Tool::Projection || t == Tool::PolyFill || t == Tool::Particles ||
                              t == Tool::SurfaceMask || t == Tool::SurfacePath;
            emit(std::string(entry.id), entry.name, entry.key, t, -1, mesh);
        }
        for (size_t i = 0; i < pluginTools.size(); ++i) {
            const auto& pt = pluginTools[i];
            emit("plugin/" + pt.plugin + "/" + pt.name, pt.name.c_str(), "", Tool::Plugin, int(i), false);
        }
    };
    bridge.Register({"shaderixel.tool_list", "Outils de la barre d'outils et des plugins, identifiant stable, raccourci et outil actif.",
        Schema({}), false, {}, [this, visit](const Json&, const std::string&) {
            Json result = Json::Object();
            result["items"] = Json::Array();
            visit([&](const std::string& id, const char* label, const char* key, Tool t, int index, bool mesh) {
                Json item = Json::Object();
                item["id"] = id;
                item["label"] = label;
                item["translated"] = Tr(label);
                item["shortcut"] = key;
                item["requiresMesh"] = mesh;
                item["available"] = !mesh || (Active() && Active()->mesh);
                if (tool == t && (t != Tool::Plugin || pluginTool == index)) result["active"] = id;
                result["items"].Push(std::move(item));
            });
            return AiResult::Ok(std::move(result));
        }, Schema({{"active", T("string")}, {"items", T("array")}}, {"items"})});
    bridge.Register({"shaderixel.tool_select", "Sélectionne un outil par id (tool.list), sans simuler de clic. Valide la transformation en cours comme la barre d'outils.",
        Schema({{"id", T("string")}}, {"id"}), true, {}, [this, visit](const Json& args, const std::string&) {
            const auto id = args["id"].S();
            auto result = AiResult::Fail("InvalidParameters", "Outil inconnu");
            visit([&](const std::string& key, const char*, const char*, Tool t, int index, bool mesh) {
                if (id != key) return;
                if (mesh && (!Active() || !Active()->mesh)) {
                    result = AiResult::Fail("WrongMode", "Cet outil nécessite un maillage");
                    return;
                }
                ChooseTool(t);
                if (t == Tool::Plugin) pluginTool = index;
                Json selected = Json::Object();
                selected["active"] = id;
                result = AiResult::Ok(std::move(selected));
            });
            return result;
        }, Schema({{"active", T("string")}}, {"active"})});
}

bool App::Use3DTools() {
    // The 3D painting tools when the 3D view is the one worked in: the only one shown, or the last clicked.
    DocView* v = Active();
    if (!v || !v->mesh) return false;
    const int f = ImGui::GetFrameCount();
    const bool canvas = canvasShownFrame >= f - 1, view3d = view3dShownFrame >= f - 1;
    if (view3d && !canvas) return true;
    if (canvas && !view3d) return false;
    return workView == 1;
}

void App::DrawToolbar() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6 * dpi, 8 * dpi));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4 * dpi, 3 * dpi));
    if (ImGui::Begin("Outils", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoTitleBar)) {
        // The column follows the scale of the screen (a layout saved on another one, a window moved between screens).
        if (ImGuiDockNode* n = ImGui::GetWindowDockNode(); n && n->ParentNode && n->ParentNode->SplitAxis == ImGuiAxis_X &&
            (n->MergedFlags & ImGuiDockNodeFlags_NoTabBar)) {
            n->SetLocalFlags(n->LocalFlags | ImGuiDockNodeFlags_NoResizeX);  // (lost when a layout is read)
            if (std::abs(n->Size.x - ToolbarWidth()) > 1.5f) {
                n->Size.x = n->SizeRef.x = ToolbarWidth();
                n->WantLockSizeOnce = true;
            }
        }
        // Every image tool, whichever view is worked in: the brush and the eraser paint in the texture (2D view) and on the
        // model (3D view) alike. The tools that only work on the model are in the 3D view's paint bar.
        auto only3D = [](Tool t) { return t == Tool::Projection || t == Tool::PolyFill || t == Tool::Particles; };
        auto separated = [](size_t g) { return g == 1 || g == 5 || g == 17; };  // before transform, brushes, gradients
        // Every tool stays visible: the buttons shrink with the height of the window (a 1080p screen, a scaled display,
        // plugin tools), on two columns when that keeps them larger.
        const ImVec2 room = ImGui::GetContentRegionAvail();
        const float gapX = 2 * dpi, line = 3 * dpi;
        float size = 0, gapY = 0;
        int columns = 1;
        for (int c = 1; c <= 2; ++c) {
            int rows = 0, lines = 0, inSection = 0;
            auto close = [&] { rows += (inSection + c - 1) / c; inSection = 0; };
            for (size_t g = 0; g < kGroups.size(); ++g) {
                if (only3D(kGroups[g][0])) continue;
                if (separated(g)) { close(); ++lines; }
                ++inSection;
            }
            close();
            if (!pluginTools.empty()) { inSection = (int)pluginTools.size(); close(); ++lines; }
            for (float gap : {3 * dpi, 1 * dpi}) {
                // Below the buttons: the two colors (as wide as the column) and the swap button (half of it).
                const float wide = std::min(room.x, 38 * dpi), colors = 1.5f * wide + 4 + 6 * dpi;
                const float fit = std::floor((room.y - colors - lines * (line + gap) - rows * gap) / rows);
                const float s = std::clamp(std::min((wide - (c - 1) * gapX) / c, fit), 14 * dpi, 38 * dpi);
                if (s > size + 0.5f) { size = s; gapY = gap; columns = c; }
            }
        }
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gapX, gapY));
        const float width = columns * size + (columns - 1) * gapX;
        auto separator = [&] {
            ImVec2 c = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(c.x + 4, c.y + 1), ImVec2(c.x + width - 4, c.y + 1), cyui::palette().line);
            ImGui::Dummy(ImVec2(width, line));
        };
        int column = 0;
        auto place = [&] { if (column++ % columns) ImGui::SameLine(); };
        for (size_t g = 0; g < kGroups.size(); ++g) {
            const auto& group = kGroups[g];
            if (only3D(group[0])) continue;
            if (separated(g)) { separator(); column = 0; }
            place();
            Tool shown = group[0];
            bool inGroup = std::find(group.begin(), group.end(), tool) != group.end();
            if (inGroup) toolGroupChoice[g] = tool;
            if (toolGroupChoice[g] != Tool::Move || g == 0) {
                if (std::find(group.begin(), group.end(), toolGroupChoice[g]) != group.end()) shown = toolGroupChoice[g];
            }
            const ToolInfo& info = Info(shown);
            char tip[128];
            snprintf(tip, sizeof(tip), "%s (%s)%s", info.name, info.key, group.size() > 1 ? "\nClic droit : autres outils" : "");
            ImVec2 pos = ImGui::GetCursorScreenPos();
            ImGui::PushID((int)g);
            if (ui::IconButton("t", info.icon, inGroup, size, tip)) {
                ChooseTool(shown);
                // The 3D tools are set in the brush material panel: brought forward.
                if (only3D(shown)) {
                    *PanelFlag("Matériau du pinceau") = true;
                    FocusPanel("Matériau du pinceau");
                }
            }
            if (group.size() > 1) {
                ImGui::GetWindowDrawList()->AddTriangleFilled(ImVec2(pos.x + size - 2, pos.y + size - 7), ImVec2(pos.x + size - 2, pos.y + size - 2),
                                                              ImVec2(pos.x + size - 7, pos.y + size - 2), cyui::palette().textDim);
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("##flyout");
                if (ImGui::BeginPopup("##flyout")) {
                    for (Tool t : group) {
                        const ToolInfo& ti = Info(t);
                        ImVec2 ip = ImGui::GetCursorScreenPos();
                        float h = ImGui::GetFrameHeight();
                        char label[96];
                        snprintf(label, sizeof(label), "      %s", ti.name);
                        if (ImGui::Selectable(label, tool == t, 0, ImVec2(220 * dpi, h))) {
                            ChooseTool(t);
                        }
                        ui::DrawIcon(ImGui::GetWindowDrawList(), ti.icon, ImVec2(ip.x + h * 0.5f, ip.y + h * 0.5f), h * 0.6f, cyui::palette().text);
                        ImGui::SameLine(200 * dpi);
                        ImGui::TextDisabled("%s", ti.key);
                    }
                    ImGui::EndPopup();
                }
            }
            ImGui::PopID();
        }
        if (!pluginTools.empty()) {
            // Tools of the plugins (Plugins > Outils too).
            separator();
            column = 0;
            for (size_t i = 0; i < pluginTools.size(); ++i) {
                const auto& pt = pluginTools[i];
                place();
                ImGui::PushID(1000 + (int)i);
                const std::string tip = pt.name + (pt.help.empty() ? "" : "\n" + pt.help) + "\n(outil de plugin)";
                if (ui::IconButton("pt", ui::IconWand, tool == Tool::Plugin && pluginTool == (int)i, size, tip.c_str())) {
                    ChooseTool(Tool::Plugin);
                    pluginTool = (int)i;
                }
                ImGui::PopID();
            }
        }
        ImGui::PopStyleVar();
        size = std::min(room.x, 38 * dpi);
        // Foreground / background swatches (Photoshop style).
        ImVec2 p = ImGui::GetCursorScreenPos();
        float sw = size * 0.62f;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 bgMin(p.x + size - sw, p.y + size - sw);
        dl->AddRectFilled(bgMin, ImVec2(bgMin.x + sw, bgMin.y + sw), ImGui::ColorConvertFloat4ToU32(ImVec4(bg.x, bg.y, bg.z, 1)), 3);
        dl->AddRect(bgMin, ImVec2(bgMin.x + sw, bgMin.y + sw), cyui::palette().line, 3);
        dl->AddRectFilled(p, ImVec2(p.x + sw, p.y + sw), ImGui::ColorConvertFloat4ToU32(ImVec4(fg.x, fg.y, fg.z, 1)), 3);
        dl->AddRect(p, ImVec2(p.x + sw, p.y + sw), IM_COL32(200, 200, 210, 255), 3);
        ImGui::SetCursorScreenPos(p);
        if (ImGui::InvisibleButton("##fg", ImVec2(sw, sw))) { editBg = false; ImGui::OpenPopup("##colorpop"); }
        ui::HelpTooltip("Couleur de premier plan");
        ImGui::SetCursorScreenPos(bgMin);
        if (ImGui::InvisibleButton("##bg", ImVec2(sw, sw))) { editBg = true; ImGui::OpenPopup("##colorpop"); }
        ui::HelpTooltip("Couleur d'arrière-plan");
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + size + 4));
        if (ui::IconButton("swap", ui::IconSwap, false, size * 0.5f, "Permuter (X)")) std::swap(fg, bg);
        // Color chooser as a popup (the Couleur panel is optional).
        if (colorPopupRequest) { ImGui::OpenPopup("##colorpop"); colorPopupRequest = false; }
        ImGui::SetNextWindowPos(ImVec2(p.x + size + 10 * dpi, p.y - 150 * dpi), ImGuiCond_Appearing);
        if (ImGui::BeginPopup("##colorpop")) {
            ImGui::TextDisabled(editBg ? "Couleur d'arrière-plan" : "Couleur de premier plan");
            ImGui::BeginChild("##colorpopbody", ImVec2(340 * dpi, 300 * dpi));
            ColorPickerBody();
            ImGui::EndChild();
            ImGui::EndPopup();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}


float2 App::ScreenToDoc(const DocView& v, ImVec2 canvasMin, ImVec2 p) const {
    return {(p.x - canvasMin.x - v.pan.x) / v.zoom, (p.y - canvasMin.y - v.pan.y) / v.zoom};
}

void App::FitView(DocView& v, ImVec2 avail) {
    float z = std::min(avail.x / v.doc->Width(), avail.y / v.doc->Height()) * 0.92f;
    v.zoom = std::clamp(z, 0.01f, 64.0f);
    v.pan = {(avail.x - v.doc->Width() * v.zoom) * 0.5f, (avail.y - v.doc->Height() * v.zoom) * 0.5f};
}

void App::DrawCanvas() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    bool visible = ImGui::Begin("Canevas", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoTitleBar);
    ImGui::PopStyleVar();
    if (visible) {
        canvasShownFrame = ImGui::GetFrameCount();
        if (ImGui::IsWindowHovered() && (ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1) || ImGui::IsMouseClicked(2))) workView = 0;
    }
    DocView* v = Active();
    if (!visible && v) {
        // Hidden canvas (other tab active): keep the document evaluated for previews and the 3D view.
        v->renderer.Prepare(*v->doc, *ctx);
        SyncTextLayers(*v);
        SyncSmartLayers(*v);
        v->lastImage = v->renderer.Evaluate(*v->doc, *ctx);
    }
    if (!visible || !v) {
        if (visible) DrawWelcome();
        ImGui::End();
        return;
    }
    Document& doc = *v->doc;
    const ImVec2 rulerOrigin = ImGui::GetCursorScreenPos();
    ImVec2 canvasMin = rulerOrigin;
    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (float R = RulerSize(); R > 0) {
        canvasMin.x += R;
        canvasMin.y += R;
        avail.x = std::max(1.0f, avail.x - R);
        avail.y = std::max(1.0f, avail.y - R);
        ImGui::SetCursorScreenPos(canvasMin);
    }
    u32 vw = (u32)std::max(1.0f, avail.x), vh = (u32)std::max(1.0f, avail.y);
    v->viewSize = {avail.x, avail.y};
    if (v->fitPending || (v->fitHold > 0 && (std::abs(avail.x - v->fitW) > 1 || std::abs(avail.y - v->fitH) > 1))) {
        if (v->fitPending) v->fitHold = 30;
        FitView(*v, avail);
        v->fitPending = false;
        v->fitW = avail.x;
        v->fitH = avail.y;
    }
    if (v->fitHold > 0) --v->fitHold;

    // Interaction first so this frame's dabs are visible this frame.
    ImGui::SetNextItemAllowOverlap();  // the transform settings bar sits over the canvas
    ImGui::InvisibleButton("##canvas", avail, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered();
    if (tool == Tool::LayerTransform && lxf.barMax.x > lxf.barMin.x) {
        ImVec2 m = ImGui::GetMousePos();
        if (m.x >= lxf.barMin.x && m.y >= lxf.barMin.y && m.x <= lxf.barMax.x && m.y <= lxf.barMax.y) hovered = false;
    }
    v->renderer.Prepare(doc, *ctx);
    SyncTextLayers(*v);
    SyncSmartLayers(*v);
    if (xf.active && xf.view != v) TransformCancel(*xf.view);
    UpdateWand(*v);
    UpdateQuickSelect(*v);
    if (!CompareSplitInput(*v, canvasMin, avail, hovered) && !GuideInput(*v, canvasMin, avail, hovered)) CanvasInput(*v, canvasMin, avail, hovered);
    TransformApply(*v);

    {
        // Tiled mode renders the visible area first.
        float iz = 1.0f / v->zoom;
        float x0 = -v->pan.x * iz, y0 = -v->pan.y * iz;
        v->renderer.SetVisibleRect({(int)std::floor(x0), (int)std::floor(y0), (int)std::ceil(x0 + vw * iz), (int)std::ceil(y0 + vh * iz)});
    }
    // View modes: up to the active layer (graph without the layers above it), active layer only.
    const bool upTo = v->viewMode == 2 && doc.Mode() == DocMode::Layers && doc.S().activeLayer;
    if (upTo) doc.BuildViewGraph(doc.S().activeLayer);
    gpu::Texture* image = v->renderer.Evaluate(doc, *ctx);
    if (upTo) doc.BuildViewGraph(0);
    v->lastImage = image;
    if (v->viewMode == 1) {
        u64 h = 0;
        if (gpu::Texture* t = ActiveLayerContent(*v, h)) image = t;
    }
    if (!v->viewTex || v->viewTex->Width() != vw || v->viewTex->Height() != vh)
        v->viewTex = gpu::Dev().CreateTexture(vw, vh, gpu::Format::RGBA8, "Viewport");
    ViewParams vp;
    vp.origin = {-v->pan.x / v->zoom, -v->pan.y / v->zoom};
    vp.invZoom = 1.0f / v->zoom;
    vp.viewW = vw;
    vp.viewH = vh;
    vp.nearest = v->zoom >= 2.0f;
    Surface* sel = doc.Selection();
    vp.selection = (sel && (!(xf.active && !xf.moveOnly) || xf.selectionOnly)) ? sel->tex.get() : nullptr;
    if (selMoving && sel) vp.selection = v->renderer.OffsetSelectionPreview(doc, *ctx, selMoveOffset);
    vp.quickMask = quickMask;
    if (Surface* im = (doc.S().showInpaint || doc.S().editInpaint) ? doc.GetSurface(doc.S().inpaintMask) : nullptr) vp.inpaint = im->tex.get();
    vp.time = (float)ImGui::GetTime();
    DisplayColorLut(*v, vp);
    // Before / after: the snapshot, reduced like the image when zoomed out.
    auto& ab = abCompare;
    if (ab.on && ab.snap && ab.view == v && ab.snap->Width() == doc.Width() && ab.snap->Height() == doc.Height()) {
        u32 factor = 1;
        while (vp.invZoom / factor > 2.0f && factor < 64) factor *= 2;
        gpu::Texture* snap = ab.snap.get();
        if (factor > 1) {
            if (!ab.reduced || ab.reducedFactor != factor) {
                ab.reduced = v->renderer.PreviewCopy(*ctx, ab.snap.get(), std::max(1u, doc.Width() / factor), std::max(1u, doc.Height() / factor));
                ab.reducedFactor = factor;
            }
            if (ab.reduced) snap = ab.reduced.get();
        }
        vp.snapshot = snap;
        vp.compare = ab.mode;
        vp.split = ab.split * vw;
    }
    if (tool == Tool::LayerTransform && lxf.overflow) {
        gpu::Texture* content = nullptr;
        if (LayerTransformOverflow(*v, content, vp.overflowInv)) vp.overflow = content;
    }
    v->renderer.Display(*ctx, v->renderer.DisplaySource(*ctx, image, vp.invZoom), doc.Width(), doc.Height(), vp, v->viewTex.get());

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddImage((ImTextureID)gpu::Dev().UiTextureId(v->viewTex.get()), canvasMin, ImVec2(canvasMin.x + vw, canvasMin.y + vh));
    DrawGridAndGuides(*v, canvasMin, avail, dl);
    TrimOverlay(*v, canvasMin, avail, dl);
    DrawArtboards(*v, canvasMin, dl);

    // Document border
    ImVec2 d0(canvasMin.x + v->pan.x, canvasMin.y + v->pan.y);
    ImVec2 d1(d0.x + doc.Width() * v->zoom, d0.y + doc.Height() * v->zoom);
    dl->AddRect(ImVec2(d0.x - 1, d0.y - 1), ImVec2(d1.x + 1, d1.y + 1), IM_COL32(0, 0, 0, 120));
    DrawSelectToolsOverlay(*v, d0, d1, dl);
    if (v->mesh) {
        // Paint 3D document: the model's UV wireframe over the texture, and the brush hovering the 3D view shown
        // where it lands on the texture (every island it touches).
        if (showUvWire) DrawUvWire(*v, d0, dl);
        if (!hovered && cursor3D.view == v && cursor3D.frame >= ImGui::GetFrameCount() - 1) {
            const float4 col = cursor3D.eraser ? float4{1, 1, 1, 0.5f} : float4{fg.x, fg.y, fg.z, 0.65f};
            if (gpu::Texture* ov = v->renderer.MeshUvCursor(*ctx, *v->mesh, doc.Width(), doc.Height(), cursor3D.p, cursor3D.r,
                                                            cursor3D.hardness, cursor3D.angle, col, cursor3D.alongNormal))
                dl->AddImage((ImTextureID)gpu::Dev().UiTextureId(ov), d0, d1);
        }
        const ImVec2 keep = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(canvasMin.x + 8 * dpi, canvasMin.y + 8 * dpi));
        if (ui::IconButton("##uvwire", ui::IconUV, showUvWire, 28 * dpi, TrC("Afficher le fil des UV du modèle sur la texture")))
            showUvWire = !showUvWire;
        ImGui::SetCursorScreenPos(keep);
    } else if (doc.kind != 1 && IsPaintTool(tool)) {
        // Painting symmetry within reach (mirror, radial, mandala), its axes drawn on the canvas.
        const ImVec2 keep = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(canvasMin.x + 8 * dpi, canvasMin.y + 8 * dpi));
        if (ui::IconButton("##sym2d", ui::IconSymmetry, paintSym.mode != 0, 28 * dpi,
                           TrC("Symétrie de peinture : miroir, deux axes, radiale, mandala (clic : réglages)")))
            ImGui::OpenPopup("##sym2dpop");
        if (ImGui::BeginPopup("##sym2dpop")) {
            ImGui::SetNextItemWidth(180 * dpi);
            SymmetryOptions(doc);
            ImGui::EndPopup();
        }
        ImGui::SetCursorScreenPos(keep);
    }
    for (size_t i = 0; i < analysis.samplers.size(); ++i) {
        const auto& sp = analysis.samplers[i];
        const ImVec2 c(d0.x + (sp.pos.x + 0.5f) * v->zoom, d0.y + (sp.pos.y + 0.5f) * v->zoom);
        dl->AddCircle(c, 7, IM_COL32(0, 0, 0, 200), 0, 3.0f);
        dl->AddCircle(c, 7, IM_COL32(255, 255, 255, 255), 0, 1.5f);
        dl->AddLine(ImVec2(c.x - 11, c.y), ImVec2(c.x - 4, c.y), IM_COL32(255, 255, 255, 255), 1.5f);
        dl->AddLine(ImVec2(c.x + 4, c.y), ImVec2(c.x + 11, c.y), IM_COL32(255, 255, 255, 255), 1.5f);
        char nb[4];
        snprintf(nb, sizeof(nb), "%d", (int)i + 1);
        dl->AddText(ImVec2(c.x + 9, c.y + 4), IM_COL32(0, 0, 0, 255), nb);
        dl->AddText(ImVec2(c.x + 8, c.y + 3), IM_COL32(255, 255, 255, 255), nb);
    }

    // Before / after split line.
    if (ab.on && ab.snap && ab.view == v && ab.mode == 1) {
        const float x = canvasMin.x + ab.split * avail.x;
        dl->AddLine(ImVec2(x, canvasMin.y), ImVec2(x, canvasMin.y + avail.y), IM_COL32(0, 0, 0, 160), 3.0f);
        dl->AddLine(ImVec2(x, canvasMin.y), ImVec2(x, canvasMin.y + avail.y), IM_COL32(255, 255, 255, 230), 1.0f);
        const float cy = canvasMin.y + avail.y * 0.5f;
        dl->AddRectFilled(ImVec2(x - 9, cy - 22), ImVec2(x + 9, cy + 22), IM_COL32(30, 30, 36, 230), 4);
        dl->AddRect(ImVec2(x - 9, cy - 22), ImVec2(x + 9, cy + 22), IM_COL32(255, 255, 255, 200), 4);
        dl->AddTriangleFilled(ImVec2(x - 6, cy), ImVec2(x - 2, cy - 5), ImVec2(x - 2, cy + 5), IM_COL32_WHITE);
        dl->AddTriangleFilled(ImVec2(x + 6, cy), ImVec2(x + 2, cy - 5), ImVec2(x + 2, cy + 5), IM_COL32_WHITE);
        dl->AddText(ImVec2(x - 8 - ImGui::CalcTextSize("Avant").x, canvasMin.y + 8), IM_COL32_WHITE, "Avant");
        dl->AddText(ImVec2(x + 8, canvasMin.y + 8), IM_COL32_WHITE, "Après");
    } else if (ab.on && ab.snap && ab.view == v) {
        dl->AddText(ImVec2(canvasMin.x + 10, canvasMin.y + 8), IM_COL32_WHITE, ab.mode == 2 ? "Avant (instantané)" : "Différence avant / après");
    }

    // Overlays
    ImVec2 mouse = ImGui::GetMousePos();
    cursorDoc = ScreenToDoc(*v, canvasMin, mouse);
    cursorInDoc = hovered && cursorDoc.x >= 0 && cursorDoc.y >= 0 && cursorDoc.x < doc.Width() && cursorDoc.y < doc.Height();
    bool panMode = tool == Tool::Hand || spaceHeld || panning;
    if (hovered && !panMode && tool == Tool::QuickSelect) {
        float r = std::max(qselSize * 0.5f * v->zoom, 1.0f);
        dl->AddCircle(mouse, r + 1, IM_COL32(0, 0, 0, 160), 0, 1.5f);
        dl->AddCircle(mouse, r, IM_COL32(255, 255, 255, 220), 0, 1.0f);
        const char* sign = ImGui::GetIO().KeyAlt ? "-" : (doc.Selection() ? "+" : "");
        if (*sign) dl->AddText(ImVec2(mouse.x + 4, mouse.y - 16), IM_COL32_WHITE, sign);
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    } else if (hovered && !panMode && IsPaintTool(tool) && !(ImGui::GetIO().KeyAlt && tool == Tool::Brush)) {
        const BrushSettings& b = CurrentBrush();
        float r = std::max(b.size * 0.5f * v->zoom, 1.0f);
        if (v->mesh) cursor2D = {ImGui::GetFrameCount(), v, cursorDoc, b.size * 0.5f, b.hardness, 0, tool == Tool::Eraser, false};
        dl->AddCircle(mouse, r + 1, IM_COL32(0, 0, 0, 160), 0, 1.5f);
        dl->AddCircle(mouse, r, IM_COL32(255, 255, 255, 220), 0, 1.0f);
        if (b.hardness < 0.95f) dl->AddCircle(mouse, r * std::max(b.hardness, 0.05f), IM_COL32(255, 255, 255, 70), 0, 1.0f);
        if (r < 4) {
            dl->AddLine(ImVec2(mouse.x - 6, mouse.y), ImVec2(mouse.x + 6, mouse.y), IM_COL32_WHITE);
            dl->AddLine(ImVec2(mouse.x, mouse.y - 6), ImVec2(mouse.x, mouse.y + 6), IM_COL32_WHITE);
        }
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    } else if (hovered && panMode) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    AnimOverlay(*v, canvasMin, dl);
    ParamPickOverlay(*v, canvasMin, dl);
    PerspectivePasteOverlay(*v, canvasMin, dl);
    RulerOverlay(*v, canvasMin, dl);
    SymmetryOverlay(*v, canvasMin, dl);
    SmartGuidesOverlay(*v, canvasMin, dl);
    CarryOverlay(*v, canvasMin, dl);
    SpotHealOverlay(*v, canvasMin, dl);
    DrawSelectionOverlay(*v, canvasMin, dl);
    DrawQuickSelectOverlay(*v, canvasMin, dl);
    DrawPenOverlay(*v, canvasMin, dl);
    CropOverlay(*v, canvasMin, avail, dl);
    TextOverlay(*v, canvasMin, dl);
    TransformDrawOverlay(*v, canvasMin, dl);
    if (tool == Tool::LayerTransform) LayerTransformOverlay(*v, canvasMin, avail, dl);
    lxf.canvasMin = canvasMin;
    if ((tool == Tool::Clone || tool == Tool::Heal) && cloneSourceSet) {
        float2 src = cloneSource;
        if (stroking && cloneOffsetValid) src = cursorDoc + float2{(float)cloneOffset.x, (float)cloneOffset.y};
        ImVec2 s(canvasMin.x + v->pan.x + src.x * v->zoom, canvasMin.y + v->pan.y + src.y * v->zoom);
        dl->AddCircle(s, std::max(CurrentBrush().size * 0.5f * v->zoom, 3.0f), IM_COL32(255, 255, 255, 140));
        dl->AddLine(ImVec2(s.x - 7, s.y), ImVec2(s.x + 7, s.y), IM_COL32_WHITE);
        dl->AddLine(ImVec2(s.x, s.y - 7), ImVec2(s.x, s.y + 7), IM_COL32_WHITE);
    }
    if (gradientDrag) {
        ImVec2 a(canvasMin.x + v->pan.x + gradientStart.x * v->zoom, canvasMin.y + v->pan.y + gradientStart.y * v->zoom);
        ImVec2 b(canvasMin.x + v->pan.x + gradientEnd.x * v->zoom, canvasMin.y + v->pan.y + gradientEnd.y * v->zoom);
        dl->AddLine(a, b, IM_COL32(0, 0, 0, 160), 3);
        dl->AddLine(a, b, IM_COL32_WHITE, 1.5f);
        dl->AddCircleFilled(a, 4, IM_COL32_WHITE);
        dl->AddCircleFilled(b, 4, cyui::palette().accent);
    }
    // Paint-target hint
    if (hovered && (IsPaintTool(tool) || tool == Tool::Gradient || tool == Tool::Bucket || tool == Tool::Move) && !doc.PaintTarget()) {
        const char* msg = doc.Mode() == DocMode::Layers ? "Sélectionnez un calque de pixels (non verrouillé)" : "Sélectionnez un nœud « Calque pixel »";
        ImVec2 ts = ImGui::CalcTextSize(msg);
        ImVec2 p(mouse.x + 16, mouse.y + 16);
        dl->AddRectFilled(ImVec2(p.x - 6, p.y - 4), ImVec2(p.x + ts.x + 6, p.y + ts.y + 4), IM_COL32(20, 20, 24, 230), 4);
        dl->AddText(p, IM_COL32(255, 200, 120, 255), msg);
    }
    if (doc.S().editInpaint) {
        dl->AddText(ImVec2(canvasMin.x + 10, canvasMin.y + 8), IM_COL32(255, 140, 230, 255),
                    "Masque d'inpainting : pinceau = zone à régénérer, gomme = garder (panneau Inpainting IA)");
    } else if (doc.Mode() == DocMode::Layers && doc.S().editMask) {
        dl->AddText(ImVec2(canvasMin.x + 10, canvasMin.y + 8), IM_COL32(255, 255, 255, 200), "Édition du masque de fusion");
    }
    // Effect dropped on the image: filter (or blend) of the active layer.
    if (const ImGuiPayload* pl = ImGui::GetDragDropPayload(); pl && pl->IsDataType(kEffectPayload) && doc.Mode() == DocMode::Layers && doc.ActiveLayer()) {
        ImRect r(canvasMin, ImVec2(canvasMin.x + avail.x, canvasMin.y + avail.y));
        if (ImGui::BeginDragDropTargetCustom(r, ImGui::GetID("##canvasdrop"))) {
            dl->AddRect(r.Min, r.Max, cyui::palette().info, 0, 0, 3.0f);
            if (const ImGuiPayload* got = ImGui::AcceptDragDropPayload(kEffectPayload)) DropEffectOnLayer(*v, doc.S().activeLayer, (const char*)got->Data);
            ImGui::EndDragDropTarget();
        }
    }
    DrawRulers(*v, rulerOrigin, canvasMin, avail);
    ImGui::End();
}

void App::CanvasInput(DocView& v, ImVec2 canvasMin, ImVec2 canvasSize, bool hovered) {
    ImGuiIO& io = ImGui::GetIO();
    Document& doc = *v.doc;
    if (stroking) tool = strokeTool;  // a shortcut pressed while painting would leave the stroke open
    ImVec2 mouse = io.MousePos;
    std::vector<PointerSample> samples = frameSamples;

    // Zoom with the wheel around the cursor.
    if (hovered && io.MouseWheel != 0.0f) {
        float factor = std::pow(1.2f, io.MouseWheel);
        float nz = std::clamp(v.zoom * factor, 0.01f, 128.0f);
        float2 local = {mouse.x - canvasMin.x, mouse.y - canvasMin.y};
        v.pan = local - (local - v.pan) * (nz / v.zoom);
        v.zoom = nz;
        v.fitHold = 0;  // (a fit still settling would undo it)
    }

    // Panning: middle mouse, space, hand tool.
    bool wantPan = (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) ||
                   (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && (tool == Tool::Hand || spaceHeld));
    if (wantPan && !stroking) panning = true;
    if (panning) {
        v.pan = v.pan + float2{io.MouseDelta.x, io.MouseDelta.y};
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle) && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) panning = false;
        return;
    }

    float2 dp = ScreenToDoc(v, canvasMin, mouse);
    if (ParamPickInput(v, dp, hovered)) return;  // a filter's position placed on the image
    if (PerspectivePasteInput(v, dp, hovered)) return;
    bool click = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (SelectToolsCanvasInput(v, dp, click)) return;
    bool alt = io.KeyAlt;

    if (xf.active) {
        TransformInput(v, canvasMin, hovered);
        return;
    }
    bool vectorLayer = doc.ActiveLayer() && (doc.ActiveLayer()->kind == LayerKind::Text || doc.ActiveLayer()->kind == LayerKind::Shape) && doc.Mode() == DocMode::Layers;
    if (tool == Tool::Text || tool == Tool::Shape || (tool == Tool::Move && vectorLayer)) {
        TextInput(v, canvasMin, hovered);
        return;
    }
    if (tool == Tool::Move) {
        if (click && TransformBegin(v, true)) TransformInput(v, canvasMin, hovered);
        return;
    }
    if (tool == Tool::LayerTransform) {
        LayerTransformInput(v, canvasMin, hovered);
        return;
    }
    if (tool == Tool::Trim) {
        TrimInput(v, canvasMin, hovered);
        return;
    }
    if (tool == Tool::Crop) {
        CropInput(v, canvasMin, hovered);
        return;
    }
    if (tool == Tool::Ruler) {
        RulerInput(v, dp, hovered);
        return;
    }
    if (tool == Tool::SpotHeal) {
        SpotHealInput(v, dp, hovered);
        return;
    }
    if (tool == Tool::MagneticLasso) {
        MagneticLassoInput(v, canvasMin, hovered);
        return;
    }
    if (tool == Tool::Patch || tool == Tool::ContentMove) {
        PatchToolInput(v, canvasMin, hovered);
        return;
    }
    if (tool == Tool::RedEye || tool == Tool::MagicEraser) {
        ClickToolInput(v, canvasMin, hovered);
        return;
    }
    if (tool == Tool::RectSelect || tool == Tool::EllipseSelect || tool == Tool::Lasso || tool == Tool::PolyLasso || tool == Tool::Wand) {
        SelectionToolInput(v, canvasMin, hovered, samples);
        return;
    }
    if (tool == Tool::QuickSelect) {
        QuickSelectInput(v, canvasMin, hovered, samples);
        return;
    }
    if (tool == Tool::Pen) {
        PenInput(v, canvasMin, hovered);
        return;
    }
    if (tool == Tool::Plugin) {
        PluginToolInput(v, canvasMin, hovered);
        return;
    }
    if (tool == Tool::Fluid) {
        FluidInput2D(v, dp, {canvasMin.x, canvasMin.y}, hovered);
        return;
    }

    // Clone / heal source (Alt+click)
    if ((tool == Tool::Clone || tool == Tool::Heal) && alt && click) {
        cloneSource = dp;
        cloneSourceSet = true;
        cloneOffsetValid = false;
        Status("Source du tampon définie");
        return;
    }
    // Eyedropper (also Alt with paint tools)
    bool picker = tool == Tool::Picker || (alt && (tool == Tool::Brush || tool == Tool::Gradient || tool == Tool::Bucket));
    if (picker && !stroking) {
        // Shift+click: a color sampler pinned there (4 at most), shown in Analyse d'image > Pixel.
        if (tool == Tool::Picker && hovered && ImGui::GetIO().KeyShift && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            dp.x >= 0 && dp.y >= 0 && dp.x < doc.Width() && dp.y < doc.Height()) {
            if (analysis.samplers.size() >= 4) analysis.samplers.erase(analysis.samplers.begin());
            App::AnalysisSampler sp;
            sp.pos = {std::floor(dp.x), std::floor(dp.y)};
            sp.doc = v.doc.get();
            analysis.samplers.push_back(sp);
            Status("Point de mesure " + std::to_string(analysis.samplers.size()) + " : Analyse d'image > Pixel");
            return;
        }
        if (hovered && ImGui::IsMouseDown(ImGuiMouseButton_Left) && v.lastImage && !pickReadback && !ImGui::GetIO().KeyShift &&
            dp.x >= 0 && dp.y >= 0 && dp.x < doc.Width() && dp.y < doc.Height())
            pickReadback = v.renderer.ReadPixel(*ctx, v.lastImage, (int)dp.x, (int)dp.y);
        return;
    }

    if (tool == Tool::Zoom && click) {
        float factor = alt ? 0.5f : 2.0f;
        float nz = std::clamp(v.zoom * factor, 0.01f, 128.0f);
        float2 local = {mouse.x - canvasMin.x, mouse.y - canvasMin.y};
        v.pan = local - (local - v.pan) * (nz / v.zoom);
        v.zoom = nz;
        v.fitHold = 0;  // (a fit still settling would undo it)
        return;
    }

    Id target = doc.PaintTarget();
    if (tool == Tool::Bucket && click && target && !wand.rb) {
        int x = (int)std::floor(dp.x), y = (int)std::floor(dp.y);
        if (x < 0 || y < 0 || x >= (int)doc.Width() || y >= (int)doc.Height()) return;
        gpu::Texture* src = bucketSampleMerged ? v.renderer.EvaluateComplete(doc, *ctx) : doc.GetSurface(target)->tex.get();
        if (!src) return;
        wand.rb = v.renderer.ExportRGBA8(*ctx, src);
        wand.x = x;
        wand.y = y;
        wand.view = &v;
        wand.fill = true;
        wand.erase = false;  // (the magic eraser sets it)
        wand.surface = target;
        return;
    }

    if (tool == Tool::Gradient) {
        if (click && target) {
            gradientDrag = true;
            gradientStart = gradientEnd = dp;
        }
        if (gradientDrag) {
            gradientEnd = dp;
            if (io.KeyShift) {  // constrain to 45 degrees
                float2 d = gradientEnd - gradientStart;
                float a = std::round(std::atan2(d.y, d.x) / (3.14159265f / 4)) * (3.14159265f / 4);
                float len = Length(d);
                gradientEnd = gradientStart + float2{std::cos(a), std::sin(a)} * len;
            }
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                gradientDrag = false;
                if (target && Length(gradientEnd - gradientStart) > 1.0f)
                {
                    // The editor's stops (foreground / background ones take the current colors).
                    std::vector<std::pair<float, float4>> stops;
                    auto sorted = gradStops;
                    std::stable_sort(sorted.begin(), sorted.end(), [](const GradStop& x, const GradStop& y) { return x.pos < y.pos; });
                    for (auto& s : sorted) {
                        float4 c = s.follow == 1 ? float4{fg.x, fg.y, fg.z, s.color.w} : s.follow == 2 ? float4{bg.x, bg.y, bg.z, s.color.w} : s.color;
                        stops.push_back({std::clamp(s.pos, 0.0f, 1.0f), c});
                    }
                    const u32 flags = (gradReverse ? 0x400u : 0u) | (gradPerceptual ? 0x800u : 0u) | (gradDither ? 0u : 0x1000u);
                    v.renderer.ApplyGradientStops(doc, *ctx, v.history, target, gradientStart, gradientEnd, gradientShape, stops, flags, gradientOpacity, "Dégradé");
                }
            }
        }
        return;
    }

    if (!IsPaintTool(tool)) return;
    if ((tool == Tool::Clone || tool == Tool::Heal) && click && !cloneSourceSet) {
        Status("Alt+clic pour définir la source du tampon");
        return;
    }

    if (click && target && !stroking) {
        const bool materialBrush = doc.kind == 1 && (tool == Tool::Brush || tool == Tool::Eraser);
        strokeTargets.clear();
        if (materialBrush) {
            strokeTargets = Paint3DTargets(v, strokeColors);
            if (strokeTargets.empty()) return;
            target = strokeTargets.front();
        }
        // History brush source: the layer as it was before its first edit (or the last snapshot).
        // (a snapshot of another size: the layer was cropped / resized since; taken again)
        if (auto it = v.snapshots.find(target); it != v.snapshots.end()) {
            const Surface* ts = doc.GetSurface(target);
            if (!it->second || !ts || it->second->Width() != ts->tex->Width() || it->second->Height() != ts->tex->Height()) v.snapshots.erase(it);
        }
        if (!v.snapshots.count(target)) TakeHistorySnapshot(v, target);
        // 3D project paint layer: the brush paints every checked channel (shared coverage).
        bool begun = materialBrush ? v.renderer.BeginStrokeMulti(doc, *ctx, strokeTargets) : v.renderer.BeginStroke(doc, *ctx, target);
        if (begun) {
            stroking = true;
            strokeTool = tool;
            strokeErase = tool == Tool::Eraser;
            if (tool == Tool::Clone || tool == Tool::Heal) {
                if (!cloneOffsetValid || !cloneAligned) {
                    cloneOffset = {(int)std::lround(cloneSource.x - dp.x), (int)std::lround(cloneSource.y - dp.y)};
                    cloneOffsetValid = true;
                }
            }
            if (!samples.empty() && samples.back().pen && samples.back().eraser) strokeErase = true;
            float pressure = platform::PenActive() ? PenPressure(platform::LastPressure()) : 1.0f;
            float2 start = dp;
            if (io.KeyShift && haveStrokeEnd) start = lastStrokeEnd;  // Shift+click: straight line
            smoothPos = lastDabPos = start;
            lastPressure = pressure;
            dabRemainder = 0;
            // First dab
            std::vector<PointerSample> first{{mouse.x, mouse.y, pressure, platform::PenActive(), false}};
            const BrushSettings& b = strokeErase ? eraser : CurrentBrush();
            std::vector<Dab> dabs;
            float rad = b.size * 0.5f * (b.pressureSize ? std::max(pressure, 0.05f) : 1.0f);
            float alpha = b.flow * (b.pressureOpacity ? pressure : 1.0f);
            dabs.push_back({start.x, start.y, rad, alpha});
            strokeStart = ImGui::GetTime();
            strokeDist = 0;
            dabCounter = 0;
            airAccum = 0;
            strokeSpeed = 0;
            lastSampleTime = 0;
            std::vector<float4> extra{{pressure, lastDirAngle, 0.0f, 0.0f}, PenExtra(platform::LastPenSample())};
            if (!platform::PenActive()) extra[1] = {0, 0, 0, 0};
            EmitDabs(v, dabs, &extra);
            if (io.KeyShift && haveStrokeEnd) {
                samples.insert(samples.begin(), first.begin(), first.end());
                smoothPos = start;
            }
        }
    }
    if (stroking) {
        bool release = !ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (samples.empty()) {
            PointerSample s = platform::PenActive() ? platform::LastPenSample() : PointerSample{0, 0, 1.0f, false, false};
            s.x = mouse.x;
            s.y = mouse.y;
            samples.push_back(s);
        }
        PaintSamples(v, canvasMin, samples, release);
        // Airbrush brushes keep painting at the cursor while the button is held.
        if (!release && (tool == Tool::Brush || tool == Tool::Eraser))
            if (auto td = TipDef(strokeErase ? eraser : CurrentBrush()); td && td->airbrush > 0) {
                const BrushSettings& b = strokeErase ? eraser : CurrentBrush();
                airAccum += io.DeltaTime * td->airbrush;
                std::vector<Dab> dabs;
                std::vector<float4> extra;
                for (; airAccum >= 1.0f && dabs.size() < 256; airAccum -= 1.0f) {
                    float rad = b.size * 0.5f * (b.pressureSize ? std::max(lastPressure, 0.05f) : 1.0f);
                    dabs.push_back({smoothPos.x, smoothPos.y, rad, b.flow * (b.pressureOpacity ? lastPressure : 1.0f)});
                    extra.push_back({lastPressure, lastDirAngle, (float)(ImGui::GetTime() - strokeStart), strokeDist});
                    extra.push_back(platform::PenActive() ? PenExtra(platform::LastPenSample()) : float4{0, 0, 0, 0});
                }
                if (!dabs.empty()) EmitDabs(v, dabs, &extra);
            }
        if (release) {
            static const char* names[] = {"", "", "", "", "", "", "Pinceau", "Gomme", "Tampon de duplication", "Correcteur", "", "",
                                          "Goutte", "Netteté", "Doigt", "Densité -", "Densité +", "Éponge", "Fluidité"};
            int ti = (int)tool;
            if (!strokeTargets.empty()) v.renderer.EndStrokeMulti(doc, *ctx, v.history, strokeErase ? "Gomme" : "Peinture 3D");
            else v.renderer.EndStroke(doc, *ctx, v.history, strokeErase ? "Gomme" : (ti < 19 && names[ti][0] ? names[ti] : "Pinceau"));
            strokeTargets.clear();
            stroking = false;
            lastStrokeEnd = lastDabPos;
            haveStrokeEnd = true;
        }
    }
}

void App::PaintSamples(DocView& v, ImVec2 canvasMin, const std::vector<PointerSample>& samples, bool release) {
    const BrushSettings& b = strokeErase ? eraser : CurrentBrush();
    std::vector<Dab> dabs;
    std::vector<float4> extra;  // per dab: (pressure, direction angle, time, distance), (tilt x, tilt y, rotation, speed)
    float4 pen = {0, 0, 0, 0};
    const float now = (float)(ImGui::GetTime() - strokeStart);
    auto tipDef = TipDef(b);
    const float tipSpacing = tipDef && tipDef->spacing > 0 ? tipDef->spacing : b.spacing;
    float smooth = std::clamp(b.smoothing, 0.0f, 0.98f);
    auto emitTo = [&](float2 target, float pressure) {
        float2 d = target - lastDabPos;
        float len = Length(d);
        float spacing = std::max(1.0f, b.size * std::max(tipSpacing, 0.01f) * (b.pressureSize ? std::max(pressure, 0.1f) : 1.0f));
        // The paint follows the cursor: a continuous brush lays a dab every screen pixel (a fraction of a large
        // diameter left millimetres unpainted while moving slowly), each dab's flow lowered so the stroke builds up
        // as with the brush's own spacing. Stamp brushes (spacing over 0.35: stitches, rivets, splatter...) keep it.
        float flowExponent = 1;
        if (tipSpacing <= 0.35f) {
            const float follow = std::min(spacing, 1.0f / std::max(v.zoom, 1e-3f));
            flowExponent = follow / spacing;
            spacing = std::max(follow, 0.25f);
        }
        float t = spacing - dabRemainder;
        if (len > 1e-3f) lastDirAngle = std::atan2(d.y, d.x);
        while (t <= len) {
            float k = t / std::max(len, 1e-5f);
            float2 p = lastDabPos + d * k;
            float pr = lastPressure + (pressure - lastPressure) * k;
            float rad = b.size * 0.5f * (b.pressureSize ? std::max(pr, 0.05f) : 1.0f);
            float alpha = b.flow * (b.pressureOpacity ? pr : 1.0f);
            if (flowExponent < 1) alpha = 1.0f - std::pow(std::max(0.0f, 1.0f - alpha), flowExponent);  // (denser dabs)
            dabs.push_back({p.x, p.y, rad, alpha});
            extra.push_back({pr, lastDirAngle, now, strokeDist + t});
            extra.push_back(pen);
            t += spacing;
        }
        strokeDist += len;
        dabRemainder = len - (t - spacing);
        if (dabRemainder < 0) dabRemainder = 0;
        // Advance anchor to target while keeping remainder for next segment.
        if (len > 0) {
            lastDabPos = target;
            lastPressure = pressure;
        }
    };
    for (const auto& s : samples) {
        float2 p = ScreenToDoc(v, canvasMin, ImVec2(s.x, s.y));
        float pressure = s.pen ? PenPressure(s.pressure) : 1.0f;
        // Speed (document pixels / second), smoothed over a few samples.
        if (lastSampleTime > 0 && s.time > lastSampleTime) {
            float inst = Length(p - smoothPos) / (float)std::max(s.time - lastSampleTime, 1e-4);
            strokeSpeed += (std::min(inst, 20000.0f) - strokeSpeed) * 0.3f;
        }
        if (s.time > 0) lastSampleTime = s.time;
        pen = PenExtra(s);
        // Exponential smoothing (lazy brush).
        smoothPos = smoothPos + (p - smoothPos) * (1.0f - smooth);
        emitTo(smoothPos, pressure);
    }
    if (release && smooth > 0) {
        float2 p = ScreenToDoc(v, canvasMin, ImGui::GetIO().MousePos);
        emitTo(p, lastPressure);
    }
    if (tool == Tool::Liquify && liquifyMode >= 1 && liquifyMode <= 4) {
        // Twirl / pucker / bloat act continuously while the button is held: one dab per frame.
        dabs.clear();
        dabs.push_back({smoothPos.x, smoothPos.y, b.size * 0.5f, b.flow});
    }
    if (dabs.empty()) return;
    EmitDabs(v, dabs, &extra);
}

float4 App::PaintColor(Document& d) {
    float4 color = LinearColor(fg);
    if (d.Mode() == DocMode::Layers && d.S().editMask) {
        // Material masks: the brush applies the material (white); masks otherwise take the gray of the color.
        if (const Layer* l = d.ActiveLayer(); l && l->material) return {1, 1, 1, 1};
        float g = 0.2126f * color.x + 0.7152f * color.y + 0.0722f * color.z;
        color = {g, g, g, 1};
    }
    return color;
}

void App::EmitDabs(DocView& v, const std::vector<Dab>& dabs, const std::vector<float4>* extra) {
    // Painting symmetry: the dabs repeated by every mirror / rotation around the center (images, brush and eraser).
    const bool symTool = tool == Tool::Brush || tool == Tool::Eraser || strokeErase;
    if (paintSym.mode == 0 || !symTool || v.doc->kind == 1 || dabs.empty()) {
        EmitDabsRaw(v, dabs, extra);
        return;
    }
    const float2 c = paintSym.center.x < 0 ? float2{v.doc->Width() * 0.5f, v.doc->Height() * 0.5f} : paintSym.center;
    const float base = paintSym.angle * 3.14159265f / 180.0f;
    struct Xf { float rot; bool mirror; float axis; };  // mirror across the axis at angle `axis`, then turn by rot
    std::vector<Xf> xfs;
    const float pi = 3.14159265f;
    switch (paintSym.mode) {
        case 1: xfs = {{0, false, 0}, {0, true, base + pi * 0.5f}}; break;
        case 2: xfs = {{0, false, 0}, {0, true, base}}; break;
        case 3: xfs = {{0, false, 0}, {0, true, base + pi * 0.5f}, {0, true, base}, {pi, false, 0}}; break;
        default: {
            const int n = std::clamp(paintSym.segments, 2, 32);
            for (int k = 0; k < n; ++k) {
                xfs.push_back({k * 2 * pi / n, false, 0});
                if (paintSym.mode == 5) xfs.push_back({k * 2 * pi / n, true, base + pi * 0.5f});
            }
        }
    }
    std::vector<Dab> all;
    std::vector<float4> allExtra;
    all.reserve(dabs.size() * xfs.size());
    std::vector<float2> placed;  // copies of the current dab (one landing on another, on an axis, is laid once)
    for (size_t i = 0; i < dabs.size(); ++i) {
        placed.clear();
        for (const Xf& x : xfs) {
            const float cr = std::cos(x.rot), sr = std::sin(x.rot), ca = std::cos(2 * x.axis), sa = std::sin(2 * x.axis);
            float2 p = float2{dabs[i].x, dabs[i].y} - c;
            if (x.mirror) p = {ca * p.x + sa * p.y, sa * p.x - ca * p.y};  // reflection across the axis
            p = float2{cr * p.x - sr * p.y, sr * p.x + cr * p.y} + c;
            bool twin = false;
            for (const float2& q : placed) twin |= Length(q - p) < std::max(dabs[i].radius * 0.3f, 0.75f);
            if (twin) continue;
            placed.push_back(p);
            Dab d = dabs[i];
            d.x = p.x;
            d.y = p.y;
            all.push_back(d);
            if (extra && extra->size() >= (i + 1) * 2) {
                float4 e0 = (*extra)[i * 2], e1 = (*extra)[i * 2 + 1];
                if (x.mirror) e0.y = 2 * x.axis - e0.y;  // the stroke's direction mirrored, then turned
                e0.y += x.rot;
                // Pen tilt (vector) and rotation follow the same mirror / turn.
                float2 tilt = {e1.x, e1.y};
                if (x.mirror) {
                    tilt = {ca * tilt.x + sa * tilt.y, sa * tilt.x - ca * tilt.y};
                    e1.z = 2 * x.axis - e1.z;
                }
                tilt = {cr * tilt.x - sr * tilt.y, sr * tilt.x + cr * tilt.y};
                e1 = {tilt.x, tilt.y, e1.z + x.rot, e1.w};
                allExtra.push_back(e0);
                allExtra.push_back(e1);
            }
        }
    }
    EmitDabsRaw(v, all, extra && allExtra.size() == all.size() * 2 ? &allExtra : nullptr);
}

void App::SymmetryOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl) {
    if (paintSym.mode == 0 || v.doc->kind == 1 || !(tool == Tool::Brush || tool == Tool::Eraser)) return;
    const float2 c = paintSym.center.x < 0 ? float2{v.doc->Width() * 0.5f, v.doc->Height() * 0.5f} : paintSym.center;
    const ImVec2 sc(canvasMin.x + v.pan.x + c.x * v.zoom, canvasMin.y + v.pan.y + c.y * v.zoom);
    const float len = (float)std::max(v.doc->Width(), v.doc->Height()) * v.zoom;
    const float base = paintSym.angle * 3.14159265f / 180.0f, pi = 3.14159265f;
    auto line = [&](float a, bool full) {
        const ImVec2 d(std::cos(a) * len, std::sin(a) * len);
        dl->AddLine(full ? ImVec2(sc.x - d.x, sc.y - d.y) : sc, ImVec2(sc.x + d.x, sc.y + d.y), IM_COL32(80, 200, 255, 120), 1.0f);
    };
    if (paintSym.mode == 1 || paintSym.mode == 3) line(base + pi * 0.5f, true);
    if (paintSym.mode == 2 || paintSym.mode == 3) line(base, true);
    if (paintSym.mode >= 4) {
        const int n = std::clamp(paintSym.segments, 2, 32);
        for (int k = 0; k < n; ++k) line(base - pi * 0.5f + k * 2 * pi / n, false);
    }
    dl->AddCircle(sc, 5, IM_COL32(80, 200, 255, 200), 0, 1.5f);
}

void App::SymmetryOptions(Document& d) {
    if (d.kind == 1) return;
    ImGui::Combo("Symétrie", &paintSym.mode, "Aucune\0Axe vertical\0Axe horizontal\0Deux axes\0Radiale\0Mandala\0");
    ui::HelpTooltip("Chaque touche du pinceau est répétée en miroir ou en rotation autour du centre.");
    if (paintSym.mode >= 4) ImGui::SliderInt("Segments", &paintSym.segments, 2, 32);
    if (paintSym.mode) {
        if (paintSym.mode != 4) ImGui::SliderFloat("Angle des axes", &paintSym.angle, -180, 180, "%.0f°");  // (radial: turning has no effect)
        float2 c = paintSym.center.x < 0 ? float2{d.Width() * 0.5f, d.Height() * 0.5f} : paintSym.center;
        if (ImGui::DragFloat2("Centre", &c.x, 1, 0, (float)std::max(d.Width(), d.Height()), "%.0f")) paintSym.center = c;
        if (ImGui::SmallButton("Centre du document")) paintSym.center = {-1, -1};
    }
}

void App::EmitDabsRaw(DocView& v, const std::vector<Dab>& dabs, const std::vector<float4>* extra) {
    Document& doc = *v.doc;
    if (strokeErase || tool == Tool::Brush || tool == Tool::Eraser) {
        float4 color = strokeTargets.empty() ? PaintColor(doc) : strokeColors[0];
        const bool maskStroke = doc.S().editInpaint || doc.PaintsMaskEdits();  // inpainting mask, smart mask corrections: white paints, the eraser paints black
        if (maskStroke) color = strokeErase ? float4{0, 0, 0, 1} : float4{1, 1, 1, 1};
        const bool erase = strokeErase && !maskStroke;
        struct ApplySlots {
            App& a;
            DocView& v;
            ~ApplySlots() {
                if (!a.strokeTargets.empty()) a.ApplyStrokeSlots(v);
            }
        } applySlots{*this, v};
        const BrushSettings& bs = strokeErase ? eraser : brush;
        if (auto td = TipDef(bs)) {
            // Programmable tip: shape, color and placement come from the brush code.
            EffectInstance tip;
            tip.params = bs.tipParams;
            BrushSettings bound = bs;
            BindTipTextures(bound, *td);
            static const std::vector<float4> none;
            if (v.renderer.StrokeProgram(doc, *ctx, dabs, extra ? *extra : none, *td, tip, bound, color, erase, dabCounter)) {
                dabCounter += (u32)dabs.size();
                return;
            }
        }
        v.renderer.StrokeDabs(doc, *ctx, dabs, strokeErase ? eraser : brush, color, erase);
        return;
    }
    if (tool == Tool::Smudge) {
        v.renderer.SmudgeDabs(doc, *ctx, dabs, retouch, retouchStrength);
        return;
    }
    if (tool == Tool::Mixer) {
        Renderer::MixerParams mp;
        mp.wet = mixerSet.wet;
        mp.load = mixerSet.load;
        mp.flow = mixerSet.flow * retouch.opacity;
        mp.clean = mixerSet.clean;
        mp.color = PaintColor(doc);  // (gray / white on masks, like the brush)
        v.renderer.MixerDabs(doc, *ctx, dabs, retouch, mp);
        return;
    }
    if (tool == Tool::Liquify) {
        v.renderer.LiquifyDabs(doc, *ctx, dabs, retouch, liquifyMode, retouchStrength);
        return;
    }
    RetouchParams rp;
    rp.strength = retouchStrength;
    rp.srcOffset = cloneOffset;
    rp.range = dodgeRange;
    switch (tool) {
        case Tool::Clone: rp.mode = RetouchMode::Clone; break;
        case Tool::Heal: rp.mode = RetouchMode::Heal; break;
        case Tool::Blur: rp.mode = RetouchMode::Blur; break;
        case Tool::Sharpen: rp.mode = RetouchMode::Sharpen; break;
        case Tool::Dodge: rp.mode = RetouchMode::Dodge; break;
        case Tool::Burn: rp.mode = RetouchMode::Burn; break;
        case Tool::HistoryBrush: {
            rp.mode = RetouchMode::History;
            auto it = v.snapshots.find(doc.PaintTarget());
            rp.source = it != v.snapshots.end() ? it->second.get() : nullptr;
            if (!rp.source) return;
            break;
        }
        case Tool::PatternStamp:
            // Pattern aligned on the document, painted like the history brush.
            rp.mode = RetouchMode::History;
            rp.source = PatternTiled(v, patternSel, patternScale);
            if (!rp.source) return;
            break;
        case Tool::BackgroundEraser:
            rp.mode = RetouchMode::BackgroundErase;
            rp.tolerance = bgEraserTolerance;
            break;
        case Tool::ColorReplace:
            rp.mode = RetouchMode::ColorReplace;
            rp.tolerance = colorReplaceTolerance;
            rp.range = colorReplaceMode;
            rp.color = PaintColor(doc);  // (gray on masks, like the brush)
            break;
        default: rp.mode = spongeSaturate ? RetouchMode::Saturate : RetouchMode::Desaturate; break;
    }
    v.renderer.RetouchDabs(doc, *ctx, dabs, retouch, rp);
}

}  // namespace sx

namespace sx {

void App::DrawUvWire(DocView& v, ImVec2 d0, ImDrawList* dl) {
    // Unique edges of the model's UV layout (texture pixels = uv * size), kept until the geometry changes.
    struct Cache { const MeshScene* scene = nullptr; u32 revision = ~0u; size_t tris = 0; std::vector<float4> edges; };
    static Cache c;
    const MeshScene& s = *v.mesh;
    const MeshData& m = s.data;
    if (c.scene != &s || c.revision != s.revision || c.tris != m.indices.size()) {
        c = {&s, s.revision, m.indices.size(), {}};
        std::unordered_set<u64> seen;
        seen.reserve(m.indices.size());
        auto key = [](float2 a) { return ((u64)(u32)std::lround(a.x * 65536.0f) << 32) | (u32)std::lround(a.y * 65536.0f); };
        for (size_t t = 0; t + 2 < m.indices.size(); t += 3)
            for (int e = 0; e < 3; ++e) {
                const float2 a = m.vertices[m.indices[t + e]].uv, b = m.vertices[m.indices[t + (e + 1) % 3]].uv;
                u64 ka = key(a), kb = key(b);
                if (ka > kb) std::swap(ka, kb);
                if (!seen.insert(ka * 0x9E3779B97F4A7C15ull ^ kb).second) continue;
                c.edges.push_back({a.x, a.y, b.x, b.y});
            }
    }
    const float W = v.doc->Width() * v.zoom, H = v.doc->Height() * v.zoom;
    const ImVec4 clip = dl->GetClipRectMax().x > 0 ? ImVec4(dl->GetClipRectMin().x, dl->GetClipRectMin().y, dl->GetClipRectMax().x, dl->GetClipRectMax().y)
                                                   : ImVec4(-1e9f, -1e9f, 1e9f, 1e9f);
    const ImU32 col = IM_COL32(255, 255, 255, 80);
    for (const float4& e : c.edges) {
        const ImVec2 a(d0.x + e.x * W, d0.y + e.y * H), b(d0.x + e.z * W, d0.y + e.w * H);
        if (std::max(a.x, b.x) < clip.x || std::min(a.x, b.x) > clip.z || std::max(a.y, b.y) < clip.y || std::min(a.y, b.y) > clip.w) continue;
        dl->AddLine(a, b, col, 1.0f);
    }
}

}  // namespace sx
