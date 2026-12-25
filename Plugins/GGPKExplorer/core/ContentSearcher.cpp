#include "ContentSearcher.h"
#include "SearchQuery.h"
#include "TextEncoding.h"
#include "ExtractJob.h"
#include "Index.h"
#include <algorithm>
#include <climits>
#include <cstdint>
#include <utility>

namespace GGPKExp {

namespace {

bool IsDatc64(const std::string& name) {
    static const FileFilter filter("*.datc64");
    return filter.Matches(name);
}

int ClampedCount(uint64_t count) {
    return static_cast<int>((std::min)(count, static_cast<uint64_t>(INT_MAX)));
}

} // namespace

ContentSearcher::~ContentSearcher() {
    CancelAndJoin();
}

bool ContentSearcher::StartFind(const SearchOptions& opts, VirtualTree* tree, GGPKManager* mgr,
                                 DatSearcher* datSearcher, DatSchema* schema) {
    return Launch(false, [this, opts] { FindWorker(opts); }, tree, mgr, datSearcher, schema);
}

bool ContentSearcher::StartReplace(const SearchOptions& opts, VirtualTree* tree, GGPKManager* mgr,
                                    DatSearcher* datSearcher, DatSchema* schema) {
    return Launch(true, [this, opts] { WriteWorker([&](ReplaceOutcome& outcome) { Replace(opts, outcome); }); },
                  tree, mgr, datSearcher, schema);
}

bool ContentSearcher::StartApply(std::vector<ReplacementPreview> previews, GGPKManager* mgr,
                                  DatSearcher* datSearcher, DatSchema* schema) {
    return Launch(true, [this, previews = std::move(previews)] {
        WriteWorker([&](ReplaceOutcome& outcome) { Apply(previews, outcome); });
    }, nullptr, mgr, datSearcher, schema);
}

bool ContentSearcher::Launch(bool writes, std::function<void()> work, VirtualTree* tree, GGPKManager* mgr,
                             DatSearcher* datSearcher, DatSchema* schema) {
    if (IsReplaceRunning()) return false;
    CancelAndJoin();

    m_tree = tree;
    m_mgr = mgr;
    m_datSearcher = datSearcher;
    m_schema = schema;
    m_replacing = writes;
    m_cancel.store(false);
    m_running.store(true);
    m_progress.store(0.0f);
    {
        std::lock_guard<std::mutex> lock(m_resultMutex);
        if (writes) {
            m_replaceOutcome = ReplaceOutcome{};
            m_replaceOutcomeReady = false;
        } else {
            m_result = SearchResult{};
            m_resultReady = false;
        }
    }

    try {
        m_worker = std::thread(std::move(work));
    } catch (...) {
        std::lock_guard<std::mutex> lock(m_resultMutex);
        if (writes) {
            m_replaceOutcome.error = "could not start the replace";
            m_replaceOutcomeReady = true;
        } else {
            m_result.completed = true;
            m_result.error = "could not start the search";
            m_resultReady = true;
        }
        m_running.store(false);
    }
    return true;
}

void ContentSearcher::Cancel() {
    m_cancel.store(true);
}

void ContentSearcher::CancelAndJoin() {
    Cancel();
    if (m_worker.joinable()) m_worker.join();
}

bool ContentSearcher::TakeResult(SearchResult& out) {
    std::lock_guard<std::mutex> lock(m_resultMutex);
    if (!m_resultReady) return false;
    out = std::exchange(m_result, SearchResult{});
    m_resultReady = false;
    return true;
}

bool ContentSearcher::TakeReplaceOutcome(ReplaceOutcome& out) {
    std::lock_guard<std::mutex> lock(m_resultMutex);
    if (!m_replaceOutcomeReady) return false;
    out = std::exchange(m_replaceOutcome, ReplaceOutcome{});
    m_replaceOutcomeReady = false;
    return true;
}

void ContentSearcher::FindWorker(const SearchOptions& opts) {
    SearchResult result;
    try {
        Find(opts, result);
    } catch (const std::exception& ex) {
        result = SearchResult{};
        result.completed = true;
        result.error = ex.what();
    } catch (...) {
        result = SearchResult{};
        result.completed = true;
        result.error = "unknown error";
    }
    if (m_mgr) m_mgr->TrimReadCache();
    {
        std::lock_guard<std::mutex> lock(m_resultMutex);
        m_result = std::move(result);
        m_resultReady = true;
    }
    m_running.store(false);
}

void ContentSearcher::WriteWorker(const std::function<void(ReplaceOutcome&)>& write) {
    ReplaceOutcome outcome;
    try {
        write(outcome);
    } catch (const std::exception& ex) {
        outcome.error = ex.what();
    } catch (...) {
        outcome.error = "unknown error";
    }
    if (m_mgr) m_mgr->TrimReadCache();
    {
        std::lock_guard<std::mutex> lock(m_resultMutex);
        m_replaceOutcome = std::move(outcome);
        m_replaceOutcomeReady = true;
    }
    m_running.store(false);
}

// Whatever is expanded, each file once. The filter picks among the files found in folders; one the
// user selected itself is taken without it. Left out: files over MAX_FILE_SIZE, and tables that can
// never match (no text column, or not in the schema), which would be read for nothing.
std::vector<ContentSearcher::ScopeFile> ContentSearcher::CollectFiles(const SearchOptions& opts) const {
    std::vector<ScopeFile> files;
    const FileFilter filter(opts.filters);
    const SearchScope scope(opts);
    size_t visited = 0;
    for (const std::string& root : scope.Roots()) {
        const bool finished = m_tree->Walk(root, [&](const FileEntry& entry) {
            if ((++visited & 0x3FF) == 0 && m_cancel.load(std::memory_order_relaxed)) return false;
            if (!entry.nodePtr || entry.Size() > MAX_FILE_SIZE) return true;
            if (!filter.Matches(entry.name) && !scope.IsSelected(entry.fullPath)) return true;
            if (!scope.Contains(entry.fullPath)) return true;
            if (IsDatc64(entry.name) && m_datSearcher && m_schema && !DatSearcher::SearchableTable(entry.fullPath, m_schema))
                return true;
            files.push_back({ &entry.fullPath, &entry.name, static_cast<GGPK::FileRecord*>(entry.nodePtr) });
            return true;
        });
        if (!finished) break;
    }
    return files;
}

void ContentSearcher::Find(const SearchOptions& opts, SearchResult& result) {
    result.completed = true;
    GGPK::Index* index = m_mgr ? m_mgr->GetIndex() : nullptr;
    if (!m_tree || !index || opts.query.empty()) return;

    const SearchQuery query(opts);
    if (!query.Valid()) {
        result.error = query.Error();
        return;
    }
    const std::vector<ScopeFile> files = CollectFiles(opts);
    std::vector<GGPK::FileRecord*> records;
    records.reserve(files.size());
    for (const auto& f : files) records.push_back(f.record);

    std::atomic<size_t> done{0};
    std::atomic<size_t> stored{0};   // matches in `found`, at most kMaxMatches
    std::atomic<uint64_t> totalMatches{0}, totalFiles{0};
    std::mutex foundMutex;
    std::vector<std::pair<size_t, FileSearchResult>> found;

    // Read grouped by bundle; each file is searched on the reader that decoded it.
    GGPK::ReadFilesOptions readOptions;
    readOptions.workers = ExtractJob::DefaultReadWorkers();
    const GGPK::ReadFilesResult read = index->ReadFiles(records,
        [&](size_t position, GGPK::FileRecord* /*record*/, std::vector<uint8_t>&& bytes, const std::string* error) {
            if (!error && !bytes.empty()) {
                try {
                    const ScopeFile& f = files[position];
                    FileSearchResult fsr;
                    if (IsDatc64(*f.name) && m_datSearcher && m_schema) {
                        fsr.isDatc64 = true;
                        fsr.datMatches = m_datSearcher->SearchInDat(*f.path, bytes, query, m_schema, fsr.totalMatches);
                    } else {
                        const TextEncoding encoding = DetectEncoding(bytes.data(), bytes.size());
                        fsr.contentMatches = FindInText(DecodeToUtf8(bytes.data(), bytes.size(), encoding), query,
                                                        fsr.totalMatches, &m_cancel);
                    }
                    if (fsr.totalMatches > 0) {
                        totalMatches.fetch_add(static_cast<uint64_t>(fsr.totalMatches));
                        totalFiles.fetch_add(1);
                        const size_t listed = fsr.contentMatches.size() + fsr.datMatches.size();
                        const size_t before = stored.fetch_add(listed);
                        if (before < kMaxMatches) {
                            const size_t room = kMaxMatches - before;
                            if (fsr.contentMatches.size() > room) fsr.contentMatches.resize(room);
                            if (fsr.datMatches.size() > room) fsr.datMatches.resize(room);
                            fsr.fullPath = *f.path;
                            std::lock_guard<std::mutex> lock(foundMutex);
                            found.emplace_back(position, std::move(fsr));
                        }
                    }
                } catch (...) {
                    // One file the search could not handle (memory): the others go on.
                }
            }
            const size_t d = done.fetch_add(1) + 1;
            m_progress.store(static_cast<float>(d) / static_cast<float>(files.size()));
        },
        &m_cancel, readOptions);

    std::sort(found.begin(), found.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    uint64_t listed = 0;
    result.fileResults.reserve(found.size());
    for (auto& entry : found) {
        listed += entry.second.contentMatches.size() + entry.second.datMatches.size();
        result.fileResults.push_back(std::move(entry.second));
    }
    result.totalMatches = ClampedCount(totalMatches);
    result.totalFiles = ClampedCount(totalFiles);
    result.truncated = listed < totalMatches;
    result.cancelled = read.cancelled || m_cancel.load();
    result.completed = !result.cancelled;
}

void ContentSearcher::Replace(const SearchOptions& opts, ReplaceOutcome& outcome) {
    GGPK::Index* index = m_mgr ? m_mgr->GetIndex() : nullptr;
    if (!m_tree || !index || opts.query.empty()) return;

    const SearchQuery query(opts);
    if (!query.ReplacementValid()) {
        outcome.error = query.Error();
        return;
    }
    const std::vector<ScopeFile> files = CollectFiles(opts);
    std::vector<GGPK::FileRecord*> records;
    records.reserve(files.size());
    for (const auto& f : files) records.push_back(f.record);

    size_t done = 0;
    std::vector<std::pair<size_t, ReplaceResult>> replaced;
    std::vector<std::pair<size_t, ReplacementPreview>> previews;
    std::vector<std::pair<size_t, std::string>> writeErrors;

    // A text file: false with `why` when it holds a match but could not be rewritten.
    auto rewrite = [&](size_t position, const std::vector<uint8_t>& data, std::string& why) {
        const TextEncoding encoding = DetectEncoding(data.data(), data.size());
        int count = 0;
        const std::string text = query.Replace(DecodeToUtf8(data.data(), data.size(), encoding), count, &m_cancel);
        if (count == 0) return true;
        if (!IsLosslessText(data.data(), data.size(), encoding)) {
            why = "not a text file";
            return false;
        }
        const std::vector<uint8_t> newData = EncodeFromUtf8(text, encoding, HasBom(data.data(), data.size()));
        if (newData == data) return true;   // replaced by the same text
        if (!m_mgr->WriteFile(files[position].record, newData, &why)) return false;
        replaced.emplace_back(position, ReplaceResult{ *files[position].path, count, static_cast<int64_t>(newData.size()) });
        return true;
    };

    // Sink calls one at a time (serializeSink): the writes go into the archive in bundle
    // order, and the lists need no lock. Decoding still runs on several readers.
    GGPK::ReadFilesOptions readOptions;
    readOptions.workers = ExtractJob::DefaultReadWorkers();
    readOptions.serializeSink = true;
    const GGPK::ReadFilesResult read = index->ReadFiles(records,
        [&](size_t position, GGPK::FileRecord* /*record*/, std::vector<uint8_t>&& data, const std::string* error) {
            const ScopeFile& f = files[position];
            if (!error && !data.empty()) {
                std::string why;
                bool ok = true;
                try {
                    if (IsDatc64(*f.name) && m_datSearcher && m_schema) {
                        auto preview = m_datSearcher->BuildPreview(*f.path, data, query, m_schema);
                        if (!preview.entries.empty())
                            previews.emplace_back(position, std::move(preview));
                    } else {
                        ok = rewrite(position, data, why);
                    }
                } catch (const std::exception& ex) {
                    ok = false;
                    why = ex.what();
                } catch (...) {
                    ok = false;
                    why = "unknown error";
                }
                if (!ok) writeErrors.emplace_back(position, *f.path + ": " + why);
            }
            ++done;
            m_progress.store(static_cast<float>(done) / static_cast<float>(files.size()));
        },
        &m_cancel, readOptions);

    auto inTreeOrder = [](auto& from, auto& to) {
        std::sort(from.begin(), from.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (auto& entry : from) to.push_back(std::move(entry.second));
    };
    inTreeOrder(replaced, outcome.replaced);
    inTreeOrder(previews, outcome.datPreviews);
    inTreeOrder(writeErrors, outcome.writeErrors);
    outcome.cancelled = read.cancelled || m_cancel.load();
}

void ContentSearcher::Apply(const std::vector<ReplacementPreview>& previews, ReplaceOutcome& outcome) {
    for (size_t i = 0; i < previews.size(); ++i) {
        if (m_cancel.load()) {
            outcome.cancelled = true;
            return;
        }
        m_progress.store(static_cast<float>(i) / static_cast<float>(previews.size()));

        const ReplacementPreview& preview = previews[i];
        std::string why;
        try {
            // The file by its path in the index (also inside a folder that is closed in the tree)
            void* const node = m_mgr->FindNodeByPath(preview.fullPath);
            const auto data = m_mgr->ReadFile(node);
            if (!data) {
                why = data.error;
            } else {
                int applied = 0;
                const std::vector<uint8_t> changed = m_datSearcher->ApplyReplacements(
                    data.value, preview, m_schema, ExtractTableName(preview.fullPath), &applied, &why);
                if (applied > 0 && m_mgr->WriteFile(node, changed, &why)) {
                    outcome.replaced.push_back({ preview.fullPath, applied, static_cast<int64_t>(changed.size()) });
                    continue;
                }
            }
        } catch (const std::exception& ex) {
            why = ex.what();
        }
        outcome.writeErrors.push_back(preview.fullPath + ": " + why);
    }
}

} // namespace GGPKExp
