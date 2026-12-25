// The texts a user reads here and in ui/ are translated: the rules are in ui/UiText.h.
#include "../../POEFixer/plugin_sdk/PluginSDK.h"
#include "lang_en.generated.h"   // the embedded English: once per DLL, after PluginSDK.h
#include "GGPKExplorer.h"
#include "core/PathUtils.h"
#include "../../POEFixer/imgui/imgui.h"
#include "lib/json.hpp"
#include "ui/FileDialogs.h"
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <chrono>
#include <future>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace fs = std::filesystem;
using json = nlohmann::json;
namespace I18n = PluginSDK::I18n;

// `category` is the log level: "Error", "Warning", "Info" or "Debug" (the host logs any other word as Info).
static void PluginLog(const PluginSDK::Context* ctx, const char* category, const char* fmt, ...) {
    if (!ctx) return;
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    ctx->Log.Log(category, buf);
}

// Over the whole window while the archive is loaded, closed or saved.
static void DrawBusyOverlay(const char* text) {
    ImVec2 winPos = ImGui::GetWindowPos();
    ImVec2 winSize = ImGui::GetWindowSize();
    ImVec2 center(winPos.x + winSize.x * 0.5f, winPos.y + winSize.y * 0.5f);
    float radius = 24.0f;
    float t = static_cast<float>(ImGui::GetTime());
    auto* drawList = ImGui::GetForegroundDrawList();
    drawList->AddRectFilled(winPos, ImVec2(winPos.x + winSize.x, winPos.y + winSize.y),
        IM_COL32(0, 0, 0, 100));
    int segments = 12;
    for (int i = 0; i < segments; ++i) {
        float angle = t * 5.0f + static_cast<float>(i) * 3.14159265f * 2.0f / static_cast<float>(segments);
        float alpha = static_cast<float>(segments - i) / static_cast<float>(segments);
        ImVec2 p(center.x + cosf(angle) * radius, center.y + sinf(angle) * radius);
        drawList->AddCircleFilled(p, 3.5f, IM_COL32(255, 255, 255, static_cast<int>(alpha * 255)));
    }
    ImVec2 textSize = ImGui::CalcTextSize(text);
    drawList->AddText(ImVec2(center.x - textSize.x * 0.5f, center.y + radius + 12.0f),
        IM_COL32(255, 255, 255, 255), text);
}

// ctx() and DirectoryPath() are set before OnEnable: the host attaches the plugin right after
// CreatePlugin().
void GGPKExplorer::OnEnable(bool /*isGameAttached*/) {
    if (ctx()->ImGuiContext)
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
    LoadSettings();

    // The model view and the skill tree read these through the pointers; ContentPanel hands them
    // on to its viewers (made when the first archive is shown).
    m_ContentPanel.SetAnimPanelState(&m_uiSettings.animPanel);
    m_ContentPanel.SetPlaybackSpeedPtr(&m_uiSettings.playbackSpeed);
    m_ContentPanel.SetUiSettings(&m_uiSettings);
    m_ContentPanel.SetViewSettings(&m_uiSettings.meshView);
    m_ContentPanel.SetInitialPlaybackSpeed(m_uiSettings.playbackSpeed);

    if (!m_taskRunner) {
        m_taskRunner = std::make_unique<GGPKExp::AsyncTaskRunner>(2);
    }

    // The runner first: the viewers made before the plugin was last turned off live on, and
    // SetDatSchema hands them the panel's runner again. The schema may still be empty here: until
    // PollDatSchema has loaded it the DAT views show "Waiting for game data".
    m_ContentPanel.SetTaskRunner(m_taskRunner.get());
    m_ContentPanel.SetDatSchema(CurrentDatSchema());

    const auto log = [this](const char* category, const char* message) { ctx()->Log.Log(category, message); };
    const auto navigate = [this](const std::string& path) { NavigateTo(path); };

    m_ContentPanel.SetManager(&m_Manager);
    m_ContentPanel.SetLogCallback([log](const char* category, const std::string& message) { log(category, message.c_str()); });
    m_ContentPanel.SetOnWritten([this](const std::string& path, int64_t size) {
        m_Tree.SetFileSize(path, size);
        m_StatusBar.totalSize = m_Tree.GetTotalSize();
        m_StatusBar.selectedSize = size;
        m_shownFileChanged = false;   // the user's version replaced the other one
        m_StatusBar.Say({ I18n::Key("save_done"), { { "name", m_StatusBar.selectedName } } });
    });
    m_ContentPanel.SetOnSaveFailed([this](const std::string& reason) {
        m_StatusBar.Fail({ I18n::Key("save_failed"), { { "reason", reason } } });
    });

    m_TreePanel.SetTree(&m_Tree);
    m_TreePanel.SetOnSelect([this](const GGPKExp::SelectedEntry& entry) {
        GGPKExp::ShellRequest request;
        request.path = entry.path;
        request.reveal = false;   // it is on screen, under the mouse
        m_requests.Post(std::move(request));
    });
    m_NavBar.SetOnNavigate([this](const std::string& path, GGPKExp::NavHistory::Step step) {
        NavigateTo(path, -1, -1, step);
    });

    m_quickJump = std::make_unique<GGPKExp::QuickJumpDialog>();
    m_quickJump->SetTree(&m_Tree);
    m_quickJump->SetOnNavigate(navigate);
    m_bookmarkMgr = std::make_unique<GGPKExp::BookmarkManager>();

    m_extractDialog = std::make_unique<GGPKExp::ExtractDialog>();
    m_extractDialog->SetManager(&m_Manager);
    m_extractDialog->SetTree(&m_Tree);
    m_extractDialog->SetStatusBar(&m_StatusBar);
    m_extractDialog->SetLogCallback(log);
    m_extractDialog->SetOnReplaced([this](const std::string& path, int64_t size) { FilesWritten({ { path, size } }); });

    m_saveAsExporter = std::make_unique<GGPKExp::SaveAsExporter>();
    m_saveAsExporter->SetManager(&m_Manager);
    m_saveAsExporter->SetTree(&m_Tree);
    m_saveAsExporter->SetStatusBar(&m_StatusBar);
    m_saveAsExporter->SetSchema(CurrentDatSchema());
    m_saveAsExporter->SetLogCallback(log);

    m_SearchDialog.SetTree(&m_Tree);
    m_SearchDialog.SetManager(&m_Manager);
    m_SearchDialog.SetDatSchema(CurrentDatSchema());
    m_SearchDialog.SetFileSearcher(&m_FileSearcher);
    m_SearchDialog.SetContentSearcher(&m_ContentSearcher);
    m_SearchDialog.SetDatSearcher(&m_DatSearcher);
    m_SearchDialog.SetStatusBar(&m_StatusBar);
    m_SearchDialog.SetLogCallback(log);
    m_SearchDialog.SetOnResults([this](GGPKExp::SearchResult result) {
        m_ResultsPanel.ShowSearchResults(std::move(result));
    });
    m_SearchDialog.SetOnReplaceLog([this](std::vector<GGPKExp::ReplaceResult> results, bool stopped) {
        std::vector<std::pair<std::string, int64_t>> files;
        files.reserve(results.size());
        for (const auto& result : results) files.emplace_back(result.path, result.newSize);
        FilesWritten(files);
        m_ResultsPanel.ShowReplaceLog(std::move(results), stopped);
    });
    const auto openMatch = [this](const std::string& path, int position, bool isRow) {
        NavigateTo(path, isRow ? -1 : position, isRow ? position : -1);
    };
    m_SearchDialog.SetOnNavigate(openMatch);
    m_ResultsPanel.SetOnNavigate(openMatch);

    RegisterShortcuts();

    GGPKExp::FileDialogs::Shared().SetOnRefused([this](GGPKExp::FileDialogs::Refusal why) {
        if (why == GGPKExp::FileDialogs::Refusal::AlreadyOpen)
            m_StatusBar.Fail({ I18n::Key("dialog_already_open"), {} });
        else
            m_StatusBar.Fail({ I18n::Key("error_detail"), { { "detail", "no thread could be started" } } });
    });

    // The program's copy of the Oodle DLL
    if (!m_OodleInitialized) {
        m_OodleInitialized = GGPKExp::GGPKManager::InitOodle();
    }

    // Only the path is filled in: the archive opens on Load.
    if (m_GgpkPath.empty()) {
        std::string ggpkPath = ReadSmootherGGPKPath();
        std::error_code ec;
        if (!ggpkPath.empty() && fs::exists(GGPKExp::PathUtils::FromUtf8(ggpkPath), ec)) {
            m_GgpkPath = ggpkPath;
        }
    }

    // Start loading the DAT schema (or adopt one a previous session left loading).
    PollDatSchema();

    PluginLog(ctx(), "Info", "GGPKExplorer enabled");
}

