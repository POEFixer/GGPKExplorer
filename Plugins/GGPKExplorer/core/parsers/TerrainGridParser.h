#pragma once

#include "../Result.h"
#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp { namespace Parsers {

struct TdtData {
    uint32_t version = 0;            // 14

    // From the string section
    std::string tgtPath;             // .tgt geometry file
    std::string tileName;            // optional
    std::string groundTypePath;      // .gt file, optional

    // From the data section; all zero when the file is too short for it
    uint32_t gridWidth = 0;
    uint32_t gridHeight = 0;
    uint8_t  tileWidth = 0;          // in grid units (1, 3, ...)
    uint8_t  tileHeight = 0;
    uint8_t  edgeData[14]{};         // mostly 0xFF: passable borders
    uint32_t groundTypeRefs[4]{};    // 0xFFFFFFFF = none

    // For the hex view
    size_t   dataSectionOffset = 0;  // in rawData
    std::vector<uint8_t> rawData;    // the whole file
};

Result<TdtData> ParseTdt(const uint8_t* data, size_t size);

}} // namespace GGPKExp::Parsers
