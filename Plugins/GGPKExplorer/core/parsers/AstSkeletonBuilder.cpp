#include "AstSkeletonBuilder.h"
#include <cstring>

namespace GGPKExp { namespace Parsers {

namespace {

constexpr std::size_t kNoIdx = static_cast<std::size_t>(-1);
constexpr int kMaxDepth = 256;

// out = a * b, row-major with row vectors: world = local * parent's world.
void MulMat4Local(const float* a, const float* b, float* out) {
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a[row * 4 + k] * b[k * 4 + col];
            }
            out[row * 4 + col] = sum;
        }
    }
}

// Visits a bone, its children and then its next siblings, which share its parent. False when a
// link makes a cycle or leaves the bones.
bool WalkFcns(const AstSkeleton& parsed, ResolvedSkeleton& out,
              std::size_t boneIdx, std::size_t parentArr,
              const float* parentWorld, std::vector<bool>& visited, int depth) {
    if (depth > kMaxDepth) return false;
    if (boneIdx >= parsed.bones.size()) return false;
    if (visited[boneIdx]) return false;
    visited[boneIdx] = true;
    out.order.push_back(boneIdx);

    const auto& src = parsed.bones[boneIdx];
    auto& dst = out.bones[boneIdx];
    dst.arrayParent = parentArr;
    if (parentArr == kNoIdx) {
        std::memcpy(dst.worldTransform, dst.localTransform, sizeof(dst.worldTransform));
    } else {
        MulMat4Local(dst.localTransform, parentWorld, dst.worldTransform);
    }

    if (src.firstChildIndex != 0xFF) {
        if (!WalkFcns(parsed, out, src.firstChildIndex, boneIdx,
                      dst.worldTransform, visited, depth + 1)) {
            return false;
        }
    }
    if (src.nextSiblingIndex != 0xFF) {
        if (!WalkFcns(parsed, out, src.nextSiblingIndex, parentArr,
                      parentWorld, visited, depth + 1)) {
            return false;
        }
    }
    return true;
}

} // anonymous namespace

Result<ResolvedSkeleton> BuildResolvedSkeleton(const AstSkeleton& parsed) {
    ResolvedSkeleton out;
    out.bones.resize(parsed.bones.size());

    if (parsed.bones.empty()) {
        out.walkSucceeded = true;
        return Result<ResolvedSkeleton>::Ok(std::move(out));
    }

    // Also behind a failed walk: the view still draws the joints.
    for (std::size_t i = 0; i < parsed.bones.size(); ++i) {
        out.bones[i].name = parsed.bones[i].name;
        std::memcpy(out.bones[i].localTransform, parsed.bones[i].transform,
                    sizeof(out.bones[i].localTransform));
    }

    static const float kIdentity[16] = {
        1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1
    };
    std::vector<bool> visited(parsed.bones.size(), false);
    out.order.reserve(parsed.bones.size());
    out.walkSucceeded = WalkFcns(parsed, out, 0, kNoIdx, kIdentity, visited, 0);

    // A bone the walk did not reach (never linked, or behind a broken link) stands on its
    // own: a zero world matrix would draw everything weighted to it at the origin.
    for (std::size_t i = 0; i < out.bones.size(); ++i) {
        if (visited[i]) continue;
        out.order.push_back(i);
        std::memcpy(out.bones[i].worldTransform, out.bones[i].localTransform,
                    sizeof(out.bones[i].worldTransform));
    }
    return Result<ResolvedSkeleton>::Ok(std::move(out));
}

void RecomposeWorldTransforms(ResolvedSkeleton& skel) {
    for (const std::size_t i : skel.order) {
        ResolvedBone& bone = skel.bones[i];
        if (bone.arrayParent == kNoIdx)
            std::memcpy(bone.worldTransform, bone.localTransform, sizeof(bone.worldTransform));
        else
            MulMat4Local(bone.localTransform, skel.bones[bone.arrayParent].worldTransform,
                         bone.worldTransform);
    }
}

}} // namespace GGPKExp::Parsers