void GGPKExplorer::RegisterShortcuts() {
    using GGPKExp::KeyChord;
    m_shortcuts = std::make_unique<GGPKExp::KeyboardShortcuts>();
    const auto add = [this](ImGuiKey key, KeyChord chord, std::function<void()> action) {
        m_shortcuts->Register(key, chord, std::move(action));
    };

    add(ImGuiKey_P, KeyChord{ .ctrl = true }, [this]() {
        if (m_Manager.IsOpen()) m_quickJump->Open();
    });
    add(ImGuiKey_F, KeyChord{ .ctrl = true, .shift = true, .inSearchDialog = true }, [this]() {
        m_SearchDialog.Open(GGPKExp::SearchDialog::FindFile, {});
    });
    add(ImGuiKey_F, KeyChord{ .ctrl = true, .inSearchDialog = true }, [this]() {
        OpenSearchHere(m_SelectedIsDirectory ? GGPKExp::SearchDialog::FindFile : GGPKExp::SearchDialog::FindReplace);
    });
    add(ImGuiKey_R, KeyChord{ .ctrl = true, .inSearchDialog = true }, [this]() {
        OpenSearchHere(GGPKExp::SearchDialog::FindReplace);
    });
    add(ImGuiKey_LeftArrow, KeyChord{ .alt = true, .repeat = true }, [this]() { m_NavBar.GoBack(); });
    add(ImGuiKey_RightArrow, KeyChord{ .alt = true, .repeat = true }, [this]() { m_NavBar.GoForward(); });
    // Not while typing: in the text editor Ctrl+D adds a cursor.
    add(ImGuiKey_D, KeyChord{ .ctrl = true, .whileTyping = false }, [this]() {
        if (m_SelectedFilePath.empty()) return;
        if (m_Tree.IsBookmarked(m_SelectedFilePath))
            m_Tree.RemoveBookmark(m_SelectedFilePath);
        else
            m_Tree.SetBookmark(m_SelectedFilePath, 0);
    });
    add(ImGuiKey_F5, KeyChord{}, [this]() {
        if (m_Manager.IsOpen()) m_requests.Post(GGPKExp::ShellRequest::Archive(GGPKExp::ShellRequest::Kind::Reload));
    });
    // The windows of the tab; each also closes itself while it has the focus (EscapeClosesWindow).
    add(ImGuiKey_Escape, KeyChord{ .whileTyping = false }, [this]() {
        m_SearchDialog.Close();
        m_bookmarkMgr->Close();
    });
}

void GGPKExplorer::OpenSearchHere(GGPKExp::SearchDialog::Tab tab) {
    if (m_SelectedFilePath.empty()) return;
    m_SearchDialog.Open(tab, { { m_SelectedFilePath, m_SelectedIsDirectory, nullptr } });
}

// The DAT schema is game data the host installs and updates (PSDK_GAMEDATA_GROUP_DAT_SCHEMA). It is
// loaded off the drawing thread, again whenever its revision moves. A host before desktop 371 always
// answers revision 0 and ships the file with the program, so it loads once.

// The schema in use: the newest one loaded, or an empty (not loaded) one before the first load.
GGPKExp::DatSchema* GGPKExplorer::CurrentDatSchema() {
    if (m_datSchemas.empty())
        m_datSchemas.push_back(std::make_unique<GGPKExp::DatSchema>());
    return m_datSchemas.back().get();
}

// Hands the schema to everything that reads it. Old schemas stay alive (m_datSchemas), so a
// viewer or a worker still holding one keeps valid tables.
void GGPKExplorer::UseDatSchema(GGPKExp::DatSchema* schema) {
    m_ContentPanel.SetDatSchema(schema);
    m_SearchDialog.SetDatSchema(schema);
    if (m_saveAsExporter) m_saveAsExporter->SetSchema(schema);
}

