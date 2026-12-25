#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <variant>
#include <unordered_map>

namespace GGPKExp {

enum class ColumnType {
    Bool, I16, U16, I32, U32, F32, String, Row, ForeignRow, EnumRow, Array,
    U8   // its CellValue is uint32_t
};

int GetTypeSize(ColumnType type);

struct ColumnDef {
    std::string name;
    ColumnType type = ColumnType::I32;
    bool isArray = false;
    bool isInterval = false;
    bool isHash = false;              // the name holds "hash": shown and exported as hex
    std::string refTable;
    std::string refFile;              // single file-ref hint from schema (e.g. ".csd")
    std::vector<std::string> refFiles; // multiple file-ref hints
    int index = 0;
};

constexpr uint64_t NULL_MARKER_64 = 0xFEFEFEFEFEFEFEFE;

struct CellArray;

using CellValue = std::variant<
    std::monostate, bool, int16_t, uint16_t, int32_t, uint32_t,
    float, std::string, int64_t, CellArray
>;

struct CellArray {
    std::vector<CellValue> items;
};

struct DatFile {
    uint32_t rowCount = 0;
    uint32_t rowLength = 0;
    std::vector<uint8_t> rawData;
    uint32_t fixedOffset = 4;
    uint32_t varOffset = 0;
    bool valid = false;
    std::string error;
};

DatFile Parse(std::vector<uint8_t> data);
// A null row key is std::monostate, as a scalar and inside an array.
CellValue DecodeCell(const DatFile& dat, uint32_t rowIndex, uint32_t columnOffset, const ColumnDef& col);
std::string DecodeString(const DatFile& dat, uint64_t varSectionOffset);
int GetColumnByteSize(const ColumnDef& col);

// The column's name, or "Col<index>" when the schema gives none (many string columns have none):
// the name of the exports, the search results and the replace preview.
std::string ColumnLabel(const ColumnDef& col);

// The byte offset of every column within a row, and one more element: the row length.
std::vector<uint32_t> ColumnOffsets(const std::vector<ColumnDef>& columns);

// A row key that names no row: the -1 of an editor's Clear, or a negative number typed into one.
// Only the 32-bit range counts. A key below it is no number anybody typed but bytes the schema
// misreads (0xFEFEFEFEFEFEFE00: a null key read one byte off), and those are written back as read.
inline bool IsNoRow(int64_t key) { return key < 0 && key >= INT32_MIN; }

// Checked text -> number conversions shared by editing and importing. The whole text must be
// the number (spaces around it are allowed); anything else throws.
// Integers (Bool, F32, String and keys are no integer types): decimal within the type's range,
// or 0x hex as the type's bit pattern (0xD3AC in an i16), the form hash columns are shown in.
CellValue ParseIntegerValue(ColumnType type, const std::string& text);
CellValue ToIntegerValue(ColumnType type, int64_t value);   // throws outside the type's range
uint32_t ParseU8Value(const std::string& text);
float ParseFloatValue(const std::string& text);

// Decoded rows as a new .datc64 file. A text used by several cells is stored once; the second half
// of an interval column is 0 (PatchIntervalSecondHalves). Throws for a value a u8 cannot hold.
std::vector<uint8_t> Serialize(const std::vector<std::vector<CellValue>>& rows,
                               const std::vector<ColumnDef>& columns);

// The second ("_range") halves of interval cells by MakeIntervalKey, each of its column's value type.
using IntervalSecondMap = std::unordered_map<uint64_t, CellValue>;

inline uint64_t MakeIntervalKey(uint32_t row, uint32_t col) {
    return (static_cast<uint64_t>(row) << 32) | col;
}

// The second half of an interval cell (DecodeCell returns the first). std::monostate for a
// column that is no interval, an interval array and a type without an interval layout.
CellValue DecodeIntervalSecond(const DatFile& dat, uint32_t rowIndex, uint32_t columnOffset, const ColumnDef& col);

// DecodeIntervalSecond of every row and column that has one.
IntervalSecondMap ExtractIntervalSeconds(const DatFile& dat,
                                         const std::vector<ColumnDef>& columns);

// Writes `seconds` into `bytes`, the output of Serialize for `rowCount` rows of the same `columns`.
// An entry of no interval column is ignored; a value of another type writes 0 (a u8 one throws).
void PatchIntervalSecondHalves(std::vector<uint8_t>& bytes,
                               uint32_t rowCount,
                               const std::vector<ColumnDef>& columns,
                               const IntervalSecondMap& seconds);

struct DatEdit {
    uint32_t rowIndex;
    uint32_t columnIndex;   // in the columns passed to ApplyEdits
    CellValue newValue;
    bool editInterval2 = false;   // the second half of an interval column
};

// dat.rawData with the edited cells written into it and every other byte unchanged. New texts and
// array blocks go to the end of the data section; a text the file already holds, or two edits
// share, is stored once. Skipped: an edit outside the table, and an array whose element type the
// schema does not know. Empty when dat is invalid or its row length is not the columns'. Throws for
// a value a u8 cannot hold.
std::vector<uint8_t> ApplyEdits(const DatFile& dat,
                                 const std::vector<ColumnDef>& columns,
                                 const std::vector<DatEdit>& edits);

} // namespace GGPKExp
