#pragma once

#include "../Result.h"
#include "AstParser.h"
#include <cstddef>
#include <string>
#include <vector>

namespace GGPKExp { namespace Parsers {

// One bone of the resolved skeleton, at the index of its AstBone.
struct ResolvedBone {
    std::string name;
    std::size_t arrayParent = static_cast<std::size_t>(-1); // -1 = root; from the walk, the file does not store it
    float       localTransform[16] = {}; // relative to the parent
    float       worldTransform[16] = {}; // local * parent's world (row vectors)
};

struct ResolvedSkeleton {
    std::vector<ResolvedBone>  bones;         // same count and order as parsed.bones
    // Every bone's index once, a parent before its children. A parent's index can be the
    // higher one (173 shipped skeletons), so index order does not do.
    std::vector<std::size_t>   order;
    bool                       walkSucceeded = false; // false: a link makes a cycle or leaves the bones
};

// Walks the tree from bones[0], a root, whose siblings are roots too (BONES.md 2). When the walk
// fails it stops there: the bones reached so far keep their parent and world transform. A bone the
// walk did not reach is a root in either case: worldTransform == localTransform.
Result<ResolvedSkeleton> BuildResolvedSkeleton(const AstSkeleton& parsed);

// Composes every bone's worldTransform again from the current localTransforms (an animated
// pose, or the bind pose put back).
void RecomposeWorldTransforms(ResolvedSkeleton& skel);

}} // namespace GGPKExp::Parsers