// Drawing thread: adopts a finished load; starts a load when the schema's game-data revision
// moved since the last attempt and the file is there (a missing file waits for the next move).
void GGPKExplorer::PollDatSchema() {
    if (m_datSchemaLoad.valid()) {
        if (m_datSchemaLoad.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready)
            return;
        std::unique_ptr<GGPKExp::DatSchema> loaded = m_datSchemaLoad.get();
        if (loaded && loaded->IsLoaded()) {
            m_datSchemas.push_back(std::move(loaded));
            UseDatSchema(m_datSchemas.back().get());
            PluginLog(ctx(), "Info", "GGPKExplorer: DAT schema loaded (game data revision %llu)",
                      static_cast<unsigned long long>(m_datSchemaRevision));
        } else if (loaded) {
            PluginLog(ctx(), "Error", "GGPKExplorer: DAT schema not loaded: %s", loaded->GetError().c_str());
            // No schema loaded yet: the views show why this load failed instead of waiting for
            // ever (a schema loaded earlier stays in use). The next revision tries again.
            if (!CurrentDatSchema()->IsLoaded()) {
                m_datSchemas.push_back(std::move(loaded));
                UseDatSchema(m_datSchemas.back().get());
            }
        }
        return;
    }

    const uint64_t revision = ctx()->Lang.GameDataRevision(PSDK_GAMEDATA_GROUP_DAT_SCHEMA);
    if (revision == m_datSchemaRevision) return;
    m_datSchemaRevision = revision;

    wchar_t exePath[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(NULL, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return;
    // Kept as an fs::path: path::string() throws when the program folder has characters outside
    // the ANSI code page.
    const fs::path schemaPath = fs::path(exePath).parent_path() / "Resources" / "dat-schema" / "schema.min.json";
    std::error_code ec;
    if (!fs::exists(schemaPath, ec)) {
        PluginLog(ctx(), "Info", "GGPKExplorer: waiting for the DAT schema (game data revision %llu)",
                  static_cast<unsigned long long>(revision));
        return;
    }
    m_datSchemaLoad = std::async(std::launch::async, [schemaPath]() {
        auto schema = std::make_unique<GGPKExp::DatSchema>();
        try {
            schema->Load(schemaPath);
        } catch (const std::exception& e) {
            schema->FailUnexpected(e.what());
        } catch (...) {
            schema->FailUnexpected(nullptr);
        }
        // A load that failed always has a reason for the views to show.
        if (!schema->IsLoaded() && schema->GetError().empty()) schema->FailUnexpected(nullptr);
        return schema;
    });
}

void GGPKExplorer::OnDisable() {
    if (m_uiSettingsDirtyTickMs != 0) {
        m_uiSettingsFile->Save(GGPKExp::UiSettingsToJson(m_uiSettings));
        m_uiSettingsDirtyTickMs = 0;
    }

    m_shortcuts.reset();

    // An open or close in flight finishes first: the archive is closed below.
    if (m_archiveTask.valid()) {
        m_archiveTask.wait();
        m_archiveTask = {};
    }

    // Nobody can be asked any more.
    if (m_ContentPanel.HasUnsavedEdits())
        PluginLog(ctx(), "Warning", "GGPKExplorer: unsaved changes in %s are dropped", m_ContentPanel.ShownPath().c_str());

    // Every job is cancelled and joined, written files are saved, then the archive closes.
    StopBackgroundJobs();
    GGPKExp::FileDialogs::Shared().SetOnRefused(nullptr);
    if (m_Manager.HasPendingWrites()) {
        std::string error;
        if (!m_Manager.FlushWrites(&error))
            PluginLog(ctx(), "Error", "GGPKExplorer: saving the replaced files failed: %s", error.c_str());
    }
    DropArchiveViews();
    m_Manager.Close();
    m_Tree.Clear();
    m_StatusBar.ClearMessage();

    m_quickJump.reset();
    m_bookmarkMgr.reset();
    m_extractDialog.reset();
    m_saveAsExporter.reset();

    // A schema load in flight finishes here; the next OnEnable adopts its result.
    if (m_datSchemaLoad.valid()) {
        m_datSchemaLoad.wait();
    }
    // The viewers outlive the runner (the plugin object is kept while it is off). DropArchiveViews
    // cleared them, so none of their tasks is waited for any more.
    m_ContentPanel.SetTaskRunner(nullptr);
    m_taskRunner.reset();

    PluginLog(ctx(), "Info", "GGPKExplorer disabled");
}

bool GGPKExplorer::AnyJobRunning() const {
    return (m_extractDialog && m_extractDialog->IsExtractRunning())
        || (m_saveAsExporter && m_saveAsExporter->IsRunning())
        || m_ContentSearcher.IsRunning()
        || m_ContentPanel.IsDatReferenceScanRunning();   // the DAT viewer's Find references
}

// Cancels and joins every job that reads the archive or walks the tree. The DAT viewer's
// reference scan and row decode stop with ContentPanel::Clear (DropArchiveViews). A save to disk
// is waited for, never cut short. The model view's texture reader is only cancelled (see "Archive
// lifecycle" in GGPKExplorer.h).
void GGPKExplorer::StopBackgroundJobs() {
    GGPKExp::FileDialogs::Shared().Close();
    if (m_quickJump) m_quickJump->Stop();
    m_FileSearcher.CancelAndJoin();
    m_ContentSearcher.CancelAndJoin();
    if (m_extractDialog) m_extractDialog->JoinExtractThread();
    if (m_saveAsExporter) m_saveAsExporter->CancelAndJoin();
    if (m_saveFuture.valid()) TakeSaveResult(m_saveFuture.get());
}

// Nothing on screen names a file, a record or a node of the archive any more.
void GGPKExplorer::DropArchiveViews() {
    m_SearchDialog.DiscardPending();
    if (m_extractDialog) {
        m_extractDialog->PollJob();
        m_extractDialog->CloseExtractOptions();
    }
    if (m_saveAsExporter) m_saveAsExporter->PollJob();
    m_ContentPanel.Clear();
    m_ResultsPanel.Clear();
    m_TreePanel.ClearSelection();
    m_NavBar.Clear();
    m_requests.Clear();
    m_shownFileChanged = false;
    m_flush.Reset();
    m_SelectedFilePath.clear();
    m_SelectedIsDirectory = false;
    m_StatusBar.fileCount = 0;
    m_StatusBar.dirCount = 0;
    m_StatusBar.totalSize = 0;
    m_StatusBar.selectedName.clear();
    m_StatusBar.selectedSize = -1;
}

// Closes the archive and, for Load and F5, opens m_GgpkPath: on a thread, because listing the
// files, making the tree's nodes and freeing the old ones takes seconds. RenderMainContent shows
// the spinner until FinishArchiveTask. The old archive is gone before the new one is read, so two
// are never in memory at once.
void GGPKExplorer::CloseArchive(bool openAgain) {
    StopBackgroundJobs();
    DropArchiveViews();
    if (openAgain && !m_OodleInitialized) {
        m_OodleInitialized = GGPKExp::GGPKManager::InitOodle();
        if (m_OodleInitialized) PluginLog(ctx(), "Info", "GGPKExplorer: Oodle initialized");
    }

    m_openError.clear();
    m_archiveOpens = openAgain;
    // The task holds the last pointer to the old file tree, so its nodes are freed there too.
    auto work = [this, path = openAgain ? m_GgpkPath : std::string(), old = m_Manager.GetTree()]() mutable {
        try {
            m_Manager.Close();
            old.reset();
            return path.empty() ? GGPKExp::Result<void>::Ok() : m_Manager.Open(path);
        } catch (...) {   // Open reports its own errors
            return GGPKExp::Result<void>::Fail("not enough memory to open the archive");
        }
    };
    m_Tree.Clear();
    m_archiveTask = std::async(std::launch::async, std::move(work));
}

void GGPKExplorer::FinishArchiveTask(const GGPKExp::Result<void>& opened) {
    if (!m_archiveOpens) return;   // it was only closed
    if (!opened) {
        m_openError = opened.error;
        PluginLog(ctx(), "Error", "GGPKExplorer: failed to open: %s", m_openError.c_str());
        return;
    }
    const char* mode = (m_Manager.GetMode() == GGPKExp::SourceMode::StandaloneGGPK) ? "GGPK" : "Bundles";
    PluginLog(ctx(), "Info", "GGPKExplorer: opened %s (mode: %s)", m_GgpkPath.c_str(), mode);

    m_Tree.BuildFromManager(m_Manager);
    if (ctx()->D3DDevice)
        m_ContentPanel.SetD3DDevice(static_cast<ID3D11Device*>(ctx()->D3DDevice));
    m_StatusBar.fileCount = m_Tree.GetFileCount();
    m_StatusBar.dirCount = m_Tree.GetDirCount();
    m_StatusBar.totalSize = m_Tree.GetTotalSize();
}

void GGPKExplorer::TickJobs() {
    if (m_archiveTask.valid()) return;   // no job runs, and m_Manager is the task's

    m_SearchDialog.PollJobs();
    m_extractDialog->PollJob();
    m_saveAsExporter->PollJob();

    if (m_saveFuture.valid() && m_saveFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        TakeSaveResult(m_saveFuture.get());

    // The program sends clicks of its own while it trades: a dialog above the game would catch
    // them. Its answer reads, writes or extracts files of the archive, which would hold this thread
    // until a save to disk that runs has ended: it is taken after that, and before the next one.
    if (auto& dialogs = GGPKExp::FileDialogs::Shared(); dialogs.IsOpen())
        dialogs.Poll(ctx()->Game.IsHostAutomationActive(), !m_flush.Running());

    // Files written into the archive's buffer go to disk as soon as no job runs any more (a
    // replace writes, the others read what is being rewritten).
    if (m_Manager.HasPendingWrites() && m_flush.ShouldStart(true, m_Manager.WriteCount(), AnyJobRunning())) {
        m_flush.Started(m_Manager.WriteCount());
        m_saveFuture = std::async(std::launch::async, [this]() -> std::string {
            std::string error;
            try {
                if (!m_Manager.FlushWrites(&error) && error.empty())
                    error = "unknown error";
            } catch (const std::exception& ex) {
                error = ex.what();
            } catch (...) {
                error = "unknown error";
            }
            return error;
        });
    }
}

void GGPKExplorer::TakeSaveResult(std::string error) {
    if (!error.empty()) {
        PluginLog(ctx(), "Error", "GGPKExplorer: saving the replaced files failed: %s", error.c_str());
        m_requests.AskAgain();   // a waiting Unload would lose them now
        m_StatusBar.ClearMessage();   // "Saved: ..." is not true yet (RenderSaveFailure says why)
    }
    m_flush.Finished(std::move(error));
}

void GGPKExplorer::NavigateTo(const std::string& path, int line, int row, GGPKExp::NavHistory::Step step) {
    GGPKExp::ShellRequest request;
    request.path = path;
    request.line = line;
    request.row = row;
    request.step = step;
    m_requests.Post(std::move(request));
}

// A link in the shown file: through the index and not the rows of the tree, which hold only the
// folders that are open.
void GGPKExplorer::FollowLink(const std::string& link, int row) {
    for (const std::string& candidate : GGPKExp::LinkCandidates(link, m_ContentPanel.ShownPath())) {
        if (void* node = m_Manager.FindNodeByPath(candidate)) {
            NavigateTo(GGPKExp::GGPKManager::GetFilePath(node), -1, row);
            return;
        }
    }
    m_ContentPanel.ShowLinkNotFound(link);
    m_StatusBar.Fail({ I18n::Key("status_not_found"), { { "path", link } } });
}

GGPKExp::UnsavedWork GGPKExplorer::Unsaved() const {
    return { m_ContentPanel.HasUnsavedEdits(), !m_flush.Error().empty() && m_Manager.HasPendingWrites() };
}

// Runs the pending request unless the user has to answer first (RenderQuestion). False when the
// archive closes now: nothing of the page can be drawn. Called where no ImGui scope is open.
bool GGPKExplorer::RunRequest() {
    using Kind = GGPKExp::ShellRequest::Kind;
    const GGPKExp::ShellRequest* pending = m_requests.Pending();
    if (!pending) return true;
    const GGPKExp::UnsavedWork unsaved = Unsaved();
    if (m_requests.Asking(unsaved, m_ContentPanel.ShownPath())) return true;

    // The archive closes once its jobs have stopped and what they wrote is on disk: TickJobs saves
    // it on the next frames, and a save that fails becomes a question.
    if (pending->kind != Kind::Open) {
        m_ContentSearcher.Cancel();
        m_extractDialog->CancelExtract();
        m_saveAsExporter->Cancel();
        m_ContentPanel.CancelDatReferenceScan();
        // These two only walk the tree, so a save does not wait for them (AnyJobRunning).
        m_FileSearcher.Cancel();
        m_quickJump->Cancel();
        if (AnyJobRunning() || m_FileSearcher.IsRunning() || m_quickJump->IsSearching()
            || (m_Manager.HasPendingWrites() && m_flush.Error().empty())) return true;
    }

    const auto request = m_requests.Next(unsaved, m_ContentPanel.ShownPath());
    if (!request) return true;
    switch (request->kind) {
    case Kind::Open:
        Show(*request);
        return true;
    case Kind::Reload:
        m_GgpkPath = m_Manager.GetOpenedPath();
        CloseArchive(true);
        return false;
    case Kind::Load:
        CloseArchive(true);
        return false;
    case Kind::Unload:
        CloseArchive(false);
        return false;
    }
    return true;
}

void GGPKExplorer::Show(const GGPKExp::ShellRequest& request) {
    if (request.reveal) m_Tree.ExpandTo(request.path);
    const uint32_t row = m_Tree.FindByPath(request.path);
    if (row == UINT32_MAX) {
        m_StatusBar.Fail({ I18n::Key("status_not_found"), { { "path", request.path } } });
        return;
    }
    const GGPKExp::TreeEntry entry = m_Tree.GetFlatList()[row];
    if (request.reveal) {
        m_TreePanel.SetSelectedPath(entry.fullPath);
        m_TreePanel.RevealSelected();
    }
    m_SelectedFilePath = entry.fullPath;
    m_SelectedIsDirectory = entry.isDirectory;
    m_StatusBar.selectedName = entry.name;
    m_StatusBar.selectedSize = entry.fileSize;
    m_NavBar.Arrive(entry.fullPath, request.step);

    if (entry.isDirectory) {
        m_ContentPanel.Clear();
        m_shownFileChanged = false;
        return;
    }
    // A jump inside the file that is open already only scrolls.
    if (entry.fullPath != m_ContentPanel.ShownPath() || m_ContentPanel.LoadFailed()) {
        m_ContentPanel.LoadFile(entry.fullPath, entry.name, entry.fileSize, entry.type, entry.nodePtr);
        m_shownFileChanged = false;
    }
    if (request.line >= 0) m_ContentPanel.ScrollToLine(request.line);
    if (request.row >= 0) m_ContentPanel.ScrollToRow(request.row);
}

void GGPKExplorer::FilesWritten(const std::vector<std::pair<std::string, int64_t>>& files) {
    for (const auto& [path, size] : files) m_Tree.SetFileSize(path, size);
    m_StatusBar.totalSize = m_Tree.GetTotalSize();
    for (const auto& [path, size] : files) {
        if (path == m_SelectedFilePath) m_StatusBar.selectedSize = size;
        if (path != m_ContentPanel.ShownPath()) continue;
        // Edits of the version before stay until the user has decided (RenderQuestion).
        if (m_ContentPanel.HasUnsavedEdits()) m_shownFileChanged = true;
        else m_ContentPanel.ReloadShown();
    }
}

// A question above the content, answered when the user likes: the program's overlays allow no modal
// window, and a popup would be gone with a click beside it.
void GGPKExplorer::RenderQuestion() {
    const GGPKExp::UnsavedWork unsaved = Unsaved();
    if (m_shownFileChanged && !unsaved.openFile) {   // the edits were taken back one by one
        m_shownFileChanged = false;
        m_ContentPanel.ReloadShown();
    }
    const bool asking = m_requests.Asking(unsaved, m_ContentPanel.ShownPath());
    if (!asking && !m_shownFileChanged) return;

    const auto line = [](const std::string& text) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "%s", text.c_str());
        ImGui::PopTextWrapPos();
    };
    const auto button = [](const char* label) {
        const float width = GGPKExp::ButtonWidth(label, 7.0f);
        const float next = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width;
        if (next <= ImGui::GetWindowPos().x + ImGui::GetWindowSize().x - ImGui::GetStyle().WindowPadding.x)
            ImGui::SameLine();
        return ImGui::Button(label, ImVec2(width, 0.0f));
    };
    const auto first = [](const char* label) {
        return ImGui::Button(label, ImVec2(GGPKExp::ButtonWidth(label, 7.0f), 0.0f));
    };

    if (m_shownFileChanged) {
        // Saving now would write the old version over the new one: decided before anything else.
        line(I18n::TrF("changed_in_archive", { { "name", m_StatusBar.selectedName } }));
        if (first(I18n::TrId("changed_reload"))) {
            m_shownFileChanged = false;
            m_ContentPanel.ReloadShown();
        }
        if (button(I18n::TrId("changed_keep"))) m_shownFileChanged = false;
    } else if (unsaved.openFile) {
        line(I18n::TrF("unsaved_body", { { "name", m_StatusBar.selectedName } }));
        if (m_ContentPanel.TextSaveRefused())
            line(I18n::TrF("unsaved_keep_steps", { { "button", I18n::Tr("unsaved_keep") } }));
        if (unsaved.archive && m_requests.Pending()->kind != GGPKExp::ShellRequest::Kind::Open)
            line(I18n::TrF("flush_failed", { { "reason", m_flush.Error() } }));
        // Saved, the request goes on (an import that is only previewed is dropped with it).
        if (first(I18n::TrId("unsaved_save")) && m_ContentPanel.SaveEdits() && m_ContentPanel.HasUnsavedEdits())
            m_requests.Discard();
        if (button(I18n::TrId("unsaved_discard"))) m_requests.Discard();
        if (button(I18n::TrId("unsaved_keep"))) {
            m_requests.Keep();
            m_TreePanel.SetSelectedPath(m_SelectedFilePath);   // back to what is shown
        }
    } else {
        // RenderSaveFailure says why the files are not on disk, and offers another try.
        line(I18n::Tr("flush_question"));
        if (first(I18n::TrId("unsaved_discard"))) m_requests.Discard();
        if (button(I18n::TrId("common_cancel"))) m_requests.Keep();
    }
    ImGui::Separator();
}

// Every frame, also while the tab or the menu is hidden: the jobs go on, nothing is drawn.
void GGPKExplorer::DrawUI() {
    if (HostCompatible()) TickJobs();
}

void GGPKExplorer::RenderMainContent() {
    if (!HostCompatible()) return;
    if (ctx()->ImGuiContext)
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));

    // Without the FontAwesome 6 icons in the host's fonts the DAT viewer labels its buttons with
    // text. Probed here and not in OnEnable, because the atlas is built by now, and again after the
    // host rebuilt it (a language change: every ImFont is new then, with a new FontId).
    ImGuiIO& atlasIo = ImGui::GetIO();
    const unsigned int atlasFontId = atlasIo.Fonts->Fonts.Size > 0 ? atlasIo.Fonts->Fonts[0]->FontId : 0u;
    if (m_fa6Checked && (m_fa6Atlas != atlasIo.Fonts || m_fa6AtlasFontId != atlasFontId))
        m_fa6Checked = false;
    if (!m_fa6Checked) {
        m_fa6Checked = true;
        m_fa6Atlas = atlasIo.Fonts;
        m_fa6AtlasFontId = atlasFontId;
        ImGuiIO& io = ImGui::GetIO();
        m_fa6Available = false;

        // ICON_FA_PEN. Any font may have it: the host merges the icons into its first font, and the
        // last one is the separate monospace font without them.
        const ImWchar fa6Probe = static_cast<ImWchar>(0xf304);
        for (ImFont* f : io.Fonts->Fonts) {
            if (f && f->IsGlyphInFont(fa6Probe)) {
                m_fa6Available = true;
                break;
            }
        }

        if (!m_fa6Available) {
            PluginLog(ctx(), "GGPKExplorer",
                "[warn] FontAwesome6 glyphs not in any loaded font - icons will fall back to text labels");
        }
        m_ContentPanel.SetFA6Available(m_fa6Available);
    }

    PollDatSchema();

    // The archive is being opened or closed: m_Manager is not ours until that is done.
    const auto archiveBusy = [this]() {
        DrawBusyOverlay(I18n::Tr(m_archiveOpens ? I18n::Key("status_loading") : I18n::Key("status_unloading")));
    };
    if (m_archiveTask.valid()) {
        if (m_archiveTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            archiveBusy();
            return;
        }
        FinishArchiveTask(m_archiveTask.get());
    }

    TickJobs();
    if (m_flush.Running()) {   // nothing may read or write the archive meanwhile
        DrawBusyOverlay(I18n::Tr("status_saving"));
        return;
    }

    m_shortcuts->ProcessInput(m_ContentPanel.EditorFocused(), m_SearchDialog.HadFocus());
    // Asked for in the frame before (a search result, a link, a hotkey), before anything is drawn.
    if (!RunRequest()) {
        archiveBusy();
        return;
    }

    RenderToolbar();
    RenderSaveFailure();
    if (m_Manager.IsOpen()) m_NavBar.Render();
    ImGui::Separator();

    const float em = ImGui::GetFontSize();
    const float spacing = ImGui::GetStyle().ItemSpacing.y;
    const float statusBarH = ImGui::GetFrameHeightWithSpacing() + spacing * 2.0f;
    const GGPKExp::PaneHeights heights =
        GGPKExp::SharePage(ImGui::GetContentRegionAvail().y, statusBarH, m_ResultsPanel.GetHeight(),
                           GGPKExp::SearchResultsPanel::HeaderHeight(), ImGui::GetTextLineHeightWithSpacing() * 6.0f);
    {
        const float availWidth = ImGui::GetContentRegionAvail().x;
        const float splitterWidth = 4.0f;
        const float minPane = em * 6.0f;
        const float leftWidth = GGPKExp::TreeWidth(availWidth, splitterWidth, m_SplitterRatio, minPane);
        const float rightWidth = (std::max)(availWidth - leftWidth - splitterWidth, 1.0f);

        ImGui::BeginChild("##LeftPane", ImVec2(leftWidth, heights.panes), ImGuiChildFlags_None);
        m_TreePanel.Render(leftWidth);
        ImGui::EndChild();

        // A click in the tree, before the content is drawn.
        if (!RunRequest()) {
            archiveBusy();
            return;
        }

        ImGui::SameLine(0.0f, 0.0f);

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.3f, 0.3f, 0.3f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.5f, 0.5f, 0.6f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.6f, 0.6f, 0.7f, 1.0f));
        ImGui::Button("##Splitter", ImVec2(splitterWidth, heights.panes));
        ImGui::PopStyleColor(3);

        if (ImGui::IsItemActive() && availWidth > 1.0f) {
            const float dragged = (leftWidth + ImGui::GetIO().MouseDelta.x) / availWidth;
            m_SplitterRatio = GGPKExp::TreeWidth(availWidth, splitterWidth, dragged, minPane) / availWidth;
        }
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }

        ImGui::SameLine(0.0f, 0.0f);

        ImGui::BeginChild("##RightPane", ImVec2(rightWidth, heights.panes), ImGuiChildFlags_Borders);
        RenderContent();
        ImGui::EndChild();
    }

    // The viewers write through their pointers into m_uiSettings: saved once nothing has changed for
    // kSaveDebounceMs. After the content was drawn, so that an edit made in this frame counts.
    if (m_ContentPanel.ConsumeUiSettingsDirty()) m_uiSettingsDirtyTickMs = GetTickCount();
    if (m_uiSettingsDirtyTickMs != 0 && GetTickCount() - m_uiSettingsDirtyTickMs >= kSaveDebounceMs) {
        m_uiSettingsFile->Save(GGPKExp::UiSettingsToJson(m_uiSettings));
        m_uiSettingsDirtyTickMs = 0;
    }

    m_ResultsPanel.Render(heights.results);
    std::vector<GGPKExp::JobProgress> jobs;
    if (auto job = m_extractDialog->Progress()) jobs.push_back(std::move(*job));
    if (auto job = m_saveAsExporter->Progress()) jobs.push_back(std::move(*job));
    if (auto job = m_SearchDialog.ReplaceProgress()) jobs.push_back(std::move(*job));
    GGPKExp::RenderStatusBar(m_StatusBar, jobs);

    HandleContextMenuActions();

    m_SearchDialog.Render();
    const std::string bookmark = m_bookmarkMgr->Render(m_Tree);
    if (!bookmark.empty()) NavigateTo(bookmark);
    m_extractDialog->RenderExtractOptions();
    m_quickJump->Render();
}

