#include "SkeletonBounds.h"

#include <cmath>

namespace GGPKExp { namespace Animation {

void SkeletonBounds::Include(float wx, float wy, float wz) {
    if (wx < minX) minX = wx; if (wx > maxX) maxX = wx;
    if (wy < minY) minY = wy; if (wy > maxY) maxY = wy;
    if (wz < minZ) minZ = wz; if (wz > maxZ) maxZ = wz;
}

SkeletonBounds ComputeBoneBounds(const Parsers::ResolvedSkeleton& sk) {
    constexpr float kMaxCoord = 1e6f;
    SkeletonBounds b;
    for (const auto& bone : sk.bones) {
        // The comparisons are false for NaN.
        const auto& m = bone.worldTransform;
        if (std::fabs(m[12]) < kMaxCoord && std::fabs(m[13]) < kMaxCoord && std::fabs(m[14]) < kMaxCoord)
            b.Include(m[12], m[13], m[14]);
    }
    return b;
}

}} // namespace GGPKExp::Animation
