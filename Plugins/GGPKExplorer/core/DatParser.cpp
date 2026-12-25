#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include "DatParser.h"
#include <charconv>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace GGPKExp {

namespace {

constexpr uint64_t kBoundaryMarker = 0xBBBBBBBBBBBBBBBB;
constexpr uint64_t kMaxArrayItems = 100000;   // a larger count is damaged data

template <typename T>
T Load(const uint8_t* p) {
    T v{};
    std::memcpy(&v, p, sizeof(T));
    return v;
}

template <typename T>
void Store(uint8_t* p, T v) {
    std::memcpy(p, &v, sizeof(T));
}

template <typename T>
T ValueOr0(const CellValue& value) {
    const T* v = std::get_if<T>(&value);
    return v ? *v : T{};
}

// "Whole text" of a number: without the spaces and line breaks around it.
std::string_view Trimmed(const std::string& text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return std::string_view(text).substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

// The numbers an integer column holds; throws for a column that holds none.
std::pair<int64_t, int64_t> IntegerRange(ColumnType type) {
    switch (type) {
    case ColumnType::U8:      return {0, 0xFF};
    case ColumnType::I16:     return {-0x8000, 0x7FFF};
    case ColumnType::U16:     return {0, 0xFFFF};
    case ColumnType::I32:
    case ColumnType::EnumRow: return {-0x80000000LL, 0x7FFFFFFFLL};
    case ColumnType::U32:     return {0, 0xFFFFFFFFLL};
    default: throw std::invalid_argument("the column holds no integers");
    }
}

// The value of a fixed-width type stored at `p` (GetTypeSize(type) bytes). A key is the first
// of its 8-byte halves; the null marker is no value.
CellValue DecodeFixed(const uint8_t* p, ColumnType type) {
    switch (type) {
    case ColumnType::U8:      return static_cast<uint32_t>(*p);
    case ColumnType::Bool:    return *p != 0;
    case ColumnType::I16:     return Load<int16_t>(p);
    case ColumnType::U16:     return Load<uint16_t>(p);
    case ColumnType::I32:
    case ColumnType::EnumRow: return Load<int32_t>(p);
    case ColumnType::U32:     return Load<uint32_t>(p);
    case ColumnType::F32:     return Load<float>(p);
    case ColumnType::Row:
    case ColumnType::ForeignRow: {
        const uint64_t key = Load<uint64_t>(p);
        if (key == NULL_MARKER_64) return std::monostate{};
        return static_cast<int64_t>(key);
    }
    default:
        return std::monostate{};
    }
}

// The inverse of DecodeFixed, for every place that writes a table: a value of another kind
// writes 0, for a key (and for IsNoRow) the null marker. A foreign key is a pair in every game
// file: {row, 0}, or the marker in both halves.
void EncodeFixed(uint8_t* p, ColumnType type, const CellValue& value) {
    switch (type) {
    case ColumnType::U8: {
        const uint32_t v = ValueOr0<uint32_t>(value);
        if (v > 255 || (!std::holds_alternative<uint32_t>(value) && !std::holds_alternative<std::monostate>(value)))
            throw std::out_of_range("u8 requires an unsigned integer in 0..255");
        *p = static_cast<uint8_t>(v);
        break;
    }
    case ColumnType::Bool:    *p = ValueOr0<bool>(value) ? 1 : 0; break;
    case ColumnType::I16:     Store(p, ValueOr0<int16_t>(value)); break;
    case ColumnType::U16:     Store(p, ValueOr0<uint16_t>(value)); break;
    case ColumnType::I32:
    case ColumnType::EnumRow: Store(p, ValueOr0<int32_t>(value)); break;
    case ColumnType::U32:     Store(p, ValueOr0<uint32_t>(value)); break;
    case ColumnType::F32:     Store(p, ValueOr0<float>(value)); break;
    case ColumnType::Row:
    case ColumnType::ForeignRow: {
        const int64_t* row = std::get_if<int64_t>(&value);
        const bool isNull = !row || IsNoRow(*row);
        Store(p, isNull ? NULL_MARKER_64 : static_cast<uint64_t>(*row));
        if (type == ColumnType::ForeignRow)
            Store(p + 8, isNull ? NULL_MARKER_64 : uint64_t{0});
        break;
    }
    default:
        break;   // String and Array: CellWriter
    }
}

// A UTF-8 text as the UTF-16LE bytes of the data section, without its 4-byte terminator.
std::string Utf16Bytes(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int units = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (units <= 0) return {};
    std::wstring wide(static_cast<size_t>(units), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), units);
    return std::string(reinterpret_cast<const char*>(wide.data()), wide.size() * 2);
}

// Writes cells into the bytes of one table: fixed-width values in place, texts and array
// blocks at the end of the data section. Offsets in a table count from the section's 0xBB
// marker (`boundary`). Every text is stored once.
class CellWriter {
public:
    CellWriter(std::vector<uint8_t>& out, size_t boundary) : m_out(out), m_boundary(boundary) {}