// The next item of a row of buttons: beside the last one, or on a new line when the page is too
// narrow for it (a large font, a long translation).
static void NextInRow(float width, float gap = -1.0f) {
    ImGui::SameLine(0.0f, gap);
    if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
}

void GGPKExplorer::RenderToolbar() {
    const float em = ImGui::GetFontSize();

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(I18n::Tr("toolbar_path"));
    ImGui::SameLine();

    const float inputW = std::clamp(ImGui::GetContentRegionAvail().x * 0.5f, em * 9.0f, em * 62.0f);
    char pathBuf[1024];
    std::snprintf(pathBuf, sizeof(pathBuf), "%s", m_GgpkPath.c_str());
    ImGui::SetNextItemWidth(inputW);
    if (ImGui::InputText("##GgpkPath", pathBuf, sizeof(pathBuf))) {
        m_GgpkPath = pathBuf;
    }

    const float browseW = GGPKExp::ButtonWidth("...", 2.0f);
    NextInRow(browseW);
    if (ImGui::Button("...", ImVec2(browseW, 0.0f))) {
        GGPKExp::FileDialogRequest request;
        request.title = GGPKExp::Wide(I18n::Tr("dialog_select_game_file"));
        request.filters = { GGPKExp::DialogFilter(I18n::Tr("dialog_filter_game_files"), L"*.ggpk;_.index.bin"),
                            GGPKExp::DialogFilter(I18n::Tr("dialog_filter_ggpk_files"), L"*.ggpk"),
                            GGPKExp::DialogFilter(I18n::Tr("dialog_filter_index_files"), L"_.index.bin"),
                            GGPKExp::DialogFilter(I18n::Tr("dialog_filter_all_files"), L"*.*") };
        GGPKExp::FileDialogs::Shared().Show(std::move(request), [this](const std::wstring& path) {
            m_GgpkPath = GGPKExp::PathUtils::WideToUtf8(path);
        });
    }

    using Kind = GGPKExp::ShellRequest::Kind;
    const auto button = [](const char* label, float gap = -1.0f, float minEm = 7.5f) {
        const float width = GGPKExp::ButtonWidth(label, minEm);
        NextInRow(width, gap);
        return ImGui::Button(label, ImVec2(width, 0.0f));
    };
    // No "game is running" gate: on patch day the files have to come out of the new build while
    // the client is still up. The library reads without write access (and falls back to read-only
    // when the game holds the files), so the open works; a write then fails with its reason.
    if (button(I18n::TrId("toolbar_load")) && !m_GgpkPath.empty())
        m_requests.Post(GGPKExp::ShellRequest::Archive(Kind::Load));

    if (!m_Manager.IsOpen()) {
        const bool failed = !m_openError.empty();
        const char* text = failed ? I18n::Tr("status_error") : I18n::Tr("status_not_loaded");
        NextInRow(ImGui::CalcTextSize(text).x);
        ImGui::TextColored(failed ? ImVec4(1.0f, 0.3f, 0.3f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled),
                           "%s", text);
        return;
    }

    if (button(I18n::TrId("toolbar_unload"))) m_requests.Post(GGPKExp::ShellRequest::Archive(Kind::Unload));

    const std::string bookmarksLabel = std::string("\xef\x80\xae ") + I18n::TrId("toolbar_bookmarks");
    if (button(bookmarksLabel.c_str(), em, 0.0f)) m_bookmarkMgr->Open();

    // The sort icon, U+F0DC
    if (button("\xef\x83\x9c", -1.0f, 1.75f)) ImGui::OpenPopup("##GGPKSortPopup");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", I18n::Tr("toolbar_sort"));
    }
    if (ImGui::BeginPopup("##GGPKSortPopup")) {
        GGPKExp::SortMode current = m_Tree.GetSortMode();
        auto item = [&](const char* label, GGPKExp::SortMode mode) {
            if (ImGui::MenuItem(label, nullptr, current == mode)) {
                m_Tree.SetSortMode(mode);
                SaveSettings();
            }
        };
        item(I18n::TrId("sort_none"),            GGPKExp::SortMode::None);
        item(I18n::TrId("sort_name"),            GGPKExp::SortMode::Name);
        item(I18n::TrId("sort_size"),            GGPKExp::SortMode::Size);
        item(I18n::TrId("sort_type"),            GGPKExp::SortMode::Type);
        item(I18n::TrId("sort_bookmarks_first"), GGPKExp::SortMode::Bookmarks);
        ImGui::EndPopup();
    }

    // A running extraction or Save As: its Cancel button (its progress bar is in the
    // status bar). The job stops on its own thread; the button goes when it has.
    if (m_extractDialog->IsExtractRunning() && button(I18n::TrId("toolbar_cancel_extract")))
        m_extractDialog->CancelExtract();
    if (m_saveAsExporter->IsRunning() && button(I18n::TrId("toolbar_cancel_save_as")))
        m_saveAsExporter->Cancel();
}

