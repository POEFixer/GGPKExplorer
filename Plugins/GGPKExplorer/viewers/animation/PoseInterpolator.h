#pragma once

#include "AnimationTypes.h"
#include <vector>
#include <cstddef>

namespace GGPKExp { namespace Animation {

// Samples clips into local transforms: row-major with row vectors, M = S * R * T, translation in
// m[12..14], like AstBone::transform.
class PoseInterpolator {
public:
    // The key each channel of a track was at in the last sample. Only a shortcut: the search
    // walks both ways from it, so a stale entry costs time, not a wrong pose.
    struct TrackIndexCache {
        std::size_t lastT = 0;
        std::size_t lastR = 0;
        std::size_t lastS = 0;
    };

    // The clip at time t: writes poses[track.boneIndex] for every track; the caller fills `poses`
    // with the bind pose first, for the bones without one. A track beyond `poses` is skipped.
    // `cache` grows to one entry per track.
    void Sample(const AnimationClip& clip,
                float t,
                std::vector<BonePose>& poses,
                std::vector<TrackIndexCache>& cache) const;

    // The same for a delta clip: its keys are differences from the pose of `base` at the
    // same time. Per bone: translations add up, scales multiply, and the difference's
    // rotation is applied before the base's.
    void SampleDelta(const AnimationClip& base,
                     const AnimationClip& delta,
                     float t,
                     std::vector<BonePose>& poses,
                     std::vector<TrackIndexCache>& baseCache,
                     std::vector<TrackIndexCache>& deltaCache);

    // The shorter way round; nearly parallel quaternions are interpolated linearly.
    static void SlerpQuat(const float a[4], const float b[4],
                          float u, float out[4]);

    static void ComposeTRS(const float T[3], const float R[4], const float S[3],
                           float m[16]);

private:
    struct BoneTRS {
        float t[3] = {0.0f, 0.0f, 0.0f};
        float r[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        float s[3] = {1.0f, 1.0f, 1.0f};
    };
    struct BasePose {
        BoneTRS trs;
        bool    sampled = false;
    };
    std::vector<BasePose> m_basePose;   // SampleDelta's scratch, one per bone

    static BoneTRS SampleTrack(const BoneTrack& track, float t, TrackIndexCache& c);

    // The last key at or before t (0 when t is before all), walked to from `hint`.
    template <typename KeyArr>
    static std::size_t FindKeyIndexForward(const KeyArr& keys,
                                           float t,
                                           std::size_t hint);
};

}} // namespace GGPKExp::Animation
