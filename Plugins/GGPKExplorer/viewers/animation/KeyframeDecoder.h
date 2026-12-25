#pragma once

#include "AnimationTypes.h"
#include "../../core/parsers/AstParser.h"

#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp { namespace Animation {

// Turns the packed keyframes of an .ast into AnimationClips: the blob is unpacked once per skeleton
// (50 to 150 ms for a monster rig), a clip is decoded when it is asked for. Format: BONES.md 5.3.
//
// Drawing thread only: the Oodle settings are per thread, the state is not locked.
class KeyframeDecoder {
public:
    // Unpacks the blob on the first call; later calls return its outcome (a failure is not tried
    // again, nor named again in *warning), as when Oodle is not loaded.
    //
    // Versions 5 to 7 keep their keyframes unpacked in rawInlineKeyframeBytes: nothing to do.
    // Before version 5 the rotation keys are encoded: refused (no shipped file is that old).
    bool DecodeBlobIfNeeded(const Parsers::AstSkeleton& skel,
                            std::string* warning = nullptr);

    // Decodes one clip; DecodeBlobIfNeeded must have succeeded. clip.tracks gets one entry per
    // bone record. Behind those a clip can carry tracks of the file's aux records (lights and the
    // like, header byte 7 counts them): they number the aux records, not the bones, and are
    // stepped over.
    //
    // The records must use exactly anim.dataSize bytes, as in the game. Damage ends the clip with
    // a line in clip.warnings and what was read stays; false with *warning is for a clip that
    // cannot be read at all.
    bool ParseAnimation(const Parsers::AstSkeleton& skel,
                        std::size_t animIndex,
                        AnimationClip& out,
                        std::string* warning = nullptr);

private:
    std::vector<uint8_t> m_blob;
    bool m_blobReady = false;
    bool m_oodleAttempted = false;              // a failure is final

    // Reads one record at the cursor and moves it behind: the header and the arrays A to F.
    // `isBone` is false for a track of an aux record: `out` is left alone.
    static bool ParseTrack(const uint8_t* base,
                           std::size_t& cursor,
                           std::size_t limit,
                           uint8_t version,
                           float fps,
                           BoneTrack& out,
                           bool& isBone,
                           std::string* warn);
};

}} // namespace GGPKExp::Animation
