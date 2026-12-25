#pragma once

#include "../Result.h"
#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp { namespace Parsers {

struct SmdVertex {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    uint8_t nx = 0, ny = 0, nz = 0;
    uint16_t uvRaw[2] = {};    // TEXCOORD0, two half floats
    uint8_t boneData[8] = {};  // BLENDINDICES [0..3], BLENDWEIGHT [4..7]
};

// One submesh: the part of indices[] that is drawn with one material.
struct SmdSubmeshRange {
    uint32_t indexOffset = 0;
    uint32_t indexCount = 0;
};

struct SmdMesh {
    uint8_t version = 0;
    uint32_t triangleCount = 0;
    uint32_t vertexCount = 0;
    uint16_t blendCount = 0;
    float bboxMin[3] = {};          // of the vertices (those at a sane position)
    float bboxMax[3] = {};
    uint32_t detectedStride = 0;

    // DOLm (version 3)
    uint16_t dolmVersion = 0;
    uint8_t levelCount = 0;         // levels of detail in the file; the mesh is the most detailed

    std::vector<uint32_t> indices;
    std::vector<SmdVertex> vertices;
    std::vector<SmdSubmeshRange> submeshRanges; // in the file's order

    // Versions 1 and 2: the submeshes' names in the order of submeshRanges, fewer when the file's
    // name block is too short. Empty for DOLm.
    std::vector<std::string> submeshNames;
};

Result<SmdMesh> ParseSmd(const uint8_t* data, size_t size);

}} // namespace GGPKExp::Parsers