// Written files that are not on disk: why, and another try. They are saved again by themselves
// only when another file is written.
void GGPKExplorer::RenderSaveFailure() {
    if (m_flush.Error().empty() || !m_Manager.HasPendingWrites()) return;
    const char* again = I18n::TrId("flush_retry");
    if (ImGui::Button(again, ImVec2(GGPKExp::ButtonWidth(again, 7.5f), 0.0f))) m_flush.Retry();
    ImGui::SameLine();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s",
                       I18n::TrF("flush_failed", { { "reason", m_flush.Error() } }).c_str());
    ImGui::PopTextWrapPos();
}

void GGPKExplorer::RenderContent() {
    if (m_Manager.IsOpen()) {
        RenderQuestion();
        m_ContentPanel.Render();

        // A link of the file: a table's row reference, a path in a text
        if (!m_ContentPanel.pendingNavigatePath.empty()) {
            const std::string link = std::exchange(m_ContentPanel.pendingNavigatePath, std::string());
            FollowLink(link, std::exchange(m_ContentPanel.pendingNavigateRow, -1));
        }
        return;
    }

    ImGui::PushTextWrapPos(0.0f);
    if (!m_openError.empty()) {
        ImGui::SetCursorPosY(ImGui::GetContentRegionAvail().y * 0.4f);
        ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%s", I18n::Tr("open_failed"));
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "%s", m_openError.c_str());
        ImGui::Spacing();
        ImGui::TextDisabled("%s", I18n::Tr("open_failed_hint"));
    } else {
        const char* msg = I18n::Tr("open_hint");
        const ImVec2 room = ImGui::GetContentRegionAvail();
        const ImVec2 textSize = ImGui::CalcTextSize(msg);
        if (textSize.x < room.x) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (room.x - textSize.x) * 0.5f);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (room.y - textSize.y) * 0.5f);
        ImGui::TextDisabled("%s", msg);
    }
    ImGui::PopTextWrapPos();
}

