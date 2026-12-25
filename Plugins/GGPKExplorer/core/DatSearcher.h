#pragma once
#include "SearchTypes.h"
#include "SearchQuery.h"
#include "DatParser.h"
#include "DatSchema.h"
#include <vector>
#include <string>
#include <cstdint>
#include <functional>

namespace GGPKExp {

class GGPKManager;

// One foreign-row reference to a target (table, row).
struct RowReference {
    std::string path;     // the referencing file in the archive
    std::string table;    // its table name (no .datc64 suffix), e.g. "GemEffects"
    std::string column;   // column in the referencing table that holds the foreign row (ColumnLabel)
    uint32_t row = 0;     // referencing row index in `table`
    std::string preview;  // first non-empty string-column value from that row, for display
};

// Stateless: every method may run on several threads at once (the schema is only read).
class DatSearcher {
public:
    // The SearchOptions forms prepare the query themselves; a search over many files prepares one
    // SearchQuery and passes it.
    std::vector<DatMatch> SearchInDat(const std::string& path,
                                       const std::vector<uint8_t>& fileData,
                                       const SearchOptions& opts,
                                       DatSchema* schema);
    // The first kMaxMatchesPerFile matches; `total` counts all of them.
    std::vector<DatMatch> SearchInDat(const std::string& path,
                                       const std::vector<uint8_t>& fileData,
                                       const SearchQuery& query,
                                       DatSchema* schema,
                                       int& total);

    // Every scalar text cell the query changes (arrays are not replaced). Throws when the
    // file could not be rewritten: a table definition of another row length, a pattern too
    // complex for a text (std::regex_error).
    ReplacementPreview BuildPreview(const std::string& path,
                                     const std::vector<uint8_t>& fileData,
                                     const SearchOptions& opts,
                                     DatSchema* schema);
    ReplacementPreview BuildPreview(const std::string& path,
                                     const std::vector<uint8_t>& fileData,
                                     const SearchQuery& query,
                                     DatSchema* schema);

    // The file with the preview's entries written. An entry whose cell is no text column or no
    // longer holds the text the preview showed is skipped: `applied` counts the others, `why`
    // says why when there is none (the bytes are then the input's).
    std::vector<uint8_t> ApplyReplacements(const std::vector<uint8_t>& fileData,
                                            const ReplacementPreview& preview,
                                            DatSchema* schema,
                                            const std::string& tableName,
                                            int* applied = nullptr,
                                            std::string* why = nullptr);

    // The cells of this one file that refer to row `targetRow` of `targetTable` (any letter case,
    // with or without ".datc64"), one per row and column: an array cell counts once.
    // `path` names the file's schema table.
    std::vector<RowReference> FindReferencesInDat(const std::string& path,
                                                   const std::vector<uint8_t>& fileData,
                                                   DatSchema* schema,
                                                   const std::string& targetTable,
                                                   uint32_t targetRow);

    // The schema table of the DAT at `path` when it has a string column (the only ones a search or
    // replace reads), else nullptr: that file never matches and need not be read.
    static const SchemaTable* SearchableTable(const std::string& path, const DatSchema* schema);

    // The lower-case names, sorted, of the tables with a ForeignRow column that refers to
    // `targetTable`: only their files can hold a reference.
    static std::vector<std::string> ReferencingTables(const DatSchema& schema, const std::string& targetTable);
};

// Find references over the archive: reads the tables that can refer to `targetTable` (the base ones
// in data/balance and data; the copies in the language folders repeat every row) through the
// index's batch reader and collects FindReferencesInDat of each in table order.
// `progress(done, total)` runs after each file, one call at a time; `cancel()` is called from several threads at once.
// Once it returns true the results so far are returned.
// Defined in DatReferenceScan.cpp (it reads the archive; DatSearcher.cpp does not).
std::vector<RowReference> FindReferencesToRow(
    GGPKManager* mgr,
    DatSchema* schema,
    const std::string& targetTable,
    uint32_t targetRow,
    std::function<void(size_t currentFileIdx, size_t totalFiles)> progress = {},
    std::function<bool()> cancel = {});

} // namespace GGPKExp
