// FindReferencesToRow (declared in DatSearcher.h): the DAT viewer's "Find references" scan
// over the archive. Kept out of DatSearcher.cpp, which stays free of archive access.
#include "DatSearcher.h"
#include "GGPKManager.h"
#include "ExtractJob.h"
#include "Index.h"
#include <algorithm>
#include <atomic>
#include <iterator>
#include <mutex>

namespace GGPKExp {

std::vector<RowReference> FindReferencesToRow(
    GGPKManager* mgr,
    DatSchema* schema,
    const std::string& targetTable,
    uint32_t targetRow,
    std::function<void(size_t, size_t)> progress,
    std::function<bool()> cancel)
{
    std::vector<RowReference> results;
    if (!mgr || !schema) return results;
    GGPK::Index* index = mgr->GetIndex();
    if (!index) return results;

    std::vector<GGPK::FileRecord*> records;
    const std::vector<std::string> names = DatSearcher::ReferencingTables(*schema, targetTable);
    for (const char* folder : { "data/balance/", "data/" })
        for (const std::string& name : names)
            if (void* record = mgr->FindNodeByPath(folder + name + ".datc64"))
                records.push_back(static_cast<GGPK::FileRecord*>(record));

    const size_t total = records.size();
    if (total == 0) return results;   // also an empty target table: nothing can refer to it

    // The files arrive in bundle order, on several threads: `position` puts the hits back in
    // table order at the end.
    DatSearcher searcher;
    std::atomic<bool> stop{false};
    std::mutex mutex;
    size_t done = 0;
    std::vector<std::pair<size_t, std::vector<RowReference>>> perFile;
    GGPK::ReadFilesOptions options;
    options.workers = ExtractJob::DefaultReadWorkers();
    try {
        index->ReadFiles(records,
            [&](size_t position, GGPK::FileRecord* record, std::vector<uint8_t>&& bytes, const std::string* error) {
                if (cancel && cancel()) {
                    stop.store(true);
                    return;
                }
                std::vector<RowReference> hits;
                if (!error && !bytes.empty())
                    hits = searcher.FindReferencesInDat(record->GetPath(), bytes, schema, targetTable, targetRow);
                std::lock_guard<std::mutex> lock(mutex);
                if (!hits.empty())
                    perFile.emplace_back(position, std::move(hits));
                ++done;
                if (progress) progress(done, total);
            },
            &stop, options);
    } catch (...) {
        // A failed scan returns what it found so far.
    }
    mgr->TrimReadCache();

    std::sort(perFile.begin(), perFile.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& [position, hits] : perFile) {
        (void)position;
        results.insert(results.end(),
                       std::make_move_iterator(hits.begin()),
                       std::make_move_iterator(hits.end()));
    }
    return results;
}

} // namespace GGPKExp