void GGPKExplorer::DrawSettings() {
    // The whole explorer lives in the plugin's settings tab.
    RenderMainContent();
}

nlohmann::json GGPKExplorer::CurrentSettings() const {
    json j;
    j["splitterRatio"] = m_SplitterRatio;
    j["sortMode"] = static_cast<int>(m_Tree.GetSortMode());
    j["ggpkPath"] = m_GgpkPath;
    j["datEditorPanelWidth"] = m_ContentPanel.GetDatEditorPanelWidth();

    json bookmarks = json::array();
    for (const auto& entry : m_Tree.GetBookmarks())
        bookmarks.push_back({ { "path", entry.path }, { "icon", entry.iconIndex } });
    j["bookmarks"] = std::move(bookmarks);

    json searchState;
    m_SearchDialog.SaveState(searchState);
    j["search"] = std::move(searchState);
    return j;
}

// The host calls this every minute, and the sort menu: an unchanged file is not written.
void GGPKExplorer::SaveSettings() {
    if (!m_settingsFile) return;   // never enabled
    const json settings = CurrentSettings();
    if (m_settingsFile->WorthAnotherLoad(settings)) {
        LoadSettings();            // another program held the file at the start
        return;
    }
    if (!m_settingsFile->Save(settings))
        PluginLog(ctx(), "Error", "GGPKExplorer: could not write %s", m_settingsFile->Path().filename().string().c_str());
    if (m_uiSettingsFile->Save(GGPKExp::UiSettingsToJson(m_uiSettings))) m_uiSettingsDirtyTickMs = 0;
}

