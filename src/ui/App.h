#pragma once
#include <array>
#include <map>
#include <set>
// Application shell: window, frame loop, documents, panels.

#include "core/Updates.h"
#include "doc/Document.h"
#include "doc/History.h"
#include "render/Renderer.h"
#include "platform/Platform.h"
#include "doc/DocFile.h"
#include "io/PsdExport.h"
#include "doc/EffectGraph.h"
#include "ai/Bridge.h"
#include "ai/Comfy.h"
#include "ai/ModelHub.h"
#include "render/MeshPaint.h"
#include "mesh/UvUnwrap.h"
#include "mesh/MeshBake.h"
#include "mesh/SurfacePath.h"
#include "mesh/ParticleProgram.h"
#include "render/PathTracer.h"
#include "io/VideoWriter.h"
#include "io/GifWriter.h"
#include "io/Lensfun.h"
#include "io/RawLoad.h"
#include "io/TextureExportPlan.h"
#include "shaderixel_plugin.h"
#include "ui/Search.h"
#include "ui/CodeEdit.h"
#include "ui/Documentation.h"
#include "doc/ShapePaths.h"
#include "ui/PartPreview.h"

#include <mutex>

#include <atomic>
#include <future>
#include <thread>

#include <imgui.h>
#include <cyui/modules/Images.h>
#include <cyui/modules/Plots.h>
#include <memory>
#include <optional>
#include <unordered_map>

namespace sx {
// Lays out the compacted HLSL of the library effects of a folder (--format-library); number of files rewritten.
int FormatLibraryCode(const std::string& dir);

std::string ExeDir();  // folder of the executable

enum class Tool {
    Move, RectSelect, EllipseSelect, Lasso, PolyLasso, Wand,
    Brush, Eraser, Clone, Heal, Gradient, Bucket, Blur, Sharpen, Smudge, Dodge, Burn, Sponge, Liquify,
    Picker, Hand, Zoom, Crop, Text, Shape, QuickSelect, Pen, MagneticLasso,
    Patch, ContentMove, RedEye, MagicEraser, BackgroundEraser, HistoryBrush, PatternStamp, Projection, LayerTransform, Trim, PolyFill, Particles, Fluid, Plugin, Mixer, Ruler, SpotHeal, ColorReplace, SurfaceMask, SurfacePath, Count
};
inline bool IsRetouchTool(Tool t) {
    return (t >= Tool::Clone && t <= Tool::Liquify && t != Tool::Gradient && t != Tool::Bucket) || t == Tool::BackgroundEraser || t == Tool::HistoryBrush ||
           t == Tool::PatternStamp || t == Tool::Mixer || t == Tool::ColorReplace;
}
inline bool IsPaintTool(Tool t) { return t == Tool::Brush || t == Tool::Eraser || IsRetouchTool(t); }

struct DocView;
// A document snapshot (History panel): the state and its own copy of every surface.
struct DocSnapshot {
    std::string name;
    DocState state;
    u64 bytes = 0;
    // The live textures and versions at capture: surfaces unchanged since are not copied again on restore.
    std::unordered_map<Id, std::pair<const gpu::Texture*, u64>> live;
    std::string icc, cmyk;
    int colorMode = 0;
};
struct PhotoJob;
struct UvJob;
struct LinkSession;  // Unreal live link (UnrealLink.cpp)
namespace procedural { class Evaluation; }
// Material presets (MaterialLayers.cpp).
int MaterialPresetCount();
// Paint simulation presets (Paint3DSim.cpp).
int SimPresetCount();
const char* SimPresetName(int i);
const char* MaterialPresetName(int i);
void MaterialPresetValues(int i, float3& color, float& rough, float& metal, float& height, bool& hasColor, bool& hasRough, bool& hasMetal, bool& hasHeight);

// Free transform / move session on one surface (+ the selection, if any).
// Actions (Actions.cpp): a command with JSON parameters, replayed on any document.
struct ActionStep {
    std::string cmd;
    Json params;
    bool enabled = true;
};
struct Action {
    std::string name;
    std::vector<ActionStep> steps;
    std::string group;  // built-in actions: their section in the editor
};
// Shared by the Actions panel, the action editor and the batch (Actions.cpp).
int ActionCmdCount();
const char* ActionCmdId(int i);
const char* ActionCmdLabel(const std::string& cmd);
Json ActionDefaultParams(const std::string& cmd);
std::string ActionStepSummary(const ActionStep& s);
std::string ActionStepDescription(const ActionStep& s);  // full sentence: what the step does exactly
const std::vector<Action>& BuiltinActions();             // simple ready-made actions (conversions, sizes...)
Json ActionToJson(const Action& a);
Action ActionFromJson(const Json& j);

struct TransformState {
    bool active = false;
    DocView* view = nullptr;
    bool pivotCustom = false;
    bool moveOnly = false;      // move tool: commit on mouse release
    Id surface = 0;
    Id selection = 0;           // selection surface at start (0 = none)
    bool selectionOnly = false; // Select > Transform Selection: transform the outline only
    Id smartLayer = 0;          // smart object layer: the corners change, the pixels are re-placed from the source
    float2 smartStart[4];
    DocState before;            // selection-only: state to restore / undo to
    gpu::TexturePtr original;   // surface content before the transform
    gpu::ReadbackPtr boundsRb;  // pending content bounds
    Rect src;                   // region being transformed
    // Parametric state (rotation/scale); `free` switches to independent corners.
    bool freeCorners = false;
    float2 center;
    float w = 1, h = 1;         // signed sizes in pixels
    float angle = 0;            // radians
    float2 corners[4];          // TL TR BR BL in document pixels (always up to date)
    float2 pivot;
    // Interaction
    int drag = -1;              // 0-3 corners, 4-7 edges, 8 move, 9 rotate, 10 pivot
    float2 dragStart;
    float2 startCenter, startPivot, startCorners[4];
    float startW = 1, startH = 1, startAngle = 0;
    bool dirty = false;
    int interp = 2;
    // Warp: bicubic Bezier patch over the region (4x4 control points, row-major).
    bool warp = false;
    bool warpPending = false;  // switch to warp once the bounds are known
    float2 grid[16], startGrid[16];
    int warpDrag = -1;         // control point, 16 = surface drag
    float2 warpUV;             // patch parameters of a surface drag
    // Mesh warps (MeshWarp.cpp): 0 = Bezier warp, 1 = puppet, 2 = perspective.
    int warpKind = 0;
    WarpMesh mesh;             // last mesh drawn (pin placement, overlay)
    std::vector<float2> pinSrc, pinDst;
    int pinSel = -1, pinDrag = -1;
    int puppetMode = 0;        // 0 rigid, 1 normal (similarity), 2 distort (affine)
    int puppetDensity = 1;
    bool showMesh = true;
    std::vector<float2> layoutPts, warpPts;
    std::vector<std::array<int, 4>> planes;
    int perspPhase = 0, ptDrag = -1, planeSel = 0;
    float2 dragOffset;
};

struct DocView {
    u32 uid = [] { static u32 last = 0; return ++last; }();  // identifies the document for the assistants
    std::unique_ptr<Document> doc;
    History history;
    u64 historySeen = ~0ull;  // revision of the history at the last NoteEdits
    bool sweepSurfaces = false;  // edited since the last FreeUnusedSurfaces
    Renderer renderer;
    float zoom = 1.0f;
    float2 pan;               // screen offset (canvas-local) of document origin
    bool fitPending = true;
    int fitHold = 0;          // frames during which a fit follows canvas resizes (dock layout settling)
    float fitW = 0, fitH = 0;
    gpu::TexturePtr viewTex;
    gpu::Texture* lastImage = nullptr;
    struct SetChannelPreview { gpu::TexturePtr texture; u64 key = 0; };
    std::map<int,SetChannelPreview> setChannelPreviews;
    float2 viewSize = {0, 0};  // the canvas area (screen pixels), for the Navigator
    std::unordered_map<Id, u64> textHashes;   // surface -> rasterized style hash
    std::unordered_map<Id, Rect> textRects;   // surface -> text bounds
    std::unique_ptr<MeshScene> mesh;          // 3D painting scene (optional)
    u64 materialsFrame = 0;                   // frame its projections and smart masks were last refreshed
    struct {
        bool hasSource = false, uncover = false;
        u32 sourceRevision = 0;
        Tool stroke = Tool::Count;
        float3 source;
        float2 last, cloneOffset;
        std::vector<Id> targets;
        std::vector<gpu::TexturePtr> merged;
        gpu::TexturePtr coverage;
        bool newPath = false;
        int pathMode = 0;
        int dragPoint = -1;
        Id dragMaterial = 0;
        SurfacePathTopology pathTopology;
        u32 pathMeshRevision = ~0u;
        int lastFrame = -1;
    } surfaceTools;
    Id particlePathSource = 0;
    std::unique_ptr<PtRenderState> render;    // render mode scene (3D projects)
    std::unique_ptr<PtRenderState> viewRT;    // ray-traced 3D view (its own scene: model + floor)
    std::shared_ptr<LinkSession> link;        // opened from the Unreal plugin (sent back on Ctrl+S)
    std::unordered_map<Id, gpu::TexturePtr> snapshots;  // history brush sources (layer state before the first edit)
    std::vector<DocSnapshot> docSnapshots;               // document snapshots (History panel)
    int snapshotCounter = 0, snapshotRenaming = -1;
    int viewMode = 0;                         // 0 final image, 1 active layer only, 2 up to the active layer
    std::string displayLutKey;                // color management chain of displayLut
    gpu::TexturePtr displayLut;
    int displayLutN = 0;
    // Inner document of a smart object (open in this tab): its parent and the object.
    struct {
        DocView* parent = nullptr;
        Id smart = 0;
        u64 syncKey = 0;
    } smartLink;
    // Graph of a function node (open in this tab): its parent document and the node.
    struct {
        DocView* parent = nullptr;
        Id node = 0;
        u64 syncKey = 0;
    } funcLink;
};

// Execution flow being run (GraphExec.cpp).
struct ExecItem {
    enum Kind : u8 { Run, Follow, Loop } kind;
    Id node;
    int port;
    int index;
    Id owner;  // function whose graph the node is in (0 = the document's graph)
};
struct ExecRun {
    u64 serial = 0;  // unique per run: an async result checks it (a new run may reuse the same address)
    DocView* view = nullptr;
    Id owner = 0;     // function node whose graph runs (0 = the document's graph)
    Id event = 0;
    std::string label;
    std::vector<ExecItem> items;  // to do (stack)
    DocState before;
    int steps = 0;
    bool waiting = false, pendingSent = false;  // ComfyUI step
    Id pendingNode = 0, pendingOwner = 0;
    Id rootOwner = 0;  // function whose event started the run
    comfy::Job pendingJob;
    gpu::ReadbackPtr pendingImage;
};
bool ValueEditor(const char* label, Value& v);

// Function library (GraphFunctions.cpp).
struct FunctionLibEntry {
    std::string name, kind, path, desc;
    int inputs = 0, outputs = 0;
};
std::vector<FunctionLibEntry>& FunctionLibrary();
u64& FunctionLibraryGen();
extern std::function<Id(Document&, float2, const std::string&)> g_insertLibraryFunction;

struct NodeEditorState {
    // Comment frames: selected, hovered (part 1 header, 2 resize corner), dragged with the nodes inside.
    Id selComment = 0, hoverComment = 0;
    int hoverCommentPart = 0, commentDrag = 0;
    std::vector<Id> commentNodes;
    std::unordered_map<Id, ImVec4> commentRects;  // screen rect of each drawn comment title (demos)
    std::optional<DocState> commentBefore;
    // Search in the graph (Ctrl+F).
    bool searchOpen = false;
    char findText[64] = {};
    // Value edited on a node (unlinked value input): dragged (numbers) or in a small popup.
    Id valNode = 0;
    int valPin = -1;
    bool valDrag = false, valMoved = false, valPopup = false, valChanged = false;
    float valMouseX = 0;
    Value valStart;
    std::optional<DocState> valBefore;
    std::unordered_map<u64, ImVec4> valRects;  // screen rect of each drawn value field (node << 8 | pin), for demos
    float2 pan = {40, 40};
    float zoom = 1.0f;
    Id dragNode = 0;
    bool draggingLink = false;
    Id linkFrom = 0;          // output side
    Id linkTo = 0;            // input side when dragging from an input
    int linkInput = -1;
    u8 linkChannel = 0;       // output used on the source side (0 RGBA, 1 R, 2 G, 3 B, 4 A)
    float2 contextPos;        // graph position of right click
    std::optional<DocState> moveBefore;
    char search[64] = {};
    std::set<Id> selection;   // selected nodes (moved / deleted together)
    bool boxSelecting = false;
    float2 boxStart;          // graph position
    // Link dropped on empty space: the node picked in the menu gets connected.
    Id pendFrom = 0, pendTo = 0;
    int pendInput = 0;
    u8 pendChannel = 0;
    bool minimapDrag = false;
};

struct EffectEditorState {
    int target = 0;  // 0 effect of the layer / node, 1 blend of the layer, 2 current brush
    int filterIndex = -1;  // target 0 in layer mode: filter edited (-1 = the layer's own effect / first editable filter)
    float2 pan = {30, 50};
    float zoom = 1.0f;
    Id selected = 0, dragNode = 0;
    bool moved = false;
    bool dragLink = false;
    Id linkFrom = 0, linkTo = 0;
    int linkFromOut = 0, linkToIn = 0;
    float2 ctxPos;
    char search[64] = {};
    bool libCode = false;  // library graph effect: its code shown instead of the graph
    Id bigCode = 0;        // custom node whose code is open in the large editor window
    Id ctxFrom = 0, ctxTo = 0;          // add menu opened from a dropped link: its output, or its input
    int ctxFromOut = 0, ctxToIn = 0;
    bool ctxSensitive = true;           // add menu: only the nodes that fit the link
    int demoAdd = 0;                    // demos: opens the add menu (1 plain, 2 from an output, 3 with a search)
    std::set<Id> multi;                 // selected nodes (the details panel shows `selected`)
    bool boxing = false;                // box selection from an empty spot
    ImVec2 boxStart;
    bool frameAll = false;              // frame the whole graph on the next frame (a graph was opened)
    std::string marksKey;               // shader errors mapped to the HLSL nodes (code lines marked red)
    std::map<Id, std::vector<ui::CodeMark>> codeMarks, declMarks;
    Id pinEditNode = 0;                 // unconnected input edited in place (double click on its label)
    Id selComment = 0, dragComment = 0, sizeComment = 0, renameComment = 0;  // comment frames
    std::vector<Id> commentNodes;       // nodes moved with the dragged comment
    std::string commentText;
    int pinEditIn = 0;
    bool nodePreviews = true;           // result previews drawn in the nodes (effect graphs)
    double lastEdit = 0;                // time of the last change (node previews wait for a pause)
    std::string cachedJson;
    EffectGraph graph;
    // Inside functions: the function nodes opened from the effect's graph, and the graphs above (parent first).
    std::vector<Id> funcPath;
    std::vector<EffectGraph> funcLevels;
    Id enterFunc = 0;       // open this function node on the next frame
    bool exitFunc = false;  // back to the parent graph on the next frame
    bool demoCollapse = false;  // collapse the selection into a function (button, demos)
    std::optional<DocState> pendingBefore;
    const Document* pendingDoc = nullptr;
    // Library page and edit session (EffectLibrary.cpp).
    bool browse = false;
    int browseKind = 0;  // 0 effects, 1 blends, 2 brushes
    std::string browseSearch, browseSel;
    bool browseGraphs = false;  // library page: only the items made with a graph
    bool unlock = false;
    struct Session {
        bool active = false;
        u32 uid = 0;  // document being edited
        DocState before;
        BrushSettings brushBefore, eraserBefore;
        std::string prevWindow;
        int prevSideTab = 0;
        bool prevHideBottom = false;
        std::string libId;  // original opened for editing ("" = copy)
        int libKind = 0;
    } session;
};

struct AssistantUi;
struct ModelHubUi;

// Rendered content of the active layer (filters included) / of everything below it.
gpu::Texture* ActiveLayerContent(DocView& v, u64& hash);
gpu::Texture* LayerBelow(DocView& v, u64& hash);
// Brings a panel forward (ImGui::SetWindowFocus) and remembers the request: a side tab coming back keeps the
// panel chosen by the user, except the one asked for here.
void FocusPanel(const char* name);

// Drag & drop payload: a library effect id (effects browser -> graph, layers, canvas).
inline constexpr const char* kEffectPayload = "SX_EFFECT";
inline constexpr const char* kPalettePayload = "SX_PALETTE";  // node palette item: "<0|1><key>"

class App {
    friend struct PluginGlue;  // C host table of the plugins (Plugins.cpp)

public:
    int Run();

