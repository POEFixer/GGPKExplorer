#pragma once
#include "SaveFormat.h"
#include "StatusBar.h"
#include "TreeSelection.h"
#include "../core/ExtractJob.h"
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace GGPKExp {

class GGPKManager;
class VirtualTree;
class DatSchema;

/// "Save As" of the tree: textures as DDS or PNG, tables as JSON or CSV. One file goes to the
/// name the user gives, more files or a folder go below a chosen folder with their archive paths.
/// Runs as an ExtractJob (core/ExtractJob.h).
class SaveAsExporter {
public:
    using LogCallback = std::function<void(const char* category, const char* message)>;

    void SetManager(GGPKManager* m)      { m_manager = m; }
    void SetTree(VirtualTree* t)         { m_tree = t; }
    void SetStatusBar(StatusBarState* s) { m_statusBar = s; }
    void SetSchema(DatSchema* s)         { m_schema = s; }
    void SetLogCallback(LogCallback cb)  { m_log = std::move(cb); }

    /// Asks where to, and starts when the user has chosen.
    void SaveSelectionAs(SaveFormat fmt, const std::vector<SelectedEntry>& selection);

    /// An export that ended: its outcome to the status bar and the log. Drawing thread, every frame.
    void PollJob();
    /// The running export, for the status bar.
    std::optional<JobProgress> Progress() const;

    bool IsRunning() const { return m_job && m_job->IsRunning(); }
    /// Ask a running export to stop (the Cancel button); it ends on its own thread.
    void Cancel()          { if (m_job) m_job->Cancel(); }
    /// Cancel and wait: before the archive closes.
    void CancelAndJoin()   { if (m_job) m_job->CancelAndJoin(); }
    ~SaveAsExporter() { CancelAndJoin(); }

private:
    static const char*    RequiredExt(SaveFormat); // ".datc64" | ".dds"
    static const wchar_t* OutExtW(SaveFormat);     // L".json" | L".csv" | L".dds" | L".png"
    static const char*    FormatName(SaveFormat);  // "JSON" | "CSV" | "DDS" | "PNG"

    std::vector<ExtractJob::Item> CollectTargets(SaveFormat fmt, const std::vector<std::string>& selection) const;
    /// `target`: the file to write for a single file, else the folder.
    void RunExport(SaveFormat fmt, std::vector<ExtractJob::Item> targets, const std::wstring& target, bool singleFile);

    GGPKManager*    m_manager   = nullptr;
    VirtualTree*    m_tree      = nullptr;
    StatusBarState* m_statusBar = nullptr;
    DatSchema*      m_schema    = nullptr;
    LogCallback     m_log;
    const char*     m_format    = "";   // of the running or last export

    // The summary of an export that ended, set on its thread and taken by PollJob.
    std::mutex m_endedMutex;
    std::optional<ExtractJob::Summary> m_ended;
    std::unique_ptr<ExtractJob> m_job;   // last: its thread writes m_ended
};

} // namespace GGPKExp
