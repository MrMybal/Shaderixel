// One index for the editor, MCP, CLI and plugin clients. Entries are routes
// into the operation registry, never a second set of execution callbacks.
#include "ui/App.h"
#include "ai/Character.h"
#include "ui/AiSchema.h"
#include "core/AppPaths.h"
#include "ui/Lang.h"
#include "doc/Brushes.h"

#include <algorithm>
#include <filesystem>
#include <sstream>
#include <unordered_set>
#include <imgui_stdlib.h>
#include <imgui_internal.h>

namespace sx {
namespace {
using namespace ai;

constexpr const char* kKinds[] = {"operation", "menu", "panel", "control", "tool", "action", "effect", "brush", "material", "function", "all"};

Json KindSchema() {
    Json field = T("string", "Famille du catalogue, operation par défaut. all recherche partout.");
    for (auto k : kKinds) field["enum"].Push(k);
    return field;
}

std::string FunctionKey(const FunctionLibEntry& entry) {
    return PathUtf8(Utf8Path(entry.path).filename());
}

Json Arguments(const char* key, const std::string& value) {
    Json args = Json::Object();
    args[key] = value;
    return args;
}

struct Row {
    std::string kind, label, route, detail;
    Json arguments;
};

}  // namespace

Json App::ApiCatalog(const Json& request) {
    const auto kind = request["kind"].S("operation");
    auto include = [&](const char* name) { return kind == name || kind == "all"; };
    std::vector<std::string> words;
    std::istringstream query(GlobalSearch::Fold(request["query"].S()));
    for (std::string word; query >> word;) words.push_back(word);
    std::vector<Row> rows;
    auto add = [&](const char* type, const std::string& label, const std::string& route, const std::string& detail, Json args) {
        if (!words.empty()) {
            auto text = GlobalSearch::Fold(label + " " + Tr(label) + " " + route + " " + detail);
            for (const auto& word : words) if (text.find(word) == std::string::npos) return;
        }
        rows.push_back({type, label, route, detail, std::move(args)});
    };
    if (include("operation")) {
        for (const auto& op : bridge.Operations()) {
            Json args = Json::Object();
            if (op.alias.starts_with("action.") && op.alias != "action.run" && op.alias != "action.list")
                args = ActionDefaultParams(op.alias.substr(7));
            add("operation", op.alias, op.alias, op.id + " " + op.description, std::move(args));
        }
    }
    const auto& search = GlobalSearch::Get();
    if (include("panel") || include("menu") || include("control")) {
        for (const auto& [key, entry] : search.Entries()) {
            if (entry.kind < 0 || entry.kind > 2 || entry.label.empty()) continue;
            const auto type = entry.kind == 0 ? "panel" : entry.kind == 1 ? "menu" : "control";
            if (!include(type)) continue;
            Json args = Arguments("label", entry.label);
            args["kind"] = type;
            args["path"] = Json::Array();
            std::string path;
            for (const auto& part : entry.path) {
                args["path"].Push(part);
                if (!path.empty()) path += " / ";
                path += part;
            }
            add(type, entry.label, "ui.activate", path, std::move(args));
        }
    }
    if (include("action")) {
        auto list = bridge.Invoke("action.list", Json::Object(), {}, false);
        for (const auto scope : {"builtin", "saved"}) {
            for (const auto& row : list.result[scope].Elements()) {
                if (!row["runnable"].B() || !row["steps"].U()) continue;
                Json args = Arguments("scope", scope);
                args["index"] = row["index"];
                args["expectedName"] = row["name"];
                add("action", row["name"].S(), "action.run", scope, std::move(args));
            }
        }
    }
    if (include("tool")) {
        auto list = bridge.Invoke("tool.list", Json::Object(), {}, false);
        for (const auto& item : list.result["items"].Elements())
            add("tool", item["label"].S(), "tool.select", item["id"].S(), Arguments("id", item["id"].S()));
    }
    if (include("effect")) {
        auto* v = Active();
        const bool nodes = v && v->doc->Mode() == DocMode::Nodes;
        for (const auto& def : Effects().All()) {
            if (!def || def->id.empty()) continue;
            auto args = Arguments("effect", def->id);
            if (nodes) args["kind"] = "effect";
            else if (v && v->doc->ActiveLayer()) args["layer"] = v->doc->S().activeLayer;
            add("effect", def->name, nodes ? "node.add" : "filter.add", def->category + " / " + def->id, std::move(args));
        }
    }
    if (include("brush"))
        for (const auto& b : Brushes().All())
            if (b && b->def) add("brush", b->def->name, "library.brush", b->id, Arguments("id", b->id));
    if (include("material"))
        for (const auto& m : SmartMaterials())
            add("material", m["name"].S(), "library.material", m["description"].S(), Arguments("name", m["name"].S()));
    if (include("function"))
        for (const auto& f : FunctionLibrary())
            add("function", f.name, "library.function", FunctionKey(f), Arguments("id", FunctionKey(f)));

    std::unordered_set<std::string_view> routes;
    for (const auto& op : bridge.Operations()) {
        routes.insert(op.id);
        if (!op.alias.empty()) routes.insert(op.alias);
    }
    std::erase_if(rows, [&](const Row& row) { return !routes.contains(row.route); });
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        return std::tie(a.kind, a.label, a.detail) < std::tie(b.kind, b.label, b.detail);
    });
    const auto offset = request["offset"].U();
    const auto limit = std::clamp(request["limit"].U(25), 1u, 100u);
    Json result = Json::Object();
    result["total"] = u32(rows.size());
    result["countsByKind"] = Json::Object();
    for (const auto& row : rows) {
        auto& count = result["countsByKind"][row.kind];
        count = count.U() + 1;
    }
    result["operationCount"] = u32(bridge.Operations().size());
    result["aliasCount"] = u32(std::ranges::count_if(bridge.Operations(), [](const auto& op) {
        return op.schemaError.empty() && !op.alias.empty() && op.id != op.alias;
    }));
    result["offset"] = offset;
    result["indexing"] = search.Crawling() || !searchCrawlChecked;
    result["permissions"]["writes"] = bridge.CanWrite();
    result["permissions"]["files"] = bridge.CanAccessFiles();
    result["items"] = Json::Array();
    for (size_t i = offset; i < rows.size() && i - offset < limit; ++i) {
        const auto& row = rows[i];
        const auto* op = bridge.Find(row.route);
        if (!op) continue;
        Json o = AiBridge::Metadata(*op, false);
        o["kind"] = row.kind;
        o["label"] = row.label;
        o["operation"] = row.route;
        o["arguments"] = row.arguments;
        if (row.kind != "operation") {
            o["translated"] = Tr(row.label);
            o["context"] = row.detail;
            o.Erase("description");
        }
        if (row.route == "ui.activate") {
            o["interaction"] = row.kind == "menu" ? "dispatch" : "reveal";
            o["files"] = row.kind == "menu" ? "required" : "none";
        }
        result["items"].Push(std::move(o));
    }
    if (size_t(offset) + limit < rows.size()) result["nextOffset"] = offset + limit;
    return result;
}