    // ---------------------------------------------------------------- plugins (Plugins.cpp, sdk/include/shaderixel_plugin.h)
    struct PluginEntry {
        std::string id, name, version, author, description, dir, dll, error;
        struct Script { std::string menu, run, description; };
        std::vector<Script> scripts;  // script plugins: menu commands running a program
        struct Panel { std::string title, run; };
        std::vector<Panel> panels;    // script plugins: windows drawn from a program's JSON
        bool enabled = true, loaded = false;
        void* module = nullptr;  // HMODULE
        std::string loadedCopy;
        void (*unload)(void*) = nullptr;
        void* unloadUser = nullptr;
        long long dllTime = 0;  // write time of the DLL when loaded (automatic reload)
    };
    struct PluginCommand { std::string plugin, path; SxCommandFn fn; void* user; };
    struct PluginPanel { std::string plugin, title; SxPanelFn fn; void* user; bool open = false; };
    struct PluginTool { std::string plugin, name, help; SxToolFn fn; void* user; };
    struct PluginOp { std::string plugin, op; };
    struct PluginCall { std::string plugin; AiResult result; SxResultFn done; void* user; };
    struct PluginProc { std::string plugin, label, log; void* process; };
    // Script panel: a long-running program (plugin.json "panels") describing its window in JSON lines on
    // stdout; the host draws it and sends the user's actions on its stdin (see docs/PLUGINS.md).
    struct ScriptPanel {
        std::string plugin, title, run, dir;
        bool open = false;
        void* process = nullptr;  // HANDLE
        void* stdinWrite = nullptr;
        std::shared_ptr<struct ScriptPanelIo> io;
        Json ui = Json::Array();
        std::string error;
    };
    std::vector<ScriptPanel> scriptPanels;
    void StartScriptPanel(ScriptPanel& sp);
    void StopScriptPanel(ScriptPanel& sp);
    void SendScriptPanel(ScriptPanel& sp, const Json& msg);
    void DrawScriptPanel(ScriptPanel& sp);
    bool pluginAutoReload = false;  // developers: a rebuilt DLL is reloaded by itself
    double pluginReloadCheck = 0;
    bool InstallPluginZip(const std::string& zip, std::string* error);
    bool CreatePluginSkeleton(const std::string& name, int kind, std::string* dirOut, std::string* error);  // 0 Python window, 1 Python command, 2 C++
    std::string pluginNewName;
    int pluginNewKind = 0;
    struct PluginRead { std::string plugin; gpu::ReadbackPtr rb; int format; SxPixelsFn done; void* user; };
    struct PluginListener { std::string plugin; SxEventFn fn; void* user; };
    std::vector<PluginListener> pluginListeners;
    Json pluginSettings;           // {plugin id: {key: value}} (plugins_settings.json)
    bool pluginSettingsDirty = false;
    const void* pluginLastDoc = nullptr;
    u64 pluginLastEdit = 0;
    void PluginEvent(int event, const std::string& text);
    std::vector<PluginRead> pluginReads;
    std::vector<PluginEntry> plugins;
    std::vector<PluginCommand> pluginCommands;
    std::vector<PluginPanel> pluginPanels;
    std::vector<PluginTool> pluginTools;
    std::vector<PluginOp> pluginOps;
    std::vector<PluginCall> pluginCalls;
    std::vector<PluginProc> pluginProcs;
    std::set<std::string> pluginsDisabled;
    std::string pluginCurrent;  // plugin being called (its registrations are tagged with it)
    int pluginTool = -1;
    bool pluginToolDown = false, pluginManager = false;
    struct { ImVec2 canvasMin; float2 pan; float zoom = 1; ImDrawList* dl = nullptr; } pluginDraw;
    void InitPlugins();
    void ScanPlugins();
    std::vector<std::string> PluginDirs();
    std::string PluginWorkspace(const std::string& plugin);
    bool LoadPlugin(PluginEntry& p);
    void UnloadPlugin(PluginEntry& p);
    void RemovePluginRegistrations(const std::string& id);
    void ShutdownPlugins();
    void UpdatePlugins();
    void FinishPluginCall(const std::string& plugin, const AiResult& r, SxResultFn done, void* user);
    void RunPluginScript(const PluginEntry& p, const PluginEntry::Script& s);
    void CallPlugin(const std::string& plugin, const std::function<void()>& fn);
    void DrawPluginsMenu();
    void DrawPluginPanels();
    void DrawPluginManager();
    void PluginToolInput(DocView& v, ImVec2 canvasMin, bool hovered);
    // ---------------------------------------------------------------- search everywhere (SearchUi.cpp, Search.cpp)
    std::string searchText;
    bool searchOpen = false, searchFocusRequest = false, searchHighlight = true, searchCrawlChecked = false, searchWasCrawling = false;
    int searchSel = 0;
    void InitSearch();
    void SaveSearch();
    void UpdateSearch();
    void DrawSearchBox();
    void ActivateSearchResult(const SearchEntry& e);
    struct SearchRow {
        int group = 0;  // 0..2 UI (entry), 3 effect, 4 brush, 5 smart material, 6 library function
        std::string label, context, payload;
        SearchEntry entry;
    };
    std::vector<SearchRow> searchRows, recentSearches;
    std::string searchRowsQuery = "\x01";
    void BuildSearchRows(const std::string& q);
    void RunSearchRow(const SearchRow& r);
    void RevealWindow(const std::string& name);
    void PluginTool3DInput(DocView& v, float2 local, u32 w, u32 h, bool hovered);  // tool events over the model (texture pixels)
    Surface* PluginSurface(unsigned layer, Id* id = nullptr);

    // Workspace state (saved in the ImGui ini / layouts, see Workspace.cpp).
    static constexpr int kSideTabs = 7;  // Général, Outils, Effets, Fusion, Peinture, 3D, IA
    int sideTab = 0;
    int sideTabRequest = -1;  // selects a side tab on the next frame
    bool hideBottom = false, hideRight = false;
    ImGuiID bottomZone = 0, rightZone = 0;
    std::vector<bool> extraWindows;  // "Fenêtre 2..." (open flags)
    struct PanelOpenFlag { bool open = true; };
    std::map<std::string, PanelOpenFlag> panelOpen;  // closed panels (tab cross)
    // 6: layouts saved before it may hold panels left floating by the incomplete default workspaces (repaired once).
    // 7: the 3D brush (Paint 3D) moved to the Paint tab, the swatches closed by default.
    static constexpr int kLayoutMigration = 8;
    int layoutMigration = 0, layoutMigrationFrames = 0;  // saved layouts from older versions start at 0
    int layoutRepairFrames = 0;
    float tooltipDelay = 0.15f;      // seconds of hover before a tooltip (View menu, saved)
    bool tooltipDelaySave = false;  // frames before MigrateLayout docks the panels left floating
    int layoutKind = 0;  // workspace currently built for: 0 image documents, 1 Paint 3D projects
    std::vector<std::string> focusAfterLayout;

private:
    std::string pendingLayoutIni, pendingLayoutName, layoutName;
    std::vector<std::string> savedLayouts;
    bool layoutSavePopup = false;
    void RegisterWorkspaceSettings();
    float ToolbarWidth() const;
    void DrawSidePanel();
    void ShowSideTab(int tab);
    struct SideZone {
        ImGuiID want = 0;  // panel tab chosen by the user
        int count = 0;     // tabs seen last frame
        int guard = 0;     // frames during which the chosen panel is enforced
    };
    std::unordered_map<ImGuiID, SideZone> sideTabSelection;  // dock node of a side tab -> its chosen panel
    int sideTabShown = -1, sideTabRestore = 0;
    void DockNewPanel(int tab, bool lower);
    // Node palette (NodeEditor.cpp): adds nodes to the layer graph (0) or the effect graph (1).
    int paletteFocus = 0;
    struct {
        bool pending = false, hasPos = false;
        int target = 0;
        std::string key;
        ImVec2 screenPos;
    } paletteAdd;
    std::string paletteSearch;
    void DrawNodePalette();
    void MigrateLayout();
    void DrawExtraWindows();
    void NewExtraWindow();
    bool Shown(const char* window) const;
    void ScanLayouts();
    void SaveLayout(const std::string& name);
    void LoadLayout(const std::string& name);
    void DeleteLayout(const std::string& name);
    void ApplyPendingLayout();
    void DrawWindowMenu();
    void DrawPanelsMenu();
    // Panels opened large in their own OS window (Workspace.cpp): corner icon, Fenêtre menu, F11 on the hovered panel.
    struct PopOut {
        ImGuiID dock = 0;  // where it was docked (to put it back)
        bool out = false;
        int pending = 0;   // frames before placing it (the undock happens at the next frame)
    };
    std::map<std::string, PopOut> popOuts;
    struct PopCorner {
        std::string name;
        ImVec2 rmin, rmax;
        bool hovered = false;
    };
    std::vector<PopCorner> popCorners;
    void TogglePopOut(const std::string& name);
    bool IsPoppedOut(const std::string& name) const { auto it = popOuts.find(name); return it != popOuts.end() && it->second.out; }
    void UpdatePopOuts();
    void PopOutCorner(const char* name);  // right after Begin(): the corner icon of a panel
    void DrawPopOutCorners();
    void DrawPopOutMenu();
    // Unreal export of a Paint 3D project (UnrealExport.cpp): mesh (OBJ), textures, material description (.sxmat.json).
    std::string exportUnrealDir;  // --export-unreal <folder>
    bool unrealDialog = false;
    Json UnrealSettings(Document& d);
    // published: the final folder when the package is written elsewhere first.
    std::string ExportForUnreal(DocView& v, const std::string& folder, bool materialOnly = false, const std::string& published = {});
    void DrawUnrealExportDialog();
    void DrawLayoutSavePopup();

    bool Init();
    void Shutdown();
    void Frame();

    // Documents
    DocView* Active();
    void NewDocument(u32 w, u32 h, Precision p, DocMode mode, int background, const std::string& name);
    void OpenImage(const std::string& path, bool asLayer);
    void OpenImageFile(const std::string& path, bool asLayer);  // (may throw: a damaged file, no memory left)
    void FreeUnusedSurfaces(DocView& v);  // surfaces of deleted layers and old selections
    // target: the document written (the active one when null; actions pass theirs: the user may switch tabs).
    void ExportImage(const std::string& path, DocView* target = nullptr, std::function<void(std::string)> completed = {});
    void ExportPsd(const std::string& path, int depth = 8, DocView* target = nullptr, std::function<void(std::string)> completed = {});
    void MergeDown(DocView& v);
    // Bake one layer's own content and filters; compositing properties stay editable.
    enum class LayerBakeResult { Done, Pending, Failed };
    bool CanRasterizeLayer(const Document& d, const Layer* layer, std::string* why = nullptr) const;
    LayerBakeResult RasterizeLayerNow(DocView& v, Id layer);
    void RequestRasterizeLayer(DocView& v, Id layer);
    void UpdateLayerBakes();
    void RasterizeLayerUI(DocView& v, Layer& layer);
    struct LayerBakeRequest { DocView* view; Id layer; double deadline; };
    std::vector<LayerBakeRequest> layerBakes;
    // PBR material channels (Material.cpp)
    Id FindChannelGroup(Document& d, PbrChannel c);
    gpu::Texture* ChannelTexture(DocView& v, PbrChannel c);
    MeshMaterial GatherMaterial(DocView& v);
    void CreatePbrChannels(DocView& v, bool project = false, u32 additionalChannels = 0);
    void ExportPbrTextures(DocView& v, const std::string& pngBasePath);
    std::array<gpu::ReadbackPtr,4> ReadSetNormals8(DocView& v, const std::vector<std::pair<std::string,Rect>>& parts);
    // Recent files (stored next to the executable).
    std::vector<std::string> recentFiles;
    void LoadRecent();
    void AddRecent(const std::string& path);
    float strokeWidth = 4;
    int strokePosition = 1;
    float strokeOpacity = 1;
    // Rulers, guides, grid, snapping (Guides.cpp)
    float RulerSize() const;
    float2 Snap(const DocView& v, float2 p) const;
    void DrawGridAndGuides(DocView& v, ImVec2 canvasMin, ImVec2 avail, ImDrawList* dl);
    bool GuideInput(DocView& v, ImVec2 canvasMin, ImVec2 avail, bool canvasHovered);
    void DrawRulers(DocView& v, ImVec2 origin, ImVec2 canvasMin, ImVec2 avail);
    bool showRulers = true, showGuides = true, showGrid = false, snapEnabled = true;
    float gridStep = 100;
    int gridSubdiv = 4;
    struct GuideDrag {
        bool active = false;
        const DocView* view = nullptr;
        bool vertical = false;
        int index = -1;  // existing guide being moved, -1 = new
        float pos = 0;
    } guideDrag;
    void MergeVisible(DocView& v, bool flatten);
    void PollPsdExport();
    void CloseDocument(int index, bool force = false);
    void SaveDocument(DocView& v, const std::string& path, bool asCopy = false, std::function<void(std::string)> completed = {},
                      bool compact = false);  // compact: without the pixels a recipe computes again when the file is opened
    void SaveCurrent(bool saveAs);
    bool LoadSxl(const std::string& path);
    // The document built from a read .sxl / .sx3d (GPU uploads, mesh, 3D view): LoadSxl's second half.
    bool FinishSxl(const std::string& path, Json& meta, std::vector<SurfaceBlob>& blobs, SavedMesh* mesh = nullptr);
    // Projects opened from the interface: the file is read and unpacked on a worker thread while a progress bar shows,
    // then the document is built (UpdateProjectLoad, every frame).
    struct ProjectLoadJob {
        std::string path;
        std::atomic<float> progress{0};
        Json meta;
        std::vector<SurfaceBlob> blobs;
        SavedMesh mesh;
        std::string error;
        std::future<bool> work;
        int finishIn = -1;  // frames left before the document is built (the "preparing" step is drawn first)
    };
    std::unique_ptr<ProjectLoadJob> projectLoad;
    void StartProjectLoad(const std::string& path);
    void UpdateProjectLoad();
    void UpdateSaves();
    void DrawClosePrompt();
    void SaveAndClose(int index);
    void DemoProjectPersistence();
    void DemoPaintIntegrity();
    void DemoPaintParticles();
    void DemoParticlePerformance(int preset);
    void UpdateTitle();
    void FitView(DocView& v, ImVec2 avail);

