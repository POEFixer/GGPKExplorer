#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp { namespace Animation {

// Keyframes as arrays C, B and A of the file hold them, except `time`: seconds here, frames there
// (KeyframeDecoder divides by the clip's fps).
struct KeyT  { float time; float value[3]; };    // C: translation
struct KeyR  { float time; float value[4]; };    // B: rotation, quaternion xyzw
struct KeyS  { float time; float value[3]; };    // A: scale

// One bone's animation curves: a channel with one key is constant, one without keys is the
// identity.
struct BoneTrack {
    uint16_t boneIndex = 0xFFFF;                 // index into the skeleton's bones
    std::vector<KeyT>  translation;
    std::vector<KeyR>  rotation;
    std::vector<KeyS>  scale;
};

// One decoded clip.
struct AnimationClip {
    std::string name;
    std::string baseName;                        // the clip a delta clip is played over, "" if none
    bool        isDelta      = false;            // the keys are differences from baseName's pose
    char        playbackType = 'n';              // 'l' = loop, 'n' = none, 'o' = once
    uint8_t     fps          = 30;
    float       duration     = 0.0f;             // seconds: the last key's time
    std::vector<BoneTrack> tracks;               // one per bone, in bone order
    std::vector<std::string> warnings;           // what the decoder stopped at or did not expect
};

// A bone's local transform at one time, row-major with row vectors: S * R * T.
struct BonePose {
    float local[16];
};

}} // namespace GGPKExp::Animation
