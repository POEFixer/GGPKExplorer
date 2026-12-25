#pragma once
#include "DatParser.h"
#include "DatSchema.h"
#include "Result.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace GGPKExp {

struct ImportResult {
    std::vector<std::vector<CellValue>> rows;
    // The number each row carries in the file (the "Row" column, "_rid"); -1 when it has none.
    std::vector<int64_t> rowIds;
    // Second halves of interval columns keyed by MakeIntervalKey(row, col). A half the file
    // does not hold has no entry (BuildImportedFile keeps the open table's).
    IntervalSecondMap intervalSeconds;
    std::vector<std::string> warnings;  // non-fatal (value coercion, missing key): the first kMaxWarnings
    size_t warningCount = 0;            // all of them
    std::vector<std::string> errors;    // fatal: `rows` must not be used
    bool valid = false;                 // read to the end without an error

    static constexpr size_t kMaxWarnings = 1000;
};

class DatImporter {
public:
    // A CSV of the whole table (UTF-8). Fatal: another encoding, a missing column, an unclosed quote.
    // A bad value is a warning and becomes the column's default, except in a u8 column, where it is
    // fatal: an out-of-range byte must not silently replace game data with zero.
    static ImportResult ImportCSV(const std::filesystem::path& path, const SchemaTable& table);

    // A JSON array of one object per row; bad values as in ImportCSV, a missing key is a warning.
    static ImportResult ImportJSON(const std::filesystem::path& path, const SchemaTable& table);

    // A std::string would be read as a path in the ANSI code page: use PathUtils::FromUtf8.
    static ImportResult ImportCSV(const std::string& path, const SchemaTable& table) = delete;
    static ImportResult ImportJSON(const std::string& path, const SchemaTable& table) = delete;
};

// The bytes of `open` with the imported rows in it.
// Rows that stand where they stood are a patch: only cells whose value differs are written, so
// everything the import cannot express (arrays of an element type the schema does not know, an
// interval half without a "_range" column) and every unchanged byte stay.
// A changed number or order of rows rebuilds the table. That is refused when the open table
// holds data a rebuild would lose, and so is a table whose row length is not the schema's.
Result<std::vector<uint8_t>> BuildImportedFile(const DatFile& open, const SchemaTable& table,
                                               const ImportResult& imported);

} // namespace GGPKExp