const char* App::AutomationPhase() const {
    if (projectLoad) return "loading";
    if (mapsBake.running) return "bake.smart_masks";
    if (baker.running) return "bake.textures";
    if (!saves.empty()) return "saving";
    if (!exports.empty() || !packJobs.empty() || !texExportJobs.empty() || psdExport) return "exporting";
    if (ImGui::GetTopMostPopupModal()) return "dialog";
    return "idle";
}

void App::RegisterApi() {
    for (const auto& operation : character::Operations()) {
        bridge.Register({operation.name,operation.description,operation.schema,true,operation.files,
            [this,name=operation.name](const Json& request,const std::string&) {
                auto args=request;
                if (name.ends_with("delight_photo_uv") && !args.Has("endpoint")) args["endpoint"]=aiSettings.comfyEndpoint;
                auto job=std::async(std::launch::async,[name,args,service=aiSettings.modelHubService] {
                    try { return AiResult::Ok(character::Run(name,args,service)); }
                    catch (const std::exception& e) { return AiResult::Fail("CharacterError",e.what()); }
                }).share();
                AiResult pending;
                pending.done=false;
                pending.poll=[job](AiResult& result) {
                    if (job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return false;
                    auto ready=job.get();
                    result=std::move(ready);
                    return true;
                };
                pending.ended=[job]{return job.wait_for(std::chrono::seconds(0))==std::future_status::ready;};
                return pending;
            },{},true});
    }
    using namespace ai;
    bridge.Register({"shaderixel.api_status",
        "Vérifie que le thread de l’éditeur répond avant un traitement par lot. Délai de 5 s via MCP et CLI.",
        Schema({}), false, {}, [this](const Json&, const std::string&) {
            Json status = Json::Object();
            status["ready"] = true;
            const std::string phase = AutomationPhase();
            status["phase"] = phase;
            status["minimized"] = IsIconic(hwnd) != 0;
            status["batchWorker"] = AppPaths().batch;
            status["busy"] = phase != "idle";
            status["retryAfterMs"] = phase == "idle" || phase == "dialog" ? 0 : 500;
            if (projectLoad) status["progress"] = projectLoad->progress.load();
            else if (mapsBake.running && mapsBake.progress) status["progress"] = mapsBake.progress->load();
            else if (baker.running && baker.progress) status["progress"] = baker.progress->load();
            status["documentOpen"] = Active() != nullptr;
            status["paint3d"] = Active() && Active()->mesh && Active()->doc->kind == 1;
            status["indexing"] = GlobalSearch::Get().Crawling() || !searchCrawlChecked;
            status["operationCount"] = u32(bridge.Operations().size());
            return AiResult::Ok(std::move(status));
        }, Schema({{"ready", T("boolean")}, {"documentOpen", T("boolean")}, {"paint3d", T("boolean")},
                   {"indexing", T("boolean")}, {"operationCount", T("integer")}, {"phase", T("string")},
                   {"busy", T("boolean")}, {"minimized", T("boolean")}, {"retryAfterMs", T("integer")},
                   {"progress", T("number")}, {"batchWorker", T("boolean")}}, {"ready", "documentOpen", "paint3d", "phase", "busy"})});
    bridge.Register({"shaderixel.api_catalog",
        "Recherche paginée de toutes les opérations et des entrées de l'interface. kind=all ou une famille. "
        "operationCount et aliasCount décrivent le registre complet. total et countsByKind comptent les entrées filtrées avant pagination. "
        "Chaque entrée donne operation et arguments à compléter via api.describe.",
        Schema({{"kind", KindSchema()}, {"query", T("string")}, {"offset", Range("integer", 0, 10000000)}, {"limit", Range("integer", 1, 100)}}),
        false, {}, [this](const Json& p, const std::string&) { return AiResult::Ok(ApiCatalog(p)); },
        Schema({{"items", T("array")}, {"offset", T("integer")}, {"total", T("integer")}, {"nextOffset", T("integer")},
                {"countsByKind", T("object")}, {"operationCount", T("integer")}, {"aliasCount", T("integer")},
                {"permissions", T("object")}, {"indexing", T("boolean")}}, {"items", "offset", "total", "indexing", "permissions"})});

    bridge.Register({"shaderixel.api_describe", "Schémas, alias et droits d'une opération. Accepte le nom court ou complet.",
        Schema({{"operation", T("string")}}, {"operation"}), false, {}, [this](const Json& p, const std::string&) {
            const auto* op = bridge.Find(p["operation"].S());
            if (!op) return AiResult::Fail("UnknownOperation", "Opération inconnue");
            return AiResult::Ok(AiBridge::Metadata(*op));
        }, Schema({{"id", T("string")}, {"alias", T("string")}, {"inputSchema", T("object")}, {"outputSchema", T("object")},
                   {"mcpOutputSchema", T("object")}, {"writes", T("boolean")}, {"files", T("string")}, {"mcp", T("boolean")}},
                  {"id", "alias", "writes", "files", "mcp"})});
    bridge.Register({"shaderixel.api_check", "Vérifie le schéma des arguments et les autorisations du profil MCP sans exécuter. Ne vérifie pas l'état du document.",
        Schema({{"operation", T("string")}, {"arguments", T("object")}}, {"operation", "arguments"}), false, {},
        [this](const Json& p, const std::string&) { return bridge.Check(p["operation"].S(), p["arguments"]); },
        Schema({{"id", T("string")}, {"writes", T("boolean")}, {"files", T("boolean")}}, {"id", "writes", "files"})});

    bridge.Register({"shaderixel.library_brush", "Active une pointe de pinceau installée (api.catalog, kind=brush).",
        Schema({{"id", T("string")}}, {"id"}), true, {}, [this](const Json& p, const std::string&) {
            const auto id = p["id"].S();
            if (!Brushes().Find(id)) return AiResult::Fail("InvalidParameters", "Pinceau inconnu");
            ChooseTool(Tool::Brush);
            SelectTip(brush, id);
            return AiResult::Ok(Arguments("id", id));
        }, Schema({{"id", T("string")}}, {"id"})});

    bridge.Register({"shaderixel.library_material", "Applique un matériau intelligent installé (api.catalog, kind=material) au projet Paint 3D.",
        Schema({{"name", T("string")}}, {"name"}), true, {}, [this](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || v->doc->kind != 1) return AiResult::Fail("WrongMode", "Projet Paint 3D requis");
            const auto name = p["name"].S();
            for (const auto& m : SmartMaterials()) if (m["name"].S() == name) {
                ApplySmartMaterial(*v, m);
                return AiResult::Ok(Arguments("name", name));
            }
            return AiResult::Fail("InvalidParameters", "Matériau inconnu");
        }, Schema({{"name", T("string")}}, {"name"})});

    bridge.Register({"shaderixel.library_function", "Insère une fonction indexée de la bibliothèque dans le graphe (api.catalog, kind=function).",
        Schema({{"id", T("string")}, {"x", T("number")}, {"y", T("number")}}, {"id"}), true, {}, [this](const Json& p, const std::string&) {
            auto* v = Active();
            if (!v || v->doc->Mode() != DocMode::Nodes) return AiResult::Fail("WrongMode", "Graphe nodal requis");
            std::string path;
            for (const auto& f : FunctionLibrary()) if (FunctionKey(f) == p["id"].S()) {
                if (!path.empty()) return AiResult::Fail("AmbiguousFunction", "Plusieurs fonctions portent cet identifiant");
                path = f.path;
            }
            if (path.empty()) return AiResult::Fail("InvalidParameters", "Fonction inconnue");
            Edit edit(*v->doc, v->history, "Insérer une fonction");
            const auto node = InsertLibraryFunction(*v, path, {p["x"].F(), p["y"].F()});
            if (!node) return AiResult::Fail("LoadFailed", "Lecture de la fonction impossible");
            edit.Commit();
            Json result = Json::Object();
            result["node"] = node;
            return AiResult::Ok(std::move(result));
        }, Schema({{"node", T("integer")}}, {"node"}), true});
}