    // UI
    void BuildDockLayout(ImGuiID dockspace);
    void DrawMenuBar();
    void DrawToolbar();
    void DrawCanvas();
    void DrawLayers();
    void DrawNodeEditor();
    void DrawProperties();
    void DrawColor();
    void DrawBrush();
    void DrawSelectionMenu();
    void DrawImageMenu();
    void SyncTextLayers(DocView& v);
    void TextInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void TextOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    // Text typed on the image (TextEditing.cpp).
    struct TextEdit {
        u32 view = 0;                 // DocView::uid
        Id layer = 0;                 // 0: no text being edited
        int caret = 0, anchor = 0;    // codepoints; the selection lies between them
        bool selecting = false;       // mouse held
        bool keyboard = false;        // no other field has it
        bool created = false;         // new layer, not in the history yet
        bool fresh = false;           // created here: removed when left empty
        bool pending = false;         // typed since the last step
        int step = 0;                 // kind of the last change
        float goal = 0;               // column kept by the up / down arrows (NAN: the caret's)
        double changed = 0, blink = 0;
        DocState before;
    } textEdit;
    std::vector<TextCaret> textCarets;
    u64 textCaretKey = 0;
    DocView* TextEditView();
    Layer* TextEditLayer(DocView& v);
    const std::vector<TextCaret>& PlacedCarets(DocView& v, const Layer& l);
    bool TextQuad(const Document& d, const Layer& l, float2 corners[4]) const;  // where its Transform filter puts the document
    bool PlacedFrame(const Document& d, const Layer& l, const Rect& r, float2 corners[4]) const;
    float2 BeforeTransform(const Document& d, const Layer& l, float2 delta) const;  // a move on the image, for the contents under that filter
    Layer* TextAt(DocView& v, float2 p);
    void BeginTextEdit(DocView& v, Id layer, int anchor, int caret);
    void NewTextAt(DocView& v, float2 p);
    void FlushTextEdit();
    void EndTextEdit();
    void TextEditReplace(DocView& v, Layer& l, int a, int b, const std::string& with, int step);
    void TextEditRestored(const std::string& old);
    static void TextContentChanged(Layer& l, const std::string& old);
    int TextEditKeys();
    void TextToolInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void TextEditOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void TextPropertiesUI(DocView& v, Layer& l);
    void ShapePropertiesUI(DocView& v, Layer& l);
    void DrawImageDialogs();
    // Frame animation (Animation.cpp): Animation panel, playback, tween, GIF / MP4 export.
    struct AnimExportJob;
    std::shared_ptr<AnimExportJob> animExport;
    struct {
        bool playing = false;
        DocView* view = nullptr;
        double acc = 0;
        int played = 0, tweenCount = 3;
        std::unordered_map<u64, u64> thumbs;  // (view, frame) -> state its thumbnail shows
        int thumbWait = 0;
        // Onion skins: the frames before / after the selected one, drawn faintly over the canvas.
        bool onion = false, onionNext = true;
        float onionOpacity = 0.3f;
        std::unordered_map<u64, u64> onionImgs;  // (view, frame) -> state its onion image shows
    } anim;
    void AnimOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void DrawAnimationPanel();
    void AnimTick();
    void AnimCaptureEntries(Document& d, std::vector<LayerComp::Entry>& out);
    void ApplyAnimEntries(DocView& v, const std::vector<LayerComp::Entry>& entries);  // no history step
    void ApplyAnimFrame(DocView& v, Id frameId);
    void AnimTween(DocView& v, int index, int count);
    void StartAnimExport(DocView& v, const std::string& path, bool video);
    // Image > Content-aware scale (ContentScale.cpp): seam carving in a worker thread, then one GPU pass per layer.
    struct CarveJob;
    std::shared_ptr<CarveJob> carveJob;
    int dlgCarveMode = 1;  // 0 ignore the selection, 1 protect it, 2 remove it
    void StartContentScale(DocView& v, u32 w, u32 h, int mode);
    void ContentScaleTick();
    void DrawContentScaleProgress();
    // Modal progress of a job (content-aware scale, animation export): the document stays as the job expects.
    void DrawJobModal(const char* title, float progress, bool* cancel);
    void CloseJobModal();
    void ApplyCanvasOp(DocView& v, u32 w, u32 h, const float m[6], int interp, const char* label);
    void RotateCanvas(DocView& v, int op);
    void ApplyCrop(DocView& v, Rect r);
    void CropInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void CropOverlay(DocView& v, ImVec2 canvasMin, ImVec2 canvasSize, ImDrawList* dl);
    Rect CropRect() const;
    void DrawSelectionDialog();
    void DrawHistory();
    void DrawHistogram();
    void DrawNavigator();  // Navigator.cpp
    void UpdateHistogram();
    struct HistogramState {
        gpu::ReadbackPtr rb;
        const void* view = nullptr;
        u64 version = 0, frame = 0;
        bool valid = false;
        u64 bins[4][256] = {};
        float norm[4][256] = {};  // 0..1 for drawing (curves background)
    } histo;
    int histoChannel = 0;
    void DrawStatusBar();
    void DrawNewDocDialog();
    void DrawShaderErrors();
    void DrawEffectEditor();
    // AI (AiOps.cpp / AiPanel.cpp)
    void RegisterAiOps();
    void RegisterAiPaint3D();
    void RegisterMaterialInputs();
    void RegisterSurfaceStudio();
    void DrawSurfaceStudio(DocView& view);
    void RegisterProjections();
    const char* AutomationPhase() const;
    void RegisterAiParticleOps();
    void RegisterAiTextureExport();
    void RegisterAiInterface();
    static AiResult CapturePng(const gpu::ReadbackPtr& pixels, const std::string& workspace, Json settings);
    void RegisterApi();
    void RegisterToolApi();
    void RegisterDecalApi();
    void DrawDecals();
    // The project's material on real parts (PartPreview.cpp)
    void RegisterPartPreview();
    // Every channel computed with its own effects: a render made while one still compiles shows a placeholder.
    bool ChannelsReady(DocView& v);
    u64 ChannelsHash(DocView& v);  // of the channels as evaluated last, 0 while an effect compiles
    AiResult WhenChannelsReady(DocView& v, std::function<AiResult(DocView&)> run);
    // Runs once `ready` says so, looked at on every frame. NotReady after `seconds`.
    AiResult WhenReady(DocView& v, std::function<bool(DocView&)> ready, std::function<AiResult(DocView&)> run, int seconds = 60);
    void DrawPartPreview();
    void AddPreviewPart(const std::string& path);
    PartEntry* PartFor(const std::string& path);
    void DropChangedPart(const std::string& path);
    void LightPart(PartModel& part, const DocView& v, const std::string& studio);
    bool DrawPart(PartModel& part, DocView& v, gpu::Texture* target, const Rect& cell, u32 samples, bool parallax);
    std::vector<PartEntry> parts;  // loaded models, the least recently used one leaves first
    struct {
        bool open = false, fit = true, relight = false;
        std::vector<PartChoice> list;
        int selected = 0, studio = 2;
        u32 compare = 0;                    // project shown on the right, 0: none
        const PartModel* framed = nullptr;  // the camera was placed for this model
        gpu::TexturePtr target[2];
        u64 drawn[2] = {};                  // what each target shows
    } partPreview;
    void DrawDecalPublish();
    bool DrawPomSettings(PomSettings& pom);
    struct {
        bool open = false, directX = false;
        std::string normal, orm, emissive, heightMap;
        PomSettings pom;
        float opacity = 1;
    } decalPublish;
    bool decalsOpen = false;
    int decalMode = 0;
    Id decalSelected = 0;
    float decalDepth = .20f, decalOffset = .001f, decalRough = .50f, decalMetal = 0;
    void PrepareDecals(DocView& view);
    void PlaceDecal(DocView& view, float2 point, u32 width, u32 height);
    AiResult ExportDecals(DocView& view, const std::string& folder);
    void ChooseTool(Tool t);
    Json ApiCatalog(const Json& request);
    void DrawApiExplorer();
    struct {
        bool open = false, busy = false, failed = false;
        std::string query, selected = "api.catalog", arguments = "{}", result, directory;
        int category = 0, page = 0;
        Json catalog;
        double refreshed = -1;
    } apiExplorer;
    void PumpAiInterface();
    void PumpAiParticles();
    void LoadAiSettings();
    bool SaveAiSettings();
    void AiAsync(std::function<std::function<void()>()> fn);
    void PollAiJobs();
    void DrawAiPanel();
    void CloseAssistant();
    void DrawImageGenPanel();
    void DrawView3D();
    void AttachMesh(DocView& v, MeshData data);
    void SetView3DPreset(MeshScene& s, int k);  // 0 front, 1 back, 2 left, 3 right, 4 top, 5 bottom (orthographic)
    void MeshPrepare3D(DocView& v);
    EffectInstance* EditedEffect(DocView& v, std::string* where);
    void HandleShortcuts();

    // Property editing helpers (undo-aware)
    // onlyGroup: draw the parameters of that //@group only (Camera Raw sections).
    bool EffectParamsUI(EffectInstance& fx, const char* label, const char* onlyGroup = nullptr);
    void TrackUndo(const char* label);
    void LayerMenuItems();
    void EffectMenu(const std::function<void(const std::string&)>& onPick, bool generators, bool filters);

    // Canvas interaction
    void CanvasInput(DocView& v, ImVec2 canvasMin, ImVec2 canvasSize, bool hovered);
    void PaintSamples(DocView& v, ImVec2 canvasMin, const std::vector<PointerSample>& samples, bool release);
    void EmitDabs(DocView& v, const std::vector<Dab>& dabs, const std::vector<float4>* extra = nullptr);
    // Tablet: pressure curve (exponent) and the pen state of each dab.
    float penPressureGamma = 1.0f;
    float strokeSpeed = 0;     // document pixels / second (smoothed)
    double lastSampleTime = 0;
    // Brush textures (//@texture): images loaded once per path; bound into BrushSettings::tipTexBound.
    std::map<std::string, gpu::TexturePtr> brushTextures;
    gpu::Texture* BrushTexture(const std::string& path);
    void BindTipTextures(BrushSettings& b, const struct BrushDef& td);
    std::string TipTexturePath(const BrushSettings& b, const struct BrushDef& td, size_t i) const;
    bool TipTexturesUI(BrushSettings& b, const struct BrushDef& td);
    u64 BrushPreviewVersion(const BrushSettings& b, const struct BrushDef& td) const;
    void BrushStrokePreview(BrushSettings& b, const struct BrushDef* td, float h, float width = 0);
    void BrushTipPicker(BrushSettings& b);
    std::vector<Id> strokeTargets;    // 3D project: layers of the current 2D stroke (several channels)
    std::vector<float4> strokeColors;
    void ApplyStrokeSlots(DocView& v) { v.renderer.StrokeApplySlots(*v.doc, *ctx, strokeErase ? eraser : brush, strokeColors, strokeErase); }
    void BeginEditSession(const char* prevWindow);
    void EndEditSession(bool cancel);
    std::string LibraryTextOf(const EffectInstance& fx);
    bool SaveOriginal(std::string* err);
    void OpenLibraryItem(int kind, const std::string& id, bool original);
    void DrawEffectLibraryPage();
    void DrawEditSessionBar();
    std::vector<PointerSample> frameSamples;  // pointer samples of this frame (canvas, 3D view, brush pad)
    struct {
        bool stroking = false, ready = false;
        float2 last;
        float remainder = 0, dist = 0;
        double start = 0;
        u32 dabs = 0;
    } pad;
    void DrawBrushPad(DocView& v, BrushSettings& b);
    float PenPressure(float raw) const { return std::pow(std::clamp(raw, 0.0f, 1.0f), penPressureGamma); }
    float4 PenExtra(const PointerSample& s) const {  // tilt x, tilt y (deg), rotation (rad), speed
        return s.pen ? float4{s.tiltX, s.tiltY, s.twist * 0.01745329f, strokeSpeed} : float4{0, 0, 0, strokeSpeed};
    }
    BrushSettings& CurrentBrush() { return tool == Tool::Eraser ? eraser : IsRetouchTool(tool) ? retouch : brush; }
    float2 ScreenToDoc(const DocView& v, ImVec2 canvasMin, ImVec2 p) const;
    float4 LinearColor(const float4& srgb) const;
    void Undo();
    void Redo();
    void NoteEdits();                 // steps added since the last call mark their document as modified
    bool HistoryReady(DocView& v);    // ends what is going on before the history moves
    void Status(const std::string& msg);

    // Selections & transform (Tools.cpp)
    SelMode ModeFromModifiers() const;
    void SelectionToolInput(DocView& v, ImVec2 canvasMin, bool hovered, const std::vector<PointerSample>& samples);
    void DrawSelectionOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void FinishPolygon(DocView& v);
    void UpdateWand(DocView& v);
    void QuickSelectInput(DocView& v, ImVec2 canvasMin, bool hovered, const std::vector<PointerSample>& samples);
    void UpdateQuickSelect(DocView& v);
    // Pen tool / paths (PenTool.cpp)
    void PenInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void DrawPenOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void DrawPathsPanel();
    VectorPath* ActivePath(Document& doc);
    bool PathToSelection(DocView& v, SelMode mode);
    void FillPath(DocView& v);
    void StrokePath(DocView& v);
    struct PenState {
        bool drawing = false;    // adding anchors to the last subpath of the active path
        bool dragging = false;   // shaping the handles of the anchor just placed
        int dragPt = 0;
        float2 dragOrigin;
        int editSub = -1, editPt = -1, editPart = -1;  // Ctrl+drag target (0 anchor, 1 in, 2 out)
        float2 editStart;
        PathAnchor editOrig;
        std::optional<DocState> before;
    } pen;
    void DrawQuickSelectOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    struct QuickSelState {
        gpu::ReadbackPtr rb;       // analyzed image (RGBA8), cached while unchanged
        const void* view = nullptr;
        Id source = 0;             // 0 = merged image
        u64 version = 0;
        std::vector<float2> pts;   // current stroke (document pixels)
        bool painting = false, pending = false;
        SelMode mode = SelMode::Replace;
    } qsel;
    float qselSize = 40, qselTolerance = 40;
    bool qselMerged = true;
    bool TransformBegin(DocView& v, bool moveOnly);
    bool TransformSelectionBegin(DocView& v);
    void TransformInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void TransformApply(DocView& v);
    void TransformCommit(DocView& v);
    void TransformCancel(DocView& v);
    void TransformDrawOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void TransformUpdateCorners();
    bool WarpBegin(DocView& v);
    void WarpFromCorners();
    void WarpInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void WarpDrawOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void MeshWarpBegin(DocView& v, int kind);  // 1 puppet, 2 perspective
    void PerspectiveInitPlanes();
    WarpMesh BuildMeshWarp();
    bool MeshWarpChanged();
    void MeshWarpInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void MeshWarpDrawOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void MeshWarpOptions();
    void Nudge(DocView& v, float dx, float dy);
    void FillOrErase(DocView& v, bool erase);
    void LayerViaCopy(DocView& v, bool cut);
    void CopyToClipboard(DocView& v, bool cut);
    void PasteClipboard(DocView& v);
    void SelectFromLayer(DocView& v, const Layer& l, SelMode mode);
    void ApplySelectionAsMask(DocView& v, Id layerId);
    // Add a mask (always, or only when a selection exists) filled from the selection.
    void MaskFromSelection(DocView& v, Id layerId, bool always);

    // Automation (command line): --test-effects, --demo [nodes], --capture <png> [--frames N]
    void ParseCommandLine();
    void RunDemo();
    void DemoTick();
    void RunRasterizeLayerDemo();
    void SurfaceToolTestTick();
    void RasterizeLayerDemoTick();
    bool testEffects = false;
    std::string testFilter;  // start of the effect ids to test, or "part/count"
    int testFailures = 0;
    bool aiTest = false;  // --ai-test: enable the MCP server and the integration fixture
    bool launchMcp = false;
    void RunDemo16k();
    int demoMode = 0;              // 0 none, 1 layers, 2 nodes, 3 selection, 4 transform
    std::string capturePath, dumpPath, cliSavePath;
    bool autoQuit = false;
    std::vector<std::string> focusAtStart;
    gpu::ReadbackPtr dumpRb;
    int captureFrame = 30;
    u64 frameCounter = 0;
    int startupFrames = 0;
    // Paint 3D with the two views: the brush hovering one view is shown where it lands in the other (the 3D brush on
    // the texture, the 2D brush on the model). p, r: 3D view pixels for cursor3D, document pixels for cursor2D.
    struct CrossCursor {
        int frame = -100;
        const void* view = nullptr;
        float2 p;
        float r = 0, hardness = 1, angle = 0;
        bool eraser = false, alongNormal = false;
    } cursor3D, cursor2D;
    bool showUvWire = true;  // the model's UV wireframe over the texture (2D view of a Paint 3D document)
    void DrawUvWire(DocView& v, ImVec2 d0, ImDrawList* dl);
    // The current brush, Substance-like: its stroke (white on black) and, for Paint 3D, its material on a sphere with
    // the painted channels (click a chip: use / ignore that channel).
    void DrawBrushPbrPreview(float h);
    // Larger preview of a hovered thumbnail (layers, masks, materials, images, patterns): a tooltip with the image
    // (its aspect kept, checkerboard behind transparency) and a title. Call when the item is hovered.
    void BigPreviewTooltip(gpu::Texture* t, const std::string& title, const std::string& info = "", bool checker = true);  // first frames counted: the loading screen closes after them
    int uiErrorCount = 0;
    gpu::ReadbackPtr captureRb;

    HWND hwnd = nullptr;
    float dpi = 1.0f;
    gpu::CommandContext* ctx = nullptr;
    std::vector<std::unique_ptr<DocView>> docs;
    int activeDoc = -1;
    int focusDocRequest = -1;

