#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include "DatImporter.h"
#include "PathUtils.h"
#include "../lib/json.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>

namespace GGPKExp {

namespace {

constexpr const char* kRangeSuffix = "_range";

// The text of a warning is only built while the list still takes it.
template <typename Text>
void Warn(ImportResult& res, Text&& text) {
    if (res.warningCount++ < ImportResult::kMaxWarnings) res.warnings.push_back(text());
}

bool ReadWholeFile(const std::filesystem::path& path, std::string& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return false;
    const std::streamoff size = f.tellg();
    if (size < 0) return false;
    out.resize(static_cast<size_t>(size));
    f.seekg(0);
    return out.empty() || static_cast<bool>(f.read(out.data(), static_cast<std::streamsize>(out.size())));
}

bool IsValidUtf8(const std::string& text) {
    return text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                               static_cast<int>(text.size()), nullptr, 0) > 0;
}

// What a CSV header or a JSON key stands for: a column, or the second half of an interval one.
class ColumnNames {
public:
    struct Target {
        int column = -1;      // -1: no column of the table
        bool isRange = false;
    };

    explicit ColumnNames(const SchemaTable& table) {
        for (size_t c = 0; c < table.columns.size(); ++c)
            m_targets.try_emplace(ColumnLabel(table.columns[c]), Target{ static_cast<int>(c), false });
        for (size_t c = 0; c < table.columns.size(); ++c) {
            if (table.columns[c].isInterval && !table.columns[c].isArray)
                m_targets.try_emplace(ColumnLabel(table.columns[c]) + kRangeSuffix, Target{ static_cast<int>(c), true });
        }
    }

    Target Find(const std::string& name) const {
        const auto it = m_targets.find(name);
        return it == m_targets.end() ? Target{} : it->second;
    }

private:
    std::unordered_map<std::string, Target> m_targets;
};

struct CsvRecords {
    std::vector<std::vector<std::string>> rows;
    bool openQuote = false;   // the file ends inside a quoted field
};

CsvRecords ParseCsv(std::string_view text) {
    CsvRecords csv;
    std::vector<std::string> row;
    std::string field;
    auto endField = [&]() { row.push_back(std::move(field)); field.clear(); };
    auto endRow = [&]() { endField(); csv.rows.push_back(std::move(row)); row.clear(); };

    size_t i = 0;
    while (i < text.size()) {
        const char ch = text[i];
        if (ch == '"' && field.empty()) {
            // A quoted field: everything up to the closing quote, "" is one quote. Exports of
            // plugin 1.0.6 and older doubled the '\r' of a line break inside a cell.
            ++i;
            bool closed = false;
            while (i < text.size()) {
                const size_t stop = (std::min)(text.find_first_of("\"\r", i), text.size());
                field.append(text, i, stop - i);
                i = stop;
                if (i >= text.size()) break;
                if (text[i] == '\r') {
                    if (text.compare(i, 3, "\r\r\n") == 0) ++i;
                    field += '\r';
                    ++i;
                } else if (i + 1 < text.size() && text[i + 1] == '"') {
                    field += '"';
                    i += 2;
                } else {
                    ++i;
                    closed = true;
                    break;
                }
            }
            if (!closed) csv.openQuote = true;
        } else if (ch == ',') {
            endField();
            ++i;
        } else if (ch == '\n') {
            endRow();
            ++i;
        } else if (ch == '\r') {
            ++i;   // the line end is the '\n'
        } else {
            const size_t stop = (std::min)(text.find_first_of(",\r\n", i), text.size());
            field.append(text, i, stop - i);
            i = stop;
        }
    }
    if (!field.empty() || !row.empty()) endRow();
    return csv;
}

CellValue DefaultScalar(ColumnType type) {
    switch (type) {
        case ColumnType::String: return std::string{};
        case ColumnType::Bool:   return false;
        case ColumnType::F32:    return 0.0f;
        case ColumnType::I16:    return int16_t{0};
        case ColumnType::U16:    return uint16_t{0};
        case ColumnType::I32:
        case ColumnType::EnumRow: return int32_t{0};
        case ColumnType::U8:
        case ColumnType::U32:    return uint32_t{0};
        default: return std::monostate{};   // Row, ForeignRow: no row; Array: unknown elements
    }
}

CellValue DefaultValue(const ColumnDef& col) {
    if (col.isArray) return CellArray{};
    return DefaultScalar(col.type);
}

CellValue KeyValue(int64_t row) {
    if (IsNoRow(row)) return std::monostate{};
    return row;
}

bool EqualsNoCase(std::string_view text, std::string_view lower) {
    return std::equal(text.begin(), text.end(), lower.begin(), lower.end(), [](char a, char b) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(a))) == b;
    });
}

