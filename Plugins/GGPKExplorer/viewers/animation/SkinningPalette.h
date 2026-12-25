#pragma once

#include "../../core/parsers/AstSkeletonBuilder.h"

#include <array>
#include <cstddef>
#include <vector>

namespace GGPKExp { namespace Animation {

// The skinning matrix of every bone, row-major with row vectors:
//
//   outPalette[i] = bindInverse[i] * skel.bones[i].worldTransform
//
// `bindInverse` holds the inverses of the bind pose's worldTransforms, taken before a clip changes
// `skel`. Both arrays have one entry per bone; bones past `maxBones` or the end of a
// shorter array are left out.
void BuildSkinningPalette(
    const Parsers::ResolvedSkeleton& skel,
    const std::vector<std::array<float, 16>>& bindInverse,
    std::size_t maxBones,
    std::vector<std::array<float, 16>>& outPalette);

}} // namespace GGPKExp::Animation
