#pragma once
#include "../../POEFixer/plugin_sdk/PluginSDK.h"
#include "core/GGPKManager.h"
#include "core/VirtualTree.h"
#include "core/DatSchema.h"
#include "core/SearchTypes.h"
#include "core/FileSearcher.h"
#include "core/ContentSearcher.h"
#include "core/DatSearcher.h"
#include "core/SettingsFile.h"
#include "ui/TreePanel.h"
#include "ui/FlushGate.h"
#include "ui/ShellRequests.h"
#include "ui/StatusBar.h"
#include "ui/ContentPanel.h"
#include "ui/SearchDialog.h"
#include "ui/SearchResultsPanel.h"
#include "ui/NavigationBar.h"
#include "ui/KeyboardShortcuts.h"
#include "ui/QuickJumpDialog.h"
#include "ui/BookmarkManager.h"
#include "ui/ExtractDialog.h"
#include "ui/SaveAsExporter.h"
#include "core/Result.h"
#include "core/AsyncTaskRunner.h"
#include "core/GGPKExplorerSettings.h"
#include <string>
#include <utility>
#include <vector>
#include <memory>
#include <future>
#include <cstdint>

class GGPKExplorer : public PluginSDK::Plugin {
public:
    void OnEnable(bool isGameAttached) override;
    void OnDisable() override;
    void DrawSettings() override;
    void DrawUI() override;
    void SaveSettings() override;
    const char* GetName() const override { return "GGPK Explorer"; }
    bool WantsOverlay() const override { return false; }

private:
    GGPKExp::GGPKManager m_Manager;
    GGPKExp::VirtualTree m_Tree;

    // Every DAT schema loaded (Resources/dat-schema/schema.min.json), newest last, kept until the
    // plugin is destroyed: viewers and workers hold raw pointers into a schema (DatViewer's table, a
    // running search or export), so a reload never frees one in use.
    // Declared before the panels, so it outlives them.
    std::vector<std::unique_ptr<GGPKExp::DatSchema>> m_datSchemas;
    std::future<std::unique_ptr<GGPKExp::DatSchema>> m_datSchemaLoad;   // a load in flight
    uint64_t m_datSchemaRevision = UINT64_MAX;   // the game-data revision of the last attempt

    GGPKExp::TreePanel m_TreePanel;
    GGPKExp::StatusBarState m_StatusBar;
    GGPKExp::ContentPanel m_ContentPanel;
    GGPKExp::FileSearcher m_FileSearcher;
    GGPKExp::ContentSearcher m_ContentSearcher;
    GGPKExp::DatSearcher m_DatSearcher;
    GGPKExp::SearchDialog m_SearchDialog;
    GGPKExp::SearchResultsPanel m_ResultsPanel;
    GGPKExp::NavigationBar m_NavBar;
    std::unique_ptr<GGPKExp::KeyboardShortcuts> m_shortcuts;
    std::unique_ptr<GGPKExp::QuickJumpDialog> m_quickJump;
    std::unique_ptr<GGPKExp::BookmarkManager> m_bookmarkMgr;
    std::unique_ptr<GGPKExp::ExtractDialog> m_extractDialog;
    std::unique_ptr<GGPKExp::SaveAsExporter> m_saveAsExporter;

    float m_SplitterRatio = 0.25f;
    std::string m_GgpkPath;
    std::unique_ptr<GGPKExp::SettingsFile> m_settingsFile;   // config/settings.json
    std::unique_ptr<GGPKExp::SettingsFile> m_uiSettingsFile; // config/ui.json

    // What the user asked for next: posted from anywhere, run by RunRequest.
    GGPKExp::ShellRequestGate m_requests;
    // The shown file was rewritten in the archive while it holds unsaved edits.
    bool m_shownFileChanged = false;

    bool m_OodleInitialized = false;
    // The entry shown: a file in the content panel, or the folder last opened
    std::string m_SelectedFilePath;
    bool m_SelectedIsDirectory = false;

    // Whether the host's fonts have the FontAwesome 6 icons (probed by RenderMainContent)
    bool m_fa6Available = false;
    bool m_fa6Checked = false;
    const void* m_fa6Atlas = nullptr;      // the atlas probed ...
    unsigned int m_fa6AtlasFontId = 0;     // ... and its first font's FontId then

    // The viewers' background work (a table's rows, a skill tree)
    std::unique_ptr<GGPKExp::AsyncTaskRunner> m_taskRunner;

    // Closes and opens the archive on a thread of its own (CloseArchive). While the task is there
    // m_Manager is the task's alone: the drawing thread must not even ask it whether it is open.
    std::future<GGPKExp::Result<void>> m_archiveTask;
    bool m_archiveOpens = false;             // it opens an archive (else it only closes one)
    std::string m_openError;                 // why the last open failed

    // The background save to disk of the files written into the archive's buffer
    GGPKExp::FlushGate m_flush;
    std::future<std::string> m_saveFuture;   // empty on success, else why

    // config/ui.json: the model view and the skill tree read and write it through pointers.
    GGPKExp::GGPKExplorerUiSettings m_uiSettings;

    // GetTickCount of the last change not saved yet, 0 = none
    uint32_t m_uiSettingsDirtyTickMs = 0;
    static constexpr uint32_t kSaveDebounceMs = 500;

    void RenderMainContent();
    GGPKExp::DatSchema* CurrentDatSchema();
    void PollDatSchema();
    void UseDatSchema(GGPKExp::DatSchema* schema);
    void LoadSettings();
    void ReadSettings(const nlohmann::json& j);
    nlohmann::json CurrentSettings() const;
    std::string ReadSmootherGGPKPath();

    // Archive lifecycle. Every background job (extraction, Save As, searches and replaces, the
    // DAT viewer's reference scan, Quick Jump's search, the save to disk) holds records of the
    // index or nodes of the tree: StopBackgroundJobs cancels and joins them all before the
    // archive closes.
    // One reader is cancelled, not joined, and no job AnyJobRunning counts: the model view's
    // texture reader (MeshMaterial). Its read in flight may overlap a save to disk: it holds the
    // index's storage lock while it reads through the index, and a save never touches the
    // streamed bundles it reads otherwise. GGPKManager::Close waits for it.
    void CloseArchive(bool openAgain);
    void FinishArchiveTask(const GGPKExp::Result<void>& opened);
    void StopBackgroundJobs();
    void DropArchiveViews();
    bool AnyJobRunning() const;

    // Upkeep that must go on while the tab or the menu is hidden: outcomes of jobs, the answer of
    // a file dialog, the save to disk. Draws nothing.
    void TickJobs();
    void TakeSaveResult(std::string error);

    void NavigateTo(const std::string& path, int line = -1, int row = -1,
                    GGPKExp::NavHistory::Step step = GGPKExp::NavHistory::Step::Visit);
    void FollowLink(const std::string& link, int row);
    GGPKExp::UnsavedWork Unsaved() const;
    bool RunRequest();
    void Show(const GGPKExp::ShellRequest& request);
    // Files of the archive have new content: sizes, and the shown file if it is one of them.
    void FilesWritten(const std::vector<std::pair<std::string, int64_t>>& files);
    void RenderQuestion();

    void RegisterShortcuts();
    void OpenSearchHere(GGPKExp::SearchDialog::Tab tab);
    void RenderToolbar();
    void RenderSaveFailure();
    void RenderContent();
    void HandleContextMenuActions();
};