// ok = false: `s` is no value of the type, the default is returned.
CellValue CoerceScalarCSV(const std::string& s, ColumnType type, bool& ok) {
    ok = true;
    if (s.empty() || s == "null") return DefaultScalar(type);
    if (type == ColumnType::String) return s;
    if (s == "<null>" && (type == ColumnType::Row || type == ColumnType::ForeignRow || type == ColumnType::Array))
        return std::monostate{};   // how the export writes a cell without a value
    try {
        switch (type) {
            case ColumnType::Bool:
                if (EqualsNoCase(s, "true") || s == "1") return true;
                if (EqualsNoCase(s, "false") || s == "0") return false;
                break;
            case ColumnType::F32: return ParseFloatValue(s);
            case ColumnType::Row: case ColumnType::ForeignRow: {
                int64_t row = 0;
                const auto parsed = std::from_chars(s.data(), s.data() + s.size(), row);
                if (parsed.ec == std::errc{} && parsed.ptr == s.data() + s.size()) return KeyValue(row);
                break;
            }
            case ColumnType::Array: break;
            default: return ParseIntegerValue(type, s);
        }
    } catch (const std::exception&) { /* not a number, or out of the type's range */ }
    ok = false;
    return DefaultScalar(type);
}

// The items of a CSV-exported array (`body`: without the brackets), separated by commas with
// optional spaces behind them; an item may be quoted, "" inside is one quote. An unquoted blank
// item (a trailing comma) is dropped, a quoted empty one is an empty text.
std::vector<std::string> TokenizeCSVArray(std::string_view body) {
    std::vector<std::string> items;
    size_t i = 0;
    while (i <= body.size()) {
        while (i < body.size() && body[i] == ' ') ++i;
        std::string item;
        bool quoted = false;
        while (i < body.size() && body[i] != ',') {
            if (body[i] == '"' && item.empty() && !quoted) {
                quoted = true;
                for (++i; i < body.size(); ++i) {
                    if (body[i] != '"') item += body[i];
                    else if (i + 1 < body.size() && body[i + 1] == '"') { item += '"'; ++i; }
                    else { ++i; break; }
                }
            } else {
                item += body[i++];
            }
        }
        if (quoted || !item.empty()) items.push_back(std::move(item));
        ++i;   // the comma, or past the end
    }
    return items;
}

CellValue CoerceCellCSV(const std::string& s, const ColumnDef& col, bool& ok) {
    if (!col.isArray) return CoerceScalarCSV(s, col.type, ok);

    // "[a, b, c]"; the brackets may be missing.
    ok = true;
    CellArray arr;
    if (s == "null" || s == "<null>") return arr;
    std::string_view body = s;
    if (body.size() >= 2 && body.front() == '[' && body.back() == ']')
        body = body.substr(1, body.size() - 2);

    for (const std::string& item : TokenizeCSVArray(body)) {
        bool itemOk = true;
        arr.items.push_back(CoerceScalarCSV(item, col.type, itemOk));
        ok = ok && itemOk;
    }
    return arr;
}

// One scalar of a JSON file as the reader delivers it.
using JsonScalar = std::variant<std::nullptr_t, bool, int64_t, uint64_t, double, std::string>;

