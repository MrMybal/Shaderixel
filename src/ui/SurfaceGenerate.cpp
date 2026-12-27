// Surfaces without a project (surface.*): the recipes and nodes available, and the maps of a recipe computed and written in
// one call. Also the export of a single map or mask (paint3d.export_map).
#include "ui/App.h"
#include "ui/AiSchema.h"
#include "ui/Procedural.h"
#include "ui/SurfaceRecipes.h"
#include "io/PngWriter.h"
#include "io/WicLoad.h"
#include "render/MeshPaint.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

namespace sx {
namespace {

using C = PbrChannel;
namespace fs = std::filesystem;

// One value of an image written as a linear gray PNG.
struct GrayMap {
    std::string name, file;        // file: "" = statistics only
    gpu::ReadbackPtr pixels;
    int component = 0;             // as sx_channel (5 is read as red)
    bool encoded = false;          // pixels of a channel: sRGB of the value, premultiplied
    float black = 0, white = 1;    // values written 0 and 1
    bool invert = false;
    int bits = 16;
};

float Component(const gpu::Readback& rb, size_t pixel, int c) {
    if (rb.format == gpu::Format::RGBA8) return rb.data[pixel * 4 + c] / 255.f;
    return rb.format == gpu::Format::RGBA32F ? reinterpret_cast<const float*>(rb.data.data())[pixel * 4 + c]
                                             : HalfToFloat(reinterpret_cast<const u16*>(rb.data.data())[pixel * 4 + c]);
}

// Writes the maps (to a temporary name first) and measures them. Throws the reason of a failure.
Json WriteGrayMaps(const std::vector<GrayMap>& maps) {
    Json out = Json::Array();
    for (const auto& m : maps) {
        const auto& rb = *m.pixels;
        const size_t count = (size_t)rb.width * rb.height;
        if (rb.data.size() != count * gpu::BytesPerPixel(rb.format)) throw std::runtime_error("lecture GPU incomplète");
        std::vector<float> values(count);
        double sum = 0;
        float lo = 1e30f, hi = -1e30f;
        for (size_t i = 0; i < count; ++i) {
            const float a = Component(rb, i, 3), inv = a > 1e-4f ? 1 / std::min(a, 1.f) : 0;
            auto part = [&](int c) { return m.encoded ? LinearToSrgb(std::max(0.f, Component(rb, i, c) * inv)) : Component(rb, i, c); };
            float v = m.component == 3 ? a : m.component == 4 ? .2126f * part(0) + .7152f * part(1) + .0722f * part(2) : part(m.component > 2 ? 0 : m.component);
            v = std::isfinite(v) ? (v - m.black) / (m.white - m.black) : 0;
            if (m.invert) v = 1 - v;
            values[i] = v;
            sum += v;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        Json row = Json::Object();
        row["name"] = m.name;
        row["width"] = rb.width;
        row["height"] = rb.height;
        row["min"] = lo;
        row["max"] = hi;
        row["mean"] = sum / count;
        // Share of the surface under each value: how to choose a threshold.
        std::vector<u64> bins(4096);
        for (float v : values) ++bins[(size_t)std::clamp((v - lo) / std::max(hi - lo, 1e-9f) * 4095.f, 0.f, 4095.f)];
        for (int q : {5, 25, 50, 75, 95}) {
            u64 under = 0;
            size_t k = 0;
            for (; k + 1 < bins.size(); ++k) if ((under += bins[k]) * 100 >= count * q) break;
            row["quantiles"]["p" + std::to_string(q)] = lo + (hi - lo) * (k + .5f) / 4096;
        }
        if (lo < -1e-4f || hi > 1 + 1e-4f) row["clipped"] = true;
        if (!m.file.empty()) {
            const int bytes = m.bits / 8;
            const size_t stride = (size_t)rb.width * bytes + 1;
            std::vector<u8> rows(stride * rb.height);
            for (u32 y = 0; y < rb.height; ++y) {
                u8* px = &rows[y * stride + 1];
                for (u32 x = 0; x < rb.width; ++x) {
                    const u32 v = (u32)std::lround(std::clamp(values[(size_t)y * rb.width + x], 0.f, 1.f) * (bytes == 2 ? 65535.f : 255.f));
                    if (bytes == 2) *px++ = u8(v >> 8);
                    *px++ = u8(v);
                }
            }
            const auto file = Utf8Path(m.file);
            fs::create_directories(file.parent_path());
            auto temporary = file;
            temporary += ".tmp";
            try {
                WritePng(temporary, rows, (int)rb.width, (int)rb.height, 1, m.bits, false);
                fs::rename(temporary, file);
            } catch (...) {
                std::error_code ec;
                fs::remove(temporary, ec);
                throw;
            }
            row["file"] = m.file;
            row["bits"] = m.bits;
        }
        out.Push(row);
    }
    return out;
}

std::string CheckFile(const std::string& file, bool overwrite) {
    const auto path = Utf8Path(file);
    std::string ext = PathUtf8(path.extension());
    for (char& c : ext) c = (char)tolower((unsigned char)c);
    if (!path.is_absolute() || ext != ".png") return "file attend un chemin absolu en .png";
    if (!overwrite && fs::exists(path)) return "Un fichier existe : " + file + " (overwrite le remplace)";
    return {};
}

std::string ReadGray(const Json& j, GrayMap& m) {
    if (j.Has("component") && (m.component = procedural::ComponentFromKey(j["component"].S())) < 0) return "component attend r, g, b, a ou luma";
    m.black = j["black"].F(0);
    m.white = j["white"].F(1);
    m.invert = j["invert"].B();
    m.bits = j["bits"].I(16);
    if (m.bits != 8 && m.bits != 16) return "bits attend 8 ou 16";
    if (std::fabs(m.white - m.black) < 1e-6f) return "black et white doivent différer";
    return {};
}

// Waits for the pixels, then writes on another thread.
AiResult FinishGray(std::vector<GrayMap> maps, Json reply, const char* list) {
    struct Work { std::vector<GrayMap> maps; std::future<Json> written; };
    auto work = std::make_shared<Work>();
    work->maps = std::move(maps);
    AiResult r;
    r.done = false;
    r.ended = [work] { return !work->written.valid() || work->written.wait_for(std::chrono::seconds(0)) == std::future_status::ready; };
    r.poll = [work, reply, list](AiResult& out) mutable {
        if (!work->written.valid()) {
            for (const auto& m : work->maps) if (!m.pixels->ready) return false;
            work->written = std::async(std::launch::async, [maps = std::move(work->maps)] { return WriteGrayMaps(maps); });
            return false;
        }
        if (work->written.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        try {
            const Json rows = work->written.get();
            if (list) reply[list] = rows;
            else for (const auto& [key, x] : rows.At(0).Items()) reply[key] = x;
            out = AiResult::Ok(reply);
        } catch (const std::exception& e) { out = AiResult::Fail("WriteFailed", e.what()); }
        return true;
    };
    return r;
}

}  // namespace

std::string procedural::WriteChannelGray(const std::string& path, const gpu::Readback& pixels) try {
    GrayMap m;
    m.file = path;
    m.pixels = std::make_shared<gpu::Readback>(pixels);
    m.encoded = true;
    WriteGrayMaps({m});
    return {};
} catch (const std::exception& e) {
    return "Écriture impossible : " + path + " (" + e.what() + ")";
}

std::vector<Json> App::SurfaceRecipes() {
    std::vector<Json> out;
    for (const Json& def : SmartMaterials()) {
        const Json& graph = def["layers"].At(0)["procedural"];
        if (def["layers"].Size() != 1 || !graph.IsObject()) continue;
        Json r = Json::Object();
        r["id"] = def["id"].S().empty() ? def["preset"].S(def["name"].S()) : def["id"].S();
        for (const char* key : {"name", "family", "description"}) r[key] = def[key];
        r["graph"] = graph;
        float w = 100, h = 100;
        if (def.Has("size")) procedural::ReadSize(def["size"], w, h);
        // The first recipes had no real size: their slope per texel gives an equivalent depth.
        r["scale"] = graph.Has("depthMm") ? "physical" : "relative";
        if (!graph.Has("depthMm")) {
            r["graph"]["depthMm"] = std::max(.1f, .8f * graph["pbr"]["intensity"].F(3));
            r["graph"]["pbr"].Erase("intensity");
            r["graph"]["pbr"].Erase("heightRange");
        }
        r["size"]["widthCm"] = w;
        r["size"]["heightCm"] = h;
        out.push_back(std::move(r));
    }
    return out;
}

Json App::SurfaceRecipe(const std::string& id) {
    for (auto& r : SurfaceRecipes()) if (std::as_const(r)["id"].S() == id || std::as_const(r)["name"].S() == id) return r;
    // A recipe written beside its maps by surface.generate.
    const auto path = Utf8Path(id);
    if (path.is_absolute() && path.extension() == ".json") {
        std::ifstream f(path, std::ios::binary);
        std::stringstream text;
        text << f.rdbuf();
        Json j;
        if (f && Json::Parse(text.str(), j) && std::as_const(j)["format"].S() == "shaderixel-surface" && std::as_const(j)["graph"].IsObject()) return j;
    }
    return {};
}

void App::RegisterSurfaceOps() {
    using namespace ai;
    bridge.Register({"shaderixel.surface_nodes",
        "Décrit les nœuds des matières procédurales : entrées, paramètres avec leurs bornes et contenu de chaque composante de la sortie. "
        "Les nœuds sx_ sont faits pour les matières (dimensions en cm et mm, motifs qui se répètent). all ajoute tous les effets de la bibliothèque. "
        "tileCm et depthMm sont fournis par le moteur.",
        Schema({{"query", T("string")}, {"id", T("string")}, {"all", T("boolean")}}), false, {}, [](const Json& p, const std::string&) {
            Json r = Json::Object();
            r["nodes"] = Json::Array();
            for (const auto& e : Effects().All()) {
                if (e->blend || (!p["all"].B() && p["id"].S().empty() && e->id.rfind("sx_", 0) != 0)) continue;
                if (!p["id"].S().empty() && e->id != p["id"].S()) continue;
                if (const auto& q = p["query"].S(); !q.empty() && e->id.find(q) == std::string::npos && e->name.find(q) == std::string::npos) continue;
                Json o = Json::Object();
                o["id"] = e->id;
                o["name"] = e->name;
                o["inputs"] = Json::Array();
                for (const auto& in : e->inputs) o["inputs"].Push(in);
                o["outputs"] = e->outputs.empty() ? std::string("R hauteur ou masque, sinon une couleur RVB") : e->outputs;
                Json params = Json::Object();
                for (const auto& d : e->params) {
                    Json q = Json::Object();
                    q["label"] = d.label;
                    if (d.id == "tileCm" || d.id == "depthMm") q["automatic"] = true;
                    const int n = d.type == ParamType::Color || d.type == ParamType::Float4 ? 4 : d.type == ParamType::Float3 ? 3 : d.type == ParamType::Float2 ? 2 : 1;
                    const float v[] = {d.def.x, d.def.y, d.def.z, d.def.w};
                    if (d.type == ParamType::Bool) q["default"] = d.def.x != 0;
                    else if (d.type == ParamType::Enum) {
                        q["default"] = (int)d.def.x;
                        for (const auto& item : d.enumItems) q["items"].Push(item);
                    } else {
                        if (n == 1) q["default"] = v[0];
                        else for (int k = 0; k < n; ++k) q["default"].Push(v[k]);
                        if (d.type != ParamType::Color) { q["min"] = d.min; q["max"] = d.max; }
                    }
                    params[d.id] = q;
                }
                o["params"] = params;
                r["nodes"].Push(o);
            }
            r["count"] = (u32)r["nodes"].Size();
            return AiResult::Ok(r);
        }});

    bridge.Register({"shaderixel.surface_recipes",
        "Liste les matières procédurales prêtes à l'emploi, avec leur taille en cm et la profondeur de leur relief en mm. id en renvoie une avec tout son graphe, "
        "à donner tel quel ou modifié à surface.generate ou paint3d.procedural.",
        Schema({{"id", T("string")}, {"query", T("string")}}), false, {}, [this](const Json& p, const std::string&) {
            Json r = Json::Object();
            if (p.Has("id")) {
                r = SurfaceRecipe(p["id"].S());
                return r.IsObject() ? AiResult::Ok(r) : AiResult::Fail("InvalidParameters", "Recette inconnue " + p["id"].S());
            }
            r["recipes"] = Json::Array();
            for (auto& recipe : SurfaceRecipes()) {
                const Json& known = recipe;
                if (const auto& q = p["query"].S(); !q.empty() && known["id"].S().find(q) == std::string::npos && known["name"].S().find(q) == std::string::npos &&
                                                    known["family"].S().find(q) == std::string::npos) continue;
                Json row = recipe;
                row.Erase("graph");
                row["depthMm"] = known["graph"]["depthMm"];
                for (const auto& n : known["graph"]["nodes"].Elements()) row["nodes"].Push(n["id"]);
                r["recipes"].Push(row);
            }
            return AiResult::Ok(r);
        }});

    bridge.Register({"shaderixel.surface_generate",
        "Calcule une matière et écrit ses cartes en un seul appel, sans projet ouvert ni changement du document. Partez de recipe (surface.recipes, ou le fichier .surface.json d'un appel précédent) "
        "ou de nodes avec height et outputs comme pour paint3d.procedural. set change quelques paramètres. size est en cm, depthMm en mm : la normale a la pente exacte. "
        "Écrit par défaut BaseColor, Normal, ORM et Height (16 bits, un canal), plus la recette. masks ajoute des masques [{name, node, component, black, white, invert, bits}]. "
        "Renvoie les fichiers, le minimum, le maximum et la moyenne de chaque canal, et pomScale.",
        Schema({{"recipe", T("string")}, {"nodes", T("array")}, {"height", T("string")}, {"outputs", T("object")}, {"pbr", T("object")}, {"ao", T("object")},
                {"set", T("object")}, {"size", SurfaceSize()}, {"depthMm", Range("number", .001, 100000)},
                {"width", Range("integer", 16, 8192)}, {"heightPx", Range("integer", 16, 8192)},
                {"folder", T("string")}, {"name", T("string")}, {"presetName", T("string")}, {"maps", T("array")}, {"masks", T("array")},
                {"format", Enum({"png8", "png16"})}, {"overwrite", T("boolean")}}, {"folder"}),
        true, {"folder"}, [this](const Json& p, const std::string&) {
            auto bad = [](const std::string& why) { return AiResult::Fail("InvalidParameters", why); };
            Json graph = Json::Object();
            float cmW = 200, cmH = 200;
            std::string name = p["name"].S();
            if (p.Has("recipe")) {
                const Json recipe = SurfaceRecipe(p["recipe"].S());
                if (!recipe.IsObject()) return bad("Recette inconnue " + p["recipe"].S() + ", voir surface.recipes");
                graph = recipe["graph"];
                procedural::ReadSize(recipe["size"], cmW, cmH);
                if (name.empty()) name = recipe["name"].S();
            }
            if (p.Has("nodes")) {
                graph["nodes"] = p["nodes"];
                if (!p.Has("height") && p["nodes"].Size() && !p["outputs"].Has("height")) graph["height"] = p["nodes"].At(p["nodes"].Size() - 1)["id"];
            }
            if (!std::as_const(graph).Has("nodes")) return bad("Donnez recipe ou nodes");
            if (auto e = procedural::Override(graph, p); !e.empty()) return bad(e);
            if (p.Has("size")) if (auto e = procedural::ReadSize(p["size"], cmW, cmH); !e.empty()) return bad(e);
            if (!std::as_const(graph).Has("depthMm")) return bad("Donnez depthMm, la profondeur du relief en millimètres");
            if (name.empty()) name = "Surface";
            if (name.find_first_of("\\/:*?\"<>|") != std::string::npos) return bad("Nom de fichier invalide " + name);
            const u32 w = p["width"].U(2048);
            const u32 h = p.Has("heightPx") ? p["heightPx"].U() : std::clamp<u32>((u32)std::lround(w * cmH / cmW / 4) * 4, 16, procedural::kMaxSide);
            const auto folder = Utf8Path(p["folder"].S());
            if (!folder.is_absolute()) return bad("Dossier absolu requis");

            procedural::Plan plan;
            if (auto e = procedural::Resolve(graph, plan); !e.empty()) return bad(e);
            if (auto e = procedural::Limits(plan.steps.size(), w, h); !e.empty()) return bad(e);
            const u32 channels = plan.Channels();

            // What is written: checked before anything is computed.
            TexExportJob job;
            job.opt.folder = PathUtf8(folder);
            job.opt.depth = p["format"].S() == "png16" ? 1 : 0;
            job.opt.gray = job.opt.deepHeight = job.opt.stats = true;
            job.opt.padding = 0;
            const int preset = TextureExportPresetIndex(p["presetName"].S("unreal"));
            if (preset < 0) return bad("Modèle d’export inconnu " + p["presetName"].S());
            job.preset = TextureExportPreset(preset);
            std::vector<std::string> wanted;
            for (const auto& m : p["maps"].Elements()) wanted.push_back(m.S());
            if (wanted.empty()) {
                for (const auto& m : job.preset.maps) {
                    const bool emissive = m.src[0].rfind("E.", 0) == 0, opacity = m.src[0] == "O", user = m.src[0].rfind("U", 0) == 0;
                    if ((emissive && !(channels & 1u << (int)C::Emissive)) || (opacity && !(channels & 1u << (int)C::Opacity)) ||
                        (user && !(channels & 1u << ((int)C::User0 + m.src[0][1] - '0')))) continue;
                    wanted.push_back(m.suffix);
                }
                if ((channels & 1u << (int)C::Height) && std::ranges::find(wanted, "Height") == wanted.end()) wanted.push_back("Height");
            }
            if (auto e = PickExportMaps(job.preset, wanted); !e.empty()) return bad(e);
            job.width = w;
            job.height = h;
            job.parts = {{"", {0, 0, (int)w, (int)h}}};
            job.partChannels = {channels};
            job.overwrite = p["overwrite"].B();
            if (auto e = texexport::PlanOutputs(job.parts, job.preset.maps, "{nom}_{carte}", name, ".png", job.outputs); !e.empty()) return bad(e);
            std::vector<GrayMap> masks;
            std::vector<std::string> kept;
            for (const auto& j : p["masks"].Elements()) {
                GrayMap m;
                m.name = j["name"].S(j["node"].S());
                if (m.name.empty() || m.name.find_first_of("\\/:*?\"<>|") != std::string::npos) return bad("masks : nom invalide");
                if (std::ranges::find(plan.steps, j["node"].S(), &procedural::Step::id) == plan.steps.end()) return bad("masks : nœud inconnu " + j["node"].S());
                if (auto e = ReadGray(j, m); !e.empty()) return bad("masks : " + e);
                m.file = PathUtf8(folder / Utf8Path(name + "_" + m.name + ".png"));
                for (const auto& other : job.outputs) if (PathUtf8(folder / Utf8Path(other.filename)) == m.file) return bad("masks : nom déjà pris " + m.name);
                for (const auto& other : masks) if (other.file == m.file) return bad("masks : nom déjà pris " + m.name);
                kept.push_back(j["node"].S());
                masks.push_back(std::move(m));
            }
            const auto recipeFile = folder / Utf8Path(name + ".surface.json");
            if (!job.overwrite) {
                std::vector<fs::path> files{recipeFile};
                for (const auto& o : job.outputs) files.push_back(folder / Utf8Path(o.filename));
                for (const auto& m : masks) files.push_back(Utf8Path(m.file));
                for (const auto& f : files) if (fs::exists(f)) return AiResult::Fail("ConfirmationRequired", "Un fichier existe : " + PathUtf8(f) + " (overwrite le remplace)");
            }

            const ReliefSize relief{cmW, cmH, plan.depthMm};
            Json reply = Json::Object();
            for (const auto& note : plan.warnings) reply["warnings"].Push(note);
            reply["relief"] = relief.ToJson();
            reply["width"] = w;
            reply["heightPx"] = h;
            reply["texelMm"] = cmW * 10 / w;
            reply["pomScale"] = plan.depthMm / (cmW * 10);
            Json saved = Json::Object();
            saved["format"] = "shaderixel-surface";
            saved["version"] = 1;
            saved["name"] = name;
            saved["graph"] = graph;
            saved["size"]["widthCm"] = cmW;
            saved["size"]["heightCm"] = cmH;
            saved["width"] = w;
            saved["heightPx"] = h;

            // Its own document and renderer: the open project keeps its state, its history and its pixels.
            struct Work {
                Work(u32 w, u32 h) : doc(w, h, Precision::Half16, DocMode::Nodes, "Surface") {}
                Document doc;
                Renderer renderer;
                std::unique_ptr<procedural::Evaluation> evaluation;
                TexExportJob job;
                std::vector<GrayMap> masks;
                std::vector<std::string> kept;
                std::vector<gpu::TexturePtr> alive;  // until the copies are recorded and done
                std::shared_ptr<std::optional<TexExportResult>> finished = std::make_shared<std::optional<TexExportResult>>();
                std::future<Json> written;
                TexExportResult maps;
                bool sent = false;
            };
            auto work = std::make_shared<Work>(w, h);
            work->evaluation = std::make_unique<procedural::Evaluation>(std::move(plan), w, h, relief, kept);
            work->job = std::move(job);
            work->masks = std::move(masks);
            work->kept = std::move(kept);
            AiResult r;
            r.done = false;
            r.ended = [work] { return !work->written.valid() || work->written.wait_for(std::chrono::seconds(0)) == std::future_status::ready; };
            r.poll = [this, work, reply, saved, recipeFile, relief, channels, w, h](AiResult& out) mutable {
                auto fail = [&](const char* code, const std::string& why) { out = AiResult::Fail(code, why); return true; };
                auto& job = work->job;
                if (work->evaluation) {
                    auto& eval = *work->evaluation;
                    const auto state = eval.Advance(work->renderer, *ctx, work->doc);
                    if (state == procedural::Evaluation::State::Running) return false;
                    if (state == procedural::Evaluation::State::Failed) return fail("RenderError", eval.Error());
                    auto channel = [&](C c) {
                        auto tex = eval.Channel(work->renderer, *ctx, work->doc, c, gpu::Format::RGBA16F);
                        if (tex) work->alive.push_back(tex);
                        return tex;
                    };
                    std::set<C> needed;
                    for (const auto& m : job.preset.maps) for (const auto& s : m.src) if (const auto c = TextureExportChannel(s)) needed.insert(*c);
                    for (C c : needed) {
                        if (c != C::Normal) {
                            if (auto tex = channel(c)) job.ch[(int)c] = ctx->ReadbackTexture(tex.get());
                            continue;
                        }
                        const auto normal = channel(C::Normal), height = channel(C::Height);
                        auto baked = work->renderer.BakeNormal(*ctx, normal.get(), height.get(), w, h, 0, true, relief.Strength(w, h));
                        if (!baked) return fail("RenderError", "Normales non calculées");
                        work->alive.push_back(baked);
                        job.normals[PbrNormalVariant(channels)] = ctx->ReadbackTexture(baked.get());
                    }
                    for (size_t i = 0; i < work->masks.size(); ++i) {
                        const auto tex = eval.Node(work->kept[i]);
                        if (!tex) return fail("RenderError", "Masque non calculé " + work->masks[i].name);
                        work->alive.push_back(tex);
                        work->masks[i].pixels = ctx->ReadbackTexture(tex.get());
                    }
                    job.completed = [finished = work->finished](TexExportResult result) { *finished = std::move(result); };
                    work->evaluation.reset();
                    texExportJobs.push_back(std::move(job));
                    return false;
                }
                if (!work->sent) {
                    if (!*work->finished) return false;
                    work->maps = std::move(work->finished->value());
                    work->alive.clear();
                    if (!work->maps.errorCode.empty()) return fail(work->maps.errorCode.c_str(), work->maps.message);
                    for (const auto& m : work->masks) if (!m.pixels->ready) return false;
                    work->sent = true;
                    work->written = std::async(std::launch::async, [masks = std::move(work->masks), saved, recipeFile] {
                        Json rows = WriteGrayMaps(masks);
                        std::ofstream f;
                        f.exceptions(std::ios::failbit | std::ios::badbit);
                        f.open(recipeFile, std::ios::binary);
                        f << saved.Dump(1);
                        f.close();
                        return rows;
                    });
                    return false;
                }
                if (work->written.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
                try {
                    const Json rows = work->written.get();
                    for (const auto& f : work->maps.files) reply["files"].Push(f);
                    for (const auto& row : rows.Elements()) reply["files"].Push(row["file"]);
                    if (rows.Size()) reply["masks"] = rows;
                    reply["stats"] = work->maps.stats;
                    reply["recipeFile"] = PathUtf8(recipeFile);
                    out = AiResult::Ok(reply);
                } catch (const std::exception& e) { return fail("WriteFailed", e.what()); }
                return true;
            };
            return r;
        }});

    bridge.Register({"shaderixel.paint3d_export_map",
        "Mesure ou écrit une seule carte en gris linéaire 16 bits, sans conversion de couleur : un canal du projet (channel) ou un nœud d'une matière procédurale (material et node, component r, g, b, a ou luma). "
        "black et white sont les valeurs écrites 0 et 1. Sans file, renvoie seulement le minimum, le maximum, la moyenne et les quantiles (p50 est la valeur sous laquelle se trouve la moitié de la surface).",
        Schema({{"channel", T("string", "baseColor, roughness, metallic, normal, emissive, ao, height, opacity, user0 à user3")},
                {"material", Range("integer", 1, 1073741823)}, {"node", T("string")}, {"component", Enum({"r", "g", "b", "a", "luma"})},
                {"file", T("string")}, {"bits", Range("integer", 8, 16)}, {"black", T("number")}, {"white", T("number")}, {"invert", T("boolean")},
                {"overwrite", T("boolean")}}),
        true, {"file"}, [this](const Json& p, const std::string&) {
            auto* v = Active();
            auto bad = [](const std::string& why) { return AiResult::Fail("InvalidParameters", why); };
            if (!v || !v->mesh || v->doc->kind != 1) return AiResult::Fail("NoMesh", "Projet Paint 3D requis");
            if (p.Has("channel") == p.Has("node")) return bad("Indiquez channel, ou material et node");
            if (p.Has("channel") && !procedural::ChannelFromKey(p["channel"].S())) return bad("Canal inconnu " + p["channel"].S());
            GrayMap m;
            m.name = p["channel"].S(p["node"].S());
            m.file = p["file"].S();
            if (auto e = ReadGray(p, m); !e.empty()) return bad(e);
            if (!m.file.empty()) if (auto e = CheckFile(m.file, p["overwrite"].B()); !e.empty()) return bad(e);
            if (p.Has("channel")) {
                const C c = *procedural::ChannelFromKey(p["channel"].S());
                return WhenMaterialsReady(*v, [this, m, c](DocView& view) {
                    return WhenChannelsReady(view, [this, m, c](DocView& view) mutable {
                        gpu::Texture* t = ChannelTexture(view, c);
                        if (!t) return AiResult::Fail("InvalidParameters", "Le projet n'a pas ce canal");
                        m.encoded = true;
                        m.pixels = ctx->ReadbackTexture(t);
                        return FinishGray({m}, Json::Object(), nullptr);
                    });
                });
            }
            Json config;
            auto* layer = AnyMaterialLayer(*v->doc, p["material"].U());
            if (!layer || !Json::Parse(layer->projection, config) || !std::as_const(config)["procedural"].IsObject()) return bad("Matériau procédural introuvable");
            procedural::Plan plan;
            if (auto e = procedural::Resolve(std::as_const(config)["procedural"], plan); !e.empty()) return bad(e);
            const std::string node = p["node"].S();
            if (std::ranges::find(plan.steps, node, &procedural::Step::id) == plan.steps.end()) return bad("Nœud inconnu " + node);
            plan.outputs = {};
            plan.height.clear();
            const u32 w = v->doc->Width(), h = v->doc->Height();
            auto eval = std::make_shared<procedural::Evaluation>(std::move(plan), w, h, ReliefOf(*v->doc), std::vector<std::string>{node});
            auto state = std::make_shared<procedural::Evaluation::State>(procedural::Evaluation::State::Running);
            return WhenReady(*v, [this, eval, state](DocView& view) {
                *state = eval->Advance(view.renderer, *ctx, *view.doc);
                return *state != procedural::Evaluation::State::Running;
            }, [this, eval, state, node, m](DocView&) mutable {
                if (*state == procedural::Evaluation::State::Failed) return AiResult::Fail("RenderError", eval->Error());
                m.pixels = ctx->ReadbackTexture(eval->Node(node).get());
                return FinishGray({m}, Json::Object(), nullptr);
            }, 600);
        }});
}

}  // namespace sx