    Tool tool = Tool::Brush;
    // Working view: the toolbar offers the canvas tools or the 3D painting tools after it, not after the project kind.
    int canvasShownFrame = -10, view3dShownFrame = -10;
    int workView = 0;                                  // 0 canvas, 1 3D view (last clicked when both are visible)
    Tool viewTool[2] = {Tool::Brush, Tool::Brush};     // last tool of each view
    bool Use3DTools();
    BrushSettings brush;
    BrushSettings eraser;
    BrushSettings retouch;
    float retouchStrength = 0.5f;
    int colorReplaceMode = 2;          // 0 hue, 1 saturation, 2 color, 3 luminosity
    // Painting symmetry (brush, eraser on images): every dab repeated around a center.
    struct {
        int mode = 0;        // 0 off, 1 vertical axis, 2 horizontal axis, 3 both axes, 4 radial, 5 mandala (radial + mirror)
        int segments = 6;
        float2 center = {-1, -1};  // document pixels (negative: the document's center)
        float angle = 0;     // degrees, turns the axes
    } paintSym;
    void EmitDabsRaw(DocView& v, const std::vector<Dab>& dabs, const std::vector<float4>* extra);
    void SymmetryOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void SymmetryOptions(Document& d);
    float colorReplaceTolerance = 0.3f;
    // Mixer brush: pickup of the canvas (wet), reload with the color (load) per dab, flow, clean between strokes.
    struct {
        float wet = 0.5f, load = 0.15f, flow = 0.8f;
        bool clean = true;
    } mixerSet;
    int dodgeRange = 1;
    bool spongeSaturate = false;
    int liquifyMode = 0;  // 0 push, 1 twirl cw, 2 twirl ccw, 3 pucker, 4 bloat, 5 reconstruct
    bool cloneAligned = true;
    bool cloneSourceSet = false;
    float2 cloneSource;
    bool cloneOffsetValid = false;
    int2 cloneOffset;
    float bucketTolerance = 32;
    bool bucketContiguous = true;
    bool bucketSampleMerged = false;
    Tool toolGroupChoice[32] = {};
    float4 fg = {0.05f, 0.05f, 0.06f, 1};  // sRGB straight
    float4 bg = {1, 1, 1, 1};
    bool editBg = false;
    std::vector<float4> recentColors;  // most recent first (sRGB)
    int colorSliderMode = 0;           // 0 RGB, 1 HSV
    void PushRecentColor(float4 c);
    int gradientShape = 0;
    // Gradient editor: stops (position, sRGB straight color with alpha); "fg/bg" stops follow the current colors.
    struct GradStop {
        float pos = 0;
        float4 color = {0, 0, 0, 1};
        int follow = 0;  // 0 own color, 1 foreground, 2 background
        u64 uiId = 0;  // stable view ID, independent of order and position
    };
    std::vector<GradStop> gradStops = {{0, {0, 0, 0, 1}, 1}, {1, {1, 1, 1, 1}, 2}};
    int gradSel = 0;
    cyui::GradientState gradUi;
    std::vector<cyui::GradientStop> gradUiModel;
    u64 gradUiNext = 1, gradUiRevision = 1;
    bool gradReverse = false, gradDither = true, gradPerceptual = true;
    void GradientEditorUI();
    // selection options
    int selModeOption = 0;          // 0 new, 1 add, 2 subtract, 3 intersect
    float selFeather = 0;
    bool selAntialias = true;
    float wandTolerance = 32;       // 0..255
    bool wandContiguous = true;
    bool wandSampleMerged = false;
    bool quickMask = false;
    // selection interaction
    bool selDragging = false;
    // Outline move: a click first probes the selection under the cursor (async readback).
    gpu::ReadbackPtr selProbe;
    float2 selProbeStart;
    bool selMoving = false;
    int2 selMoveOffset;
    SelMode selDragMode = SelMode::Replace;
    float2 selStart, selEnd;
    std::vector<float2> lassoPts;
    bool polyActive = false;
    struct WandRequest { gpu::ReadbackPtr rb; int x = 0, y = 0; SelMode mode = SelMode::Replace; DocView* view = nullptr; bool fill = false, erase = false; Id surface = 0; };
    WandRequest wand;
    int selDialog = 0;              // 1 feather, 2 expand, 3 contract, 4 color range
    float selDialogValue = 4;
    TransformState xf;
    // Smart guides (SmartGuides.cpp): the other layers' boxes, the alignment found while moving.
    bool smartGuides = true;
    struct {
        DocView* view = nullptr;
        std::vector<Rect> rects;
        std::vector<gpu::ReadbackPtr> pending;
        float lineX = NAN, lineY = NAN;
        Rect withX, withY, box;
        gpu::ReadbackPtr selfRb;  // the moved layer's content (the move tool moves the whole surface)
        Rect self;
        bool vectorDrag = false;  // a text / shape layer being moved (its own move code)
        Rect vectorStart;         // its box when the drag started
    } sg;
    // Smart guides for a text / shape move: the delta adjusted so the box lines up (Shift: only the free axis).
    float2 SmartGuidesVector(DocView& v, float2 delta, bool shift);
    void SmartGuidesCollect(DocView& v, Id exclude, Id selection);
    // The visible box of a shape layer: its frame and its added parts, rotated, plus the stroke when drawn.
    static Rect ShapeBox(const ShapeStyle& s);
    // Layer > Align (AlignLayer.cpp): mode 0 left, 1 horizontal centers, 2 right, 3 top, 4 vertical centers, 5 bottom,
    // 6 / 7 distribute the horizontal / vertical centers (three layers or more).
    struct {
        bool active = false;
        DocView* view = nullptr;
        int mode = 0;
        std::vector<Id> layers;
        gpu::ReadbackPtr selRb;
        std::unordered_map<Id, gpu::ReadbackPtr> layerRb;
    } alignJob;
    void StartAlignLayer(DocView& v, int mode);
    void AlignLayerTick();
    // A layer's content box: pixels from a bounds readback (`rb`), text / shape / smart object from their geometry.
    Rect LayerBox(DocView& v, const Layer& l, const gpu::ReadbackPtr& rb);
    // A whole layer moved by whole pixels (pixel layers through the move tool's path, the others by geometry);
    // false when it cannot be. The caller groups the history steps and restores the active layer.
    bool MoveLayerBy(DocView& v, Id layer, float2 delta, bool& smart);
    // The other chosen layers follow a move of the active one (move tool, text / shape move): their boxes shown
    // while dragging, moved on release in the same undo step. Not with a pixel selection (only it moves then).
    struct {
        DocView* view = nullptr;
        std::vector<Id> ids;
        std::vector<gpu::ReadbackPtr> rbs;
        std::vector<Rect> boxes;
        float2 delta = {0, 0};
    } carry;
    void CarryBegin(DocView& v);
    void CarryEnd(DocView& v);  // (inside the caller's history group)
    void CarryOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    float2 SmartGuidesSnap(DocView& v, float2 center, float2 half);
    void SmartGuidesOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    TextStyle textDefaults;
    ShapeStyle shapeDefaults;
    bool shapeDragging = false;
    float2 shapeStart;
    float4 shapeRectStart;
    bool textDragging = false;
    float2 textDragStart, textPosStart;
    char fontFilter[64] = {};
    bool shapePartDrag = false;
    int textSelStart = 0, textSelEnd = 0;  // last selection in the text field (codepoints)
    Id textSelLayer = 0;
    Id charStyleSel = 0, paraStyleSel = 0;
    void DrawTextStylesPanel();
    int imageDialog = 0;            // 1 image size, 2 canvas size, 3 content-aware scale, 4 trim, 5 arbitrary rotation
    int dlgW = 0, dlgH = 0, dlgAnchor = 4, dlgInterp = 2;
    bool dlgKeepRatio = true;
    bool cropActive = false, cropDragging = false;
    float2 cropStart, cropEnd;
    // Perspective crop: the frame's 4 corners (TL, TR, BR, BL, document pixels), dragged one by one.
    bool cropPersp = false, cropQuadSet = false;
    float2 cropQuad[4];
    int cropCorner = -1;
    void ApplyPerspectiveCrop(DocView& v);
    static bool QuadToRectMatrix(const float2 q[4], u32& w, u32& h, float m[9]);
    // File > Automate > Crop and Straighten Photos (CropStraighten.cpp): the photos of a scan found on its plain
    // background, each straightened into its own document.
    struct {
        DocView* view = nullptr;
        gpu::ReadbackPtr rb;
        gpu::TexturePtr image;  // the merged image (copied: the renderer reuses its textures)
        Precision precision = Precision::Half16;
    } cropPhotos;
    void StartCropPhotos(DocView& v);
    // File > Automate > Contact Sheet (ContactSheet.cpp).
    struct {
        bool open = false, subfolders = false, captions = true, flatten = false, running = false, cancel = false;
        std::string folder;
        int width = 2480, height = 3508, cols = 5, rows = 6, margin = 80, spacing = 40, fontSize = 32;
        std::vector<std::string> files;
        size_t index = 0, failed = 0;
        int pages = 0, placed = 0;
        DocView* page = nullptr;  // the page being filled
        Id thumbs = 0, names = 0;  // its layers
    } contactSheet;
    void DrawContactSheetDialog();
    void DrawExamplesMenu();  // File > Examples (App.cpp)
    void StartContactSheet();
    void ContactSheetTick();
    void CropPhotosTick();
    // The photos' frames (TL, TR, BR, BL, document pixels) in an RGBA8 image, background found on its border.
    static std::vector<std::array<float2, 4>> FindPhotos(const u8* rgba, u32 w, u32 h);
    // Ruler tool and Image > Rotate > Arbitrary (Ruler.cpp). edges: 0 keep the size, 1 crop the empty corners, 2 enlarge.
    struct {
        bool active = false;
        float2 a, b;
        int drag = 0;   // 1 start, 2 end
        int edges = 1;
    } ruler;
    float rotateAngle = 0;
    int rotateEdges = 2;
    void RotateCanvasArbitrary(DocView& v, float degrees, int edges);
    void RulerInput(DocView& v, float2 dp, bool hovered);
    void RulerOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void RulerOptions(DocView* v);
    float RulerAngle() const;
    // Edit > Paste in perspective (PerspectivePaste.cpp): the active layer laid on a plane drawn on the image.
    struct PerspPaste {
        bool active = false;
        DocView* view = nullptr;
        Id layer = 0;             // the new layer receiving the warped image
        Id srcSurface = 0;        // a copy of the source layer's pixels
        gpu::TexturePtr src;
        float4 srcRect;           // the source's content (pixels)
        gpu::ReadbackPtr boundsRb;
        float2 quad[4];           // the plane: TL, TR, BR, BL (document pixels)
        int drag = -1;            // corner dragged, 4: the whole plane
        float2 dragFrom;
        bool tile = false;
        float tileSize = 0.25f;   // tiles: size of one repetition across the plane (fraction)
        float opacity = 1;
        bool dirty = true;
        size_t histCursor = 0;    // history position right after the step that added the layer
        u64 warpedVersion = 0;    // the layer's surface version after our last warp (another change ends the session)
        u64 othersVersion = 0;    // sum of the other surfaces' versions then (all bumped together: a refresh, not an edit)
    } persp;
    void StartPerspectivePaste(DocView& v);
    void FinishPerspectivePaste(bool keep);
    bool PerspectivePasteInput(DocView& v, float2 dp, bool hovered);
    void PerspectivePasteOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void PerspectivePasteTick();
    // Position parameters placed on the image (ParamPick.cpp): a float2 of a layer's filter / adjustment.
    struct ParamPick {
        bool active = false;
        DocView* view = nullptr;
        Id layer = 0;
        int filter = -1;  // -1: the layer's own effect
        size_t param = 0;
        bool dragging = false;
        std::optional<DocState> before;
    } paramPick;
    EffectInstance* ParamPickTarget();
    bool ParamPickButton(EffectInstance& fx, size_t param);
    bool ParamPickInput(DocView& v, float2 dp, bool hovered);
    void ParamPickOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    // Layer > Frequency separation: low (Gaussian blur) and high (detail around mid gray, Linear Light) copies.
    void FrequencySeparation(DocView& v, float radius);
    float freqRadius = 6;
    // Image > Trim: transparent pixels or the color of a corner, read back from the composite.
    gpu::ReadbackPtr trimRb;
    DocView* trimView = nullptr;
    int trimMode = 0;              // 0 transparent pixels, 1 top-left pixel color, 2 bottom-right pixel color
    bool trimSides[4] = {true, true, true, true};  // top, bottom, left, right
    void TrimTick();
    gpu::ReadbackPtr cropBoundsRb;
    DocView* cropBoundsView = nullptr;
    gpu::TexturePtr clipboard;
    float gradientOpacity = 1.0f;