// ok = false: `j` is no value of the type, the default is returned.
CellValue CoerceJsonScalar(const JsonScalar& j, ColumnType type, bool& ok) {
    ok = true;
    if (std::holds_alternative<std::nullptr_t>(j)) return DefaultScalar(type);
    const std::string* text = std::get_if<std::string>(&j);
    const double* fraction = std::get_if<double>(&j);
    // A whole number; one above int64 fits no column.
    const int64_t* number = std::get_if<int64_t>(&j);
    int64_t whole = 0;
    if (const uint64_t* v = std::get_if<uint64_t>(&j); v && *v <= static_cast<uint64_t>(INT64_MAX)) {
        whole = static_cast<int64_t>(*v);
        number = &whole;
    }
    try {
        switch (type) {
            case ColumnType::String:
                if (text) return *text;
                break;
            case ColumnType::Bool:
                if (const bool* v = std::get_if<bool>(&j)) return *v;
                if (number && (*number == 0 || *number == 1)) return *number == 1;
                break;
            case ColumnType::F32:
                if (text) return ParseFloatValue(*text);
                if (number) return static_cast<float>(*number);
                if (fraction && std::abs(*fraction) <= (std::numeric_limits<float>::max)()) return static_cast<float>(*fraction);
                break;
            case ColumnType::Row: case ColumnType::ForeignRow:
                if (number) return KeyValue(*number);
                break;
            case ColumnType::Array: break;
            default:
                if (text) return ParseIntegerValue(type, *text);
                if (number) return ToIntegerValue(type, *number);
                break;
        }
    } catch (const std::exception&) { /* not a number, or out of the type's range */ }
    ok = false;
    return DefaultScalar(type);
}

std::vector<CellValue> DefaultRow(const SchemaTable& table) {
    std::vector<CellValue> row;
    row.reserve(table.columns.size());
    for (const auto& col : table.columns) row.push_back(DefaultValue(col));
    return row;
}

// One coerced value into its place. False: an invalid u8 (fatal, the error is added).
bool Place(ImportResult& res, const SchemaTable& table, ColumnNames::Target target, CellValue value, bool ok,
           std::vector<CellValue>& row, size_t fileRow) {
    const ColumnDef& col = table.columns[static_cast<size_t>(target.column)];
    if (!ok) {
        auto where = [&]() {
            return "Row " + std::to_string(fileRow) + " col '" + ColumnLabel(col) + (target.isRange ? kRangeSuffix : "") + "': ";
        };
        if (col.type == ColumnType::U8) {
            res.errors.push_back(where() + "invalid u8 value");
            return false;
        }
        Warn(res, [&]() { return where() + "coercion failed, used default"; });
    }
    if (target.isRange)
        res.intervalSeconds.insert_or_assign(
            MakeIntervalKey(static_cast<uint32_t>(res.rows.size()), static_cast<uint32_t>(target.column)), std::move(value));
    else
        row[static_cast<size_t>(target.column)] = std::move(value);
    return true;
}

// Rows are known by their number in other tables, so a changed order is worth a word; and a
// "_range" half the file does not hold keeps the open table's value (BuildImportedFile).
void WarnAboutRowsAndHalves(ImportResult& res, const SchemaTable& table, const std::vector<bool>& halfSeen) {
    int64_t last = -1;
    const bool ascending = std::all_of(res.rowIds.begin(), res.rowIds.end(), [&last](int64_t id) {
        if (id < 0) return true;   // a row without a number: a new one
        const bool ok = id > last;
        last = id;
        return ok;
    });
    if (!ascending)
        Warn(res, []() { return std::string("The row numbers are not in ascending order: the rows are written in the "
                                            "file's order, and other tables refer to rows by their number"); });
    for (size_t c = 0; c < table.columns.size(); ++c) {
        const ColumnDef& col = table.columns[c];
        if (!col.isInterval || col.isArray || halfSeen[c]) continue;
        Warn(res, [&]() {
            return "No '" + ColumnLabel(col) + kRangeSuffix + "' in the file: rows of the open table keep their second "
                   "value, new rows get 0";
        });
    }
}

} // namespace

