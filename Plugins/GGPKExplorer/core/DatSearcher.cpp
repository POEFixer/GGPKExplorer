// No archive access here (FindReferencesToRow, the scan over the archive, is DatReferenceScan.cpp):
// tests/run_tests.bat builds this file with DatParser, DatSchema and SearchQuery alone.
#include "DatSearcher.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <stdexcept>
#include <variant>

namespace GGPKExp {

namespace {

// Lower case, without a ".datc64" / ".dat64" / ".dat" suffix: makes the schema's refTable ("Stats")
// comparable with a name taken from a file ("stats.datc64").
std::string NormalizeTableName(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out += static_cast<char>(std::tolower(c));
    auto stripSuffix = [&](const char* suffix) {
        size_t n = std::strlen(suffix);
        if (out.size() > n &&
            out.compare(out.size() - n, n, suffix) == 0) {
            out.resize(out.size() - n);
        }
    };
    stripSuffix(".datc64");
    stripSuffix(".dat64");
    stripSuffix(".dat");
    return out;
}

// The first scalar text of the row that is neither empty nor null, "" when there is none.
std::string BuildRowPreview(const DatFile& dat,
                            uint32_t rowIdx,
                            const std::vector<ColumnDef>& columns) {
    uint32_t colOff = 0;
    for (const auto& col : columns) {
        if (col.type == ColumnType::String && !col.isArray) {
            CellValue v = DecodeCell(dat, rowIdx, colOff, col);
            if (std::holds_alternative<std::string>(v)) {
                const std::string& s = std::get<std::string>(v);
                if (!s.empty() && s != "null")
                    return s;
            }
        }
        colOff += static_cast<uint32_t>(GetColumnByteSize(col));
    }
    return std::string{};
}

bool ForeignRowEquals(const CellValue& v, uint32_t targetRow) {
    if (std::holds_alternative<int64_t>(v)) {
        int64_t raw = std::get<int64_t>(v);
        if (raw < 0) return false;   // misread bytes: a null key decodes to std::monostate
        return static_cast<uint64_t>(raw) == static_cast<uint64_t>(targetRow);
    }
    return false;
}

// The columns of `table` that are ForeignRow references to the (normalized) target table.
bool FlagReferenceColumns(const SchemaTable& table, const std::string& normTarget,
                          std::vector<bool>* colMatches) {
    bool anyMatch = false;
    if (colMatches) colMatches->assign(table.columns.size(), false);
    for (size_t i = 0; i < table.columns.size(); ++i) {
        const auto& col = table.columns[i];
        if (col.type != ColumnType::ForeignRow) continue;
        if (col.refTable.empty()) continue;
        if (NormalizeTableName(col.refTable) == normTarget) {
            if (colMatches) (*colMatches)[i] = true;
            anyMatch = true;
        }
    }
    return anyMatch;
}

// Calls onCell(row, column index, offset within the row) for every cell of a text column (arrays
// too), row by row.
template <typename OnCell>
void ForEachTextCell(const DatFile& dat, const SchemaTable& table, OnCell&& onCell) {
    const std::vector<uint32_t> offsets = ColumnOffsets(table.columns);
    std::vector<int> texts;
    for (size_t c = 0; c < table.columns.size(); ++c)
        if (table.columns[c].type == ColumnType::String) texts.push_back(static_cast<int>(c));
    for (uint32_t row = 0; row < dat.rowCount; ++row)
        for (int c : texts) onCell(row, c, offsets[static_cast<size_t>(c)]);
}

} // namespace

const SchemaTable* DatSearcher::SearchableTable(const std::string& path, const DatSchema* schema) {
    const SchemaTable* table = schema ? schema->FindTable(ExtractTableName(path)) : nullptr;
    if (!table) return nullptr;
    for (const auto& col : table->columns)
        if (col.type == ColumnType::String) return table;
    return nullptr;
}

std::vector<std::string> DatSearcher::ReferencingTables(const DatSchema& schema, const std::string& targetTable) {
    std::vector<std::string> names;
    const std::string normTarget = NormalizeTableName(targetTable);
    if (normTarget.empty()) return names;
    for (const auto& [name, table] : schema.Tables())
        if (FlagReferenceColumns(table, normTarget, nullptr)) names.push_back(name);
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<DatMatch> DatSearcher::SearchInDat(const std::string& path,
                                                const std::vector<uint8_t>& fileData,
                                                const SearchOptions& opts,
                                                DatSchema* schema) {
    int total = 0;
    return SearchInDat(path, fileData, SearchQuery(opts), schema, total);
}

std::vector<DatMatch> DatSearcher::SearchInDat(const std::string& path,
                                                const std::vector<uint8_t>& fileData,
                                                const SearchQuery& query,
                                                DatSchema* schema,
                                                int& total) {
    total = 0;
    // The schema first: a table it does not know is never parsed.
    const SchemaTable* table = SearchableTable(path, schema);
    if (!table || !query.Valid()) return {};
    DatFile dat = Parse(fileData);
    if (!dat.valid) return {};

    std::vector<DatMatch> matches;
    ForEachTextCell(dat, *table, [&](uint32_t row, int c, uint32_t offset) {
        const ColumnDef& col = table->columns[static_cast<size_t>(c)];
        const CellValue cell = DecodeCell(dat, row, offset, col);

        // One match per cell, an array shown as its joined texts.
        std::string joined;
        const std::string* shown = std::get_if<std::string>(&cell);
        if (shown) {
            if (!query.Matches(*shown)) return;
        } else if (const CellArray* array = std::get_if<CellArray>(&cell)) {
            bool any = false;
            for (const CellValue& item : array->items) {
                const std::string& text = std::get<std::string>(item);
                any = any || query.Matches(text);
                if (&item != &array->items.front()) joined += ", ";
                joined += text;
            }
            if (!any) return;
            shown = &joined;
        } else {
            return;
        }

        ++total;
        if (matches.size() >= kMaxMatchesPerFile) return;
        size_t at = 0, length = 0;
        if (shown->size() > kMaxExcerptChars) {
            try {
                query.ForEachHit(*shown, [&](size_t start, size_t n) { at = start; length = n; return false; });
            } catch (const std::regex_error&) { /* shown from its start */ }
        }
        matches.push_back({ static_cast<int>(row), c, ColumnLabel(col), ExcerptAround(*shown, at, length) });
    });
    return matches;
}

ReplacementPreview DatSearcher::BuildPreview(const std::string& path,
                                              const std::vector<uint8_t>& fileData,
                                              const SearchOptions& opts,
                                              DatSchema* schema) {
    return BuildPreview(path, fileData, SearchQuery(opts), schema);
}

ReplacementPreview DatSearcher::BuildPreview(const std::string& path,
                                              const std::vector<uint8_t>& fileData,
                                              const SearchQuery& query,
                                              DatSchema* schema) {
    ReplacementPreview preview;
    preview.fullPath = path;

    const SchemaTable* table = SearchableTable(path, schema);
    if (!table || !query.ReplacementValid()) return preview;
    DatFile dat = Parse(fileData);
    if (!dat.valid) return preview;

    ForEachTextCell(dat, *table, [&](uint32_t row, int c, uint32_t offset) {
        const ColumnDef& col = table->columns[static_cast<size_t>(c)];
        if (col.isArray) return;
        const CellValue cell = DecodeCell(dat, row, offset, col);
        const std::string* text = std::get_if<std::string>(&cell);
        if (!text) return;
        int count = 0;
        std::string after = query.Replace(*text, count);
        if (count > 0 && after != *text)
            preview.entries.push_back({ static_cast<int>(row), c, ColumnLabel(col), *text, std::move(after) });
    });
    if (!preview.entries.empty() && ColumnOffsets(table->columns).back() != dat.rowLength)
        throw std::runtime_error("the table definition does not match this file, so nothing can be written to it");
    return preview;
}

std::vector<uint8_t> DatSearcher::ApplyReplacements(const std::vector<uint8_t>& fileData,
                                                      const ReplacementPreview& preview,
                                                      DatSchema* schema,
                                                      const std::string& tableName,
                                                      int* applied,
                                                      std::string* why) {
    if (applied) *applied = 0;
    auto unchanged = [&](std::string reason) {
        if (why) *why = std::move(reason);
        return fileData;
    };
    const DatFile dat = Parse(fileData);
    if (!dat.valid) return unchanged(dat.error);
    const SchemaTable* table = schema ? schema->FindTable(tableName) : nullptr;
    if (!table) return unchanged("no schema for " + tableName);
    const std::vector<uint32_t> offsets = ColumnOffsets(table->columns);
    if (offsets.back() != dat.rowLength) return unchanged("the table definition does not match this file");

    std::vector<DatEdit> edits;
    edits.reserve(preview.entries.size());
    for (const auto& entry : preview.entries) {
        if (entry.line < 0 || static_cast<uint32_t>(entry.line) >= dat.rowCount) continue;
        if (entry.columnIndex < 0 || static_cast<size_t>(entry.columnIndex) >= table->columns.size()) continue;
        const uint32_t row = static_cast<uint32_t>(entry.line);
        const uint32_t c = static_cast<uint32_t>(entry.columnIndex);
        const ColumnDef& col = table->columns[c];
        if (col.type != ColumnType::String || col.isArray) continue;
        const CellValue now = DecodeCell(dat, row, offsets[c], col);
        const std::string* text = std::get_if<std::string>(&now);
        if (!text || *text != entry.before) continue;
        edits.push_back({ row, c, entry.after });
    }
    if (edits.empty()) return unchanged("the table no longer holds the texts the preview showed");

    if (applied) *applied = static_cast<int>(edits.size());
    return ApplyEdits(dat, table->columns, edits);
}

std::vector<RowReference> DatSearcher::FindReferencesInDat(const std::string& path,
                                                            const std::vector<uint8_t>& fileData,
                                                            DatSchema* schema,
                                                            const std::string& targetTable,
                                                            uint32_t targetRow) {
    std::vector<RowReference> hits;
    if (!schema) return hits;

    // The schema first: a file whose table cannot refer to the target is never parsed.
    std::string tableName = ExtractTableName(path);
    const SchemaTable* table = schema->FindTable(tableName);
    if (!table) return hits;

    const std::string normTarget = NormalizeTableName(targetTable);
    if (normTarget.empty()) return hits;

    std::vector<bool> colMatches;
    if (!FlagReferenceColumns(*table, normTarget, &colMatches)) return hits;

    DatFile dat = Parse(fileData);
    if (!dat.valid) return hits;

    // A row that refers to the target in two columns is listed twice, once per column.
    const std::vector<uint32_t> offsets = ColumnOffsets(table->columns);
    for (uint32_t rowIdx = 0; rowIdx < dat.rowCount; ++rowIdx) {
        for (size_t i = 0; i < table->columns.size(); ++i) {
            if (!colMatches[i]) continue;
            const auto& col = table->columns[i];
            const CellValue cell = DecodeCell(dat, rowIdx, offsets[i], col);
            bool refers = ForeignRowEquals(cell, targetRow);
            if (const CellArray* array = std::get_if<CellArray>(&cell))
                refers = std::any_of(array->items.begin(), array->items.end(),
                                     [&](const CellValue& item) { return ForeignRowEquals(item, targetRow); });
            if (refers)
                hits.push_back({ path, tableName, ColumnLabel(col), rowIdx, BuildRowPreview(dat, rowIdx, table->columns) });
        }
    }
    return hits;
}

} // namespace GGPKExp
