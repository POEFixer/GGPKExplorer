#include "TerrainGridParser.h"
#include "../BinaryReader.h"
#include <cstring>

namespace GGPKExp { namespace Parsers {

static std::string Utf16ToUtf8(const char16_t* str, size_t maxLen) {
    std::string result;
    for (size_t i = 0; i < maxLen && str[i] != 0; ++i) {
        char16_t ch = str[i];
        if (ch < 0x80) {
            result.push_back(static_cast<char>(ch));
        } else if (ch < 0x800) {
            result.push_back(static_cast<char>(0xC0 | (ch >> 6)));
            result.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else {
            result.push_back(static_cast<char>(0xE0 | (ch >> 12)));
            result.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        }
    }
    return result;
}

Result<TdtData> ParseTdt(const uint8_t* data, size_t size) {
    if (!data || size < 8)
        return Result<TdtData>::Fail("Data too small for TDT header (need 8 bytes)");

    BinaryReader reader(data, size);
    TdtData result;
    result.rawData.assign(data, data + size);

    result.version = reader.Read<uint32_t>();
    uint32_t totalWcharCount = reader.Read<uint32_t>();
    if (!reader.IsValid())
        return Result<TdtData>::Fail("Failed to read TDT header");

    if (totalWcharCount > 100000)
        return Result<TdtData>::Fail("Wchar count too large: " + std::to_string(totalWcharCount));

    size_t stringBytesNeeded = static_cast<size_t>(totalWcharCount) * 2;
    if (reader.Remaining() < stringBytesNeeded)
        return Result<TdtData>::Fail("Not enough data for string section");

    std::u16string wcharData = reader.ReadWString(totalWcharCount);
    if (!reader.IsValid())
        return Result<TdtData>::Fail("Failed to read string section");

    // Up to three null-terminated strings.
    size_t pos = 0;
    auto extractNext = [&]() -> std::string {
        if (pos >= wcharData.size()) return {};
        size_t nullPos = wcharData.find(u'\0', pos);
        size_t len = (nullPos != std::u16string::npos) ? nullPos - pos : wcharData.size() - pos;
        std::string s = Utf16ToUtf8(wcharData.c_str() + pos, len);
        pos = (nullPos != std::u16string::npos) ? nullPos + 1 : wcharData.size();
        return s;
    };

    result.tgtPath = extractNext();
    result.tileName = extractNext();
    result.groundTypePath = extractNext();

    result.dataSectionOffset = reader.Position();

    // Data section: u32 gridWidth, u32 0, u32 gridHeight, 14 edge bytes, u8 tileWidth,
    // u8 tileHeight, 4 x u32 ground references.
    constexpr size_t minDataSection = 4 + 4 + 4 + 14 + 2 + 16;
    if (reader.Remaining() >= minDataSection) {
        result.gridWidth = reader.Read<uint32_t>();
        reader.Read<uint32_t>(); // always 0
        result.gridHeight = reader.Read<uint32_t>();

        auto edgeBytes = reader.ReadBytes(14);
        if (edgeBytes.size() == 14)
            std::memcpy(result.edgeData, edgeBytes.data(), 14);

        result.tileWidth = reader.Read<uint8_t>();
        result.tileHeight = reader.Read<uint8_t>();

        for (int i = 0; i < 4; ++i)
            result.groundTypeRefs[i] = reader.Read<uint32_t>();
    }

    return Result<TdtData>::Ok(std::move(result));
}

}} // namespace GGPKExp::Parsers