ImportResult DatImporter::ImportCSV(const std::filesystem::path& path, const SchemaTable& table) {
    ImportResult res;
    std::string text;
    if (!ReadWholeFile(path, text)) {
        res.errors.push_back("Cannot open file: " + PathUtils::WideToUtf8(path.native()));
        return res;
    }
    if (!IsValidUtf8(text)) {
        res.errors.push_back("This CSV is not UTF-8. In Excel choose \"CSV UTF-8 (Comma delimited)\" and save it again");
        return res;
    }

    std::string_view body = text;
    if (body.starts_with("\xEF\xBB\xBF")) body.remove_prefix(3);
    const CsvRecords csv = ParseCsv(body);
    if (csv.rows.empty()) {
        res.errors.push_back("Empty file");
        return res;
    }
    if (csv.openQuote) {
        res.errors.push_back("The file ends inside a quoted cell: a closing quote is missing");
        return res;
    }

    // The first column is the row number, whatever its header says.
    const auto& header = csv.rows[0];
    if (header.size() < 2) {
        res.errors.push_back("Header must have at least Row + 1 column");
        return res;
    }

    const ColumnNames names(table);
    std::vector<ColumnNames::Target> targets(header.size());
    std::vector<bool> columnSeen(table.columns.size(), false), halfSeen(table.columns.size(), false);
    for (size_t i = 1; i < header.size(); ++i) {
        targets[i] = names.Find(header[i]);
        if (targets[i].column < 0)
            Warn(res, [&]() { return "Unknown CSV column ignored: " + header[i]; });
        else
            (targets[i].isRange ? halfSeen : columnSeen)[static_cast<size_t>(targets[i].column)] = true;
    }
    for (size_t c = 0; c < table.columns.size(); ++c) {
        if (!columnSeen[c])
            res.errors.push_back("Missing CSV column: '" + ColumnLabel(table.columns[c]) + "'");
    }
    if (!res.errors.empty()) return res;

    const std::vector<CellValue> defaults = DefaultRow(table);
    res.rows.reserve(csv.rows.size() - 1);
    for (size_t r = 1; r < csv.rows.size(); ++r) {
        const auto& record = csv.rows[r];
        // A blank line, or a row a spreadsheet emptied: an exported row always has its number.
        if (std::all_of(record.begin(), record.end(), [](const std::string& f) { return f.empty(); })) continue;
        const size_t fileRow = r - 1;
        if (record.size() != header.size())
            Warn(res, [&]() {
                return "Row " + std::to_string(fileRow) + ": " + std::to_string(record.size()) + " fields, the header has " +
                       std::to_string(header.size());
            });

        int64_t rowId = -1;
        const auto parsed = std::from_chars(record[0].data(), record[0].data() + record[0].size(), rowId);
        if (parsed.ec != std::errc{} || parsed.ptr != record[0].data() + record[0].size()) rowId = -1;

        std::vector<CellValue> row = defaults;   // for columns missing from this record
        for (size_t i = 1; i < record.size() && i < targets.size(); ++i) {
            if (targets[i].column < 0) continue;
            const ColumnDef& col = table.columns[static_cast<size_t>(targets[i].column)];
            bool ok = true;
            CellValue value = targets[i].isRange ? CoerceScalarCSV(record[i], col.type, ok)
                                                 : CoerceCellCSV(record[i], col, ok);
            if (!Place(res, table, targets[i], std::move(value), ok, row, fileRow)) return res;
        }
        res.rows.push_back(std::move(row));
        res.rowIds.push_back(rowId);
    }

    WarnAboutRowsAndHalves(res, table, halfSeen);
    res.valid = true;
    return res;
}

namespace {

// Reads an array of row objects straight into the result: a DOM of a large table costs several
// times the parse. Values that are no value of their column (a nested object, a list in a scalar
// column) are skipped whole and count as one bad value.
class JsonRows : public nlohmann::json_sax<nlohmann::json> {
public:
    JsonRows(const SchemaTable& table, ImportResult& res)
        : m_table(table), m_res(res), m_names(table), m_defaults(DefaultRow(table)),
          m_filled(table.columns.size(), false), m_halfSeen(table.columns.size(), false) {}

    bool null() override { return Scalar(nullptr); }
    bool boolean(bool v) override { return Scalar(v); }
    bool number_integer(number_integer_t v) override { return Scalar(static_cast<int64_t>(v)); }
    bool number_unsigned(number_unsigned_t v) override { return Scalar(static_cast<uint64_t>(v)); }
    bool number_float(number_float_t v, const string_t&) override { return Scalar(static_cast<double>(v)); }
    bool string(string_t& v) override { return Scalar(std::move(v)); }
    bool binary(binary_t&) override { return Skipped(); }   // not in a JSON text

