#pragma once

#include "../Result.h"
#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp { namespace Parsers {

inline constexpr uint16_t MTP_BASE_TILE_HEIGHT = 40;   // pixels

struct MtpEntry {
    uint32_t tileId = 0;       // terrain tile type (index into the .tdt)
    uint16_t variant = 0;      // rotation / variant, usually 0-3
    uint16_t tileWidth = 0;    // atlas pixels, like every atlas* field
    uint16_t tileRows = 0;     // rows of MTP_BASE_TILE_HEIGHT pixels
    uint16_t atlasX = 0;
    uint16_t atlasY = 0;
    uint16_t atlasYEnd = 0;    // atlasY + pixelHeight()
    uint16_t atlasXEnd = 0;    // atlasX + tileWidth
    uint16_t reserved = 0;     // always 0

    uint16_t pixelHeight() const { return tileRows * MTP_BASE_TILE_HEIGHT; }
};

struct MtpData {
    uint32_t version = 0;      // 1
    uint32_t headerField1 = 0; // always 1
    uint32_t headerField2 = 0; // always 0
    uint32_t entryCount = 0;
    std::vector<MtpEntry> entries;
    std::string minimapPath;     // the .dds minimap atlas
    std::string terrainDataPath; // the .tdt file
};

Result<MtpData> ParseMtp(const uint8_t* data, size_t size);

}} // namespace GGPKExp::Parsers