    // Tells the writer about the texts it is going to write, so ReuseExistingTexts finds them.
    void ExpectTexts(const ColumnDef& col, const CellValue& value) {
        if (col.type != ColumnType::String) return;
        if (!col.isArray) {
            ExpectText(value);
        } else if (const CellArray* array = std::get_if<CellArray>(&value)) {
            for (const CellValue& item : array->items) ExpectText(item);
        }
    }

    // One pass over the data section as it is now: an expected text found there is reused at its
    // first place. A text starts right behind the marker or behind a 4-byte zero terminator (so
    // never inside a longer one) and ends with such a terminator.
    void ReuseExistingTexts() {
        size_t missing = m_texts.size();
        if (missing == 0) return;
        std::vector<bool> lengths;   // [bytes / 2]: some expected text has this length
        for (const auto& [text, offset] : m_texts) {
            if (lengths.size() <= text.size() / 2) lengths.resize(text.size() / 2 + 1);
            lengths[text.size() / 2] = true;
        }

        const size_t end = m_out.size();
        auto unit = [this](size_t at) { return Load<uint16_t>(m_out.data() + at); };
        bool atStart = true;
        size_t zeros = 0;   // zero units right before `at`
        for (size_t at = m_boundary + 8; at + 2 <= end && missing > 0;) {
            if (atStart) {
                size_t stop = at;
                while (stop + 2 <= end && unit(stop) != 0) stop += 2;
                const size_t length = stop - at;
                if (stop + 4 <= end && unit(stop + 2) == 0 && length / 2 < lengths.size() && lengths[length / 2]) {
                    const auto found = m_texts.find(
                        std::string_view(reinterpret_cast<const char*>(m_out.data() + at), length));
                    if (found != m_texts.end() && found->second == kNotStored) {
                        found->second = at - m_boundary;
                        --missing;
                    }
                }
                if (length > 0) {
                    at = stop;
                    zeros = 0;
                    atStart = false;
                    continue;
                }
            }
            zeros = unit(at) == 0 ? zeros + 1 : 0;
            at += 2;
            atStart = zeros >= 2;
        }
    }

    // The cell at byte `at` of the fixed section. False: the cell cannot be written (an array of
    // a type the schema does not know: neither the size nor the meaning of its elements).
    bool Write(size_t at, const ColumnDef& col, const CellValue& value) {
        if (col.type == ColumnType::Array) return false;
        if (col.isArray) {
            WriteArray(at, col.type, value);
        } else if (col.type == ColumnType::String) {
            const uint64_t offset = TextOffset(value);   // may grow m_out
            Store(m_out.data() + at, offset);
        } else {
            EncodeFixed(m_out.data() + at, col.type, value);
        }
        return true;
    }

    // An array without elements, as the game's files write it: 8 is the first byte behind the
    // marker, always inside the file.
    void WriteEmptyArray(size_t at) {
        Store(m_out.data() + at, uint64_t{0});
        Store(m_out.data() + at + 8, uint64_t{8});
    }

private:
    static constexpr uint64_t kNotStored = 0;   // no text has offset 0 (the marker is there)

    struct TextHash {
        using is_transparent = void;
        size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
    };

    // The text of a string cell; a value that is no text is written as an empty one.
    static const std::string& TextOf(const CellValue& value) {
        static const std::string empty;
        const std::string* text = std::get_if<std::string>(&value);
        return text ? *text : empty;
    }

    void ExpectText(const CellValue& value) {
        const std::string& text = TextOf(value);
        if (text != "null") m_texts.try_emplace(Utf16Bytes(text), kNotStored);
    }

    // The offset of the cell's text, stored now unless it already is. An empty text points at a
    // terminator like in every game file; the null marker is written only for the text "null",
    // which is what DecodeCell makes of the marker.
    uint64_t TextOffset(const CellValue& value) {
        const std::string& text = TextOf(value);
        if (text == "null") return NULL_MARKER_64;
        const auto place = m_texts.try_emplace(Utf16Bytes(text), kNotStored).first;
        if (place->second == kNotStored) {
            place->second = m_out.size() - m_boundary;
            m_out.insert(m_out.end(), place->first.begin(), place->first.end());
            m_out.resize(m_out.size() + 4, 0);
        }
        return place->second;
    }

