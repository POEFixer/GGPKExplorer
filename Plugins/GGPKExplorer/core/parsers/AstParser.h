#pragma once

#include "../Result.h"
#include <cstdint>
#include <string>
#include <vector>

namespace GGPKExp { namespace Parsers {

// One bone, linked first child / next sibling (BONES.md 1.2): both links are indices into the bone
// array. The file does not store a bone's parent; AstSkeletonBuilder derives it.
struct AstBone {
    std::string name;
    uint8_t nextSiblingIndex = 0xFF;  // 0xFF = the last child of its parent
    uint8_t firstChildIndex  = 0xFF;  // 0xFF = no children
    float transform[16] = {};         // row-major, relative to the parent; translation in [12][13][14]
};

// One clip's header record (BONES.md 5.2). KeyframeDecoder reads its keyframes.
struct AstAnimation {
    std::string name;
    std::string name2;                   // version 11 on: the clip a delta clip is played over, "" if none
    char        playbackType = 'n';      // 'l' = loop, 'n' = none, 'o' = once
    uint8_t     animBoneCount = 0;       // tracks in the keyframe block: the bones', then those of aux records
    uint8_t     fps = 30;                // key times count frames of this rate
    uint8_t     compressed = 0;          // version 10 on: 1 = the keys are differences from the clip name2
    // The keyframes' range: in the decompressed blob from version 8 on (header fields), in
    // AstSkeleton::rawInlineKeyframeBytes before it (found by the parser; 0 bytes when the
    // block is truncated).
    uint32_t    dataOffset = 0;
    uint32_t    dataSize = 0;
};

// Behind the clip headers from version 8 on: the keyframes of all clips (BONES.md 5.3.5).
struct AstAnimationTail {
    uint32_t sizeUncompressedTotal = 0;  // the sum of the clips' dataSize
    std::vector<uint8_t> compressedChunk;// as in the file; KeyframeDecoder unpacks it
};

struct AstSkeleton {
    uint8_t  version = 0;              // 0x02..0x0C are read; the game ships 6 to 12 (24.12.2026)
    std::vector<AstBone> bones;
    std::vector<AstAnimation> animations;

    // Empty before version 8.
    AstAnimationTail animationTail;

    // Why the clip list is cut short or without keyframes, "" when it is complete. The bones are
    // valid either way.
    std::string animationParseWarning;

    // Up to version 7 the keyframes stand between the clip headers: the bytes from the first header
    // to the end of the last block. Empty from version 8 on.
    std::vector<uint8_t> rawInlineKeyframeBytes;
};

Result<AstSkeleton> ParseAst(const uint8_t* data, size_t size);

}} // namespace GGPKExp::Parsers