    bool start_object(std::size_t) override {
        if (m_skipping > 0) { ++m_skipping; return true; }
        if (m_place == At::Root) return Fatal("JSON root must be an array of row objects");
        if (m_place != At::Rows) { m_skipping = 1; return true; }
        m_place = At::Row;
        m_row = m_defaults;
        m_rowId = -1;
        m_filled.assign(m_filled.size(), false);
        return true;
    }

    bool key(string_t& v) override {
        if (m_skipping > 0) return true;
        m_isRowId = v == "_rid";
        m_target = m_isRowId ? ColumnNames::Target{} : m_names.Find(v);
        if (!m_isRowId && m_target.column < 0)
            Warn(m_res, [&]() { return "Row " + std::to_string(m_fileRow) + ": unknown key '" + v + "'"; });
        return true;
    }

    bool end_object() override {
        if (m_skipping > 0) return EndSkipped();
        for (size_t c = 0; c < m_table.columns.size(); ++c) {
            if (!m_filled[c])
                Warn(m_res, [&]() {
                    return "Row " + std::to_string(m_fileRow) + ": missing '" + ColumnLabel(m_table.columns[c]) + "', used default";
                });
        }
        m_res.rows.push_back(std::move(m_row));
        m_res.rowIds.push_back(m_rowId);
        ++m_fileRow;
        m_place = At::Rows;
        return true;
    }

    bool start_array(std::size_t) override {
        if (m_skipping > 0) { ++m_skipping; return true; }
        if (m_place == At::Root) { m_place = At::Rows; return true; }
        if (m_place == At::Row && m_target.column >= 0 && !m_target.isRange && Column().isArray) {
            m_place = At::Items;
            m_items = CellArray{};
            m_itemsOk = true;
            m_itemType = Column().type;
            return true;
        }
        m_skipping = 1;
        return true;
    }

    bool end_array() override {
        if (m_skipping > 0) return EndSkipped();
        if (m_place != At::Items) return true;   // the end of the rows
        m_place = At::Row;
        return Put(std::move(m_items), m_itemsOk);
    }

    bool parse_error(std::size_t, const std::string&, const nlohmann::detail::exception& e) override {
        return Fatal(std::string("JSON parse error: ") + e.what());
    }

    const std::vector<bool>& HalfSeen() const { return m_halfSeen; }

private:
    enum class At { Root, Rows, Row, Items };

    const ColumnDef& Column() const { return m_table.columns[static_cast<size_t>(m_target.column)]; }

    bool Fatal(std::string error) {
        m_res.errors.push_back(std::move(error));
        return false;
    }

    bool Scalar(JsonScalar value) {
        if (m_skipping > 0) return true;
        switch (m_place) {
        case At::Root:
            return Fatal("JSON root must be an array of row objects");
        case At::Rows:
            return Skipped();
        case At::Items: {
            bool ok = true;
            m_items.items.push_back(CoerceJsonScalar(value, m_itemType, ok));
            m_itemsOk = m_itemsOk && ok;
            return true;
        }
        case At::Row:
            break;
        }
        if (m_isRowId) {
            if (const int64_t* v = std::get_if<int64_t>(&value)) m_rowId = *v;
            if (const uint64_t* v = std::get_if<uint64_t>(&value); v && *v <= static_cast<uint64_t>(INT64_MAX))
                m_rowId = static_cast<int64_t>(*v);
            return true;
        }
        if (m_target.column < 0) return true;
        const ColumnDef& col = Column();
        if (col.isArray) return Put(CellArray{}, std::holds_alternative<std::nullptr_t>(value));
        bool ok = true;
        CellValue cell = CoerceJsonScalar(value, col.type, ok);
        return Put(std::move(cell), ok);
    }

    // A value with no place of its own: a row that is no object, a bad item, a bad cell.
    bool Skipped() {
        if (m_place == At::Rows) {
            Warn(m_res, [&]() { return "Row " + std::to_string(m_fileRow) + ": not an object, skipped"; });
            ++m_fileRow;
        } else if (m_place == At::Items) {
            m_items.items.push_back(DefaultScalar(m_itemType));
            m_itemsOk = false;
        } else if (m_place == At::Row && m_target.column >= 0) {
            return Put(DefaultValue(Column()), false);
        }
        return true;
    }

    bool EndSkipped() { return --m_skipping > 0 || Skipped(); }

