#pragma once
#include "SearchTypes.h"
#include "VirtualTree.h"
#include "GGPKManager.h"
#include "DatSearcher.h"
#include "DatSchema.h"
#include <functional>
#include <thread>
#include <mutex>
#include <atomic>

namespace GGPK { class FileRecord; }

namespace GGPKExp {

/// Find (and replace) in the contents of the files of a scope, on one worker thread. The
/// files are read through the index's batch reader (grouped by bundle, a few readers) and
/// searched as they arrive; results come in tree order. Both jobs take the same files and the
/// same matches (SearchQuery, SearchScope, FileFilter).
class ContentSearcher {
public:
    ~ContentSearcher();

    /// A new search replaces a running one. False while a job that writes runs (a replace, or its
    /// confirmed previews): it is never cut short by another job, nor started twice over files it
    /// already rewrote (Cancel ends it).
    bool StartFind(const SearchOptions& opts, VirtualTree* tree, GGPKManager* mgr,
                   DatSearcher* datSearcher, DatSchema* schema);

    /// Replace in the files of the scope: text files are rewritten in the archive (pending
    /// until the next flush), .datc64 matches come back as previews to confirm. The outcome
    /// is collected with TakeReplaceOutcome once the job ended. False as StartFind's.
    bool StartReplace(const SearchOptions& opts, VirtualTree* tree, GGPKManager* mgr,
                      DatSearcher* datSearcher, DatSchema* schema);

    /// Writes the confirmed previews into their tables. The outcome as StartReplace's; a table
    /// that was not changed is in writeErrors with the reason. False as StartFind's.
    bool StartApply(std::vector<ReplacementPreview> previews, GGPKManager* mgr,
                    DatSearcher* datSearcher, DatSchema* schema);

    void Cancel();
    /// Cancel and wait for the worker: before the archive closes or the tree is cleared.
    void CancelAndJoin();
    bool IsRunning() const { return m_running.load(); }
    /// The running job writes to the archive (a replace, or its confirmed previews).
    bool IsReplaceRunning() const { return m_running.load() && m_replacing; }
    float GetProgress() const { return m_progress.load(); }

    /// The result of the last StartFind that ended, cancelled ones included, once (false: none
    /// waiting).
    bool TakeResult(SearchResult& out);

    struct ReplaceOutcome {
        std::vector<ReplaceResult> replaced;            // files rewritten (tree order)
        std::vector<ReplacementPreview> datPreviews;    // .datc64 matches to confirm
        std::vector<std::string> writeErrors;           // "<path>: <why>": a match, but not rewritten
        std::string error;                              // the job itself failed
        bool cancelled = false;                         // `replaced` is what was done before
    };
    /// The outcome of the last replace or apply that ended, once (false: none waiting).
    bool TakeReplaceOutcome(ReplaceOutcome& out);

private:
    // One file of the scope: the tree's own path and name strings (stable while the
    // tree lives, which outlives the job) and its record.
    struct ScopeFile {
        const std::string* path = nullptr;
        const std::string* name = nullptr;
        GGPK::FileRecord* record = nullptr;
    };

    bool Launch(bool writes, std::function<void()> work, VirtualTree* tree, GGPKManager* mgr,
                DatSearcher* datSearcher, DatSchema* schema);
    void FindWorker(const SearchOptions& opts);
    void WriteWorker(const std::function<void(ReplaceOutcome&)>& write);
    void Find(const SearchOptions& opts, SearchResult& result);
    void Replace(const SearchOptions& opts, ReplaceOutcome& outcome);
    void Apply(const std::vector<ReplacementPreview>& previews, ReplaceOutcome& outcome);
    std::vector<ScopeFile> CollectFiles(const SearchOptions& opts) const;

    std::thread m_worker;
    std::atomic<bool> m_cancel{false};
    std::atomic<bool> m_running{false};
    std::atomic<float> m_progress{0.0f};
    bool m_replacing = false;   // the job started last writes (drawing thread)
    std::mutex m_resultMutex;
    SearchResult m_result;
    bool m_resultReady = false;
    ReplaceOutcome m_replaceOutcome;
    bool m_replaceOutcomeReady = false;
    // Not owned: GGPKExplorer keeps them alive until the worker is joined.
    VirtualTree* m_tree = nullptr;
    GGPKManager* m_mgr = nullptr;
    DatSearcher* m_datSearcher = nullptr;
    DatSchema* m_schema = nullptr;

    static constexpr int64_t MAX_FILE_SIZE = 50 * 1024 * 1024;   // a larger file is not searched
};

} // namespace GGPKExp
