#pragma once
#include "../core/SearchTypes.h"
#include "../core/FileTypeDetector.h"
#include "../core/FileSearcher.h"
#include "../core/ContentSearcher.h"
#include "../core/DatSearcher.h"
#include "../core/VirtualTree.h"
#include "../core/GGPKManager.h"
#include "../core/DatSchema.h"
#include "../lib/json.hpp"
#include "FindCursor.h"
#include "ResultRows.h"
#include "StatusBar.h"
#include "TreeSelection.h"
#include "UiText.h"
#include <optional>
#include <string>
#include <vector>
#include <functional>

namespace GGPKExp {

class SearchDialog {
public:
    using ResultCallback = std::function<void(SearchResult result)>;
    /// Files of the archive were rewritten. `stopped`: the job was cancelled before the last one.
    using ReplaceLogCallback = std::function<void(std::vector<ReplaceResult> results, bool stopped)>;
    using LogCallback = std::function<void(const char* category, const char* message)>;
    /// Find Next: open this file at a text line or a table row.
    using NavigateCallback = std::function<void(const std::string& path, int position, bool isRow)>;

    enum Tab { FindFile = 0, FindReplace = 1 };

    void SetTree(VirtualTree* tree) { m_tree = tree; }
    void SetManager(GGPKManager* mgr) { m_mgr = mgr; }
    void SetDatSchema(DatSchema* schema) { m_schema = schema; }
    void SetFileSearcher(FileSearcher* fs) { m_fileSearcher = fs; }
    void SetContentSearcher(ContentSearcher* cs) { m_contentSearcher = cs; }
    void SetDatSearcher(DatSearcher* ds) { m_datSearcher = ds; }
    void SetStatusBar(StatusBarState* bar) { m_statusBar = bar; }

    void SetOnResults(ResultCallback cb) { m_onResults = std::move(cb); }
    void SetOnReplaceLog(ReplaceLogCallback cb) { m_onReplaceLog = std::move(cb); }
    void SetOnNavigate(NavigateCallback cb) { m_onNavigate = std::move(cb); }
    void SetLogCallback(LogCallback cb) { m_log = std::move(cb); }

    void SaveState(nlohmann::json& j) const;
    void LoadState(const nlohmann::json& j);

    /// `scope`: the folders and files to search, empty for the whole archive.
    void Open(Tab tab, const std::vector<SelectedEntry>& scope);
    void Close() { m_isOpen = false; }

    void Render();
    /// The dialog had the keyboard focus in its last frame.
    bool HadFocus() const { return m_hadFocus; }

    /// Takes the results of jobs that ended, also while the dialog is closed or the tab is
    /// hidden. Drawing thread, every frame; draws nothing.
    void PollJobs();
    /// A running replace, for the status bar.
    std::optional<JobProgress> ReplaceProgress() const;

    /// The archive closes (its jobs have stopped): waiting results, a preview to confirm and the
    /// Find Next position name files of it, so they are dropped.
    void DiscardPending();

private:
    static constexpr size_t kHistoryLimit = 10;

    bool m_isOpen = false;
    bool m_hadFocus = false;
    int m_tabToSelect = -1;   // a Tab, on the frame after Open

    // The window grows and shrinks with its content (a progress bar comes and goes) until the
    // user drags its height.
    bool m_firstRender = true;
    bool m_userResizedHeight = false;
    float m_lastWindowWidth = 0.0f;
    float m_lastRenderedHeight = 0.0f;
    float m_contentHeight = 0.0f;

    // All non-owning, lifetime guaranteed by GGPKExplorer
    VirtualTree* m_tree = nullptr;
    GGPKManager* m_mgr = nullptr;
    DatSchema* m_schema = nullptr;
    FileSearcher* m_fileSearcher = nullptr;
    ContentSearcher* m_contentSearcher = nullptr;
    DatSearcher* m_datSearcher = nullptr;
    StatusBarState* m_statusBar = nullptr;

