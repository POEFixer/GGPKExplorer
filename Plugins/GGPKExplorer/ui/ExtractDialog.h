#pragma once
#include "../core/GGPKManager.h"
#include "../core/VirtualTree.h"
#include "../core/ExtractJob.h"
#include "FileDialogs.h"
#include "StatusBar.h"
#include "TreeSelection.h"
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace GGPKExp {

struct ExtractFilter {
    std::string extension;
    int count = 0;
    bool included = true;
};

struct ExtractOptions {
    std::vector<ExtractFilter> filters;
    bool skipLargeFiles = false;
    int64_t maxFileSize = 500;
    int sizeUnit = 0;  // 0=KB, 1=MB, 2=GB
    std::string targetDirPath;
};

/// Handles all extract/replace operations and the Extract Options window. A folder or
/// selection extraction runs as an ExtractJob (core/ExtractJob.h) on its own threads.
class ExtractDialog {
public:
    using LogCallback = std::function<void(const char* category, const char* message)>;
    /// Replace File wrote this file of the archive: its path and new size.
    using ReplacedCallback = std::function<void(const std::string& path, int64_t size)>;

    ~ExtractDialog();

    void SetManager(GGPKManager* mgr) { m_manager = mgr; }
    void SetTree(VirtualTree* tree) { m_tree = tree; }
    void SetStatusBar(StatusBarState* bar) { m_statusBar = bar; }
    void SetLogCallback(LogCallback cb) { m_log = std::move(cb); }
    void SetOnReplaced(ReplacedCallback cb) { m_onReplaced = std::move(cb); }

    void OpenExtractOptions(const std::string& dirPath);
    void RenderExtractOptions();
    /// The archive closes: the window names a folder of it.
    void CloseExtractOptions() { m_showExtractOptions = false; }

    /// A job that ended: its outcome to the status bar and the log. Drawing thread, every frame.
    void PollJob();
    /// The running job, for the status bar.
    std::optional<JobProgress> Progress() const;

    bool IsExtractRunning() const { return m_job && m_job->IsRunning(); }

    /// Ask a running extraction to stop (the Cancel button); it ends on its own thread.
    void CancelExtract() { if (m_job) m_job->Cancel(); }

    /// Cancel a running extraction and wait for it: before the archive closes.
    void JoinExtractThread();

    // Each asks for a file or folder first and goes on when the user has chosen.
    void DoExtractFile(const SelectedEntry& file);
    void DoReplaceFile(const SelectedEntry& file);
    void DoExtractSelected(const std::vector<SelectedEntry>& entries);

private:
    void CollectExtensionStats(const std::string& dirPath);
    void ExtractDirectoryFiltered();
    void WriteFileTo(const std::string& path, const std::wstring& target);
    void ReplaceFileWith(const std::string& path, const std::wstring& source);
    void ChooseOutputFolder(const char* titleKey, FileDialogs::Chosen then);
    void StartJob(std::vector<ExtractJob::Item> items, const std::wstring& outputDir, const char* progressKey);
    void Fail(const char* key, const std::string& name, const std::string& reason);

    // All non-owning, lifetime guaranteed by GGPKExplorer
    GGPKManager* m_manager = nullptr;
    VirtualTree* m_tree = nullptr;
    StatusBarState* m_statusBar = nullptr;
    LogCallback m_log;
    ReplacedCallback m_onReplaced;

    bool m_showExtractOptions = false;
    ExtractOptions m_extractOptions;

    LocText m_progressLabel;
    // The summary of a job that ended, set on its thread and taken by PollJob.
    std::mutex m_endedMutex;
    std::optional<ExtractJob::Summary> m_ended;
    std::unique_ptr<ExtractJob> m_job;   // last: its thread writes m_ended
};

} // namespace GGPKExp
