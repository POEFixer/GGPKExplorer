// Plugins/GGPKExplorer/viewers/DatTableOrder.h
// The row order of a DAT table sorted by one column. Every row gets its sort key once, before the
// sort; the comparator only compares keys (a click on a header sorts up to 60,000 rows on the
// drawing thread). No ImGui.
#pragma once
#include "../core/DatExport.h"
#include "../core/DatParser.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp::DatTableOrder {

struct Key {
    double number = 0.0;
    const std::string* text = nullptr;   // compared instead of `number` in a text column
    int row = 0;
    bool isNull = false;
};

// A cell of a numeric column as the number the table shows (hash columns: the unsigned value).
inline bool Number(const CellValue& value, bool hex, double& out) {
    if (const auto* v = std::get_if<bool>(&value)) out = *v ? 1.0 : 0.0;
    else if (const auto* v16 = std::get_if<int16_t>(&value)) out = hex ? double(static_cast<uint16_t>(*v16)) : double(*v16);
    else if (const auto* u16 = std::get_if<uint16_t>(&value)) out = double(*u16);
    else if (const auto* v32 = std::get_if<int32_t>(&value)) out = hex ? double(static_cast<uint32_t>(*v32)) : double(*v32);
    else if (const auto* u32 = std::get_if<uint32_t>(&value)) out = double(*u32);
    else if (const auto* row = std::get_if<int64_t>(&value)) out = double(*row);
    else if (const auto* f = std::get_if<float>(&value)) out = double(*f);
    else return false;
    return !std::isnan(out);
}

inline bool NumberText(const std::string& text, double& out) {
    const char* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, out);
    return !text.empty() && result.ec == std::errc() && result.ptr == end && std::isfinite(out);
}

// Row numbers in display order. Empty cells come last in both directions. A text column is
// ordered as numbers only when every filled cell is one, so a column always has one order.
inline std::vector<int> Sorted(const std::vector<std::vector<CellValue>>& rows, size_t column,
                               const ColumnDef& def, bool hex, bool ascending) {
    std::vector<Key> keys(rows.size());
    std::vector<std::string> arrayTexts;   // the texts of an array column; `text` points into it

    bool textIsNumbers = !def.isArray && def.type == ColumnType::String;
    for (size_t r = 0; r < rows.size(); ++r) {
        Key& key = keys[r];
        key.row = static_cast<int>(r);
        if (column >= rows[r].size() || std::holds_alternative<std::monostate>(rows[r][column])) {
            key.isNull = true;
            continue;
        }
        const CellValue& value = rows[r][column];
        if (std::holds_alternative<CellArray>(value)) {
            if (arrayTexts.empty()) arrayTexts.resize(rows.size());
            arrayTexts[r] = DatExport::CellToString(value, hex ? &def : nullptr);
            key.text = &arrayTexts[r];
        } else if (const auto* text = std::get_if<std::string>(&value)) {
            key.text = text;
            if (textIsNumbers && !text->empty() && *text != "null") textIsNumbers = NumberText(*text, key.number);
        } else {
            key.isNull = !Number(value, hex, key.number);
        }
    }
    if (textIsNumbers) {
        for (Key& key : keys) {
            if (!key.text) continue;
            key.isNull = key.text->empty() || *key.text == "null";
            key.text = nullptr;
        }
    }

    std::stable_sort(keys.begin(), keys.end(), [ascending](const Key& a, const Key& b) {
        if (a.isNull || b.isNull) return !a.isNull && b.isNull;
        if (a.text && b.text) {
            const int order = a.text->compare(*b.text);
            return ascending ? order < 0 : order > 0;
        }
        if (a.text || b.text) return !a.text;   // never mixed in one column; numbers first
        return ascending ? a.number < b.number : a.number > b.number;
    });

    std::vector<int> order(keys.size());
    for (size_t i = 0; i < keys.size(); ++i) order[i] = keys[i].row;
    return order;
}

} // namespace GGPKExp::DatTableOrder
