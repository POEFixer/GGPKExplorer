#pragma once

#include "../Result.h"
#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp { namespace Parsers {

// Section 1. Key: the material's identity hash (the file is sorted by it, ascending); value: the
// id of the material's compiled shader graph.
struct MatEntry {
    uint64_t keyHash = 0;
    uint64_t valueHash = 0;
};

// Section 2: a graph combination; paramOffset / paramCount name a slice of MatTableData::paramIds,
// which can lie out of range (the parser does not check it). paramCount 0 is a null marker, which
// the engine keeps in order and leaves out of its count of valid combinations.
struct GraphComboEntry {
    uint64_t comboKey = 0;
    uint32_t paramOffset = 0;
    uint16_t paramCount = 0;
};

// mat_table.dat, version 2. Without the file, or with another version, the engine logs
// `[MAT] (...) will cause shader recompile on most shaders`.
struct MatTableData {
    uint32_t version = 0;
    std::vector<MatEntry>        mats;             // Section 1
    std::vector<GraphComboEntry> combos;           // Section 2, null markers included
    std::vector<uint16_t>        paramIds;         // Section 3

    // The number the engine logs at load time: "N graph combinations have inlined parameters".
    uint32_t ValidCombosCount() const {
        uint32_t n = 0;
        for (const auto& c : combos)
            if (c.paramCount > 0) ++n;
        return n;
    }
};

Result<MatTableData> ParseMatTable(const uint8_t* data, size_t size);

}} // namespace GGPKExp::Parsers