    std::vector<std::string> m_scopePaths;
    std::string m_scopeText;          // the first few of them, for the scope row
    bool m_scopeFilesOnly = false;

    ResultCallback m_onResults;
    ReplaceLogCallback m_onReplaceLog;
    NavigateCallback m_onNavigate;
    LogCallback m_log;

    char m_findFileBuf[256] = {};
    char m_findFileFilterBuf[256] = "*.*";
    bool m_searchFileNames = true;
    bool m_searchFolderNames = true;
    bool m_searchByPath = false;
    bool m_ffMatchWholeWord = false;
    bool m_ffMatchCase = false;
    bool m_ffInSubFolders = true;
    int m_ffSearchMode = 0; // a SearchMode
    std::string m_ffError;   // why the last search did not run

    char m_findContentBuf[256] = {};
    char m_replaceBuf[256] = {};
    int m_filterPresetIndex = 1; // search_preset_text_and_datc64
    char m_customFilterBuf[1024] = {};   // takes the longest preset (kTextAndTableMasks)
    bool m_frMatchWholeWord = false;
    bool m_frMatchCase = false;
    bool m_frInSubFolders = true;
    int m_frSearchMode = 0; // a SearchMode
    std::string m_frError;   // why the last search or replace did not run

    std::vector<std::string> m_searchHistory;
    std::vector<std::string> m_replaceHistory;

    // The content search that runs or ran last: Find Next steps through its matches.
    SearchOptions m_searchOptions;
    uint64_t m_searchWrites = 0;      // files written when it started
    bool m_searchIsFindNext = false;  // started by Find Next: goes to the first match
    FindCursor m_cursor;

    // Table replacements waiting for the user's confirmation; not empty = the preview is open.
    std::vector<ReplacementPreview> m_previewData;
    ResultRows m_previewRows;
    bool m_previewIsNew = false;      // comes to the front once

    // Filter presets: the name is a lang/ key, looked up when drawn. The text ones hold every
    // text and shader type the viewer knows, and the text formats with a viewer of their own.
    static constexpr FileMasks<768> kTextMasks{ "*.ini *.ao *.aoc *.sm", kTextExtensions };
    static constexpr FileMasks<768> kTextAndTableMasks{ "*.ini *.ao *.aoc *.sm *.shader *.datc64", kTextExtensions, kShaderTextExtensions };
    struct FilterPreset { const char* nameKey; const char* value; };
    static constexpr FilterPreset FILTER_PRESETS[] = {
        {I18n::Key("search_preset_all_files"), "*.*"},
        {I18n::Key("search_preset_text_and_datc64"), kTextAndTableMasks.text},
        {I18n::Key("search_preset_text_only"), kTextMasks.text},
        {I18n::Key("search_preset_data_files"), "*.datc64 *.dat"},
        {I18n::Key("search_preset_shaders"), "*.shader *.hlsl *.glsl"},
        {I18n::Key("search_preset_custom"), ""},
    };
    static constexpr int kCustomPreset = 5;

    bool Replacing() const { return m_contentSearcher && m_contentSearcher->IsReplaceRunning(); }
    void Log(const char* category, const std::string& message) const;
    void Say(LocText text) { if (m_statusBar) m_statusBar->Say(std::move(text)); }
    void Fail(const char* key, const std::string& reason);

    void RenderFindFileTab();
    void RenderFindReplaceTab();
    void RenderFilterField(float width);
    void RenderReplacePreview();
    SearchOptions BuildFindFileOptions() const;
    SearchOptions BuildContentOptions() const;
    std::string GetCurrentFilter() const;
    void DoFindFiles();
    void DoFindInFiles(bool forFindNext);
    void DoFindNext();
    void GoToNextMatch();
    void DoReplaceInFiles();
    void TakeOutcome(ContentSearcher::ReplaceOutcome outcome);

    static bool RenderHistoryInput(const char* id, char* buf, int bufSize,
                                   std::vector<std::string>& history, float inputW);
    static void AddToHistoryList(std::vector<std::string>& history, const std::string& entry);
};

} // namespace GGPKExp
