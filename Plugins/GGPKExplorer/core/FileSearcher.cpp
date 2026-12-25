#include "FileSearcher.h"
#include "SearchQuery.h"
#include <utility>

namespace GGPKExp {

FileSearcher::~FileSearcher() {
    CancelAndJoin();
}

void FileSearcher::Start(const SearchOptions& opts, VirtualTree* tree,
                           bool searchFiles, bool searchFolders, bool searchByPath) {
    CancelAndJoin();

    m_tree = tree;
    m_cancel.store(false);
    m_running.store(true);
    m_progress.store(0.0f);
    {
        std::lock_guard<std::mutex> lock(m_resultMutex);
        m_result = SearchResult{};
        m_resultReady = false;
    }

    try {
        m_worker = std::thread(&FileSearcher::WorkerThread, this, opts, searchFiles, searchFolders, searchByPath);
    } catch (...) {
        std::lock_guard<std::mutex> lock(m_resultMutex);
        m_result.completed = true;
        m_result.error = "could not start the search";
        m_resultReady = true;
        m_running.store(false);
    }
}

void FileSearcher::Cancel() {
    m_cancel.store(true);
}

void FileSearcher::CancelAndJoin() {
    Cancel();
    if (m_worker.joinable()) m_worker.join();
}

bool FileSearcher::TakeResult(SearchResult& out) {
    std::lock_guard<std::mutex> lock(m_resultMutex);
    if (!m_resultReady) return false;
    out = std::exchange(m_result, SearchResult{});
    m_resultReady = false;
    return true;
}

void FileSearcher::WorkerThread(SearchOptions opts, bool searchFiles, bool searchFolders, bool searchByPath) {
    SearchResult result;
    try {
        Search(opts, searchFiles, searchFolders, searchByPath, result);
    } catch (const std::exception& ex) {
        result = SearchResult{};
        result.completed = true;
        result.error = ex.what();
    } catch (...) {
        result = SearchResult{};
        result.completed = true;
        result.error = "unknown error";
    }
    {
        std::lock_guard<std::mutex> lock(m_resultMutex);
        m_result = std::move(result);
        m_resultReady = true;
    }
    m_running.store(false);
}

void FileSearcher::Search(const SearchOptions& opts, bool searchFiles, bool searchFolders, bool searchByPath,
                          SearchResult& result) {
    result.completed = true;
    if (!m_tree || opts.query.empty()) return;

    const SearchQuery query(opts);
    if (!query.Valid()) {
        result.error = query.Error();
        return;
    }
    const FileFilter filter(opts.filters);
    const SearchScope scope(opts);

    // The walk itself costs next to nothing beside the names it compares, so a selection is
    // counted first.
    size_t total = 0;
    if (opts.scopePaths.empty()) {
        total = static_cast<size_t>(m_tree->GetFileCount()) + m_tree->GetDirCount();
    } else {
        for (const std::string& root : scope.Roots())
            m_tree->Walk(root, [&total](const FileEntry&) { ++total; });
    }

    size_t visited = 0;
    auto visit = [&](const FileEntry& entry) {
        if ((++visited & 0x3FF) == 0) {
            if (m_cancel.load(std::memory_order_relaxed)) return false;
            m_progress.store(static_cast<float>(visited) / static_cast<float>(total), std::memory_order_relaxed);
        }
        if (entry.isDirectory ? !searchFolders : !searchFiles || !filter.Matches(entry.name)) return true;
        if (!opts.scopePaths.empty() && !scope.Contains(entry.fullPath)) return true;
        if (!query.Matches(entry.name) && !(searchByPath && query.Matches(entry.fullPath))) return true;

        ++result.totalMatches;
        if (result.fileMatches.size() >= kMaxPathMatches) {
            result.truncated = true;
            return true;
        }
        const int64_t size = entry.Size();
        result.fileMatches.push_back({ entry.fullPath, entry.name, entry.isDirectory,
                                       size >= 0 ? static_cast<uint64_t>(size) : 0 });
        return true;
    };
    for (const std::string& root : scope.Roots())
        if (!m_tree->Walk(root, visit)) break;

    result.totalFiles = result.totalMatches;
    result.cancelled = m_cancel.load();
    result.completed = !result.cancelled;
}

} // namespace GGPKExp
