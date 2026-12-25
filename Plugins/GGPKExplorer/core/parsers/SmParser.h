#pragma once

#include "../Result.h"
#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp { namespace Parsers {

struct SmData {
    std::string smdPath;

    /// The `Materials` lines: each covers the next submeshCount submeshes of the .smd in their
    /// order. The counts add up to the submeshes of the .smd.
    struct MaterialEntry {
        std::string path;
        uint32_t    submeshCount = 1;  // 1 when the line has no number
    };
    std::vector<MaterialEntry> materialPaths;
};

Result<SmData> ParseSm(const uint8_t* data, size_t size);

}} // namespace GGPKExp::Parsers