    bool Put(CellValue value, bool ok) {
        (m_target.isRange ? m_halfSeen : m_filled)[static_cast<size_t>(m_target.column)] = true;
        return Place(m_res, m_table, m_target, std::move(value), ok, m_row, m_fileRow);
    }

    const SchemaTable& m_table;
    ImportResult& m_res;
    const ColumnNames m_names;
    const std::vector<CellValue> m_defaults;
    std::vector<bool> m_filled, m_halfSeen;

    At m_place = At::Root;
    int m_skipping = 0;          // open brackets of a value that is skipped
    size_t m_fileRow = 0;
    std::vector<CellValue> m_row;
    int64_t m_rowId = -1;
    bool m_isRowId = false;      // the key read last, and what it stands for
    ColumnNames::Target m_target;
    CellArray m_items;           // the list being read, its items' type, all of them valid
    ColumnType m_itemType = ColumnType::I32;
    bool m_itemsOk = true;
};

} // namespace

ImportResult DatImporter::ImportJSON(const std::filesystem::path& path, const SchemaTable& table) {
    ImportResult res;
    std::string text;
    if (!ReadWholeFile(path, text)) {
        res.errors.push_back("Cannot open file: " + PathUtils::WideToUtf8(path.native()));
        return res;
    }

    JsonRows reader(table, res);
    nlohmann::json::sax_parse(text, &reader);
    if (!res.errors.empty()) return res;

    WarnAboutRowsAndHalves(res, table, reader.HalfSeen());
    res.valid = true;
    return res;
}

