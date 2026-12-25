// Plugins/GGPKExplorer/viewers/CellText.h
// One scalar DAT cell as text and back, for everything that edits a cell: the inline field, the
// side panel and paste. A text is taken only when all of it is a value of the column's type; a
// number that does not fit is refused, never cut to the type's width. No ImGui.
#pragma once
#include "../core/DatParser.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>

namespace GGPKExp::CellText {

struct IntegerRange {
    int64_t min = 0;
    int64_t max = 0;
};

inline bool IsInteger(ColumnType type) {
    switch (type) {
    case ColumnType::U8:
    case ColumnType::I16:
    case ColumnType::U16:
    case ColumnType::I32:
    case ColumnType::U32:
    case ColumnType::EnumRow:
        return true;
    default:
        return false;
    }
}

inline IntegerRange RangeOf(ColumnType type) {
    switch (type) {
    case ColumnType::U8:  return { 0, 255 };
    case ColumnType::I16: return { (std::numeric_limits<int16_t>::min)(), (std::numeric_limits<int16_t>::max)() };
    case ColumnType::U16: return { 0, (std::numeric_limits<uint16_t>::max)() };
    case ColumnType::U32: return { 0, (std::numeric_limits<uint32_t>::max)() };
    default:              return { (std::numeric_limits<int32_t>::min)(), (std::numeric_limits<int32_t>::max)() };
    }
}

// `value` as a cell of an integer column; false when it does not fit the type.
inline bool IntegerCell(ColumnType type, int64_t value, CellValue& out) {
    const IntegerRange range = RangeOf(type);
    if (!IsInteger(type) || value < range.min || value > range.max) return false;
    switch (type) {
    case ColumnType::I16: out = static_cast<int16_t>(value); break;
    case ColumnType::U16: out = static_cast<uint16_t>(value); break;
    case ColumnType::U8:
    case ColumnType::U32: out = static_cast<uint32_t>(value); break;
    default:              out = static_cast<int32_t>(value); break;
    }
    return true;
}

inline std::string_view Trimmed(std::string_view text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

// The whole text as a decimal number, or as a 0x number.
inline bool WholeNumber(std::string_view text, int64_t& value, bool& hex) {
    text = Trimmed(text);
    hex = text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
    if (hex) text.remove_prefix(2);
    if (text.empty() || (hex && text[0] == '-')) return false;
    const char* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value, hex ? 16 : 10);
    return result.ec == std::errc() && result.ptr == end;
}

inline bool ParseInteger(ColumnType type, std::string_view text, CellValue& out) {
    int64_t value = 0;
    bool hex = false;
    if (!IsInteger(type) || !WholeNumber(text, value, hex)) return false;
    // Hash columns show a signed value as its unsigned bits (0xF0000000): take that form back.
    if (hex && type == ColumnType::I16 && value > 0x7FFF && value <= 0xFFFF) value -= 0x10000;
    if (hex && (type == ColumnType::I32 || type == ColumnType::EnumRow) && value > 0x7FFFFFFF && value <= 0xFFFFFFFF)
        value -= 0x100000000;
    return IntegerCell(type, value, out);
}

inline bool ParseFloat(std::string_view text, CellValue& out) {
    text = Trimmed(text);
    float value = 0.0f;
    const char* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    if (text.empty() || result.ec != std::errc() || result.ptr != end || !std::isfinite(value)) return false;
    out = value;
    return true;
}

// A row number; an empty text or a negative number is "no row" (std::monostate, the one null of
// Row and ForeignRow cells).
inline bool ParseRow(std::string_view text, CellValue& out) {
    text = Trimmed(text);
    int64_t value = -1;
    bool hex = false;
    if (!text.empty() && !WholeNumber(text, value, hex)) return false;
    if (value < 0) out = std::monostate{};
    else out = value;
    return true;
}

inline bool ParseBool(std::string_view text, CellValue& out) {
    text = Trimmed(text);
    if (text == "true" || text == "1") { out = true; return true; }
    if (text == "false" || text == "0") { out = false; return true; }
    return false;
}

inline bool Parse(ColumnType type, const std::string& text, CellValue& out) {
    switch (type) {
    case ColumnType::Bool:       return ParseBool(text, out);
    case ColumnType::F32:        return ParseFloat(text, out);
    case ColumnType::String:     out = text; return true;
    case ColumnType::Row:
    case ColumnType::ForeignRow: return ParseRow(text, out);
    default:                     return ParseInteger(type, text, out);
    }
}

// The text an editor starts with. It reads back as exactly the same value (the table shows a
// float rounded to four digits). `hex`: a hash column, shown as the table shows it.
inline std::string EditText(const CellValue& value, bool hex) {
    char buffer[40];
    if (const auto* text = std::get_if<std::string>(&value)) return *text;
    if (const auto* flag = std::get_if<bool>(&value)) return *flag ? "true" : "false";
    if (const auto* number = std::get_if<float>(&value)) {
        const auto result = std::to_chars(buffer, buffer + sizeof(buffer), *number);
        return std::string(buffer, result.ptr);
    }
    if (const auto* row = std::get_if<int64_t>(&value)) return *row < 0 ? std::string() : std::to_string(*row);
    if (const auto* number = std::get_if<int16_t>(&value)) {
        std::snprintf(buffer, sizeof(buffer), hex ? "0x%04X" : "%d", hex ? static_cast<uint16_t>(*number) : *number);
        return buffer;
    }
    if (const auto* number = std::get_if<uint16_t>(&value)) {
        std::snprintf(buffer, sizeof(buffer), hex ? "0x%04X" : "%u", static_cast<unsigned>(*number));
        return buffer;
    }
    if (const auto* number = std::get_if<int32_t>(&value)) {
        std::snprintf(buffer, sizeof(buffer), hex ? "0x%08X" : "%d", *number);
        return buffer;
    }
    if (const auto* number = std::get_if<uint32_t>(&value)) {
        std::snprintf(buffer, sizeof(buffer), hex ? "0x%08X" : "%u", *number);
        return buffer;
    }
    return {};
}

// What a refused text should have been ("Type ...").
inline std::string Expected(ColumnType type) {
    if (IsInteger(type)) {
        const IntegerRange range = RangeOf(type);
        return "a whole number from " + std::to_string(range.min) + " to " + std::to_string(range.max);
    }
    switch (type) {
    case ColumnType::Bool:       return "true or false";
    case ColumnType::F32:        return "a number with a point, for example 0.5";
    case ColumnType::Row:
    case ColumnType::ForeignRow: return "a row number, or nothing for no row";
    default:                     return "a text";
    }
}

} // namespace GGPKExp::CellText