void App::DrawApiExplorer() {
    auto& ui = apiExplorer;
    if (!ui.open) return;
    ImGui::SetNextWindowSize(ImVec2(900 * dpi, 620 * dpi), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Explorateur API", &ui.open)) { ImGui::End(); return; }
    ImGui::SetNextItemWidth(150 * dpi);
    bool refresh = ImGui::Combo("##scope", &ui.category, kKinds, int(std::size(kKinds)));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-130 * dpi);
    refresh |= ImGui::InputTextWithHint("##query", "Rechercher une opération...", &ui.query);
    ImGui::SameLine();
    refresh |= ImGui::Button("Actualiser");
    if (refresh) ui.page = 0;
    constexpr int perPage = 40;
    if (refresh || ui.refreshed < 0 || ImGui::GetTime() - ui.refreshed > 2) {
        Json request = Arguments("kind", kKinds[ui.category]);
        request["query"] = ui.query;
        request["offset"] = ui.page * perPage;
        request["limit"] = perPage;
        ui.catalog = ApiCatalog(request);
        ui.refreshed = ImGui::GetTime();
    }
    const Json& catalog = ui.catalog;
    ImGui::Separator();
    const float left = std::min(320 * dpi, ImGui::GetContentRegionAvail().x * .39f);
    ImGui::BeginChild("##browser", ImVec2(left, 0), ImGuiChildFlags_Borders);
    ImGui::BeginDisabled(ui.page == 0);
    if (ImGui::Button("<##previous")) { --ui.page; ui.refreshed = -1; }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Text("%d / %d  (%d)", ui.page + 1, std::max(1, (catalog["total"].I() + perPage - 1) / perPage), catalog["total"].I());
    ImGui::SameLine();
    ImGui::BeginDisabled(!catalog.Has("nextOffset"));
    if (ImGui::Button(">##next")) { ++ui.page; ui.refreshed = -1; }
    ImGui::EndDisabled();
    ImGui::BeginChild("##items");
    ImGui::BeginDisabled(ui.busy);
    int index = 0;
    for (const auto& entry : catalog["items"].Elements()) {
        ImGui::PushID(index++);
        const auto label = entry["translated"].S(entry["label"].S());
        const auto args = entry["arguments"].Dump(2);
        if (ImGui::Selectable(label.c_str(), ui.selected == entry["operation"].S() && args == ui.arguments)) {
            ui.selected = entry["operation"].S();
            ui.arguments = args;
            ui.result.clear();
            ui.failed = false;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", entry["context"].S(entry["description"].S()).c_str());
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##operation");
    if (const auto* op = bridge.Find(ui.selected)) {
        ImGui::TextUnformatted(op->alias.c_str());
        ImGui::TextDisabled("%s", op->id.c_str());
        ImGui::TextWrapped("%s", op->description.c_str());
        if (ImGui::CollapsingHeader("Schémas et autorisations")) {
            auto schema = AiBridge::Metadata(*op).Dump(2);
            ImGui::InputTextMultiline("##schema", &schema, ImVec2(-1, 150 * dpi), ImGuiInputTextFlags_ReadOnly);
        }
        ImGui::SeparatorText("Arguments JSON");
        ImGui::BeginDisabled(ui.busy);
        ImGui::InputTextMultiline("##args", &ui.arguments, ImVec2(-1, 123 * dpi));
        const bool verify = ImGui::Button("Vérifier");
        ImGui::SameLine();
        const bool run = ImGui::Button(op->write ? "Exécuter et modifier" : "Exécuter");
        ImGui::EndDisabled();
        if (verify || run) {
            auto finish = [this](const AiResult& reply) {
                apiExplorer.busy = false;
                apiExplorer.failed = !reply.errorCode.empty();
                apiExplorer.result = apiExplorer.failed ? reply.errorCode + " — " + reply.errorMessage : reply.result.Dump(2);
            };
            Json args;
            std::string err;
            if (!Json::Parse(ui.arguments, args, &err)) finish(AiResult::Fail("InvalidJson", err));
            else if (verify) finish(bridge.Check(ui.selected, args));
            else {
                ui.result.clear();
                ui.busy = true;
                std::string workspace;
                std::error_code ec;
                if (op->remoteOutput.IsObject()) {
                    const auto path = std::filesystem::temp_directory_path(ec) / ("Shaderixel-" + net::RandomToken(16));
                    if (!ec && std::filesystem::create_directory(path, ec)) workspace = PathUtf8(path);
                    else finish(AiResult::Fail("FileError", "Dossier de capture indisponible"));
                }
                if (ui.busy && !bridge.Submit(ui.selected, std::move(args), workspace, finish))
                    finish(AiResult::Fail("Busy", "File d’attente indisponible"));
            }
        }
    }
    ImGui::SeparatorText(ui.busy ? "En cours..." : "Résultat");
    if (!ui.result.empty()) {
        if (ui.failed) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1,.54f,.39f,1));
        ImGui::InputTextMultiline("##output", &ui.result, ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
        if (ui.failed) ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::End();
}

}  // namespace sx