namespace {

// Two texts that differ only in the kind of their line breaks: a spreadsheet and older exports
// change those, so such a cell counts as unchanged.
bool SameText(const std::string& a, const std::string& b) {
    size_t i = 0, k = 0;
    auto next = [](const std::string& s, size_t& at) -> int {
        size_t end = at;
        while (end < s.size() && s[end] == '\r') ++end;
        if (end > at && end < s.size() && s[end] == '\n') at = end;
        return at < s.size() ? static_cast<unsigned char>(s[at++]) : -1;
    };
    for (;;) {
        const int ca = next(a, i), cb = next(b, k);
        if (ca != cb) return false;
        if (ca < 0) return true;
    }
}

bool SameValue(const CellValue& a, const CellValue& b) {
    if (a.index() != b.index()) return false;
    if (const auto* text = std::get_if<std::string>(&a)) {
        const std::string& other = std::get<std::string>(b);
        return *text == other || SameText(*text, other);
    }
    if (const auto* number = std::get_if<float>(&a)) {
        const float other = std::get<float>(b);
        return *number == other ? std::signbit(*number) == std::signbit(other) : std::isnan(*number) && std::isnan(other);
    }
    if (const auto* array = std::get_if<CellArray>(&a)) {
        const CellArray& other = std::get<CellArray>(b);
        return std::equal(array->items.begin(), array->items.end(), other.items.begin(), other.items.end(), SameValue);
    }
    if (const auto* v = std::get_if<bool>(&a)) return *v == std::get<bool>(b);
    if (const auto* v = std::get_if<int16_t>(&a)) return *v == std::get<int16_t>(b);
    if (const auto* v = std::get_if<uint16_t>(&a)) return *v == std::get<uint16_t>(b);
    if (const auto* v = std::get_if<int32_t>(&a)) return *v == std::get<int32_t>(b);
    if (const auto* v = std::get_if<uint32_t>(&a)) return *v == std::get<uint32_t>(b);
    if (const auto* v = std::get_if<int64_t>(&a)) return *v == std::get<int64_t>(b);
    return true;   // both std::monostate
}

// Every imported row stands where it stood in the open table.
bool RowsStandInPlace(const DatFile& open, const ImportResult& imported) {
    if (open.rowCount != imported.rows.size()) return false;
    const bool unnumbered = std::all_of(imported.rowIds.begin(), imported.rowIds.end(), [](int64_t id) { return id < 0; });
    if (unnumbered) return true;
    for (size_t r = 0; r < imported.rowIds.size(); ++r)
        if (imported.rowIds[r] != static_cast<int64_t>(r)) return false;
    return true;
}

// The first column of an element type the schema does not know that holds data; -1: none.
int UnknownArrayWithData(const DatFile& open, const SchemaTable& table, const std::vector<uint32_t>& offsets) {
    for (size_t c = 0; c < table.columns.size(); ++c) {
        if (table.columns[c].type != ColumnType::Array) continue;
        for (uint32_t r = 0; r < open.rowCount; ++r) {
            const size_t at = open.fixedOffset + static_cast<size_t>(r) * open.rowLength + offsets[c];
            const uint8_t* count = open.rawData.data() + at;
            if (std::any_of(count, count + 8, [](uint8_t b) { return b != 0; })) return static_cast<int>(c);
        }
    }
    return -1;
}

std::vector<uint8_t> PatchRows(const DatFile& open, const SchemaTable& table, const ImportResult& imported,
                               const std::vector<uint32_t>& offsets) {
    std::vector<DatEdit> edits;
    for (uint32_t r = 0; r < open.rowCount; ++r) {
        for (uint32_t c = 0; c < table.columns.size(); ++c) {
            const ColumnDef& col = table.columns[c];
            if (col.type == ColumnType::Array) continue;
            const CellValue& value = imported.rows[r][c];
            if (!SameValue(value, DecodeCell(open, r, offsets[c], col)))
                edits.push_back({ r, c, value, false });
            if (!col.isInterval || col.isArray) continue;
            const auto half = imported.intervalSeconds.find(MakeIntervalKey(r, c));
            if (half != imported.intervalSeconds.end() &&
                !SameValue(half->second, DecodeIntervalSecond(open, r, offsets[c], col)))
                edits.push_back({ r, c, half->second, true });
        }
    }
    return ApplyEdits(open, table.columns, edits);
}

std::vector<uint8_t> RebuildRows(const DatFile& open, const SchemaTable& table, const ImportResult& imported,
                                 const std::vector<uint32_t>& offsets) {
    std::vector<std::vector<CellValue>> rows = imported.rows;
    IntervalSecondMap seconds = imported.intervalSeconds;
    for (uint32_t r = 0; r < rows.size(); ++r) {
        const int64_t id = r < imported.rowIds.size() ? imported.rowIds[r] : -1;
        if (id < 0 || id >= static_cast<int64_t>(open.rowCount)) continue;   // a new row
        const uint32_t was = static_cast<uint32_t>(id);
        for (uint32_t c = 0; c < table.columns.size(); ++c) {
            const ColumnDef& col = table.columns[c];
            CellValue old = DecodeCell(open, was, offsets[c], col);
            if (SameValue(rows[r][c], old)) rows[r][c] = std::move(old);   // the table's own line breaks
            if (col.isInterval && !col.isArray)
                seconds.try_emplace(MakeIntervalKey(r, c), DecodeIntervalSecond(open, was, offsets[c], col));
        }
    }
    std::vector<uint8_t> bytes = Serialize(rows, table.columns);
    PatchIntervalSecondHalves(bytes, static_cast<uint32_t>(rows.size()), table.columns, seconds);
    return bytes;
}

} // namespace

Result<std::vector<uint8_t>> BuildImportedFile(const DatFile& open, const SchemaTable& table,
                                               const ImportResult& imported) {
    using Built = Result<std::vector<uint8_t>>;
    if (!imported.valid) return Built::Fail("Nothing to import");

    const std::vector<uint32_t> offsets = ColumnOffsets(table.columns);
    const bool hasRows = open.valid && open.rowCount > 0;
    if (hasRows && open.rowLength != offsets.back())
        return Built::Fail(table.name + ": the file has " + std::to_string(open.rowLength) + " bytes per row, the table "
                           "definition " + std::to_string(offsets.back()) + ". The definition does not match this game "
                           "version; wait for the game data update");

    if (hasRows && RowsStandInPlace(open, imported))
        return Built::Ok(PatchRows(open, table, imported, offsets));

    if (hasRows) {
        const int column = UnknownArrayWithData(open, table, offsets);
        if (column >= 0)
            return Built::Fail("Rows were added, removed or moved, and the table definition does not know what column '" +
                               ColumnLabel(table.columns[static_cast<size_t>(column)]) + "' holds: rebuilding the table "
                               "would erase it. Keep the number and the order of the rows");
    }
    return Built::Ok(RebuildRows(open, table, imported, offsets));
}

} // namespace GGPKExp
