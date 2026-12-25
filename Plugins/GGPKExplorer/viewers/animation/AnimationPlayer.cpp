#include "AnimationPlayer.h"
#include "AnimationDefaults.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace GGPKExp { namespace Animation {

void AnimationPlayer::AttachSkeleton(const Parsers::AstSkeleton* skel) {
    Reset();
    m_skeleton = skel;
    if (!skel) return;

    m_animNames.reserve(skel->animations.size());
    for (const auto& a : skel->animations) m_animNames.push_back(a.name);
    m_clips.resize(skel->animations.size());
    m_clipParsed.assign(skel->animations.size(), false);

    const std::size_t idx = PickDefaultAnimIndex(m_animNames);
    if (idx != static_cast<std::size_t>(-1)) {
        SelectAnimation(idx);
        m_playing = false;
    }
}

void AnimationPlayer::Reset() {
    m_skeleton = nullptr;
    m_decoder = KeyframeDecoder{};
    m_clips.clear();
    m_clipParsed.clear();
    m_animNames.clear();
    m_warnings.clear();

    m_animIndex = -1;
    m_baseIndex = -1;
    m_posedClip = -1;
    m_time      = 0.0f;
    m_playing   = false;
    m_speed     = m_defaultSpeed;

    m_pose.clear();
    ResetSampling();
}

const AnimationClip* AnimationPlayer::SelectedClip() const {
    if (m_animIndex < 0 || static_cast<std::size_t>(m_animIndex) >= m_clips.size()) return nullptr;
    return &m_clips[static_cast<std::size_t>(m_animIndex)];
}

void AnimationPlayer::EnsureParsed(std::size_t animIndex) {
    if (m_clipParsed[animIndex]) return;
    m_clipParsed[animIndex] = true;

    AnimationClip& clip = m_clips[animIndex];
    std::string warn;
    // On failure the partial clip is kept: it can still be selected.
    if (!m_decoder.ParseAnimation(*m_skeleton, animIndex, clip, &warn) && !warn.empty())
        m_warnings.push_back("parse: " + warn);
    for (const auto& w : clip.warnings)
        m_warnings.push_back(clip.name + ": " + w);
}

void AnimationPlayer::SelectAnimation(std::size_t animIndex) {
    if (!m_skeleton) return;
    if (animIndex >= m_skeleton->animations.size()) return;

    std::string warn;
    if (!m_decoder.DecodeBlobIfNeeded(*m_skeleton, &warn)) {
        if (!warn.empty()) m_warnings.push_back("decode: " + warn);
        return;
    }

    EnsureParsed(animIndex);

    int baseIndex = -1;
    if (m_clips[animIndex].isDelta) {
        const std::string& baseName = m_clips[animIndex].baseName;
        const auto it = std::find(m_animNames.begin(), m_animNames.end(), baseName);
        if (it != m_animNames.end()) {
            const auto base = static_cast<std::size_t>(it - m_animNames.begin());
            EnsureParsed(base);
            if (!m_clips[base].isDelta) baseIndex = static_cast<int>(base);
        }
        if (baseIndex < 0) {
            const std::string w = "'" + m_animNames[animIndex] + "' changes the clip '" + baseName +
                                  "', which this skeleton does not have: it cannot be shown";
            if (std::find(m_warnings.begin(), m_warnings.end(), w) == m_warnings.end())
                m_warnings.push_back(w);
        }
    }

    m_animIndex = static_cast<int>(animIndex);
    m_baseIndex = baseIndex;
    m_time      = 0.0f;
    ResetSampling();
}

void AnimationPlayer::Play() {
    if (const AnimationClip* clip = SelectedClip()) {
        // A clip that plays once stands at its end when it is done: from there it
        // starts over (m_playing alone would only be cleared again).
        if (clip->playbackType != 'l' && m_time >= clip->duration) {
            m_time = 0.0f;
            ResetSampling();
        }
    }
    m_playing = true;
}

void AnimationPlayer::SeekSeconds(float t) {
    m_playing = false;
    float clamped = std::max(0.0f, t);
    if (const AnimationClip* clip = SelectedClip()) {
        if (clip->duration > 0.0f) clamped = std::min(clamped, clip->duration);
    }
    m_time = clamped;
    ResetSampling();
}

void AnimationPlayer::Tick(float dt) {
    if (!m_playing) return;
    const AnimationClip* clip = SelectedClip();
    if (!clip) return;

    // One pose, no playhead to move: shown until the user pauses it.
    if (clip->duration <= 0.0f) {
        m_time = 0.0f;
        return;
    }

    // A stall (the tab out of sight) moves the clip by 10 s at most.
    m_time += std::min(dt, 10.0f) * m_speed;

    if (clip->playbackType == 'l') {
        m_time = std::fmod(m_time, clip->duration);
    } else if (m_time >= clip->duration) {
        m_time    = clip->duration;
        m_playing = false;
    }
}

bool AnimationPlayer::UpdatePose(Parsers::ResolvedSkeleton& skel) {
    if (!m_skeleton || m_skeleton->bones.size() != skel.bones.size()) return false;

    const AnimationClip* clip = SelectedClip();
    const bool showClip = clip && (m_playing || m_time > 0.0f) && (!clip->isDelta || m_baseIndex >= 0);
    const int  posed    = showClip ? m_animIndex : -1;
    if (posed == m_posedClip && (posed < 0 || m_time == m_posedTime)) return false;
    m_posedClip = posed;
    m_posedTime = m_time;

    // Always from the bind pose: bones the clip does not animate stand there, not where
    // another clip left them.
    if (!showClip) {
        for (std::size_t i = 0; i < skel.bones.size(); ++i)
            std::memcpy(skel.bones[i].localTransform, m_skeleton->bones[i].transform, sizeof(float) * 16);
    } else {
        m_pose.resize(skel.bones.size());
        for (std::size_t i = 0; i < skel.bones.size(); ++i)
            std::memcpy(m_pose[i].local, m_skeleton->bones[i].transform, sizeof(float) * 16);
        if (clip->isDelta)
            m_interpolator.SampleDelta(m_clips[static_cast<std::size_t>(m_baseIndex)], *clip, m_time,
                                       m_pose, m_baseCache, m_kfCache);
        else
            m_interpolator.Sample(*clip, m_time, m_pose, m_kfCache);
        for (std::size_t i = 0; i < skel.bones.size(); ++i)
            std::memcpy(skel.bones[i].localTransform, m_pose[i].local, sizeof(float) * 16);
    }
    Parsers::RecomposeWorldTransforms(skel);
    return true;
}

void AnimationPlayer::InjectClipForTesting(AnimationClip clip) {
    m_clips.clear();
    m_clipParsed.clear();
    m_clips.push_back(std::move(clip));
    m_clipParsed.push_back(true);

    m_animIndex = 0;
    m_time      = 0.0f;
    m_playing   = false;   // tests call Play() explicitly
    ResetSampling();
}

uint32_t AnimationPlayer::CurrentFrame() const {
    const AnimationClip* clip = SelectedClip();
    // Key times are frame / fps: a playhead on frame N can come back a rounding error below N.
    return clip ? static_cast<uint32_t>(m_time * static_cast<float>(clip->fps) + 0.001f) : 0;
}

}} // namespace GGPKExp::Animation
