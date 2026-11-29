#include "ui/App.h"
#include "ui/Theme.h"
#include <cyui/Locale.h>
#ifdef _WIN32
#include <shellapi.h>
#endif

namespace sx {
void App::InitUpdates() {
    cyui::registerTranslations("fr", {
        {"Check for updates...", "Rechercher des mises à jour..."},
        {"Software updates", "Mises à jour du logiciel"},
        {"Check at startup", "Vérifier au démarrage"},
        {"Include alpha and prerelease versions", "Inclure les versions alpha et préliminaires"},
        {"Check now", "Vérifier maintenant"},
        {"Checking with CyInstaller...", "Vérification avec CyInstaller..."},
        {"You are up to date.", "Vous utilisez la dernière version."},
        {"Open CyInstaller", "Ouvrir CyInstaller"},
        {"View releases on GitHub", "Voir les versions sur GitHub"},
        {"A new Shaderixel version is available.", "Une nouvelle version de Shaderixel est disponible."},
        {"Install the complete CyInstaller setup or extract a managed portable archive. Development and legacy copies require a new installation.",
         "Installez le setup CyInstaller complet ou extrayez une archive portable gérée. Les copies de développement et anciennes nécessitent une nouvelle installation."},
        {"CyInstaller handles download, verification, installation and rollback. Keep working if you choose Later. When it requests closure, save your documents normally.",
         "CyInstaller gère le téléchargement, la vérification, l'installation et le retour arrière. Continuez à travailler si vous choisissez Plus tard. Lorsqu'il demande la fermeture, enregistrez vos documents normalement."},
        {"Offline result from the verified cache.", "Résultat hors ligne issu du cache vérifié."},
        {"Startup recovery is required.", "Une récupération du démarrage est nécessaire."}
    });
    std::string saved;
    Json settings;
    if (ReadTextFile(settingsPath, saved) && Json::Parse(saved, settings) &&
        (settings["updates"].Has("checkAtStartup") || settings["updates"].Has("includePrereleases")))
        updateClient.SetPreferences(settings["updates"].Has("checkAtStartup") ? std::optional(updateCheckAtStartup) : std::nullopt,
                                    settings["updates"].Has("includePrereleases") ? std::optional(updateIncludePrereleases) : std::nullopt, true);
    if (updateCheckRequested) updateClient.CheckNow(false);
    else if (!Automated()) updateClient.CheckNow(true);
    if (!updatedFrom.empty()) {
        Log("[updates] Updated from %s to %s", updatedFrom.c_str(), updates::Version);
        Status("Shaderixel " + std::string(updates::Version) + " (CyInstaller, " + updatedFrom + ")");
    }
}
void App::DrawUpdates() {
    auto state = updateClient.Get();
    if (!state.busy) {
        if (state.autoCheck.has_value()) updateCheckAtStartup = *state.autoCheck;
        if (state.prereleases.has_value()) updateIncludePrereleases = *state.prereleases;
    }
    if (state.phase == updates::Phase::Rollback && !state.windowOpen && !state.busy && !updateRecoveryLaunched) {
        updateRecoveryLaunched = updateClient.OpenWindow(true);
        if (updateRecoveryLaunched) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        else showUpdates = true;
    }
    if (!updateStartupConfirmed && frameCounter >= 4 && !projectLoad && pendingDrop.empty() && pendingDrops.empty() &&
        state.phase != updates::Phase::Rollback) {
        updateStartupConfirmed = true;
        updateClient.ConfirmStartup();
    }
    if (state.phase == updates::Phase::Checking) updateNotified = false;
    if ((state.phase == updates::Phase::Available || state.phase == updates::Phase::Ready) && !updateNotified) {
        updateNotified = true; showUpdates = true;
        if (!Automated()) cyui::notify(cyui::tr("A new Shaderixel version is available.").c_str());
    }
    if (!showUpdates) return;
    auto label = [](const char* text) { return cyui::trLabel(text); };
    auto text = [](const char* value) { ImGui::TextWrapped("%s", cyui::tr(value).c_str()); };
    ImGui::SetNextWindowSize(ImVec2(610 * dpi, 380 * dpi), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(label("Software updates").c_str(), &showUpdates)) { ImGui::End(); return; }
    ImGui::Text("Shaderixel %s", updates::Version);
    if (!updateClient.Managed()) {
        text("Install the complete CyInstaller setup or extract a managed portable archive. Development and legacy copies require a new installation.");
    } else {
        ImGui::BeginDisabled(state.busy || state.windowOpen);
        if (ImGui::Checkbox(label("Check at startup").c_str(), &updateCheckAtStartup)) {
            SaveAiSettings(); updateClient.SetPreferences(updateCheckAtStartup, updateIncludePrereleases);
        }
        if (ImGui::Checkbox(label("Include alpha and prerelease versions").c_str(), &updateIncludePrereleases)) {
            SaveAiSettings(); updateClient.SetPreferences(updateCheckAtStartup, updateIncludePrereleases);
        }
        if (ImGui::Button(label("Check now").c_str())) updateClient.CheckNow(false);
        ImGui::SameLine();
        if (ImGui::Button(label("Open CyInstaller").c_str())) updateClient.OpenWindow(state.phase == updates::Phase::Rollback);
        ImGui::EndDisabled();
        text("CyInstaller handles download, verification, installation and rollback. Keep working if you choose Later. When it requests closure, save your documents normally.");
    }
    if (ImGui::Button(label("View releases on GitHub").c_str()))
        ShellExecuteW(hwnd, L"open", Widen(updates::ReleasesUrl).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    ImGui::Separator();
    if (state.phase == updates::Phase::Checking) text("Checking with CyInstaller...");
    if (state.phase == updates::Phase::Current) text("You are up to date.");
    if (state.phase == updates::Phase::Rollback) text("Startup recovery is required.");
    if (state.offline) text("Offline result from the verified cache.");
    if (!state.error.empty()) ImGui::TextWrapped("%s", state.error.c_str());
    if (!state.version.empty()) ImGui::Text("%s (%s)", state.version.c_str(), state.severity.c_str());
    if (!state.notes.empty()) ImGui::TextWrapped("%s", state.notes.c_str());
    ImGui::End();
}
}