    void WriteArray(size_t at, ColumnType type, const CellValue& value) {
        const CellArray* array = std::get_if<CellArray>(&value);
        if (!array || array->items.empty()) {
            WriteEmptyArray(at);
            return;
        }
        const size_t stride = static_cast<size_t>(GetTypeSize(type));
        std::vector<uint8_t> block(array->items.size() * stride, 0);
        for (size_t i = 0; i < array->items.size(); ++i) {
            if (type == ColumnType::String)
                Store(block.data() + i * stride, TextOffset(array->items[i]));
            else
                EncodeFixed(block.data() + i * stride, type, array->items[i]);
        }
        const uint64_t offset = m_out.size() - m_boundary;
        m_out.insert(m_out.end(), block.begin(), block.end());
        Store(m_out.data() + at, static_cast<uint64_t>(array->items.size()));
        Store(m_out.data() + at + 8, offset);
    }

    std::vector<uint8_t>& m_out;
    const size_t m_boundary;
    std::unordered_map<std::string, uint64_t, TextHash, std::equal_to<>> m_texts;   // UTF-16LE bytes -> offset
};

} // namespace

CellValue ToIntegerValue(ColumnType type, int64_t value) {
    const auto [low, high] = IntegerRange(type);
    if (value < low || value > high)
        throw std::out_of_range("requires an integer in " + std::to_string(low) + ".." + std::to_string(high));
    switch (type) {
    case ColumnType::I16: return static_cast<int16_t>(value);
    case ColumnType::U16: return static_cast<uint16_t>(value);
    case ColumnType::I32:
    case ColumnType::EnumRow: return static_cast<int32_t>(value);
    default: return static_cast<uint32_t>(value);   // U8, U32
    }
}

CellValue ParseIntegerValue(ColumnType type, const std::string& text) {
    std::string_view digits = Trimmed(text);
    const bool negative = !digits.empty() && digits.front() == '-';
    if (negative || (!digits.empty() && digits.front() == '+')) digits.remove_prefix(1);
    const bool hex = digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X');
    if (hex) digits.remove_prefix(2);

    uint32_t magnitude = 0;   // no integer column is wider
    const char* const end = digits.data() + digits.size();
    const auto parsed = std::from_chars(digits.data(), end, magnitude, hex ? 16 : 10);
    if (parsed.ec != std::errc{} || parsed.ptr != end || (hex && negative))
        throw std::invalid_argument("requires an integer");

    int64_t value = negative ? -static_cast<int64_t>(magnitude) : static_cast<int64_t>(magnitude);
    const auto [low, high] = IntegerRange(type);
    if (hex && value > high && value <= high - low)
        value += 2 * low;   // the bit pattern of a negative number
    return ToIntegerValue(type, value);
}

uint32_t ParseU8Value(const std::string& text) {
    return std::get<uint32_t>(ParseIntegerValue(ColumnType::U8, text));
}

