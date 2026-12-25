#include "DatExport.h"
#include <charconv>
#include <cstdio>
#include <fstream>
#include <string_view>
#include <unordered_map>

namespace GGPKExp::DatExport {

namespace {

std::string HexText(uint32_t value, int digits) {
    char b[16];
    snprintf(b, sizeof(b), "0x%0*X", digits, value);
    return b;
}

// The hex text of a hash column's integer; "" for a value that is no integer.
std::string HashText(const CellValue& val) {
    if (const auto* v = std::get_if<int16_t>(&val))  return HexText(static_cast<uint16_t>(*v), 4);
    if (const auto* v = std::get_if<uint16_t>(&val)) return HexText(*v, 4);
    if (const auto* v = std::get_if<int32_t>(&val))  return HexText(static_cast<uint32_t>(*v), 8);
    if (const auto* v = std::get_if<uint32_t>(&val)) return HexText(*v, 8);
    return {};
}

std::string FloatText(float value, bool exact) {
    char buf[64];
    if (!exact) {
        snprintf(buf, sizeof(buf), "%.4f", value);
        return buf;
    }
    const auto written = std::to_chars(buf, buf + sizeof(buf), value);
    return std::string(buf, written.ptr);
}

std::string CellText(const CellValue& val, const ColumnDef* col, bool exactFloats) {
    if (std::holds_alternative<std::monostate>(val)) return "<null>";
    if (const auto* v = std::get_if<bool>(&val)) return *v ? "true" : "false";
    if (col && col->isHash) {
        std::string hex = HashText(val);
        if (!hex.empty()) return hex;
    }
    if (const auto* v = std::get_if<int16_t>(&val))  return std::to_string(*v);
    if (const auto* v = std::get_if<uint16_t>(&val)) return std::to_string(*v);
    if (const auto* v = std::get_if<int32_t>(&val))  return std::to_string(*v);
    if (const auto* v = std::get_if<uint32_t>(&val)) return std::to_string(*v);
    if (const auto* v = std::get_if<int64_t>(&val))  return std::to_string(*v);
    if (const auto* v = std::get_if<float>(&val)) return FloatText(*v, exactFloats);
    if (const auto* v = std::get_if<std::string>(&val)) return *v;
    if (const auto* arr = std::get_if<CellArray>(&val)) {
        std::string out = "[";
        for (size_t i = 0; i < arr->items.size(); ++i) {
            if (i > 0) out += ", ";
            out += CellText(arr->items[i], col, exactFloats);
        }
        out += "]";
        return out;
    }
    return "";
}

void AppendQuoted(std::string& out, const std::string& text) {
    out += '"';
    for (char ch : text) {
        if (ch == '"') out += '"';
        out += ch;
    }
    out += '"';
}

// One CSV field, quoted when its text needs it.
void AppendCsvField(std::string& out, const std::string& text) {
    if (text.find_first_of(",\"\r\n") != std::string::npos)
        AppendQuoted(out, text);
    else
        out += text;
}

// An array cell: [a, b, c]. A text item is quoted when reading the list back would cut it,
// drop it (empty) or trim it.
std::string CsvArrayText(const CellArray& arr, const ColumnDef& col) {
    std::string out = "[";
    for (size_t i = 0; i < arr.items.size(); ++i) {
        if (i > 0) out += ", ";
        const std::string item = CellToExactText(arr.items[i], &col);
        const bool quote = std::holds_alternative<std::string>(arr.items[i]) &&
            (item.empty() || item.front() == ' ' || item.back() == ' ' ||
             item.find_first_of(",\"[]") != std::string::npos);
        if (quote) AppendQuoted(out, item);
        else out += item;
    }
    out += "]";
    return out;
}

// The file WriteCsv writes. Record ends are "\r\n"; the text of a cell is kept byte for byte.
std::string CsvText(const DatFile& dat, const SchemaTable& table,
                    const std::vector<std::vector<CellValue>>& rows) {
    const std::vector<uint32_t> offsets = ColumnOffsets(table.columns);
    std::string out = "Row";
    for (const auto& col : table.columns) {
        const std::string label = ColumnLabel(col);
        out += ',';
        AppendCsvField(out, label);
        if (col.isInterval && !col.isArray) {
            out += ',';
            AppendCsvField(out, label + "_range");
        }
    }
    out += "\r\n";

    for (size_t r = 0; r < rows.size(); ++r) {
        out += std::to_string(r);
        const auto& row = rows[r];
        for (size_t c = 0; c < table.columns.size(); ++c) {
            const auto& col = table.columns[c];
            out += ',';
            if (c < row.size()) {
                const CellArray* arr = std::get_if<CellArray>(&row[c]);
                AppendCsvField(out, arr ? CsvArrayText(*arr, col) : CellToExactText(row[c], &col));
            }
            if (col.isInterval && !col.isArray) {
                out += ',';
                AppendCsvField(out, CellToExactText(
                    DecodeIntervalSecond(dat, static_cast<uint32_t>(r), offsets[c], col), &col));
            }
        }
        out += "\r\n";
    }
    return out;
}

template <typename T>
void AppendNumber(std::string& out, T value) {
    char buf[24];
    out.append(buf, std::to_chars(buf, buf + sizeof(buf), value).ptr);
}

// A cell as nlohmann prints it (CellValueToJson(...).dump()); integers without the detour.
void AppendJsonScalar(std::string& out, const CellValue& val, bool isHash) {
    if (!isHash) {
        if (const auto* v = std::get_if<int32_t>(&val))  { AppendNumber(out, *v); return; }
        if (const auto* v = std::get_if<uint32_t>(&val)) { AppendNumber(out, *v); return; }
        if (const auto* v = std::get_if<int64_t>(&val))  { AppendNumber(out, *v); return; }
    }
    if (std::holds_alternative<std::monostate>(val)) { out += "null"; return; }
    if (const auto* v = std::get_if<bool>(&val)) { out += *v ? "true" : "false"; return; }
    // Invalid UTF-8 (a text cut by an editor) becomes U+FFFD instead of an exception.
    out += CellValueToJson(val, isHash).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

// The file WriteJson writes: an array of one object per row as nlohmann's dump(2) prints it,
// with CRLF line ends. The rows are printed directly; a DOM of them costs several times more.
std::string JsonText(const DatFile& dat, const SchemaTable& table,
                     const std::vector<std::vector<CellValue>>& rows) {
    if (rows.empty()) return "[]";

    // The keys of a row object in order. A key two columns share keeps its first place and
    // gets the last one's value, as in an object.
    struct Key { std::string text; size_t column; bool second; };
    std::vector<Key> keys;
    std::unordered_map<std::string, size_t> places;
    auto addKey = [&](const std::string& name, size_t column, bool second) {
        const auto [place, isNew] = places.try_emplace(name, keys.size());
        if (isNew) keys.push_back({ nlohmann::json(name).dump(), column, second });
        else { keys[place->second].column = column; keys[place->second].second = second; }
    };
    for (size_t c = 0; c < table.columns.size(); ++c) {
        const std::string label = ColumnLabel(table.columns[c]);
        addKey(label, c, false);
        if (table.columns[c].isInterval && !table.columns[c].isArray) addKey(label + "_range", c, true);
    }

    const std::vector<uint32_t> offsets = ColumnOffsets(table.columns);
    std::string out = "[";
    for (size_t r = 0; r < rows.size(); ++r) {
        out += r == 0 ? "\r\n  {\r\n    \"_rid\": " : ",\r\n  {\r\n    \"_rid\": ";
        AppendNumber(out, r);
        const auto& row = rows[r];
        for (const Key& key : keys) {
            const auto& col = table.columns[key.column];
            out += ",\r\n    ";
            out += key.text;
            out += ": ";
            if (key.second) {
                AppendJsonScalar(out, DecodeIntervalSecond(dat, static_cast<uint32_t>(r), offsets[key.column], col),
                                 col.isHash);
            } else if (key.column >= row.size()) {
                out += "null";
            } else if (const CellArray* arr = std::get_if<CellArray>(&row[key.column])) {
                out += "[";
                for (size_t i = 0; i < arr->items.size(); ++i) {
                    out += i == 0 ? "\r\n      " : ",\r\n      ";
                    AppendJsonScalar(out, arr->items[i], col.isHash);
                }
                out += arr->items.empty() ? "]" : "\r\n    ]";
            } else {
                AppendJsonScalar(out, row[key.column], col.isHash);
            }
        }
        out += "\r\n  }";
    }
    out += "\r\n]";
    return out;
}

bool WriteText(const std::filesystem::path& out, const std::string& text) {
    std::ofstream f{out, std::ios::binary};
    if (!f.is_open()) return false;
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    f.close();
    if (!f.fail()) return true;
    std::error_code ec;
    std::filesystem::remove(out, ec);
    return false;
}

using TextOf = std::string (*)(const DatFile&, const SchemaTable&, const std::vector<std::vector<CellValue>>&);

bool ConvertBytes(const std::vector<uint8_t>& bytes, const std::string& tableName, const DatSchema& schema,
                  TextOf textOf, std::vector<uint8_t>& out, std::string* err) {
    DatFile dat = Parse(bytes);
    if (!dat.valid) { if (err) *err = dat.error.empty() ? "parse failed" : dat.error; return false; }
    const SchemaTable* table = schema.FindTable(tableName);
    if (!table) { if (err) *err = "no schema for " + tableName; return false; }
    const std::string text = textOf(dat, *table, DecodeRows(dat, *table));
    out.assign(text.begin(), text.end());
    return true;
}

} // namespace

std::string CellToString(const CellValue& val, const ColumnDef* col) {
    return CellText(val, col, false);
}

std::string CellToExactText(const CellValue& val, const ColumnDef* col) {
    return CellText(val, col, true);
}

nlohmann::json CellValueToJson(const CellValue& val, bool isHash) {
    if (std::holds_alternative<std::monostate>(val)) return nullptr;
    if (const auto* v = std::get_if<bool>(&val)) return *v;
    if (isHash) {
        std::string hex = HashText(val);
        if (!hex.empty()) return hex;
    }
    if (const auto* v = std::get_if<int16_t>(&val))  return *v;
    if (const auto* v = std::get_if<uint16_t>(&val)) return *v;
    if (const auto* v = std::get_if<int32_t>(&val))  return *v;
    if (const auto* v = std::get_if<uint32_t>(&val)) return *v;
    if (const auto* v = std::get_if<int64_t>(&val))  return *v;
    if (const auto* v = std::get_if<float>(&val)) return *v;
    if (const auto* v = std::get_if<std::string>(&val))
        return (*v == "null") ? nlohmann::json(nullptr) : nlohmann::json(*v);
    return nullptr;
}

std::vector<std::vector<CellValue>> DecodeRows(const DatFile& dat, const SchemaTable& table) {
    const std::vector<uint32_t> offsets = ColumnOffsets(table.columns);
    std::vector<std::vector<CellValue>> rows;
    rows.reserve(dat.rowCount);
    for (uint32_t r = 0; r < dat.rowCount; ++r) {
        std::vector<CellValue> row;
        row.reserve(table.columns.size());
        for (size_t c = 0; c < table.columns.size(); ++c)
            row.push_back(DecodeCell(dat, r, offsets[c], table.columns[c]));
        rows.push_back(std::move(row));
    }
    return rows;
}

bool WriteCsv(const std::filesystem::path& out, const DatFile& dat,
              const SchemaTable& table, const std::vector<std::vector<CellValue>>& rows) {
    return WriteText(out, CsvText(dat, table, rows));
}

bool WriteJson(const std::filesystem::path& out, const DatFile& dat,
               const SchemaTable& table, const std::vector<std::vector<CellValue>>& rows) {
    return WriteText(out, JsonText(dat, table, rows));
}

bool ConvertBytesToCsvBytes(const std::vector<uint8_t>& bytes, const std::string& tableName,
                            const DatSchema& schema, std::vector<uint8_t>& out, std::string* err) {
    return ConvertBytes(bytes, tableName, schema, CsvText, out, err);
}

bool ConvertBytesToJsonBytes(const std::vector<uint8_t>& bytes, const std::string& tableName,
                             const DatSchema& schema, std::vector<uint8_t>& out, std::string* err) {
    return ConvertBytes(bytes, tableName, schema, JsonText, out, err);
}

} // namespace GGPKExp::DatExport