void GGPKExplorer::LoadSettings() {
    using Read = GGPKExp::SettingsFile::Read;
    const auto load = [this](std::unique_ptr<GGPKExp::SettingsFile>& file, const wchar_t* name, json& read) {
        file = std::make_unique<GGPKExp::SettingsFile>(DirectoryPath() / "config" / name);
        const Read outcome = file->Load(read);
        const std::string shown = file->Path().filename().string();
        if (outcome == Read::Corrupt)
            PluginLog(ctx(), "Warning", "GGPKExplorer: config/%s is damaged; it is kept as config/%s.corrupt, the defaults are used",
                      shown.c_str(), shown.c_str());
        else if (outcome == Read::Unreadable)
            PluginLog(ctx(), "Warning", "GGPKExplorer: config/%s could not be opened; it is left as it is and read again later",
                      shown.c_str());
        return outcome == Read::Loaded;
    };

    json read;
    if (load(m_settingsFile, L"settings.json", read)) ReadSettings(read);
    m_settingsFile->HoldWhile(CurrentSettings());

    json uiRead;
    if (load(m_uiSettingsFile, L"ui.json", uiRead)) GGPKExp::ReadUiSettings(uiRead, m_uiSettings);
    m_uiSettingsFile->HoldWhile(GGPKExp::UiSettingsToJson(m_uiSettings));
}

