#pragma once

#include "../../core/parsers/AstSkeletonBuilder.h"   // ResolvedSkeleton

#include <cstdint>
#include <limits>
#include <vector>

namespace GGPKExp { namespace Animation {

// A box in world space; empty (Valid() == false) until a point is included.
struct SkeletonBounds {
    float minX = std::numeric_limits<float>::infinity();
    float minY = std::numeric_limits<float>::infinity();
    float minZ = std::numeric_limits<float>::infinity();
    float maxX = -std::numeric_limits<float>::infinity();
    float maxY = -std::numeric_limits<float>::infinity();
    float maxZ = -std::numeric_limits<float>::infinity();

    bool Valid() const { return minX <= maxX; }

    void Include(float wx, float wy, float wz);

    // Of a valid box.
    void Center(float& cx, float& cy, float& cz) const {
        cx = 0.5f * (minX + maxX);
        cy = 0.5f * (minY + maxY);
        cz = 0.5f * (minZ + maxZ);
    }
};

// The box around the bones' worldTransforms. A bone at a position that is not finite or absurdly
// far away is left out; empty when nothing is left.
SkeletonBounds ComputeBoneBounds(const Parsers::ResolvedSkeleton& sk);

}} // namespace GGPKExp::Animation
