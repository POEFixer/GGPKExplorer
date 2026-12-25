#pragma once
#include "SearchTypes.h"
#include "VirtualTree.h"
#include <thread>
#include <mutex>
#include <atomic>

namespace GGPKExp {

/// Find files and folders by name (or path), on one worker thread.
class FileSearcher {
public:
    ~FileSearcher();

    void Start(const SearchOptions& opts, VirtualTree* tree,
               bool searchFiles, bool searchFolders, bool searchByPath = false);
    void Cancel();
    /// Cancel and wait for the worker: before the tree is cleared.
    void CancelAndJoin();
    bool IsRunning() const { return m_running.load(); }
    float GetProgress() const { return m_progress.load(); }

    /// The result of the last Start that ended, cancelled ones included, once (false: none
    /// waiting).
    bool TakeResult(SearchResult& out);

private:
    void WorkerThread(SearchOptions opts, bool searchFiles, bool searchFolders, bool searchByPath);
    void Search(const SearchOptions& opts, bool searchFiles, bool searchFolders, bool searchByPath,
                SearchResult& result);

    std::thread m_worker;
    std::atomic<bool> m_cancel{false};
    std::atomic<bool> m_running{false};
    std::atomic<float> m_progress{0.0f};
    std::mutex m_resultMutex;
    SearchResult m_result;
    bool m_resultReady = false;
    VirtualTree* m_tree = nullptr;  // not owned; it outlives the worker
};

} // namespace GGPKExp