// Each value on its own: one of the wrong kind keeps its default and costs no other.
void GGPKExplorer::ReadSettings(const nlohmann::json& j) {
    using GGPKExp::JsonValue;
    m_SplitterRatio = GGPKExp::SavedSplitterRatio(JsonValue(j, "splitterRatio", m_SplitterRatio), m_SplitterRatio);
    m_GgpkPath = JsonValue(j, "ggpkPath", m_GgpkPath);
    m_ContentPanel.SetDatEditorPanelWidth(std::clamp(JsonValue(j, "datEditorPanelWidth", 400.0f), 300.0f, 800.0f));
    m_Tree.SetSortMode(static_cast<GGPKExp::SortMode>(
        GGPKExp::JsonChoice(j, "sortMode", 0, 4, static_cast<int>(m_Tree.GetSortMode()))));

    if (const auto it = j.find("bookmarks"); it != j.end() && it->is_array()) {
        std::vector<GGPKExp::BookmarkEntry> bookmarks;
        for (const auto& b : *it) {
            // Settings files of the first versions hold a bookmark as a plain path.
            GGPKExp::BookmarkEntry entry;
            entry.path = b.is_string() ? b.get<std::string>() : JsonValue(b, "path", std::string());
            entry.iconIndex = GGPKExp::JsonChoice(b, "icon", 0, 9, 0);
            if (!entry.path.empty()) bookmarks.push_back(std::move(entry));
        }
        m_Tree.SetBookmarks(std::move(bookmarks));
    }
    if (const auto it = j.find("search"); it != j.end() && it->is_object()) m_SearchDialog.LoadState(*it);
}

// The archive path the program knows: from the Smoother's own config, else from the general one
// (AppPaths::Config::General, written by Config::saveGeneral).
std::string GGPKExplorer::ReadSmootherGGPKPath() {
    wchar_t exePathBuf[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(NULL, exePathBuf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return {};

    fs::path exeDir = fs::path(exePathBuf).parent_path();

    {
        fs::path smootherCfg = exeDir / "Configs" / "smoother" / "config.json";
        if (fs::exists(smootherCfg)) {
            try {
                std::ifstream file{ smootherCfg };
                if (file.is_open()) {
                    json j = json::parse(file);
                    if (j.contains("ggpkPathPoE2") && j["ggpkPathPoE2"].is_string()) {
                        std::string path = j["ggpkPathPoE2"].get<std::string>();
                        if (!path.empty()) {
                            PluginLog(ctx(), "Info", "GGPKExplorer: found GGPK path from smoother config: %s", path.c_str());
                            return path;
                        }
                    }
                }
            } catch (...) {
                // Ignore parse errors
            }
        }
    }

    {
        fs::path generalCfg = exeDir / "Configs" / "general" / "config.json";
        if (fs::exists(generalCfg)) {
            try {
                std::ifstream file{ generalCfg };
                if (file.is_open()) {
                    json j = json::parse(file);
                    if (j.contains("smootherGGPKPath") && j["smootherGGPKPath"].is_string()) {
                        std::string path = j["smootherGGPKPath"].get<std::string>();
                        if (!path.empty()) {
                            PluginLog(ctx(), "Info", "GGPKExplorer: found GGPK path from general config: %s", path.c_str());
                            return path;
                        }
                    }
                }
            } catch (...) {
                // Ignore parse errors
            }
        }
    }

    return {};
}

void GGPKExplorer::HandleContextMenuActions() {
    const auto taken = [](bool& flag) { return std::exchange(flag, false); };
    // The single-entry actions act on the entry the menu was opened for, the others on the selection.
    const GGPKExp::SelectedEntry target = m_TreePanel.ContextTarget();

    if (taken(m_TreePanel.wantsCopyPath)) {
        ImGui::SetClipboardText(target.path.c_str());
        PluginLog(ctx(), "Info", "GGPKExplorer: copied path: %s", target.path.c_str());
    }
    if (taken(m_TreePanel.wantsCopyName)) {
        const std::string name = target.path.substr(target.path.rfind('/') + 1);
        ImGui::SetClipboardText(name.c_str());
        PluginLog(ctx(), "Info", "GGPKExplorer: copied name: %s", name.c_str());
    }

    const auto selectedPaths = [this]() {
        std::vector<std::string> paths;
        for (auto& entry : m_TreePanel.GetSelection()) paths.push_back(std::move(entry.path));
        return paths;
    };
    if (taken(m_TreePanel.wantsRemoveBookmark)) m_Tree.RemoveBookmarks(selectedPaths());
    if (taken(m_TreePanel.wantsAddBookmark)) m_Tree.SetBookmarks(selectedPaths(), m_TreePanel.bookmarkIconChoice);

    if (taken(m_TreePanel.wantsExtractFile)) m_extractDialog->DoExtractFile(target);
    if (taken(m_TreePanel.wantsReplaceFile)) m_extractDialog->DoReplaceFile(target);
    if (taken(m_TreePanel.wantsExtractSelectedFiles)) m_extractDialog->DoExtractSelected(m_TreePanel.GetSelection());
    if (taken(m_TreePanel.wantsExtractDir)) m_extractDialog->OpenExtractOptions(target.path);
    if (taken(m_TreePanel.wantsSaveAs))
        m_saveAsExporter->SaveSelectionAs(m_TreePanel.saveAsFormat, m_TreePanel.GetSelection());

    if (taken(m_TreePanel.wantsExpandAll)) {
        m_Tree.ExpandSubtree(target.path);
        PluginLog(ctx(), "Info", "GGPKExplorer: expanded all: %s", target.path.c_str());
    }
    if (taken(m_TreePanel.wantsCollapseAll)) {
        m_Tree.CollapseSubtree(target.path);
        PluginLog(ctx(), "Info", "GGPKExplorer: collapsed all: %s", target.path.c_str());
    }

    if (taken(m_TreePanel.wantsSearch)) {
        m_SearchDialog.Open(taken(m_TreePanel.wantsSearchFilesTab) ? GGPKExp::SearchDialog::FindReplace
                                                                   : GGPKExp::SearchDialog::FindFile,
                            m_TreePanel.GetSelection());
    }
}

extern "C" PLUGIN_API PluginSDK::Plugin* CreatePlugin() { return new GGPKExplorer(); }
extern "C" PLUGIN_API void DestroyPlugin(PluginSDK::Plugin* plugin) { delete plugin; }

// Plugin info: the host checks it before CreatePlugin; the publish tool reads it.
POEFIXER_PLUGIN_INFO(
    "GGPKExplorer",
    "GGPK Explorer",
    "1.0.7",
    "POEFixer",
    "Browses the game's content files: searchable file tree, viewers for tables, images, models and audio, and file extraction.")
