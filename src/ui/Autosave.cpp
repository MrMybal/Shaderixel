// Automatic saves and recovery after a crash. Each running instance keeps copies of its modified documents in
// <data>/recovery/<session>; the folder is locked while the instance lives and removed when it ends normally. A folder
// that remains without its lock belongs to an instance that stopped abruptly: its documents are offered at the next start.
#include "ui/App.h"
#include "ui/Lang.h"
#include "core/AppPaths.h"
#include "render/MeshPaint.h"

#include <imgui_internal.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#include <shellapi.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#endif

namespace fs = std::filesystem;

namespace sx {
namespace {

#ifdef _WIN32
HANDLE OpenLock(const fs::path& file, bool create) {
    return CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, create ? CREATE_ALWAYS : OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
}
#endif
// Held until the process ends, however it ends.
#ifdef _WIN32
HANDLE sessionLock = INVALID_HANDLE_VALUE;
bool LockSession(const fs::path& folder) {
    sessionLock = OpenLock(folder / "lock", true);
    return sessionLock != INVALID_HANDLE_VALUE;
}
void UnlockSession() { CloseHandle(sessionLock); }
#else
int sessionLock = -1;
bool LockSession(const fs::path& folder) {
    sessionLock = open((folder / "lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    return sessionLock >= 0 && flock(sessionLock, LOCK_EX | LOCK_NB) == 0;
}
void UnlockSession() { close(sessionLock); }
#endif

bool SessionAlive(const fs::path& folder) {
    std::error_code ec;
    if (!fs::exists(folder / "lock", ec)) return false;
#ifdef _WIN32
    const HANDLE h = OpenLock(folder / "lock", false);
    if (h == INVALID_HANDLE_VALUE) return true;
    CloseHandle(h);
    return false;
#else
    const int h = open((folder / "lock").c_str(), O_RDWR | O_CLOEXEC);
    if (h < 0) return true;
    const bool alive = flock(h, LOCK_EX | LOCK_NB) != 0;
    close(h);
    return alive;
#endif
}

double Now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }  // as App::lastInput

fs::path Sidecar(const fs::path& file) { return fs::path(file).concat(".json"); }

void RemoveCopy(const fs::path& file) {
    std::error_code ec;
    fs::remove(file, ec);
    fs::remove(Sidecar(file), ec);
}

// Only what this module writes is ever deleted: a folder holding anything else stays.
void RemoveSession(const fs::path& folder) {
    std::error_code ec;
    fs::remove(folder / "lock", ec);
    fs::remove(folder, ec);
}

std::string LocalTime(const fs::path& file) {
    std::error_code ec;
    const auto age = fs::file_time_type::clock::now() - fs::last_write_time(file, ec);
    if (ec) return "?";
    const std::time_t t = std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::now() - std::chrono::duration_cast<std::chrono::system_clock::duration>(age));
    char text[64] = "";
    if (const std::tm* local = std::localtime(&t)) std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", local);
    return text;
}

}  // namespace

double App::AutosaveInterval() const {
    if (Automated() || AppPaths().data.empty()) return 0;
    if (const char* seconds = getenv("SX_TEST_AUTOSAVE")) return atof(seconds);  // tests: hidden workers too
    return AppPaths().batch ? 0 : autosaveMinutes * 60.0;
}

// The folder of this instance, created and locked on first use ("" if it cannot be).
std::string App::RecoverySession() {
    if (!recoverySession.empty()) return recoverySession;
    const fs::path folder = AppPaths().data / "recovery" /
        (std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + "-" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::create_directories(folder, ec);
    if (!LockSession(folder)) { Log("Autosave: cannot lock %s", PathUtf8(folder).c_str()); return {}; }
    return recoverySession = PathUtf8(folder);
}

void App::FindRecovery() {
    if (Automated() || (AppPaths().batch && !getenv("SX_TEST_AUTOSAVE")) || AppPaths().data.empty()) return;
    std::error_code ec;
    for (const auto& session : fs::directory_iterator(AppPaths().data / "recovery", ec)) {
        if (!session.is_directory(ec) || SessionAlive(session.path())) continue;
        bool kept = false;
        for (const auto& item : fs::directory_iterator(session.path(), ec)) {
            const auto ext = item.path().extension();
            if (ext != ".sxl" && ext != ".sx3d") continue;
            kept = true;
            RecoveredDocument r;
            r.file = PathUtf8(item.path());
            r.time = LocalTime(item.path());
            std::string text;
            Json info;
            if (ReadTextFile(PathUtf8(Sidecar(item.path())), text)) Json::Parse(text, info);
            r.path = info["path"].S("");
            r.name = info["name"].S(PathUtf8(item.path().filename()));
            recovered.push_back(std::move(r));
        }
        if (!kept) RemoveSession(session.path());
    }
}

void App::UpdateAutosave() {
    // Copies that are no longer needed: the document was saved, or closed.
    for (auto it = autosaves.begin(); it != autosaves.end();) {
        const DocView* view = nullptr;
        for (const auto& v : docs) if (v->uid == it->first) view = v.get();
        if (!it->second.writing && (!view || !view->doc->dirty)) {
            if (!it->second.file.empty()) RemoveCopy(Utf8Path(it->second.file));
            it = autosaves.erase(it);
        } else ++it;
    }
    const double interval = AutosaveInterval();
    if (interval <= 0 || !saves.empty() || sim.view || fluidRun.active || ImGui::IsAnyMouseDown()) return;
    const double now = Now();
    for (const auto& v : docs) {
        Document& d = *v->doc;
        if (!d.dirty || v->smartLink.parent || v->funcLink.parent) continue;  // inner documents travel with their parent
        Autosave& a = autosaves[v->uid];
        if (!a.since) a.since = now;
        if (a.writing || a.revision == d.dirty.Revision()) continue;
        const double due = a.since + interval;
        // Reading the pixels back takes a moment on large documents: during a pause, unless none comes.
        if (now < due || (now - lastInput < 3 && now < due + interval)) continue;
        a.since = now;
        u64 bytes = 0;
        for (const auto& [id, s] : d.S().surfaces) if (s.tex) bytes += (u64)s.tex->Width() * s.tex->Height() * gpu::BytesPerPixel(s.tex->GetFormat());
#ifdef _WIN32
        MEMORYSTATUSEX memory = {sizeof(memory)};
        if (GlobalMemoryStatusEx(&memory) && bytes * 2 > memory.ullAvailPhys) {
            Status("Sauvegarde automatique impossible : mémoire insuffisante. Enregistrez le document.");
            continue;
        }
#endif
        const std::string folder = RecoverySession();
        if (folder.empty()) return;
        const fs::path file = Utf8Path(folder) / (std::to_string(v->uid) + (d.kind == 1 ? ".sx3d" : ".sxl"));
        Json info = Json::Object();
        info["path"] = d.path;
        info["name"] = d.Name();
        std::ofstream(Sidecar(file), std::ios::binary) << info.Dump(1);
        a.file = PathUtf8(file);
        a.writing = true;
        const u64 revision = d.dirty.Revision();
        quietSave = true;
        SaveDocument(*v, a.file, true, [this, uid = v->uid, revision](std::string error) {
            Autosave& done = autosaves[uid];
            done.writing = false;
            if (error.empty()) done.revision = revision;
            else {
                Log("Autosave failed: %s", error.c_str());
                Status("Sauvegarde automatique impossible : " + error);
            }
        });
        quietSave = false;
        return;  // one document at a time
    }
}

void App::RecoverDocuments() {
    const auto list = std::move(recovered);
    recovered.clear();
    for (const auto& r : list) {
        if (!LoadSxl(r.file)) { recovered.push_back(r); recoveryLater = true; continue; }  // offered again at the next start
        DocView& v = *docs.back();
        v.doc->path = r.path;
        v.doc->SetName(r.name);
        v.doc->dirty = true;  // the file of the user is older than what is shown
        // The copy is kept until the document is saved or closed.
        Autosave& a = autosaves[v.uid];
        a.file = r.file;
        a.since = Now();
        if (const std::string folder = RecoverySession(); !folder.empty()) {  // with this instance: not offered to another one
            const fs::path from = Utf8Path(r.file), to = Utf8Path(folder) / (std::to_string(v.uid) + PathUtf8(from.extension()));
            std::error_code ec;
            fs::rename(from, to, ec);
            if (!ec) {
                fs::rename(Sidecar(from), Sidecar(to), ec);
                RemoveSession(from.parent_path());
                a.file = PathUtf8(to);
            }
        }
        Status("Document récupéré : " + r.name + ". Enregistrez-le pour le conserver.");
    }
}

void App::DrawRecovery() {
    if (recovered.empty() || recoveryLater || startupFrames < 8 || projectLoad) return;
    if (AppPaths().batch) { RecoverDocuments(); return; }
    const char* title = "Documents récupérés";
    if (!ImGui::IsPopupOpen(title)) ImGui::OpenPopup(title);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40);
    ImGui::TextUnformatted("Shaderixel s'est arrêté sans enregistrer ces documents. Voici leur dernière sauvegarde automatique.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    for (const auto& r : recovered) {
        ImGui::BulletText("%s   (%s)", r.name.c_str(), r.time.c_str());
        if (!r.path.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", r.path.c_str());
    }
    ImGui::Spacing();
    if (ImGui::Button("Récupérer", ImVec2(140 * dpi, 0))) {
        RecoverDocuments();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Plus tard", ImVec2(110 * dpi, 0))) {
        recoveryLater = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Supprimer ces copies")) {
        for (const auto& r : recovered) {
            RemoveCopy(Utf8Path(r.file));
            RemoveSession(Utf8Path(r.file).parent_path());
        }
        recovered.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// Normal end: every document was saved or given up by the user.
void App::EndAutosave() {
    for (const auto& [uid, a] : autosaves) if (!a.file.empty()) RemoveCopy(Utf8Path(a.file));
    autosaves.clear();
    if (recoverySession.empty()) return;
    UnlockSession();
    RemoveSession(Utf8Path(recoverySession));
    recoverySession.clear();
}

// The textures went with the device: what is left is what was already on the CPU, and the automatic copies.
int App::OnDeviceLost() {
    Log("Graphics device lost: closing");
    // Files whose pixels were already read back can still be completed.
    for (auto& s : saves) if (s->started && s->writing.valid()) s->writing.wait();
    for (auto& e : exports) if (e.writing.valid()) e.writing.wait();
    if (packedMapWrite.valid()) packedMapWrite.wait();
    std::string lost;
    for (const auto& v : docs) {
        if (!v->doc->dirty) continue;
        const auto a = autosaves.find(v->uid);
        std::error_code ec;
        const bool copy = a != autosaves.end() && !a->second.file.empty() && fs::exists(Utf8Path(a->second.file), ec);
        lost += "\n- " + v->doc->Name() + " : " + (copy ? Tr("copie automatique de ") + LocalTime(Utf8Path(a->second.file)) : std::string(Tr("aucune copie automatique")));
        Log("  unsaved: %s (%s)", v->doc->Name().c_str(), copy ? a->second.file.c_str() : "no automatic copy");
    }
    bridge.Shutdown();
    ShutdownLink();
#ifdef _WIN32
    if (!Automated() && !AppPaths().batch) {
        std::string text = Tr("La carte graphique a été réinitialisée (pilote, veille, surcharge). Shaderixel doit redémarrer.");
        if (!lost.empty()) text += "\n\n" + std::string(Tr("Documents non enregistrés :")) + lost;
        text += "\n\n" + std::string(Tr("Redémarrer maintenant ?"));
        if (MessageBoxW(nullptr, Widen(text).c_str(), L"Shaderixel", MB_YESNO | MB_ICONWARNING) == IDYES) {
            wchar_t exe[MAX_PATH] = L"";
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            ShellExecuteW(nullptr, L"open", exe, nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
    TerminateProcess(GetCurrentProcess(), 3);  // the usual cleanup would wait for the device
#else
    _exit(3);
#endif
    return 3;
}

}  // namespace sx