    // stroke state
    bool stroking = false;
    Tool strokeTool = Tool::Brush;  // the tool the stroke started with: it does not change before the end
    bool strokeErase = false;
    float2 smoothPos, lastDabPos, lastStrokeEnd;
    float lastPressure = 1.0f;
    float dabRemainder = 0;
    // Programmable brushes: per-stroke dab information.
    double strokeStart = 0;
    float strokeDist = 0, lastDirAngle = 0, airAccum = 0;
    u32 dabCounter = 0;
    std::shared_ptr<const struct BrushDef> TipDef(const BrushSettings& b);
    void SelectTip(BrushSettings& b, const std::string& id);
    void DrawBrushPanel();
    void DrawBlendPanel();
    // Smart objects (SmartObjects.cpp).
    gpu::TexturePtr LoadImageTexture(DocView& v, const std::string& path, u32& w, u32& h);
    SmartObject* NewSmartObject(Document& d, const std::string& name, gpu::TexturePtr content);
    Layer* AddSmartLayer(DocView& v, SmartObject& so, const float2 corners[4]);
    void SyncSmartLayers(DocView& v);
    void ConvertToSmartObject(DocView& v);
    void PlaceSmartFile(DocView& v, const std::string& path, bool linked, bool nativeSize = false);
    // Drag and drop: by the window under the drop point (render scene, graph / canvas, or a new document).
    struct DropRequest { std::string path; float x = 0, y = 0; };
    std::vector<DropRequest> pendingDrops;
    bool RouteDrop(const DropRequest& r);
    void AddImageNode(DocView& v, const std::string& path);  // node mode: image surface + Transformation node
    // Layer transform tool (LayerTransform.cpp): move / rotate / scale / pivot of image layers without loss
    // (smart objects keep the whole image), snapping grids, 3 speeds, world / relative axes.
    struct {
        int mode = 0;                 // 0 move, 1 rotate, 2 scale, 3 pivot
        bool world = true;            // axes of the document (world) or of the layer (relative)
        bool arrows = true;           // gizmo arrows / ring in the viewport
        bool overflow = true;         // show the parts outside the document
        bool lockAspect = true;
        bool snap[3] = {false, false, false};  // move (px), rotate (deg), scale
        float step[3] = {10.0f, 15.0f, 0.1f};
        int drag = -1;
        float2 startMouse, prevMouse, virt;
        double accRot = 0, accLog[2] = {0, 0};
        float2 sPos, sScale, sPivot;
        float sRot = 0;
        DocState before;
        bool changed = false;
        ImVec2 barMin, barMax;        // settings bar (last frame): not a canvas click
        ImVec2 canvasMin;             // view origin (last frame), for scripted tests
    } lxf;
    bool transformSizePixels = false, transformSizeLock = false;
    bool shapeSizePixels = true, shapeSizeLock = false;
    // What the transform tool acts on: a smart layer (Image: whole image kept), or a "Transformation"
    // effect (Draw layers: fill / text / shape filter; node mode: the Transform node).
    struct LayerXfTarget {
        Layer* layer = nullptr;       // smart layer (corners)
        EffectInstance* fx = nullptr; // transform_2d effect
        float W = 0, H = 0;           // transformed rectangle (contents, or the document for effects)
        bool created = false;         // converted to a smart object / Transform added just now
    };
    bool LayerXfResolve(DocView& v, bool create, LayerXfTarget& t);
    // Graph tools (GraphTools.cpp): bake / upscale / ComfyUI nodes.
    enum class ToolAction : u8 { Bake, ToggleLive, ConvertToImage, Export };
    struct ToolRequest { DocView* view; Id node; ToolAction action; int tries; };
    struct ToolJob { DocView* view = nullptr; Id node = 0; u64 inHash = 0; gpu::ReadbackPtr image; };
    struct ToolExportJob { gpu::ReadbackPtr image; std::string path; };
    std::vector<ToolRequest> toolRequests;
    std::vector<ToolJob> toolJobs;
    std::vector<ToolExportJob> toolExports;
    std::set<Id> toolBusy;
    bool graphFocused = false;       // the graph editor had the focus last frame (its own keys)
    bool showMinimap = true;         // graph editor minimap (M)
    bool graphFrameRequest = false;  // frame all nodes in the graph editor (demos)
    std::set<Id> graphFrameOnly;     // ... or only these
    bool ViewAlive(const DocView* v) const;
    void RequestToolAction(DocView& v, Id node, ToolAction a);
    bool ToolBakeNow(DocView& v, Id node, int tries);
    void ToolLaunchComfy(ToolJob& job);
    void ToolConvertToImage(DocView& v, Id node);
    void ToolExport(DocView& v, Id node);
    void UpdateGraphTools();
    void ToolNodeUI(DocView& v, Node& n);
    // Functions (GraphFunctions.cpp)
    void InitFunctions();
    void ScanFunctionLibrary();
    Id InsertLibraryFunction(DocView& v, const std::string& path, float2 pos);
    void FunctionFromSelection(DocView& v, const std::set<Id>& selection, const std::string& funcKind);
    gpu::Texture* NodeOutputTexture(DocView& v, Id src, u8 channel);
    void EditFunction(DocView& parent, Id fid);
    void UpdateFunctionEdits();
    bool FunctionApplyNow(DocView& v, Id fid, int tries);
    void SaveFunctionToLibrary(DocView& v, Id fid);
    void FunctionNodeUI(DocView& v, Node& n);
    std::pair<DocView*, Id> functionEditRequest{nullptr, 0};  // opened next frame (outside the graph window)
    // Typed nodes and execution (GraphExec.cpp)
    std::unique_ptr<ExecRun> execRun;
    void ValueInputsUI(DocView& v, Node& n);
    void GraphVariablesUI(DocView& v, Graph& g);
    void TypedNodeUI(DocView& v, Node& n);
    void FunctionSettingsUI(DocView& v, Node& f);
    void EffectPinsUI(DocView& v, Node& n);
    void StartExec(DocView& v, Id owner, Id event);
    const Graph* ExecGraph(ExecRun& r);
    void FinishExec(const std::string& msg);
    void ExecStoreResult(ExecRun& r, Id node, gpu::Texture* tex, gpu::TexturePtr full);
    void UpdateExec();
    // Trim sheets (TrimSheet.cpp)
    struct {
        int preset = 0;
        std::string custom = "256, 128, 128, 64, 64, 0";
        int splitCols = 4;
        float seamBlend = 0.25f;
        float previewOffset = 0.5f;
        int hoverTrim = -1, hoverEdge = -1;  // edge: 0 left, 1 top, 2 right, 3 bottom
        bool dragging = false;
        u32 uid = 0;  // document whose edge is dragged
        DocState before;
    } trimUi;
    void DrawTrimPanel();
    void DrawZoneToggles();
    // Resources panel (ResourceBrowser.cpp): image / mesh explorer, lights and objects
    struct ExplorerThumbData {
        std::vector<u8> rgba;
        int w = 0, h = 0;
        std::string info;
    };
    struct ExplorerThumbEntry {
        gpu::TexturePtr tex;
        std::shared_ptr<std::future<ExplorerThumbData>> job;
        std::string info;
        bool done = false;
    };
    struct {
        bool loaded = false;
        int tab = 0, running = 0;
        std::string dirImages, dirMeshes, filter, listedKey, savedDir[3];
        std::vector<std::string> pins, folders, files;
        double listedTime = 0;
        float thumb = 96;
        std::map<std::string, ExplorerThumbEntry> thumbs;
    } explorer;
    void LoadExplorerSettings();
    void SaveExplorerSettings();
    gpu::Texture* ExplorerThumb(const std::string& path, bool mesh, std::string* info);
    void AddScenePreset(int kind);
    void DrawResourceBrowser();
    int explorerTabRequest = -1;  // tab to show (demos)
    // AI inpainting (AiInpaint.cpp)
    struct {
        bool busy = false, launched = false;
        DocView* view = nullptr;
        u32 viewUid = 0;  // (another document may take the address of a closed one)
        gpu::ReadbackPtr image, mask;
        std::string prompt, negative, workflow;
        int provider = 0;  // 0 ComfyUI, 1 OpenAI, 2 Gemini, 3 local test
        int variations = 1, grow = 8, feather = 24, margin = 30;
        float denoise = 1.0f;
        Rect crop;
        std::vector<u8> maskFull;  // grown + feathered mask (document size)
        std::vector<std::vector<u8>> results;
        std::vector<gpu::TexturePtr> thumbs;
        Id layer = 0, surface = 0;
        int current = 0;
    } inpaint;
    bool InpaintViewAlive() const { return ViewAlive(inpaint.view) && inpaint.view->uid == inpaint.viewUid; }
    void EnsureInpaintMask(DocView& v);
    void StartInpaint(DocView& v);
    void UpdateInpaint();
    void FinishInpaint(const std::vector<std::vector<u8>>& results, const std::string& err);
    void ShowInpaintVariant(int k);
    void DrawInpaintPanel();  // fold / unfold the graph zone, quick layer pick (Workspace.cpp)
    // Templates (Templates.cpp)
    struct TemplateEntry {
        std::string name, category, desc, path, thumb;
        bool user = false;
        u32 w = 0, h = 0;
    };
    std::vector<TemplateEntry> templates;
    std::map<std::string, gpu::TexturePtr> templateThumbs;
    struct ThumbJob {
        gpu::ReadbackPtr image;
        std::string path;
        std::vector<Rect> trims;  // drawn over the thumbnail (trim sheets)
    };
    std::vector<ThumbJob> thumbJobs;
    struct {
        std::string category, search, saveName, saveCategory = "Mes modèles", saveDesc;
        int selected = -1, tabRequest = 0;
        bool confirmDelete = false, saveRequest = false;
    } tplUi;
    void ScanTemplates();
    bool NewFromTemplate(const TemplateEntry& t);
    void SaveAsTemplate(DocView& v, const std::string& name, const std::string& category, const std::string& desc, const std::string& dir = "");
    struct BuiltinTemplate { DocView* view; std::string name, category, desc; };
    std::vector<BuiltinTemplate> BuildBuiltinTemplates();  // TemplatesBuiltin.cpp
    void UpdateTemplateJobs();
    gpu::Texture* TemplateThumb(const std::string& path);
    void DrawSaveTemplateDialog();
    void TrimOverlay(DocView& v, ImVec2 canvasMin, ImVec2 avail, ImDrawList* dl);
    void TrimInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void TrimSelectPixels(DocView& v, int idx);
    void TrimMakeSeamless(DocView& v, int idx);
    void TrimIdLayer(DocView& v);
    bool ExportTrimLayout(DocView& v, const std::string& path);
    void TrimApplyLayout(DocView& v, std::vector<Trim> trims, const std::string& label);
    void TrimPreview3D(DocView& v);
    // SubGraph: a Shaderixel document (.sxl / .sx3d) used as a smart object, its output baked as the image.
    std::unique_ptr<Document> loadedSubDoc;  // set by LoadImageTexture for a document (embedded placement takes it)
    std::vector<std::pair<u64, std::shared_ptr<DocView>>> deferredViews;  // released once the GPU is done with them
    void LayerTransformInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void LayerTransformOverlay(DocView& v, ImVec2 canvasMin, ImVec2 avail, ImDrawList* dl);
    bool LayerTransformOverflow(DocView& v, gpu::Texture*& content, float inv[9]);  // outside-document preview
    void LayerImagePropertiesUI(DocView& v, Layer& l);
    // Unreal .uasset (UAssetSupport.cpp): textures decoded natively, meshes converted by Unreal in the background.
    struct UAssetJob {
        std::string path, name;
        std::future<std::pair<std::string, std::string>> result;  // glb, error
        std::vector<std::function<void(const std::string&)>> done;
    };
    std::vector<std::unique_ptr<UAssetJob>> uassetJobs;
    std::set<std::string> uassetFailed;
    unsigned char* LoadImagePixels(const std::string& path, int& w, int& h);  // RGBA8 (stbi_image_free), .uasset too
    void ConvertUAssetAsync(const std::string& path, std::function<void(const std::string& glb)> done);
    void UpdateUAssetJobs();
    bool OpenUAsset(const std::string& path, bool asLayer);  // true: handled (mesh, error)
    void ReplaceSmartContents(DocView& v, SmartObject& so, const std::string& path);
    void UpdateLinkedSmartObjects(DocView& v, bool force);
    void EditSmartContents(DocView& parent, Layer& l);
    void UpdateSmartChildren();
    void DetachSmartChild(DocView& v);
    void SmartPropertiesUI(DocView& v, Layer& l);
    void SmartObjectsMenu(DocView* v);
    // Selection tools (SelectTools.cpp): Color Range, Select and Mask.
    struct {
        bool open = false;
        int preset = 0, mode = 0, pickOp = 0;
        float fuzz = 40;
        bool invert = false;
        std::vector<float4> samples;  // straight linear colors
        gpu::ReadbackPtr pick;
        gpu::Texture* mask = nullptr;
        u64 hash = 0, version = 0;
    } colorRange;
    struct {
        bool open = false;
        Renderer::RefineParams params;
        int view = 0, output = 0;
        gpu::Texture* mask = nullptr;
        gpu::Texture* preview = nullptr;
        u64 hash = 0;
    } selectMask;
    // Tool sessions tied to the document worked on (lasso points, pen subpath, select-and-mask previews...):
    // dropped when another document becomes active or this one closes.
    void ResetToolSessions();
    const DocView* toolSessionsView = nullptr;
    bool SelectToolsCanvasInput(DocView& v, float2 dp, bool click);
    void DrawSelectToolsOverlay(DocView& v, ImVec2 d0, ImVec2 d1, ImDrawList* dl);
    void DrawColorRangeWindow();
    // Selection > Focus Area: the in-focus parts of the image selected (focus_area effect), shown live.
    struct FocusArea {
        bool open = false, live = false;
        DocView* view = nullptr;
        float radius = 6, threshold = 0.05f, softness = 0.02f, fill = 12;
        bool invert = false;
        bool applied = false;     // our selection step is in the history
        size_t appliedCursor = 0; // history position right after it
        bool closeWhenDone = false;
    } focusArea;
    void DrawFocusAreaWindow();
    void FocusAreaApply();
    void DrawSelectMaskWindow();
    // Magnetic lasso (MagneticLasso.cpp): edge cost map + live-wire path.
    struct {
        gpu::ReadbackPtr rb;
        std::vector<float> cost;
        int w = 0, h = 0, scale = 1;
        float2 anchor, lastCursor;
        std::vector<float2> live;
        std::vector<size_t> anchors;  // lassoPts sizes at each anchor
        float anchorEvery = 90.0f;    // document pixels between automatic anchors
    } magLasso;
    void MagneticBuildCost();
    std::vector<float2> MagneticPath(float2 from, float2 to);
    void MagneticLassoInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void MagneticLassoUndoAnchor();
    // Select > Subject / Sky (SelectSubject.cpp).
    struct {
        bool active = false, sky = false;
        DocView* view = nullptr;
        gpu::ReadbackPtr rb;
        std::future<int> proc;
        std::shared_ptr<modelhub::Result> model;
        std::string in, out;
        int w = 0, h = 0;
    } subjectJob;
    std::future<int> subjectInstall;
    std::shared_ptr<modelhub::Result> subjectInstallResult;
    bool subjectInstallPrompt = false;
    void StartSelectSubject(DocView& v, bool sky);
    void UpdateSelectSubject();
    void InstallSubjectModel();
    void UpdateSubjectInstall();
    // Retouching (Retouch2.cpp): content-aware fill, Patch / content-aware move, red eye, magic eraser, history brush.
    struct FillJob {
        bool active = false;
        DocView* view = nullptr;
        Id surface = 0, selection = 0;
        gpu::ReadbackPtr pixels, mask;
        int cx = 0, cy = 0, cw = 0, ch = 0;
        std::vector<float> rgba;
        std::vector<u8> hole;
        std::future<bool> work;
        std::atomic<bool> cancel{false};
        std::atomic<float> progress{0};
        std::function<void()> then;
        std::vector<u8> maskCpu;  // a mask given by the caller (spot healing brush) instead of the selection
        std::string label = "Remplissage d'après le contenu";
        FillJob() = default;
        FillJob& operator=(FillJob&& o) noexcept {
            active = o.active; view = o.view; surface = o.surface; selection = o.selection;
            pixels = std::move(o.pixels); mask = std::move(o.mask);
            cx = o.cx; cy = o.cy; cw = o.cw; ch = o.ch;
            rgba = std::move(o.rgba); hole = std::move(o.hole); work = std::move(o.work);
            cancel = o.cancel.load(); progress = o.progress.load(); then = std::move(o.then);
            maskCpu = std::move(o.maskCpu); label = std::move(o.label);
            return *this;
        }
    } fillJob;
    struct {
        gpu::ReadbackPtr probe;
        float2 start;
        bool dragging = false;
    } patchDrag;
    float patchBlend = 0.4f, redEyeSize = 40, redEyeDarken = 0.5f, bgEraserTolerance = 0.25f;
    void StartContentAwareFill(DocView& v, std::function<void()> then = {});
    // Spot healing brush: the painted area (document-sized mask) rebuilt from its surroundings.
    void StartContentAwareFillMask(DocView& v, std::vector<u8> mask, const std::string& label);
    struct {
        std::vector<float4> dabs;  // x, y, radius (document pixels)
        bool painting = false;
        DocView* view = nullptr;   // the document the stroke is painted on
        float size = 30;
    } spotHeal;
    void SpotHealInput(DocView& v, float2 dp, bool hovered);
    void SpotHealApply(DocView& v);  // the stroke's area rebuilt
    void SpotHealOverlay(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void UpdateContentAwareFill();
    void PatchToolInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void ClickToolInput(DocView& v, ImVec2 canvasMin, bool hovered);
    void TakeHistorySnapshot(DocView& v, Id surface);
    // Actions and batch processing (Actions.cpp).
    std::vector<Action> actions;
    int actionSel = 0, actionRecordInto = -1;
    bool actionRecording = false, actionReplaying = false, actionRename = false;
    Id recordFilterLayer = 0;
    std::unordered_map<const ActionStep*, std::string> stepJsonEdit;
    struct ActionRun {
        bool active = false;
        DocView* view = nullptr;
        std::string name, error, exportFolder, exportStem, lastExport, key;
        std::vector<ActionStep> steps;
        std::vector<int> srcIndex;  // index of each step in its action (editor highlight)
        size_t next = 0;
        int retries = 0;
        bool exporting = false;
        gpu::ReadbackPtr wait;
        std::function<void(bool)> done;
        std::shared_ptr<AiResult> pendingOp;  // an "op" step still working (render...)
    } actionRun;
    std::string actionLastExport;  // last file written by an Exporter step
    std::string imageWriteError;   // WriteImageAs: what failed, known once nothing is left to write
    int exportQuality = 92;        // JPG quality of ExportImage
    // File > Export As (ExportAs.cpp).
    struct {
        bool open = false;
        int format = 0, quality = 90, area = 0;  // area: 0 image, 1 selection, 2 every layer
        bool transparent = true, trim = false;
        float4 matte = {1, 1, 1, 1};
        std::vector<std::pair<float, std::string>> scales = {{1.0f, ""}};
        gpu::ReadbackPtr selRb;
        Rect selRect;
        DocView* selFor = nullptr;  // the document / selection selRect was read for
        Id selId = 0;
    } exportAs;
    struct ExportAsJob;
    std::shared_ptr<ExportAsJob> exportAsJob;
    void DrawExportAsWindow();
    void ExportAsRun(DocView& v, const std::string& basePath);
    void ExportAsTick();
    // Action editor (ActionsEditor.cpp).
    int actionStepSel = -1, builtinSel = -1;  // builtinSel >= 0: a built-in action is shown
    std::string actionFxFilter;
    bool actionEditorFocus = false;
    struct BatchLog {
        std::string file, out, msg;
        int state = 0;  // 0 done, 1 skipped, 2 error
    };
    struct {
        bool open = false, running = false, cancel = false, subfolders = false, keepTree = true, opened = false;
        int sourceKind = 0;  // 0 folder, 1 open documents
        int format = 1;      // 0 none (Exporter steps only), 1 PNG, 2 JPG, 3 TGA, 4 BMP, 5 PSD, 6 SXL, 7 same as the source
        int quality = 92, conflict = 2, stage = 0;  // conflict: 0 replace, 1 skip, 2 numbered copy
        std::string source, dest, pattern = "{nom}", extFilter;
        std::vector<std::string> chain;  // "u:<name>" my actions, "b:<name>" built-in
        std::vector<std::string> files, errors;
        std::vector<DocView*> views;     // source = open documents
        std::vector<BatchLog> log;
        size_t index = 0, done = 0, skipped = 0;
        DocView* view = nullptr;
    } batch;
    const Action* FindActionKey(const std::string& key) const;
    bool StartActionSteps(DocView& v, const std::string& name, const std::vector<ActionStep>& steps, int first, int last, const std::string& key,
                          std::function<void(bool)> done = {});
    void WriteImageAs(DocView& v, const std::string& path, const std::string& format, int quality);
    std::vector<std::string> BatchScan() const;
    std::string BatchName(size_t i, const Document* d) const;    // d null: preview, sizes unknown
    std::string BatchFolder(size_t i, const Document* d) const;
    void ImportActions();
    void ExportActions(int index);  // -1: all
    void DrawActionEditor();
    void DrawActionInspector(ActionStep& s, bool readOnly);
    std::string ActionsPath() const;
    void LoadActions();
    void SaveActions();
    void RecordAction(const std::string& cmd, Json params = Json::Object());
    void RecordSelect(const char* what) {
        Json p = Json::Object();
        p["what"] = what;
        RecordAction("select", p);
    }
    void FinalizeRecordedFilter();
    void StopRecording();
    bool StartAction(DocView& v, int index, std::function<void(bool)> done = {});
    int ExecActionStep(DocView& v, const ActionStep& s);  // 0 done, 1 wait, 2 failed
    void UpdateActionRun();
    void StartBatch();
    void UpdateBatch();
    void DrawActionsPanel();
    // Layer comps and artboards (LayerComps.cpp).
    Id compRename = 0;
    void CaptureComp(Document& d, LayerComp& c);
    void ApplyComp(DocView& v, Id compId, bool undoable);
    void DrawLayerCompsPanel();
    void ExportComps(DocView& v, const std::string& basePath);
    void WriteRectMask(Document& d, Id surface, const Rect& r);
    void NewArtboard(DocView& v);
    void Prepare(DocView& v);
    void DrawArtboards(DocView& v, ImVec2 canvasMin, ImDrawList* dl);
    void ExportArtboards(DocView& v, const std::string& basePath);
    void ArtboardPropertiesUI(DocView& v, Layer& l);
    // Color management (ColorManage.cpp, io/ColorMgmt).
    struct {
        bool on = false, gamutWarning = false, useMonitor = true;
        std::string profile;  // "" = the document's CMYK profile
        int intent = 1;
    } proof;
    std::string monitorProfile;
    int colorDialog = 0;  // 1 assign, 2 convert
    std::string colorDialogProfile;
    bool spotDialog = false;
    std::string spotName = "Encre 1";
    float4 spotColor = {0.9f, 0.1f, 0.4f, 1};
    float spotSolidity = 1;
    struct CmykExport { std::string path; gpu::ReadbackPtr rb; std::string rgbProfile, cmykProfile; int intent = 1; };
    std::vector<CmykExport> cmykExports;
    std::string DocProfile(DocView* v) const;
    std::string CmykProfileFor(DocView* v) const;
    void DisplayColorLut(DocView& v, ViewParams& vp);
    bool ApplyColorLutToDocument(DocView& v, const std::vector<std::string>& chain, int intent, const std::string& label);
    void SetColorMode(DocView& v, int mode);
    void OpenedImageProfile(DocView& v, const std::string& path);
    void ExportCmykTiff(DocView& v, const std::string& path);
    void UpdateColorJobs();
    void NewSpotColor(DocView& v, const std::string& name, float4 srgb, float solidity);
    void DrawProofMenu();
    void DrawColorEditMenu();
    void DrawColorModeMenu();
    void DrawColorDialogs();
    // Photo tools (PhotoMerge.cpp): panorama, auto-align / auto-blend, HDR merge, RAW through WIC.
    std::shared_ptr<PhotoJob> photoJob;
    struct {
        bool open = false, blend = true;
        int kind = 1, layout = 0, blendMode = 0;
        std::vector<std::string> files;
    } photoDlg;
    void StartPhotoJob(int kind, DocView* v);
    void UpdatePhotoJob();
    void ApplyPhotoJob(PhotoJob& J);
    void WriteMaskData(Document& d, Id surface, const std::vector<float>& m, int mw, int mh);
    bool OpenWithWic(const std::string& path, bool asLayer);
    // Camera Raw workspace (CameraRawUi.cpp): development of the active layer with the "camera_raw" and
    // "lens_profile" filters (lensfun profiles), big preview, before / after, OK / Annuler.
    struct {
        bool open = false;
        DocView* view = nullptr;
        Id layer = 0;
        std::optional<DocState> before;
        bool compare = false;      // show the image before the development
        int zoom = 0;              // 0 fit, 1 100 %
        float2 pan = {0.5f, 0.5f}; // 100 %: view center (fraction of the image)
        u64 changeFrame = 0;
        u64 lastHash = 0;
        bool firstFrame = false;
        size_t histStart = 0;      // history entries of the session, merged into one on OK
        std::vector<char> savedEnabled;  // states of the Photo RAW filters while comparing
        gpu::TexturePtr tex;       // preview
        bool pickWB = false;       // white balance eyedropper active
        gpu::ReadbackPtr wbRb;     // picked pixels (layer source)
        gpu::ReadbackPtr statsRb;  // downsampled source for the automatic settings
        gpu::TexturePtr statsTex;
        int statsWant = 0;         // 1 white balance, 2 tones
        int preset = -1;
        char presetName[64] = "";
        bool presetWB = false;
        int localSel = -1;         // selected local adjustment (index among the layer's photo_raw_local filters)
        int dragHandle = -1;       // 0 A / center, 1 B, 2 both (linear), 3 radius x, 4 radius y
        float2 viewOrigin = {0, 0};
        float viewInv = 1;
        ImVec2 viewPos = {0, 0};
    } camRaw;
    // Local adjustments overlay (handles on the Photo RAW preview); true while a handle is dragged.
    bool PhotoRawLocalHandles(Layer& l, ImVec2 p0, ImVec2 size, bool activated, bool active);
    void PhotoRawLocalsUI(DocView& v, Layer& l);
    void PhotoRawCompare(Layer* l, bool on);
    std::optional<EffectInstance> rawClipboard;  // Photo RAW settings copied (Copier / Coller)
    void PhotoRawPresetsUI(EffectInstance& fx, DocView& v);
    void PhotoRawAuto(DocView& v, Layer& l, int want);
    void PhotoRawPoll(DocView& v, Layer& l);
    // Action step "photo_raw" (batch development): 0 done, 1 wait, 2 error.
    int PhotoRawStep(DocView& v, const Json& p, std::string& error, int& retries);
    bool LensPickFromShot(const Document& d);  // lensPick <- the lens of the photo's metadata
    Json PhotoRawSettings(const EffectInstance& fx);  // {id: value} differing from the defaults (+ "tone")
    void PhotoRawToAction(DocView& v, Layer& l, bool openBatch);
    // Lens picker (lensfun) state shared by Camera Raw and the effect's properties.
    struct {
        char filter[128] = "";
        int lens = -1;          // index in Lensfun().lenses
        float focal = 0, aperture = 0, distance = 1000, crop = 0;
        std::string status;
        const void* autoFor = nullptr;  // document whose shot preselected the lens
        bool applyDist = true, applyTca = true, applyVig = true;
    } lensPick;
    std::string lensfunDir;  // setting ("": automatic)
    std::string uiTheme = "violet";
    bool uiComfortable = true;
    std::string uiLanguage = "en";  // interface language (ui/Lang.h), English by default
    void OpenCameraRaw(DocView& v);
    void DrawCameraRaw();
    void EnsureLensfun(bool reload = false);
    // Lens database status + lens / focal / aperture picker; writes the profile into fx (a lens_profile
    // effect). doc: its shot metadata preselects the lens. True when fx changed.
    bool LensfunPickerUI(EffectInstance& fx, const Document* doc);
    void ApplyLensPick(EffectInstance& fx);  // the lensPick choice -> lens_profile parameters
    void DrawPhotoDialog();
    // Paint 3D projects (Paint3D.cpp).
    struct {
        bool open = false;
        int mesh = 0, resolution = 1, exportTemplate = 1, basePreset = 1;  // resolution: 1024 << value, longest side
        int aspect = 0;  // width to height: 0 square, 1 is 2:1, 2 is 1:2, 3 is 4:1, 4 is 1:4
        std::string meshPath;
        bool channels[(int)PbrChannel::Count] = {true, true, true, true, false, true, true};
        bool autoUv = false;  // xatlas UVs at creation (meshes without usable UVs)
        bool resolutionPerTile = false;
        std::string tileResolutions; // optional "UDIM or material name = pixel size", one per line
        int tileMode = 0;     // 0 split overlaps, 1 split all, 2 keep material UVs, 3 skip packing, 4 canonical character
        int uvSet = 0;        // texture coordinate set of the file
        bool skipPaintLayer = false;  // no "Peinture 1" (the caller adds its layers first)
    } p3dNew;
    struct {
        float opacity = 1.0f, occlusion = 1.0f, user[4] = {};
        float3 normal{0.5f, 0.5f, 1.0f};
        bool use[(int)PbrChannel::Count] = {true, true, false, false, false, false, false};
        float rough = 0.45f, metal = 0.0f, height = 0.6f;
        float4 emissive = {1, 0.6f, 0.2f, 1};
        // 3D brush dynamics (View3D.cpp).
        bool tip = true;     // the programmable tip of the brush (Pinceaux panel)
        float jitterSize = 0, jitterAngle = 0, scatter = 0, jitterFlow = 0, angle = 0;
        bool follow = false;  // dab angle follows the stroke
        bool followTilt = false, followTwist = false;
        float lazy = 0;       // lazy mouse distance (screen px)
        int polyMode = 1;     // polygon fill: 0 triangle, 1 flat face, 2 UV island, 3 mesh part, 4 whole model
        bool limitMaterial = false;  // models with a tile per material: a stroke stays on the material it starts on
        bool normalProject = false;  // dabs laid on the plane of the average normal under the brush (not projected from the camera)
        bool modelSize = false;
        float modelDiameter = 0.08f; // model-space units after mesh normalization
        gpu::ReadbackPtr cursorFrame;  // that plane under the cursor (oriented outline)
        float cursorFrameData[16] = {};
        bool cursorFrameValid = false;
    } brush3D;
    struct ParticleBrush {
        std::string name;
        int behavior = 0, source = 0; // cursor, selection, selected surface path
        u32 seed = 777;
        float rate = 60, size = 0.015f, gravity = 1, adhesion = 0.5f, life = 2.5f, spread = 0.5f;
        float hardness = 0.35f, flow = 0.25f, opacity = 1;
        bool adjustable = false, wet = false, customMaterial = false;
        u32 channels = 0;
        std::array<float4, (int)PbrChannel::Count> colors{}, impactColors{};
        std::array<float2, (int)PbrChannel::Count> deposits{}; // trail, impact
        std::string script;
        int scriptVersion = 1;
        std::shared_ptr<const particles::Program> program;
        particles::ControlValues scriptValues{};
        std::array<std::optional<bool>,particles::MaxControls> scriptGroupOpen{};
        bool SetScript(std::string source, particles::Diagnostic& error);
        Json ToJson(bool includeGroupState = true) const;
        static ParticleBrush FromJson(const Json& j);
    };
    static ParticleBrush DefaultParticleBrush(int preset);
    ParticleBrush particleBrush = DefaultParticleBrush(0);
    std::vector<ParticleBrush> particlePresets;
    void DrawParticleOptions(DocView& v);
    void DrawParticleCodeEditor();
    struct {
        std::string text;
        particles::Diagnostic diagnostic;
    } particleCode;
    Json ParticleGestureJson(const MeshData& mesh) const;
    bool LoadParticleGesture(DocView& v, const Json& j);
    // Polygon fill (Paint3DTools.cpp): mesh adjacency, rebuilt when the mesh changes.
    struct MeshTopology {
        const void* scene = nullptr;
        u32 revision = ~0u;
        size_t tris = 0;
        std::vector<u32> face, island, part;  // group of each triangle
    } meshTopo;
    int polyHover = -1;
    struct SimParticle {
        float3 p, v, n;
        float life = 1, size = 0.01f, alpha = 1, trail = 0, age = 0;
        bool onSurface = false, alive = true, justPlaced = false;
    };
    struct ParticleOrigin {
        float3 point, normal, rayOrigin, rayDirection;
        float radius = 0;
        bool valid = false;
    };
    struct ParticleInput {
        u32 tick = 0;
        ParticleOrigin origin;
    };
    struct ParticleSimulation {
        DocView* view = nullptr;
        u32 rev = ~0u;
        std::vector<SimParticle> parts;
        std::vector<Id> targets;
        std::vector<ParticleInput> inputs;
        std::vector<ParticleOrigin> origins;
        std::vector<float4> wetDabs, wetExtra;
        gpu::ReadbackPtr sourceMask;
        std::vector<std::pair<Id,u64>> versions;
        std::map<Id,std::vector<Rect>> disabledRegions;
        std::vector<Renderer::ParticleDeposit> deposits;
        ParticleBrush settings;
        ParticleOrigin previous;
        double elapsed = 0, emitAcc = 0;
        size_t replayIndex = 0;
        u32 tick = 0, rng = 777, scriptRng = 0;
        bool stroking = false, held = false, playing = false, replay = false, burst = false, queued = false;
        bool wasDirty = false;
        u64 lastRevision = 0;
        Id activeLayer = 0;
        Id selection = 0;
    } sim;
    particles::State ParticleScriptState(const SimParticle& particle) const;
    u32 fluidRng = 777;
    // Liquid paint tool (FluidPaintUi.cpp): a film of paint (the brush material: color, roughness, metal,
    // relief, emissive) simulated on the GPU that runs with gravity, on the model or on a tilted image.
    struct FluidSettings {
        int preset = 0;
        float flow = 2.0f;          // extra paint per second (pools when the brush stays)
        float viscosity = 1.0f;     // slower runs
        float gravity = 1.0f;
        float retention = 0.3f;     // film that stays: longer runs when low
        float spread = 0.25f;       // the paint levels itself sideways
        float cohesion = 0.15f;     // runs gather into rivulets
        float pickup = 0.15f;       // the liquid takes the color of the paint already there
        float bristle = 0, bristleCount = 7;  // bristle marks (grooves along the stroke)
        float coat = 1.3f;          // coat laid by the brush, relative to the retained film (above 1: runs everywhere)
        float setTime = 8;          // s: the paint stops running
        float noise = 0.5f, noiseScale = 6;
        float absorb = 0.03f;       // stain left in the support
        float density = 3.0f, relief = 1.0f, wetGloss = 0.8f, bed = 0.5f, dripOff = 0.5f;
        float hardness = 0.5f;
        float timeScale = 1;
        int gravMode = 0;           // 0 world (down), 1 bottom of the view, 2 custom
        float azimuth = 0, tilt = 0;    // custom (degrees): around the vertical, away from straight down
        float dir2D = 0, tilt2D = 90;   // image: direction of the slope (0: toward the bottom), tilt of the support (0 flat, 90 wall, 180 ceiling)
        int simRes = 0;             // 0 auto (2048 at most), 1 document, 2 half, 3 quarter
        bool offEdges = true;
        bool paused = false;
    } fluidSet;
    struct {
        DocView* view = nullptr;
        bool active = false, painting = false, erase = false;
        float idle = 0;             // s of simulation since the last paint
        float2 lastDoc;
        bool haveDoc = false;
        float3 lastHit;
        bool haveHit = false;
        std::vector<float4> dabs, ex;
        float bristleAngle = 0;  // direction of the image stroke so far (a batch of one dab has none of its own)
        bool world = false;
        u64 gravKey = 0;
        int substeps = 0;
        float seed = 1;
        float4 overrideColor;
        bool useOverride = false;
        bool mesh = false;
        std::optional<ParticleBrush> particleMaterial;
        u32 simW = 0, simH = 0;
        std::vector<u64> versions;  // painted layers as the last composite left them
        // Drops fallen from overhangs, landing lower on the model (times in simulation seconds).
        struct Drop { float3 from, to, n; float t0, t1, volume; float3 color; };
        std::vector<Drop> drops;
        int collectFrame = 0;
        int landed = 0;
    } fluidRun;
    Renderer::FluidParams FluidParamsNow(DocView& v);
    bool FluidStart(DocView& v, const ParticleBrush* particleMaterial = nullptr);
    void FluidFinish(bool keep);
    void FluidInput2D(DocView& v, float2 dp, float2 canvasMin, bool hovered);
    void FluidInput3D(DocView& v, float2 local, u32 w, u32 h, bool hovered, bool orbit, ImVec2 origin);
    void FluidTick();
    bool FluidRunLayer(DocView& v);  // the paint of the active layer becomes liquid and runs
    void DrawFluidOptions(bool in3D);
    void ApplyFluidPreset(int i);
    bool CameraRay(MeshScene& s, float2 local, u32 w, u32 h, float3& o, float3& d);
    float Rand01();
    ParticleOrigin ParticleOriginAt(MeshScene& s, float2 local, u32 w, u32 h);
    void SimEmit(MeshScene& s, const ParticleOrigin& origin, int count);
    void SimStep(MeshScene& s, std::vector<float4>& dabs, std::vector<float4>& ex);
    bool BeginParticleStroke(DocView& v, bool replay = false);
    void AdvanceParticles(double dt, ParticleOrigin origin, bool held);
    void FinishParticles(bool keep);
    void UpdateSimulation(DocView& v, bool clicked, bool held, float2 local, u32 w, u32 h);
    bool ParticlePathOrigins(DocView& v, std::vector<ParticleOrigin>& origins);
    void ParticleSelectionOrigins(DocView& v);
    void CheckParticleSession();
    void SetParticleBrush(int preset);
    bool PickMeshHit(MeshScene& s, float2 screen, u32 w, u32 h, u32& triangle, float3& weights);
    int PickMeshTriangle(MeshScene& s, float2 screen, u32 w, u32 h);
    void BuildMeshTopology(MeshScene& s);
    std::vector<u32> PolyFillTriangles(MeshScene& s, int tri, int mode);
    void PolygonFill(DocView& v, int tri, bool erase);
    void DrawPolyHighlight(MeshScene& s, int tri, ImVec2 origin, u32 w, u32 h);
    struct {
        gpu::TexturePtr tex;
        int w = 0, h = 0;
        std::string path;
        float size = 0.4f, rotation = 0, opacity = 1;
        bool imageColor = true;
        // Stencil (Substance-like): the image stays on screen, the brush paints through it.
        bool stencil = false, stencilInvert = false, stencilLuminance = true, stencilPlaced = false;
        float stencilThreshold = 0.5f, stencilContrast = 2.0f;  // luminance mode: mid-tone images made black and white
        float2 stencilPos;  // view-local pixels
    } decal;
    struct PackJob {
        std::string path;
        bool unity = false;
        gpu::ReadbackPtr ao, rough, metal;
        Rect crop;  // one material's tile (empty: the whole texture)
        std::function<void(std::string)> completed;
    };
    // Parts of a texture export: the whole texture, or one per material tile (file suffix, pixel rect).
    std::vector<std::pair<std::string, Rect>> ExportParts(DocView& v, bool actualSets = false);
    bool exportWholeTexture = false;  // ExportParts: the whole texture only (the Unreal export: one set, packed UVs)
    // An existing project: each material gets its own UV tile, the paint follows (one undo step for the pixels).
    void RetileMaterials(DocView& v);
    std::vector<PackJob> packJobs;
    std::future<std::string> packedMapWrite;
    std::string layoutSlot[2];        // saved workspace of each kind
    void NewPaint3DProject();
    Id AddPaintLayer3D(DocView& v, const std::string& name);
    bool IsPaintLayer3D(Document& d, Id material);
    std::vector<Id> Paint3DTargets(DocView& v, std::vector<float4>& colors);
    void DrawLayers3DPanel();
    void DrawBrushMaterialPanel();
    bool LoadDecal(const std::string& path);
    void ExportProjectTextures(DocView& v, const std::string& basePath);
    void UpdatePaint3D();
    void DrawPaint3DNewDialog();
    void SwitchWorkspaceKind();
    // Automatic UVs (UvTool.cpp, xatlas).
    struct {
        bool open = false, hasResult = false, preview = false, transfer = true;
        int preset = 0;
        UnwrapOptions options{.resolution = 0};
        std::string message;
        std::shared_ptr<MeshData> previousMesh;
        std::unique_ptr<MeshScene> scene;
        const void* sceneFor = nullptr;
        gpu::TexturePtr checker;
    } uvTool;
    std::shared_ptr<UvJob> uvJob;
    void StartUvUnwrap(DocView& v);
    void ApplyUvUnwrap(DocView& v);
    void DrawUvToolWindow();
    gpu::Texture* UvPreviewRender(DocView& v, u32 w, u32 h);
    // Render mode (RenderMode.cpp): path traced scene of a 3D project.
    PtRenderState& RenderStateFor(DocView& v);
    std::shared_ptr<MeshData> RenderObjectMesh(DocView& v, PtObject& o);
    DocView* RenderHiddenProject(PtRenderState& r, const std::string& path);  // imported .sx3d (not a tab)
    bool ImportIntoRender(DocView& v, const std::string& path);              // model / .sx3d into the render scene
    Json RenderToJson(const PtRenderState& r, const std::string& baseDir = "");
    void RenderFromJson(DocView& v, const Json& j, const std::string& baseDir = "");
    // Scenes (RenderScenes.cpp): scene files, presets, gathering the files a scene uses.
    struct ScenePreset { std::string name, desc, path; bool user = false; };
    std::vector<ScenePreset> scenePresets;
    struct {
        int preset = 0, mode = 0;  // mode: 0 everything, 1 lighting + environment, 2 add the objects
        std::string saveName, saveDesc;
    } sceneUi;
    bool SaveScene(DocView& v, const std::string& path, const std::string& name, const std::string& desc);
    bool LoadScene(DocView& v, const std::string& path, int mode);
    void ScanScenePresets();
    void GatherSceneFiles(DocView& v);
    void DrawScenesUI(DocView& v);
    struct BuiltinScene { std::string name, desc; PtRenderState* state; };
    void SaveBuiltinScenes(DocView& v, const std::string& dir);
    gpu::Texture* UpdateRender(DocView& v, u32 w, u32 h);
    int RenderSamples(PtRenderState& r);
    void ExportRender(DocView& v, const std::string& path);
    void ExportRenderPasses(DocView& v, const std::string& path);  // image + albedo, normal, depth, mask
    void DrawRenderView();
    void DrawRenderScenePanel();
    void DemoExample3D();  // example projects for the package (DemoExamples.cpp)
    // Unreal live link (UnrealLink.cpp).
    void InitLink();
    void ShutdownLink();
    bool OpenLinkSession(const std::string& sessionFile);
    void SendToUnreal(DocView& v, bool save = true);
    bool LinkLive(DocView& v) const;
    bool LinkBusy() const;
    bool LinkSending(const DocView& v) const;  // files of a revision still being written
    void SetLinkLive(DocView& v, bool live);
    void UpdateLink();
    bool linkInstanceFile = false;
    std::string pendingLinkOpen;  // --link <session.json>, opened once the app runs
    // Resources (Resources.cpp): patterns, swatches, .abr / .pat import.
    struct PatternEntry {
        std::string name, path;
        int w = 0, h = 0;
        std::vector<u8> rgba;
        gpu::TexturePtr thumb;
    };
    std::vector<PatternEntry> patterns;
    bool patternsScanned = false;
    int patternSel = 0;
    float patternScale = 1;
    gpu::TexturePtr patternTiled;
    u64 patternTiledKey = 0;
    struct {
        bool active = false;
        DocView* view = nullptr;
        gpu::ReadbackPtr image, bounds;
        bool brush = false;  // Define Brush Preset (the same readbacks)
    } patternDefine;
    void DefineBrush(DocView& v);
    struct SwatchEntry {
        std::string name;
        float4 srgb;
    };
    std::vector<SwatchEntry> swatches;
    std::string swatchPath;
    bool swatchesLoaded = false;
    std::string PatternDir() const;
    void EnsureDefaultPatterns();
    void ScanPatterns();
    bool LoadPattern(PatternEntry& p);
    gpu::Texture* PatternTiled(DocView& v, int index, float scale);
    void FillWithPattern(DocView& v, int index, float scale);
    void DefinePattern(DocView& v);
    void UpdateResources();
    void ImportPatFile(const std::string& path);
    void DrawPatternsPanel();
    std::string SwatchDir() const;
    void LoadSwatchLibrary(const std::string& path);
    void SaveSwatches();
    void EnsureSwatches();
    void DrawSwatchesPanel();
    void ImportAbrFile(const std::string& path);
    void DrawBatchWindow();
    Id smartEditRequest = 0;
    void ColorPickerBody();  // Couleur panel / toolbar popup
    bool colorPopupRequest = false;
    // Closable panels (tab cross), reopened from Affichage > Panneaux; saved with the layout.
    bool* PanelFlag(const char* name) { return &panelOpen[name].open; }
    bool PanelIsOpen(const char* name) const { auto it = panelOpen.find(name); return it == panelOpen.end() || it->second.open; }
    // Material layers (Substance-like): one fill per PBR channel group sharing a mask.
    Id materialSel = 0;
    std::optional<DocState> materialEditBefore;
    const Document* materialEditDoc = nullptr;
    void FinishMaterialEdit();
    // Undo groups opened by an assistant are closed after a silence (lost connection, forgotten end).
    double lastAiCall = 0;
    bool inBridge = false;
    // An operation aimed at another tab: that document is active while the operation runs.
    std::string SelectAiDocument(u32 uid);
    DocView* aiShownView = nullptr;
    int aiTargetIndex = -1;
    static u64 UndoGesture();
    static bool UserActing();
    bool paint3DLayoutRequest = false;
    std::vector<Id> MaterialIds(Document& d);
    Layer* MaterialChannelLayer(Document& d, Id material, PbrChannel c);
    Layer* AnyMaterialLayer(Document& d, Id material);
    Layer* AddMaterialChannel(Document& d, Id material, PbrChannel c, const std::string& name, Id mask, float4 value, float opacity);
    void AddMaterialLayer(DocView& v, int preset);
    // Fill material with explicit values (sRGB color; channels without a value are left out). Returns its id.
    Id AddMaterialLayerValues(DocView& v, const std::string& name, const float3* color, const float* rough, const float* metal, const float* height,
                              bool fullMask);
    // Smart masks and smart materials (SmartMaterials.cpp).
    struct {
        DocView* view = nullptr;
        std::shared_ptr<std::atomic<float>> progress;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::future<MeshMaps> job;
        u32 revision = 0;
        bool running = false;
    } mapsBake;
    std::map<Id, std::string> smartMaskDone;  // mask surface -> settings it was generated with
    int mapsResolution = 1024;
    void StartMeshMapsBake(DocView& v);
    // Baker (Baker.cpp): maps from the project's model or a high poly model.
    struct {
        bool open = false, running = false, useHigh = false, toChannels = true, heightToChannel = false, exportPng = false;
        std::string highPath, cagePath, exportDir;
        BakeOptions opt;
        int sizeIndex = 2, idMode = 0;
        DocView* view = nullptr;
        std::shared_ptr<std::atomic<float>> progress;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::future<BakeResult> job;
        u32 revision = 0;
        double startTime = 0;
    } baker;
    void StartBake(DocView& v);
    void PollBake();
    void DrawBakerWindow();
    void DrawView3DRenderSettings(MeshScene& s);
    gpu::Texture* UpdateViewRayTrace(DocView& v, u32 w, u32 h);
    gpu::Texture* UpdateRenderState(DocView& v, PtRenderState& r, u32 w, u32 h);
    bool DrawPostSettings(PostSettings& p, bool withExposure);  // shared by the 3D view and the render mode
    void WriteLayerPixels(Document& d, Id surface, const std::vector<float>& src, int channels, int w, int h, bool dataChannel);
    Id AddBakedLayer(DocView& v, PbrChannel c, const std::string& name, const std::vector<float>& src, int channels, int size);
    void PollMeshMapsBake();
    // wait: the masks computed on the CPU are finished on return (exports, assistants), else by a worker.
    void UpdateSmartMasks(DocView& v, bool wait = false);
    // Projected materials and smart masks follow the document. False while the mesh maps they need are baking.
    bool RefreshMaterials(DocView& v, bool wait);
    bool MeshMapsPending(DocView& v);
    // Runs an export once the materials are current: at once, or when the bake is done.
    AiResult WhenMaterialsReady(DocView& v, std::function<AiResult(DocView&)> run);
    void WhenMaterialsReady(DocView& v, const std::string& tag, std::function<void(DocView&)> run);
    struct WaitingExport { u32 uid; std::string tag; std::function<void(DocView&)> run; };
    std::vector<WaitingExport> waitingExports;
    // Mesh operators (Calques 3D > + Maillage): a paint layer holding a map computed from the model (world normal,
    // position, occlusion, curvature, edges, cavities, thickness, gradient, noise), or a material masked by it.
    // Generated once the mesh maps are baked (pending jobs, UpdateSmartMasks).
    struct MeshMapJob { const DocView* view; Id surface; int type; bool invert; int dir; };
    std::vector<MeshMapJob> meshMapJobs;
    void AddMeshMapLayer(DocView& v, int type, bool asMask);
    bool DrawMeshOperatorMenu(DocView& v);
    void DrawSmartMaskEditor(DocView& v, Id material);
    // Projected materials (Projection.cpp).
    struct ProjectedImage {
        gpu::TexturePtr texture;
        std::filesystem::file_time_type time{};
        u64 size = 0;
        double checked = -1e9;
    };
    std::map<std::string, ProjectedImage> projImages;  // source -> image, read again when the file changes
    static Id ProjectionKey(const Document& d, Id surface);
    std::map<Id, std::string> projectionDone;          // layer surface -> settings it was generated with
    // Procedural materials (ProceduralMaterials.cpp). Large recipes are computed over several frames.
    std::map<std::pair<u32, Id>, std::shared_ptr<procedural::Evaluation>> proceduralJobs;  // document uid, material
    std::map<Id, u64> proceduralVersions;              // layer surface -> version of the pixels computed (not painted since)
    std::string proceduralError;                       // of the last recipe that could not be computed
    bool GenerateProcedural(DocView& v, const Json& graph, Id material, const std::string& signature);  // false: not finished
    bool ProceduralPending(const DocView& v) const;
    void RefreshProcedural(DocView& v);                // once per frame, for the operations waiting for the pixels
    u64 proceduralFrame = 0;
    u32 proceduralFrameUid = 0;
    void FitRelief(Document& d);                       // depth of the Height channel: the deepest material
    void SetReliefSize(DocView& v, float widthCm, float heightCm, std::optional<float> depthMm);
    void DrawProceduralEditor(DocView& v, Id material, Json& settings);
    void RegisterProcedural();
    void RegisterSurfaceOps();                         // surface.* (SurfaceGenerate.cpp)
    void RegisterVertexColors();        // masks carried by the vertices (VertexColors.cpp)
    gpu::Texture* ProjectionImage(const std::string& source, bool fresh = false);  // fresh: checks the file now
    Id AddProjectedMaterial(DocView& v, const std::string& source, const std::string& name);
    void UpdateProjections(DocView& v);
    void DrawProjectionEditor(DocView& v, Id material);
    void ApplyProjection(DocView& v, Id material, const Json& settings, const std::vector<PbrChannel>& addedChannels);
    void DrawMaterialFilters(DocView& v, Id material);
    void SoloMaterial(DocView& v, Id material);  // Alt + click on a 3D layer's visibility
    // 3D folders: a group per channel group (same material id, shared mask).
    bool IsFolder3D(Document& d, Id material);
    Id Folder3DOf(Document& d, Id material);
    int Folder3DDepth(Document& d, Id material);
    Id CreateFolder3D(DocView& v, Id wrap, const std::string& name = {}, const std::vector<Rect>& regions = {}, bool fromSelection = false, const std::string& textureSet = {});
    void SetTextureSetChannels(DocView& v, const std::string& set, u32 channels, bool inherit = false);
    Id NewLayerParent3D(Document& d, PbrChannel c, Id material = 0);
    void MoveIntoFolder3D(DocView& v, Id material, Id folder);
    void MoveOutOfFolder3D(DocView& v, Id material);
    void UngroupFolder3D(DocView& v, Id folder);
    // 3D eyedropper: the material under a point of the 3D view goes to the brush material.
    bool PickMeshUv(MeshScene& s, float2 sp, u32 w, u32 h, float2& uv);
    void StartMaterialPick(DocView& v, float2 sp, u32 w, u32 h);
    void PollMaterialPick();
    bool cloneVisible3D = false;
    void SurfaceToolInput(DocView& v, float2 pos, u32 w, u32 h, bool hovered);
    void EndSurfaceTool(DocView& v);
    void SurfacePathInput(DocView& v, float2 pos, u32 w, u32 h, bool hovered, ImVec2 origin);
    void SurfacePathOptions(DocView& v);
    float4 BrushChannelValue(PbrChannel c);
    bool WriteSurfacePath(DocView& v, Id material, const Json& definition, const char* label);
    struct {
        std::array<gpu::ReadbackPtr, (int)PbrChannel::Count> rb;
        bool active = false;
    } matPick;
    // Graph: a relay node inserted on the link src -> dst (input, channel), at graph position pos.
    void InsertRelay(DocView& v, Id src, Id dst, int input, u8 channel, float2 pos);  // Alt + click on a 3D layer's visibility
    // Texture export presets (TextureExport.cpp).
    struct TexExportOptions {
        bool open = false;
        bool atlas = false;
        int preset = 0, depth = 0, size = 0, normal = -1, padding = 8;
        std::string folder, name, pattern = "{nom}_{carte}";
        // Assistants: names of the maps wanted (empty: all of the preset), data maps of a single value written with one
        // channel, Height always in 16 bits, extremes and mean of the channels.
        std::vector<std::string> maps;
        bool gray = false, deepHeight = false, stats = false;
    } texExport;
    std::vector<texexport::Preset> customExportPresets;
    texexport::Preset exportPresetDraft;
    int exportPresetEditing = -2; // -2 closed, -1 new, otherwise custom preset index
    void LoadTextureExportPresets(const Json& settings);
    Json TextureExportPresetsJson() const;
    struct TexExportResult {
        std::string message, errorCode;
        std::vector<std::string> files;
        Json stats;
    };
    struct TexExportJob {
        TexExportOptions opt;
        std::array<gpu::ReadbackPtr, (int)PbrChannel::Count> ch{};
        std::array<gpu::ReadbackPtr,4> normals{};
        std::vector<gpu::TexturePtr> bakedNormals;
        gpu::ReadbackPtr pos;
        u32 width = 0, height = 0;
        texexport::Preset preset;
        std::vector<std::pair<std::string, Rect>> parts;
        std::vector<u32> partChannels;
        std::vector<std::pair<Rect,u32>> atlasChannels;
        std::vector<texexport::Output> outputs;
        std::future<TexExportResult> result;
        std::function<void(TexExportResult)> completed;
        bool overwrite = true;
    };
    std::vector<TexExportJob> texExportJobs;
    void StartTextureExport(DocView& v, std::function<void(TexExportResult)> completed = {}, bool overwrite = true);
    void PollTextureExports();
    // Preset by name (unreal, unity, unity-urp, gltf, godot, separate, or one of the user's), -1 = unknown.
    int TextureExportPresetIndex(const std::string& name) const;
    texexport::Preset TextureExportPreset(int index) const;
    static std::optional<PbrChannel> TextureExportChannel(const std::string& source);  // read by "R", "N.g"..., none for a constant
    // Maps of an export: those asked for, taken in the preset, then among the separate textures. Returns the reason of a refusal.
    std::string PickExportMaps(texexport::Preset& preset, const std::vector<std::string>& maps) const;
    // Recipe of the library (SurfaceGenerate.cpp): {id, name, family, description, graph, size, ...}, Null when unknown.
    std::vector<Json> SurfaceRecipes();
    Json SurfaceRecipe(const std::string& id);
    void DrawTextureExportDialog();
    // Presentation (Marmoset-like): lighting presets, camera bookmarks, focus picking, turntable export.
    struct TurntableState {
        bool open = false, running = false;
        int frames = 120, fps = 30, width = 1920, height = 1080, samples = 96;
        bool viewSize = false, png = false, mp4 = true, gif = false, fixedLighting = true;
        std::string path;  // .mp4 (images: <name>_0001.png beside it)
        DocView* view = nullptr;
        int frame = 0, settle = 0, written = 0;
        float yaw0 = 0, env0 = 0, lightYaw0 = 0;
        int samples0 = 0;
        std::vector<float> xYaw0;
        std::vector<gpu::ReadbackPtr> pending;  // in frame order
        std::unique_ptr<VideoWriter> video;
        std::unique_ptr<GifWriter> gifw;
        std::string error;
    } turntable;
    struct {
        bool on = false;
        float t = 0;
        CameraBookmark from, to;
    } camAnim;
    bool focusPick = false;  // next click on the 3D view sets the depth of field's focus
    void DrawLightingSettings(MeshScene& s);  // + ApplyLightingPreset (below App)
    void DrawCameraBookmarks(MeshScene& s);
    void UpdateCameraAnimation(MeshScene& s);
    bool PickFocus(MeshScene& s, float2 local, u32 w, u32 h);
    void DrawTurntableDialog();
    void StartTurntable(DocView& v);
    void TurntableFrame(DocView& v, u32& w, u32& h);
    void TurntableCapture(DocView& v, gpu::Texture* img);
    void StopTurntable();
    void PollTurntable();
    void ApplySmartMaterial(DocView& v, const Json& def);
    std::vector<std::string> SmartMaterialDirs();
    std::string SmartMaterialUserDir();
    gpu::Texture* SmartMaterialThumb(DocView& v, const std::string& name);
    bool DrawSmartMaterialGrid(DocView& v);
    bool smartGridRequest = false;  // opens the smart material grid (demos)
    std::vector<Json> smartList;
    bool smartListLoaded = false;
    bool SaveSmartMaterial(DocView& v, const std::string& name, const std::string& desc);
    void SaveViewCrop(const gpu::Readback& rb, ImVec4 rect, const std::string& path);
    void PollSmartMaterialSave();
    std::string smartSaveName, smartSaveDesc;
    struct {
        gpu::ReadbackPtr rb;
        ImVec4 rect;
        std::string path, name;
    } smartSave;
    std::unordered_map<std::string, gpu::TexturePtr> smartThumbs;  // previews (thumbs/<name>.png)
    const std::vector<Json>& SmartMaterials();
    void SelectMaterial(Document& d, Id material);
    void ApplyPaint3DLayout();
    void DrawMaterialPanel();
    float4 PaintColor(Document& d);  // brush color: fg, gray on masks, white on material masks
    void OpenGraphEditor(int target);  // 0 effect, 1 blend of the layer, 2 brush
    // Library (Library.cpp): shipped items protected, user items (//@user) lockable (//@locked).
    enum class LibKind { Effect, Blend, Brush };
    std::string LibraryPath(LibKind k, const std::string& name);
    int LibraryState(const std::string& path);  // 0 free, 1 user item, 2 protected
    bool LibraryItemLocked(LibKind k, const std::string& id);
    bool IsUserLibraryItem(LibKind k, const std::string& id);
    void SetLibraryLock(LibKind k, const std::string& id, bool lock);
    bool SaveToLibrary(LibKind k, const std::string& name, const std::string& category, const std::string& text, bool lock, bool replace, std::string* err);
    bool LibrarySavePopup(const char* popupId, LibKind k, const std::string& defName, const std::string& defCategory, const std::string& text,
                          std::string* savedId = nullptr);
    // Effect editor: code and library views (graphs have their canvas).
    void DrawLibraryItemView(DocView& v, EffectInstance& fx, bool blend);
    void DrawEffectCodeEditor(DocView& v, EffectInstance& fx);
    // HLSL import (annotated HLSL or a function -> custom node with its pins).
    bool CreateEffectFromHlsl(DocView& v, const std::string& source, std::string* error);
    void DrawHlslImportPopup(EffectGraph* g, float2 pos, bool* changed);
    std::string hlslImportBuffer, hlslImportError;
    bool hlslImportRequest = false;
    void DrawBrushCodeEditor(DocView& v, BrushSettings& b);
    void DropEffectOnLayer(DocView& v, Id layer, const std::string& effectId);
    struct {
        std::string search, buffer, bufferKey, errors;
        std::string saveName, saveCategory = "Mes pinceaux";
        std::unordered_map<std::string, u64> thumbHash;  // the library's stroke thumbnails: source hash drawn
        std::unordered_map<std::string, int> thumbTries;  // times drawn for that source
    } brushEd;
    std::set<std::string> brushFavorites;  // brush ids (settings)
    void BrushTileMenu(BrushSettings& b, const std::string& id, const BrushDef* def, const std::string& name);
    bool haveStrokeEnd = false;
    bool gradientDrag = false;
    float2 gradientStart, gradientEnd;
    bool panning = false;
    bool spaceHeld = false;
    ImVec2 lastMouse;
    float2 cursorDoc;
    bool cursorInDoc = false;

    // async GPU readbacks
    gpu::ReadbackPtr pickReadback;
    // crop: part of the image written (empty = all); trim: transparent edges cut; matte.w >= 0: flattened on that
    // color (sRGB), else the alpha is kept.
    struct PendingExport {
        std::string path;
        gpu::ReadbackPtr rb;
        Rect crop;
        int quality = 92;
        bool trim = false;
        float4 matte = {0, 0, 0, -1};
        std::function<void(std::string)> completed;
        std::future<std::string> writing;  // cropped, encoded and written by a worker
        bool gray = false;                 // one channel of a project, linear 16-bit gray
        std::string icc;                   // color profile of the image, embedded in the file (empty: sRGB, nothing to say)
    };
    std::vector<PendingExport> exports;
    bool WritesPending() const;  // files still being written: the application stays open until they are done
    bool Working();              // background work that needs frames
    double lastInput = 0;        // last window message (idle: fewer frames)
    // Automatic saves and recovery after a crash (Autosave.cpp).
    struct Autosave { std::string file; u64 revision = 0; double since = 0; bool writing = false; };
    std::map<u32, Autosave> autosaves;  // by document uid
    struct RecoveredDocument { std::string file, path, name, time; };
    std::vector<RecoveredDocument> recovered;
    bool recoveryLater = false, quietSave = false;
    std::string recoverySession;
    int autosaveMinutes = 5;  // 0: off
    double AutosaveInterval() const;  // seconds, 0: off
    void RecoverDocuments();
    std::string RecoverySession();
    void FindRecovery();
    void UpdateAutosave();
    void DrawRecovery();
    void EndAutosave();
    int OnDeviceLost();
    struct PsdExportState {
        PsdExportJob job;
        std::function<void(std::string)> completed;
        bool writing = false;
        std::atomic<bool> done{false};
        bool ok = false;
        std::string error;
    };
    std::shared_ptr<PsdExportState> psdExport;
    struct PendingSave {
        bool quiet = false;  // automatic copy: no message
        std::string path;
        Json meta;
        std::vector<SurfaceBlob> blobs;
        SavedMesh mesh;
        std::vector<gpu::ReadbackPtr> readbacks;
        std::future<std::string> writing;  // error message ("" = ok)
        bool started = false;
        Document* doc = nullptr;  // null for copies and explicitly discarded documents
        u64 revision = 0;
        std::optional<u64> closeRevision;
        std::string nextPath;
        std::function<void(std::string)> completed;
    };
    std::vector<std::unique_ptr<PendingSave>> saves;
    int closePrompt = -1;        // document index awaiting save/discard, -2 = quitting
    bool quitAfterPrompt = false;
    bool quitting = false;
    std::string lastTitle;

    // dialogs / panels
    bool showNewDoc = false;
    bool showAbout = false, aboutAtStart = false;
    ui::DocumentationState documentation;
    void DrawDocumentation();
    std::string SelectedDocumentationTopic();
    std::string DocumentationTopic();
    updates::Client updateClient;
    bool updateCheckAtStartup = true, updateIncludePrereleases = true;
    bool showUpdates = false, updateNotified = false, updateCheckRequested = false;
    std::string updatedFrom;
    bool updateStartupConfirmed = false, updateRecoveryLaunched = false;
    void InitUpdates();
    void DrawUpdates();

    gpu::TexturePtr logoTex;  // embedded logo (resource 2), loaded on the first frame
    bool logoTried = false;
    void LoadLogo();
    void DrawAbout();
    void DrawWelcome();
    // Effects: one entry point for every way of applying a library effect.
    enum class FxApply { Filter, Adjustment, Destructive, Node };
    void ApplyLibraryEffect(DocView& v, const std::string& id, FxApply how);
    void DrawEffectBrowser();
    // Reference image for previews (effect thumbnails, function inputs with nothing linked).
    gpu::Texture* ReferenceTexture(DocView& v);
    // Reference images (N x N, RGBA8): 0 logo on a background, 1 color chart, 2 gradient, 3 checker, 4 white, 5 black.
    std::vector<u8> ReferencePixels(int kind, int N);
    // Image analysis panel (Analysis.cpp): scopes from a reduced sRGB copy of the image or of the active layer / node.
    // Before / after: a snapshot of the image compared on the canvas (split, alone, difference).
    struct {
        gpu::TexturePtr snap, reduced;
        u32 reducedFactor = 0;
        DocView* view = nullptr;
        int mode = 1;            // 1 split, 2 snapshot only, 3 difference (shown when a snapshot exists and `on`)
        bool on = false;
        float split = 0.5f;      // fraction of the view width
        bool dragging = false;
    } abCompare;
    void TakeSnapshot(DocView& v);
    // Undo history memory (MB, 0 = automatic), saved in the settings.
    int histGpuMB = 0, histGpuMaxMB = 0, histRamMB = 0;
    bool demoOpenHistMem = false;  // demos: opens the memory settings of the History panel
    void ApplyHistoryLimits();
    void DrawHistoryMemorySettings();
    void TakeDocSnapshot(DocView& v);
    // Image > Apply Image (ApplyImage.cpp).
    struct {
        bool open = false;
        DocView* source = nullptr;
        Id layer = 0;  // 0: the merged image
        int channel = 0, mode = 1;
        bool invert = false, preserve = false;
        float opacity = 1;
    } applyImage;
    void DrawApplyImageDialog();
    void ApplyImageRun(DocView& v);
    // Image > Calculations (Calculations.cpp): channel 0 gray, 1 red, 2 green, 3 blue, 4 transparency; result 0
    // selection, 1 new layer, 2 new document.
    struct {
        bool open = false;
        struct Source { DocView* view = nullptr; Id layer = 0; int channel = 0; bool invert = false; } src[2];
        int mode = 0, result = 0;
        float opacity = 1;
    } calculations;
    void DrawCalculationsDialog();
    void CalculationsRun(DocView& v);
    void RestoreDocSnapshot(DocView& v, size_t index);
    void DocSnapshotsUI(DocView& v);
    // Custom shapes (ShapeLibrary.cpp).
    std::vector<CustomShape> userShapes;
    bool userShapesLoaded = false;
    std::string shapeNewName;
    gpu::TexturePtr shapeAtlas;  // picker icons
    u64 shapeAtlasKey = 0;
    std::vector<CustomShape>& UserShapes();
    bool SaveUserShape(const std::string& name, std::vector<SubPath> path);
    bool ShapePicker(ShapeStyle& s, DocView* v);  // true: the shape changed
    bool CompareSplitInput(DocView& v, ImVec2 canvasMin, ImVec2 size, bool hovered);
    void DrawCompareMenu();
    struct AnalysisSampler {
        float2 pos;
        const void* doc = nullptr;  // document the point was pinned on
        gpu::ReadbackPtr rb;
        float4 value;
        bool valid = false;
        u64 frame = 0;
    };
    struct AnalysisStat {
        float min = 0, max = 0, mean = 0, median = 0, sd = 0, clipLow = 0, clipHigh = 0;
    };
    struct {
        int source = 0;          // 0 whole image, 1 active layer / node
        int waveMode = 0;        // 0 luma, 1 RGB overlay, 2 RGB parade
        int histoChannel = 0;
        bool logHisto = false, quad = false;
        float gain = 1.0f;       // scope brightness
        gpu::ReadbackPtr rb;
        DocView* view = nullptr;
        u64 hash = 0, frame = 0, version = 0;
        bool valid = false;
        u32 w = 0, h = 0, srcW = 0, srcH = 0, waveW = 0;
        std::vector<float> px;   // RGBA 0..1 (sRGB)
        u64 bins[5][256] = {};   // R, G, B, luma, alpha
        AnalysisStat stats[5];
        float transparent = 0;
        std::vector<u32> wave[4];
        std::vector<u32> vs;
        std::vector<float> vsColor, spectrum;
        std::vector<std::pair<float4, float>> palette;  // dominant colors and their share
        gpu::TexturePtr tex[6];  // waveform, vectorscope, spectrum, false color, sharpness map, difference
        u64 texKey[6] = {};
        // Sharpness (local variance of the Laplacian) and noise (Immerkaer) of the analysed copy.
        std::vector<float> sharpMap;
        u32 sharpW = 0, sharpH = 0;
        float sharpness = 0, noise = 0;
        // Comparison with another layer (same reduced size).
        Id compareLayer = 0;
        bool compareWanted = false;
        gpu::ReadbackPtr rbB;
        u64 hashB = 0, hashBFor = 0, frameB = 0, versionB = 0;
        std::vector<float> pxB;
        float diffMean = 0, diffMax = 0, psnr = 0, changedShare = 0;
        gpu::ReadbackPtr probe;
        float4 probeValue;
        bool probeValid = false, wantProbe = false;
        float2 probePos{-1, -1};
        u64 probeFrame = 0;
        int demoTab = -1;        // demos: tab to select
        int overlay = 0;         // on the canvas: 1 zebras, 2 clipping, 3 false color, 4 focus peaking, 5 luminance
        bool selectionOnly = false;  // only the pixels of the selection
        gpu::ReadbackPtr rbSel;      // selection reduced to the analysis size
        std::vector<float> sel;      // coverage 0..1 per analysed pixel (empty: none)
        u64 selVersion = 0;
        // Color samplers pinned on the canvas (Shift+click with the eyedropper), read continuously.
        std::vector<AnalysisSampler> samplers;
        float zebra = 0.95f, peaking = 0.12f;
    } analysis;
    void UpdateAnalysis();
    void ComputeAnalysis();
    gpu::Texture* AnalysisImage(DocView& v, int kind);
    void DrawAnalysis();
    // Effect previews (effect editor and its library page): simulated inputs run through an effect.
    struct {
        int src[4] = {0, 2, 4, 3};  // per input: logo, chart, gradient, checker, white, black, active layer, whole image, file
        std::string path[4];
        bool show = true;           // preview column of the effect editor
        bool node = false;          // the selected node instead of the effect output
        std::map<std::string, gpu::TexturePtr> refs;
        struct Live { gpu::TexturePtr tex; u64 hash = 0, frame = 0; } live[4];
        struct Slot { gpu::TexturePtr out; u64 hash = 0; int frame = 0; };
        std::map<u64, Slot> slots;   // 0 effect, 1 node, 2 library page, 0x100000000 + id: previews on the nodes
        std::map<Id, std::pair<std::string, std::string>> nodeGraphs;  // node -> (key, graph with the output on it)
        std::string nodeKey, nodeGraph;  // node preview: graph with the output on the selected node
    } efPv;
    gpu::Texture* PreviewSource(DocView& v, int input, u64& hash);
    // The effect on the simulated inputs (cached per slot); `waiting`: an update is compiling.
    gpu::Texture* RenderEffectPreview(DocView& v, const EffectInstance& fx, int inputs, u64 slot, bool* waiting = nullptr);
    void DrawPreviewSources(DocView& v, int inputs, bool blend);
    void DrawPreviewImage(DocView& v, gpu::Texture* t, u64 key, u64 hash, float width, float maxHeight = 0);
    // Custom code: declarations (inputs/params) + code + compile + save to library.
    // Returns true when the instance changed. `errorNode`: node whose compile errors to show (0 = find).
    bool CustomCodeUI(DocView& v, EffectInstance& fx, Id errorNode, const char* key);
    void ConvertToCustomCode(DocView& v, EffectInstance& fx);
    void DrawLayerPreview();
    struct {
        std::string search, category, selected;
        bool favoritesOnly = false, favLoaded = false;
        std::set<std::string> favorites;
        std::string family;        // "" = all
        int origin = 0;            // 0 all, 1 Shaderixel, 2 CyTexture
        bool showVariants = false, recentOnly = false, recentLoaded = false;
        bool graphOnly = false;    // only the effects made with a node graph
        std::vector<std::string> recent;  // last applied, most recent first
        int source = 0;            // 0 active layer, 1 whole image, 2 reference image
        int refKind = 0;           // reference: 0 logo on a background, 1 color chart, 2 image file
        std::string refPath, refKey;
        gpu::TexturePtr refTex;
        float thumb = 120;
        gpu::TexturePtr sourceSmall;
        u64 sourceHash = 0, sourceFrame = 0;
        std::map<std::string, gpu::TexturePtr> previews;
    } fxBrowser;
    struct {
        std::string search, category;
        gpu::TexturePtr a, b;  // small copies of below / layer
        u64 sourceHash = 0, sourceFrame = 0;
        std::map<std::string, gpu::TexturePtr> previews;
    } blendBrowser;
    void UpdateRelativeDrag();
    // Scripted run (--demo, --capture, --dump-image, --save): never takes the focus or the real cursor.
    bool Automated() const { return demoMode != 0 || testEffects || !capturePath.empty() || !dumpPath.empty() || !cliSavePath.empty() || !exportUnrealDir.empty(); }  // hidden, pinned cursor while a slider/drag is dragged
    // Selection -> work path (selection read back, traced on the CPU).
    struct {
        DocView* view = nullptr;
        gpu::ReadbackPtr mask;
        float tolerance = 2.0f;
    } selToPath;
    void MakePathFromSelection(DocView& v);
    void UpdateSelectionToPath();
    bool showShaderErrors = false;
    bool showDemo = false;
    bool multiWindowTest = false;  // --multiwindow: viewports enabled in a scripted run
    bool layoutBuilt = false;
    bool resetLayout = false;
    char newName[64] = "Sans titre";
    int newW = 1920, newH = 1080, newPrecision = 0, newMode = 0, newBackground = 0;
    std::optional<DocState> editBefore;  // undo snapshot while a widget is active
    const Document* editBeforeDoc = nullptr;
    DocState frameBefore;                // properties panel state at frame start
    bool frameBeforeValid = false;
    NodeEditorState nodeEd;
    EffectEditorState efEd;
    bool meshStroking = false;
    bool meshStrokeEraser = false;
    bool meshDebugCanvas = false;
    float2 meshLastDab;
    float meshDabRemainder = 0;
    float2 meshLazy, meshLineEnd;
    bool meshLineValid = false;
    u32 meshRng = 12345;
    AiBridge bridge;
    struct AiUiSequence {
        struct Event { ImVec2 point{}; float wheel = 0; int button = -1; ImGuiKey key = ImGuiKey_None; bool down = false, move = false; std::string text; };
        std::vector<Event> events;
        size_t next = 0;
    };
    std::shared_ptr<AiUiSequence> aiUiSequence;
    std::weak_ptr<gpu::Readback> aiUiCapture;
    struct AiParticleSequence {
        DocView* view = nullptr;
        std::vector<ParticleOrigin> origins;
        size_t next = 0;
        int ticksPerPoint = 1;
        bool finished = false, failed = false;
    };
    std::shared_ptr<AiParticleSequence> aiParticleSequence;
    AiSettings aiSettings;
    std::string settingsPath;
    std::shared_ptr<AssistantUi> assistant;
    std::shared_ptr<ModelHubUi> modelHubUi;
    std::stop_source modelHubStop;
    bool modelHubNoticePending = false;
    void DrawModelHub();
    void UpdateModelHub();
    void DrawModelHubNotice();
    void ReportModelHub(const modelhub::Result& result);
    std::vector<std::future<std::function<void()>>> aiJobs;
    std::atomic<bool> stopJobs{false};  // the application closes
    std::string genPrompt;
    int genSize = 0;
    bool genUseImage = false, genNewDoc = false, genBusy = false;
    void StartImageGeneration();
    void UpdateImageGeneration();  // provider, prompt and options from the Génération IA panel
    gpu::ReadbackPtr genRefReadback;
    std::future<std::string> genRefEncoding;
    std::function<void(std::string)> genPendingLaunch;
    // Generative fill (GenFill.cpp)
    struct GenFillState {
        DocView* view = nullptr;
        gpu::ReadbackPtr image, mask;
        std::string prompt;
        Id selection = 0;
        bool busy = false, launched = false;
    } genFill;
    void StartGenerativeFill(DocView& v, const std::string& prompt);
    void UpdateGenerativeFill();
    std::string statusMsg;
    double statusTime = 0;
    std::string pendingDrop;
};

// Lighting presets of the 3D view (Presentation.cpp).
int LightingPresetCount();
void ApplyLightingPreset(MeshScene& s, int index);

}  // namespace sx