float ParseFloatValue(const std::string& text) {
    std::string_view number = Trimmed(text);
    if (!number.empty() && number.front() == '+') number.remove_prefix(1);
    float value = 0.0f;
    const char* const end = number.data() + number.size();
    const auto parsed = std::from_chars(number.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        throw std::out_of_range("requires a number");
    return value;
}

int GetTypeSize(ColumnType type) {
    switch (type) {
    case ColumnType::Bool:       return 1;
    case ColumnType::U8:         return 1;
    case ColumnType::I16:        return 2;
    case ColumnType::U16:        return 2;
    case ColumnType::I32:        return 4;
    case ColumnType::U32:        return 4;
    case ColumnType::F32:        return 4;
    case ColumnType::EnumRow:    return 4;
    case ColumnType::String:     return 8;
    case ColumnType::Row:        return 8;
    case ColumnType::ForeignRow: return 16;
    case ColumnType::Array:      return 16;
    default:                     return 4;
    }
}

int GetColumnByteSize(const ColumnDef& col) {
    if (col.isArray) return 16;
    int base = GetTypeSize(col.type);
    return col.isInterval ? base * 2 : base;
}

std::string ColumnLabel(const ColumnDef& col) {
    return col.name.empty() ? "Col" + std::to_string(col.index) : col.name;
}

std::vector<uint32_t> ColumnOffsets(const std::vector<ColumnDef>& columns) {
    std::vector<uint32_t> offsets;
    offsets.reserve(columns.size() + 1);
    uint32_t at = 0;
    for (const ColumnDef& col : columns) {
        offsets.push_back(at);
        at += static_cast<uint32_t>(GetColumnByteSize(col));
    }
    offsets.push_back(at);
    return offsets;
}

DatFile Parse(std::vector<uint8_t> data) {
    DatFile result;
    if (data.size() < 4) {
        result.error = "File too small";
        return result;
    }

    result.rawData = std::move(data);
    const std::vector<uint8_t>& bytes = result.rawData;
    result.rowCount = Load<uint32_t>(bytes.data());
    result.fixedOffset = 4;

    if (result.rowCount == 0) {
        // An empty table: the marker follows the row count, there is no row length.
        result.varOffset = 4;
        result.rowLength = 0;
        result.valid = true;
        return result;
    }

    // The marker that ends the rows: the first one at a whole number of bytes per row (a row may
    // hold the same bytes), else the first one at all.
    size_t alignedPos = 0;
    size_t firstPos = 0;

    for (size_t pos = 4; pos + 8 <= bytes.size(); pos++) {
        if (Load<uint64_t>(bytes.data() + pos) == kBoundaryMarker) {
            if (firstPos == 0) firstPos = pos;
            if ((pos - 4) % result.rowCount == 0) {
                alignedPos = pos;
                break;
            }
        }
    }

    size_t boundaryPos = alignedPos > 0 ? alignedPos : firstPos;
    if (boundaryPos == 0) {
        result.error = "Boundary marker 0xBBBB...BB not found";
        return result;
    }

    uint32_t fixedSize = static_cast<uint32_t>(boundaryPos - 4);
    result.rowLength = fixedSize / result.rowCount;
    result.varOffset = static_cast<uint32_t>(boundaryPos);

    if (result.rowLength == 0) {
        result.error = "Computed row length is 0";
        return result;
    }

    result.valid = true;
    return result;
}

std::string DecodeString(const DatFile& dat, uint64_t varSectionOffset) {
    size_t absOffset = dat.varOffset + static_cast<size_t>(varSectionOffset);
    if (absOffset >= dat.rawData.size()) return "";

    std::wstring ws;
    while (absOffset + 2 <= dat.rawData.size()) {
        const uint16_t ch = Load<uint16_t>(dat.rawData.data() + absOffset);
        if (ch == 0) break;
        ws.push_back(static_cast<wchar_t>(ch));
        absOffset += 2;
    }

    if (ws.empty()) return "";
    int needed = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return "";
    std::string utf8(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), utf8.data(), needed, nullptr, nullptr);
    return utf8;
}

CellValue DecodeCell(const DatFile& dat, uint32_t rowIndex, uint32_t columnOffset, const ColumnDef& col) {
    const size_t size = dat.rawData.size();
    const size_t offset = dat.fixedOffset + static_cast<size_t>(rowIndex) * dat.rowLength + columnOffset;
    const size_t width = col.isArray ? 16 : static_cast<size_t>(GetTypeSize(col.type));
    if (offset + width > size) return std::monostate{};
    const uint8_t* const cell = dat.rawData.data() + offset;

    if (col.isArray) {
        const uint64_t count = Load<uint64_t>(cell);
        const uint64_t arrOffset = Load<uint64_t>(cell + 8);
        const size_t stride = static_cast<size_t>(GetTypeSize(col.type));
        // Elements past the end of the file are cut off.
        const uint64_t section = dat.varOffset <= size ? size - dat.varOffset : 0;
        const uint64_t available = arrOffset <= section ? (section - arrOffset) / stride : 0;

        CellArray result;
        if (count == 0 || count > kMaxArrayItems || available == 0) return result;
        const size_t items = static_cast<size_t>(count < available ? count : available);
        result.items.reserve(items);
        const uint8_t* element = dat.rawData.data() + dat.varOffset + static_cast<size_t>(arrOffset);
        for (size_t i = 0; i < items; ++i, element += stride) {
            if (col.type == ColumnType::String)
                result.items.emplace_back(DecodeString(dat, Load<uint64_t>(element)));
            else
                result.items.push_back(DecodeFixed(element, col.type));
        }
        return result;
    }

    if (col.type == ColumnType::String) {
        const uint64_t textOffset = Load<uint64_t>(cell);
        if (textOffset == NULL_MARKER_64) return std::string("null");
        return DecodeString(dat, textOffset);
    }
    return DecodeFixed(cell, col.type);
}

