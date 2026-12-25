#pragma once
#include "DatParser.h"
#include "DatSchema.h"
#include "../lib/json.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace GGPKExp::DatExport {

// One decoded cell as plain text for the table view: hash columns in hex, floats with four
// decimals, an array as "[a, b]".
std::string CellToString(const CellValue& v, const ColumnDef* col);

// The same with floats in the shortest form that reads back to the same bits (a CSV cell).
std::string CellToExactText(const CellValue& v, const ColumnDef* col);

// One decoded scalar cell as JSON (an array gives null): an integer of a hash column (`isHash`) as
// hex text, a missing value and the text "null" (DecodeCell's form of the null marker) as null.
nlohmann::json CellValueToJson(const CellValue& v, bool isHash);

std::vector<std::vector<CellValue>> DecodeRows(const DatFile& dat, const SchemaTable& table);

// Write decoded rows as CSV / JSON (UTF-8, CRLF line ends). False on a file-open or I/O
// failure (a full disk); a partly written file is removed.
bool WriteCsv(const std::filesystem::path& out, const DatFile& dat,
              const SchemaTable& table, const std::vector<std::vector<CellValue>>& rows);
bool WriteJson(const std::filesystem::path& out, const DatFile& dat,
               const SchemaTable& table, const std::vector<std::vector<CellValue>>& rows);

// The bytes WriteCsv / WriteJson write, from the bytes of a DAT file (Save As converts on a pool of
// threads and writes with its own writers). False sets *err (when non-null); SaveAsExporter counts
// an error that starts with "no schema" as a skipped file, not a failed one.
bool ConvertBytesToCsvBytes(const std::vector<uint8_t>& bytes, const std::string& tableName,
                            const DatSchema& schema, std::vector<uint8_t>& out, std::string* err);
bool ConvertBytesToJsonBytes(const std::vector<uint8_t>& bytes, const std::string& tableName,
                             const DatSchema& schema, std::vector<uint8_t>& out, std::string* err);

} // namespace GGPKExp::DatExport
