#pragma once

#include "AnimationTypes.h"
#include "KeyframeDecoder.h"
#include "PoseInterpolator.h"
#include "../../core/parsers/AstParser.h"
#include "../../core/parsers/AstSkeletonBuilder.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp { namespace Animation {

// Plays one clip of a skeleton: AttachSkeleton, then per frame Tick and UpdatePose. The first
// SelectAnimation of a skeleton unpacks its keyframes (KeyframeDecoder).
//
// The loop policy is the clip's playbackType: 'l' loops, every other clip plays
// once and pauses at its end; Play there starts it over. A clip of one pose
// (duration 0) has no end: it is shown until it is paused.
//
// A delta clip is played over the clip it names as its base.
//
// Drawing thread only. The skeleton must outlive the player or the next Reset.
class AnimationPlayer {
public:
    void AttachSkeleton(const Parsers::AstSkeleton* skel);

    void SelectAnimation(std::size_t animIndex);
    std::size_t SelectedAnimIndex() const {
        return (m_animIndex < 0) ? static_cast<std::size_t>(-1)
                                 : static_cast<std::size_t>(m_animIndex);
    }

    void Play();
    void Pause() { m_playing = false; }
    void SeekSeconds(float t);                        // pauses

    void Tick(float dtSeconds);

    // Brings `skel` (built from the attached skeleton, whose bind pose it holds at first) to
    // the pose to show: the selected clip at the playhead while it plays or stands past 0,
    // else the bind pose. Paused at 0 is the bind pose on purpose: a freshly opened mesh
    // whose vertices are baked in a pose (corpses) must not be moved by its first clip.
    // Returns true when it changed `skel`, false when the pose is already there.
    bool UpdatePose(Parsers::ResolvedSkeleton& skel);

    // For tests: `clip` becomes the only clip and is selected.
    void InjectClipForTesting(AnimationClip clip);

    bool        IsPlaying()   const { return m_playing; }
    float       CurrentTime() const { return m_time; }
    uint32_t    CurrentFrame() const;
    float       Speed()       const { return m_speed; }   // 1 = the clip's own speed
    // Also the speed Reset goes back to: the user's choice outlives a change of the model.
    void        SetSpeed(float s)   { m_speed = s; m_defaultSpeed = s; }

    const std::vector<std::string>&   AnimNames()   const { return m_animNames; }
    const std::vector<AnimationClip>& Clips()       const { return m_clips; }
    // Clips are parsed when they are first selected: before that, Clips()[i] is empty.
    bool IsParsed(std::size_t i)  const { return i < m_clipParsed.size() && m_clipParsed[i]; }
    const std::vector<std::string>&   GetWarnings() const { return m_warnings; }

    void Reset();

private:
    const Parsers::AstSkeleton* m_skeleton = nullptr;
    KeyframeDecoder             m_decoder;
    PoseInterpolator            m_interpolator;
    std::vector<AnimationClip>  m_clips;              // one per AstSkeleton::animations
    std::vector<bool>           m_clipParsed;
    std::vector<std::string>    m_animNames;
    std::vector<std::string>    m_warnings;

    int   m_animIndex = -1;     // the selected clip; -1 = none
    int   m_baseIndex = -1;     // the clip a selected delta clip is played over; -1 = none
    float m_time      = 0.0f;   // playhead in seconds
    bool  m_playing   = false;
    float m_speed     = 1.0f;
    float m_defaultSpeed = 1.0f;

    // What UpdatePose left in the skeleton: this clip at this time, -1 = the bind pose.
    int   m_posedClip = -1;
    float m_posedTime = 0.0f;

    // Sampling scratch (reused across frames).
    std::vector<BonePose>                          m_pose;
    std::vector<PoseInterpolator::TrackIndexCache> m_kfCache;
    std::vector<PoseInterpolator::TrackIndexCache> m_baseCache;

    const AnimationClip* SelectedClip() const;
    void EnsureParsed(std::size_t animIndex);
    void ResetSampling() { m_kfCache.clear(); m_baseCache.clear(); }
};

}} // namespace GGPKExp::Animation