std::vector<uint8_t> Serialize(const std::vector<std::vector<CellValue>>& rows,
                               const std::vector<ColumnDef>& columns) {
    const std::vector<uint32_t> offsets = ColumnOffsets(columns);
    const size_t rowLength = offsets.back();
    const size_t boundary = 4 + rows.size() * rowLength;

    // [row count][rows][marker], the data section grows behind it. The second half of an
    // interval stays 0 (PatchIntervalSecondHalves).
    std::vector<uint8_t> out(boundary + 8, 0);
    Store(out.data(), static_cast<uint32_t>(rows.size()));
    Store(out.data() + boundary, kBoundaryMarker);

    static const CellValue kMissing;
    CellWriter writer(out, boundary);
    for (size_t r = 0; r < rows.size(); ++r) {
        for (size_t c = 0; c < columns.size(); ++c) {
            const size_t at = 4 + r * rowLength + offsets[c];
            if (!writer.Write(at, columns[c], c < rows[r].size() ? rows[r][c] : kMissing))
                writer.WriteEmptyArray(at);
        }
    }
    return out;
}

std::vector<uint8_t> ApplyEdits(const DatFile& dat,
                                 const std::vector<ColumnDef>& columns,
                                 const std::vector<DatEdit>& edits) {
    if (!dat.valid) return {};
    if (edits.empty()) return dat.rawData;

    const std::vector<uint32_t> offsets = ColumnOffsets(columns);
    if (offsets.back() != dat.rowLength) return {};

    std::vector<uint8_t> out = dat.rawData;
    CellWriter writer(out, dat.varOffset);
    auto applies = [&](const DatEdit& edit) {
        return edit.rowIndex < dat.rowCount && edit.columnIndex < columns.size();
    };
    for (const DatEdit& edit : edits)
        if (applies(edit)) writer.ExpectTexts(columns[edit.columnIndex], edit.newValue);
    writer.ReuseExistingTexts();

    for (const DatEdit& edit : edits) {
        if (!applies(edit)) continue;
        const ColumnDef& col = columns[edit.columnIndex];
        size_t at = 4 + static_cast<size_t>(edit.rowIndex) * dat.rowLength + offsets[edit.columnIndex];
        if (edit.editInterval2 && col.isInterval && !col.isArray)
            at += static_cast<size_t>(GetTypeSize(col.type));
        writer.Write(at, col, edit.newValue);
    }

    return out;
}

CellValue DecodeIntervalSecond(const DatFile& dat, uint32_t rowIndex, uint32_t columnOffset, const ColumnDef& col) {
    if (!col.isInterval || col.isArray || rowIndex >= dat.rowCount) return std::monostate{};
    switch (col.type) {
    case ColumnType::String:
    case ColumnType::Row:
    case ColumnType::ForeignRow:
    case ColumnType::Array:
        return std::monostate{};
    default:
        break;
    }
    const size_t half = static_cast<size_t>(GetTypeSize(col.type));
    const size_t offset = dat.fixedOffset + static_cast<size_t>(rowIndex) * dat.rowLength + columnOffset + half;
    if (offset + half > dat.rawData.size()) return std::monostate{};
    return DecodeFixed(dat.rawData.data() + offset, col.type);
}

IntervalSecondMap ExtractIntervalSeconds(const DatFile& dat,
                                         const std::vector<ColumnDef>& columns) {
    IntervalSecondMap out;
    if (!dat.valid || dat.rowCount == 0) return out;

    const std::vector<uint32_t> offsets = ColumnOffsets(columns);
    for (uint32_t c = 0; c < columns.size(); ++c) {
        if (!columns[c].isInterval) continue;
        for (uint32_t r = 0; r < dat.rowCount; ++r) {
            CellValue v = DecodeIntervalSecond(dat, r, offsets[c], columns[c]);
            if (!std::holds_alternative<std::monostate>(v))
                out.emplace(MakeIntervalKey(r, c), std::move(v));
        }
    }
    return out;
}

void PatchIntervalSecondHalves(std::vector<uint8_t>& bytes,
                               uint32_t rowCount,
                               const std::vector<ColumnDef>& columns,
                               const IntervalSecondMap& seconds) {
    if (seconds.empty()) return;

    const std::vector<uint32_t> offsets = ColumnOffsets(columns);
    const size_t rowLength = offsets.back();
    if (bytes.size() < 4 + rowCount * rowLength) return;   // not Serialize's output for these rows

    for (const auto& [key, value] : seconds) {
        const uint32_t r = static_cast<uint32_t>(key >> 32);
        const uint32_t c = static_cast<uint32_t>(key & 0xFFFFFFFFu);
        if (r >= rowCount || c >= columns.size()) continue;
        const ColumnDef& col = columns[c];
        if (!col.isInterval || col.isArray) continue;
        EncodeFixed(bytes.data() + 4 + r * rowLength + offsets[c] + GetTypeSize(col.type), col.type, value);
    }
}

} // namespace GGPKExp
