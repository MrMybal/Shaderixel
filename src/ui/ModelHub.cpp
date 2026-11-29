#include "ui/App.h"
#include "ui/Lang.h"
#include "ui/Theme.h"
#include <imgui_stdlib.h>
#ifdef _WIN32
#include <shellapi.h>
#endif

namespace sx {
struct ModelHubUi {
    std::string query;
    std::size_t offset = 0;
    enum class Action { list, resolve, subject } action = Action::list;
    modelhub::Result catalogue, selection;
    std::future<modelhub::Result> request;
};

void App::ReportModelHub(const modelhub::Result& result) {
    Status(result.message.empty() ? "CyModelHub : " + result.status : result.message);
    if (result.errorCode == "ServiceUnavailable" || result.errorCode == "NetworkError" || result.errorCode == "Timeout") {
        modelHubNoticePending = true;
    }
}

void App::UpdateModelHub() {
    if (!modelHubUi || !modelHubUi->request.valid() ||
        modelHubUi->request.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    auto& view = *modelHubUi;
    auto result = view.request.get();
    if (view.action == ModelHubUi::Action::list) view.catalogue = std::move(result);
    else {
        view.selection = std::move(result);
        if (view.action == ModelHubUi::Action::subject && view.selection.ready()) {
            aiSettings.subjectModelId = view.selection.modelId;
            SaveAiSettings();
            Status("Modèle de sujet partagé sélectionné");
        }
    }
    const auto& updated = view.action == ModelHubUi::Action::list ? view.catalogue : view.selection;
    if (!updated.errorCode.empty()) ReportModelHub(updated);
}

void App::DrawModelHubNotice() {
    if (modelHubNoticePending) {
        ImGui::OpenPopup("CyModelHub indisponible");
        modelHubNoticePending = false;
    }
    if (ImGui::BeginPopupModal("CyModelHub indisponible", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(TrC("Installez ou réparez CyModelHub, puis réessayez."));
        ImGui::TextUnformatted(modelhub::SetupUrl);
        if (ImGui::Button("Ouvrir le setup officiel"))
            ShellExecuteW(hwnd, L"open", Widen(modelhub::SetupUrl).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        ImGui::SameLine();
        if (ImGui::Button("Fermer")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void App::DrawModelHub() {
    if (!ImGui::CollapsingHeader("Modèles partagés (CyModelHub)", ImGuiTreeNodeFlags_DefaultOpen)) return;
    if (!modelHubUi) modelHubUi = std::make_shared<ModelHubUi>();
    auto& view = *modelHubUi;
    bool busy = view.request.valid();
    ImGui::PushID("CyModelHub");
    ImGui::BeginDisabled(busy);
    if (ImGui::InputText("Service CyModelHub (facultatif)", &aiSettings.modelHubService)) SaveAiSettings();
    ui::HelpTooltip("Vide : découverte et démarrage gérés par le client. CYMODELHUB_SERVICE peut aussi indiquer l'exécutable.");
    ImGui::InputText("Rechercher dans le catalogue", &view.query);
    ImGui::EndDisabled();
    auto list = [&] {
        if (view.request.valid()) return;
        const auto service = aiSettings.modelHubService, query = view.query;
        const auto offset = view.offset;
        view.action = ModelHubUi::Action::list;
        view.request = std::async(std::launch::async, [service, query, offset] { return modelhub::List(service, query, offset); });
    };
    ImGui::BeginDisabled(busy);
    if (ImGui::Button("Actualiser le catalogue")) { view.offset = 0; list(); }
    ImGui::SameLine();
    if (ImGui::Button("Résoudre un modèle") && !view.query.empty() && !view.request.valid()) {
        const auto service = aiSettings.modelHubService, query = view.query;
        view.action = ModelHubUi::Action::resolve;
        view.request = std::async(std::launch::async, [service, query] { return modelhub::Resolve(service, query); });
    }
    if (view.offset) {
        if (ImGui::Button("Page précédente")) { view.offset -= 100; list(); }
        ImGui::SameLine();
    }
    if (view.offset + view.catalogue.models.size() < view.catalogue.total && ImGui::Button("Page suivante")) {
        view.offset += 100; list();
    }
    if (ImGui::BeginListBox("##models", ImVec2(-1, cyui::dp(160)))) {
        for (const auto& model : view.catalogue.models) {
            ImGui::PushID(model.id.c_str());
            const auto label = model.name + " (" + model.format + ")";
            if (ImGui::Selectable(label.c_str(), model.id == view.selection.modelId) && !view.request.valid()) {
                const auto service = aiSettings.modelHubService, id = model.id;
                view.action = ModelHubUi::Action::resolve;
                view.request = std::async(std::launch::async, [service, id] { return modelhub::Resolve(service, id); });
            }
            ImGui::PopID();
        }
        ImGui::EndListBox();
    }
    ImGui::EndDisabled();
    if (busy) ImGui::TextUnformatted(TrC("Connexion à CyModelHub en arrière-plan..."));
    if (!view.catalogue.message.empty()) ImGui::TextWrapped("%s", Tr(view.catalogue.message).c_str());
    if (!view.selection.status.empty()) ImGui::Text("État du modèle : %s", view.selection.status.c_str());
    if (!view.selection.message.empty()) ImGui::TextWrapped("%s", Tr(view.selection.message).c_str());
    if (view.selection.ready()) {
        const auto path = modelhub::Utf8(view.selection.path);
        ImGui::TextWrapped("%s", path.c_str());
        if (ImGui::Button("Copier le chemin partagé")) ImGui::SetClipboardText(path.c_str());
    }
    if (!view.selection.models.empty() && view.selection.models.front().format == "onnx") {
        ImGui::BeginDisabled(view.request.valid());
        if (ImGui::Button("Utiliser pour la sélection du sujet") && !view.request.valid()) {
            const auto service = aiSettings.modelHubService, id = view.selection.modelId;
            const auto stop = modelHubStop.get_token();
            view.action = ModelHubUi::Action::subject;
            view.request = std::async(std::launch::async, [service, id, stop] { return modelhub::Subject(service, id, false, stop); });
        }
        ImGui::EndDisabled();
    }
    if (!aiSettings.subjectModelId.empty()) {
        ImGui::TextUnformatted(TrC("Modèle de sujet mémorisé"));
        ImGui::BeginDisabled(view.request.valid());
        if (ImGui::Button("Rétablir le modèle de sujet par défaut")) { aiSettings.subjectModelId.clear(); SaveAiSettings(); }
        ImGui::EndDisabled();
    }
    ImGui::TextDisabled("Les modèles restent partagés et en lecture seule.");
    if (ImGui::Button("Setup officiel CyModelHub"))
        ShellExecuteW(hwnd, L"open", Widen(modelhub::SetupUrl).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    ImGui::PopID();
}
} // namespace sx
