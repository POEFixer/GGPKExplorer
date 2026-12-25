#include "PoseInterpolator.h"

#include <cmath>
#include <cstring>
#include <algorithm>

namespace GGPKExp { namespace Animation {

void PoseInterpolator::SlerpQuat(const float a[4], const float b[4],
                                 float u, float out[4]) {
    float dot = a[0]*b[0] + a[1]*b[1] + a[2]*b[2] + a[3]*b[3];
    float sign = (dot < 0.0f) ? -1.0f : 1.0f;
    float bs[4] = { sign*b[0], sign*b[1], sign*b[2], sign*b[3] };
    dot = std::fabs(dot);
    float s0, s1;
    if (dot > 0.9995f) {
        s0 = 1.0f - u;
        s1 = u;
    } else {
        float theta = std::acos(dot);
        float sinT  = std::sin(theta);
        s0 = std::sin((1.0f - u) * theta) / sinT;
        s1 = std::sin(u * theta) / sinT;
    }
    for (int i = 0; i < 4; ++i) out[i] = s0 * a[i] + s1 * bs[i];
    float n = std::sqrt(out[0]*out[0] + out[1]*out[1] + out[2]*out[2] + out[3]*out[3]);
    if (n > 1e-6f) for (int i = 0; i < 4; ++i) out[i] /= n;
}

void PoseInterpolator::ComposeTRS(const float T[3], const float R[4], const float S[3],
                                  float m[16]) {
    const float qx=R[0], qy=R[1], qz=R[2], qw=R[3];
    const float xx=qx*qx, yy=qy*qy, zz=qz*qz;
    const float xy=qx*qy, xz=qx*qz, yz=qy*qz;
    const float wx=qw*qx, wy=qw*qy, wz=qw*qz;
    m[ 0] = (1.0f - 2.0f*(yy + zz)) * S[0];
    m[ 1] = (2.0f*(xy + wz))        * S[0];
    m[ 2] = (2.0f*(xz - wy))        * S[0];
    m[ 3] = 0.0f;
    m[ 4] = (2.0f*(xy - wz))        * S[1];
    m[ 5] = (1.0f - 2.0f*(xx + zz)) * S[1];
    m[ 6] = (2.0f*(yz + wx))        * S[1];
    m[ 7] = 0.0f;
    m[ 8] = (2.0f*(xz + wy))        * S[2];
    m[ 9] = (2.0f*(yz - wx))        * S[2];
    m[10] = (1.0f - 2.0f*(xx + yy)) * S[2];
    m[11] = 0.0f;
    m[12] = T[0];
    m[13] = T[1];
    m[14] = T[2];
    m[15] = 1.0f;
}

template <typename KeyArr>
std::size_t PoseInterpolator::FindKeyIndexForward(const KeyArr& keys,
                                                  float t,
                                                  std::size_t hint) {
    if (keys.empty()) return 0;
    if (hint >= keys.size()) hint = 0;

    while (hint + 1 < keys.size() && keys[hint + 1].time <= t) ++hint;
    while (hint > 0 && keys[hint].time > t) --hint;
    return hint;
}

namespace {

inline void Lerp3(const float a[3], const float b[3], float u, float out[3]) {
    out[0] = a[0] + (b[0] - a[0]) * u;
    out[1] = a[1] + (b[1] - a[1]) * u;
    out[2] = a[2] + (b[2] - a[2]) * u;
}

template <typename KeyArr>
float ComputeLerpU(const KeyArr& keys, std::size_t i, float t) {
    if (i + 1 >= keys.size()) return 0.0f;
    float t0 = keys[i].time, t1 = keys[i+1].time;
    if (t1 <= t0) return 0.0f;
    return std::clamp((t - t0) / (t1 - t0), 0.0f, 1.0f);
}

} // anonymous namespace

PoseInterpolator::BoneTRS PoseInterpolator::SampleTrack(const BoneTrack& track, float t,
                                                        TrackIndexCache& c) {
    // A channel without keys stays the identity; one key is a constant.
    BoneTRS out;
    if (!track.translation.empty()) {
        std::size_t i = FindKeyIndexForward(track.translation, t, c.lastT);
        c.lastT = i;
        if (i + 1 >= track.translation.size()) {
            std::memcpy(out.t, track.translation[i].value, sizeof(out.t));
        } else {
            float u = ComputeLerpU(track.translation, i, t);
            Lerp3(track.translation[i].value, track.translation[i+1].value, u, out.t);
        }
    }
    if (!track.rotation.empty()) {
        std::size_t i = FindKeyIndexForward(track.rotation, t, c.lastR);
        c.lastR = i;
        if (i + 1 >= track.rotation.size()) {
            std::memcpy(out.r, track.rotation[i].value, sizeof(out.r));
        } else {
            float u = ComputeLerpU(track.rotation, i, t);
            SlerpQuat(track.rotation[i].value, track.rotation[i+1].value, u, out.r);
        }
    }
    if (!track.scale.empty()) {
        std::size_t i = FindKeyIndexForward(track.scale, t, c.lastS);
        c.lastS = i;
        if (i + 1 >= track.scale.size()) {
            std::memcpy(out.s, track.scale[i].value, sizeof(out.s));
        } else {
            float u = ComputeLerpU(track.scale, i, t);
            Lerp3(track.scale[i].value, track.scale[i+1].value, u, out.s);
        }
    }

    // NaN and Inf from a damaged file become the identity, without a warning: it would come every
    // frame. A scale of zero stays: clips hide a part by it, and only bind matrices are ever
    // inverted.
    for (float& v : out.t) if (!std::isfinite(v)) v = 0.0f;
    for (int i = 0; i < 4; ++i) if (!std::isfinite(out.r[i])) out.r[i] = (i == 3 ? 1.0f : 0.0f);
    for (float& v : out.s) if (!std::isfinite(v)) v = 1.0f;
    return out;
}

void PoseInterpolator::Sample(const AnimationClip& clip,
                              float t,
                              std::vector<BonePose>& poses,
                              std::vector<TrackIndexCache>& cache) const {
    if (cache.size() < clip.tracks.size()) cache.resize(clip.tracks.size());

    for (std::size_t ti = 0; ti < clip.tracks.size(); ++ti) {
        const auto& track = clip.tracks[ti];
        if (track.boneIndex >= poses.size()) continue;
        const BoneTRS b = SampleTrack(track, t, cache[ti]);
        ComposeTRS(b.t, b.r, b.s, poses[track.boneIndex].local);
    }
}

void PoseInterpolator::SampleDelta(const AnimationClip& base,
                                   const AnimationClip& delta,
                                   float t,
                                   std::vector<BonePose>& poses,
                                   std::vector<TrackIndexCache>& baseCache,
                                   std::vector<TrackIndexCache>& deltaCache) {
    if (baseCache.size() < base.tracks.size())   baseCache.resize(base.tracks.size());
    if (deltaCache.size() < delta.tracks.size()) deltaCache.resize(delta.tracks.size());

    // The base pose, bone by bone; its own length can differ from the delta clip's: it
    // holds its last pose.
    const float baseTime = (std::min)(t, base.duration);
    m_basePose.assign(poses.size(), {});
    for (std::size_t ti = 0; ti < base.tracks.size(); ++ti) {
        const auto& track = base.tracks[ti];
        if (track.boneIndex >= poses.size()) continue;
        m_basePose[track.boneIndex] = { SampleTrack(track, baseTime, baseCache[ti]), true };
    }

    for (std::size_t ti = 0; ti < delta.tracks.size(); ++ti) {
        const auto& track = delta.tracks[ti];
        if (track.boneIndex >= poses.size() || !m_basePose[track.boneIndex].sampled) continue;
        BoneTRS& b = m_basePose[track.boneIndex].trs;
        const BoneTRS d = SampleTrack(track, t, deltaCache[ti]);
        for (int i = 0; i < 3; ++i) b.t[i] += d.t[i];
        for (int i = 0; i < 3; ++i) b.s[i] *= d.s[i];
        // The difference turns the bone first, the base after it: base x delta.
        const float r[4] = {
            b.r[3]*d.r[0] + b.r[0]*d.r[3] + b.r[1]*d.r[2] - b.r[2]*d.r[1],
            b.r[3]*d.r[1] - b.r[0]*d.r[2] + b.r[1]*d.r[3] + b.r[2]*d.r[0],
            b.r[3]*d.r[2] + b.r[0]*d.r[1] - b.r[1]*d.r[0] + b.r[2]*d.r[3],
            b.r[3]*d.r[3] - b.r[0]*d.r[0] - b.r[1]*d.r[1] - b.r[2]*d.r[2],
        };
        std::memcpy(b.r, r, sizeof(r));
    }

    for (std::size_t i = 0; i < poses.size(); ++i) {
        const auto& b = m_basePose[i];
        if (b.sampled) ComposeTRS(b.trs.t, b.trs.r, b.trs.s, poses[i].local);
    }
}

template std::size_t PoseInterpolator::FindKeyIndexForward<std::vector<KeyT>>(
    const std::vector<KeyT>&, float, std::size_t);
template std::size_t PoseInterpolator::FindKeyIndexForward<std::vector<KeyR>>(
    const std::vector<KeyR>&, float, std::size_t);
template std::size_t PoseInterpolator::FindKeyIndexForward<std::vector<KeyS>>(
    const std::vector<KeyS>&, float, std::size_t);

}} // namespace GGPKExp::Animation
