#include "AstParser.h"
#include "../BinaryReader.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace GGPKExp { namespace Parsers {

namespace {
// The fixed part of an aux-bone record, by version. Behind it stands a name whose length is the
// record's byte 0. (The 92 bytes of the game's onAuxBoneRecord are its struct in memory.)
constexpr size_t AuxBoneFixedSize(uint8_t version) {
    if (version <= 0x03) return 43;
    if (version <= 0x05) return 51;
    if (version == 0x06) return 52;
    if (version <= 0x08) return 56;
    return 60;
}

// From version 8 on a flag byte stands between a bone name's length and the name.
constexpr bool HasNameFlagByte(uint8_t version) {
    return version >= 0x08;
}

// The shortest animation header (version < 8, no name): what one record takes at least.
constexpr size_t kMinAnimationHeaderSize = 5;

Result<AstAnimation>     ParseOneAnimation(BinaryReader& reader, uint8_t version);
Result<AstAnimationTail> ParseAnimationTail(BinaryReader& reader);
Result<void>             SkipInlineKeyframeBlock(BinaryReader& reader, uint8_t animBoneCount);

std::string HexByte(uint8_t value) {
    char text[8];
    std::snprintf(text, sizeof(text), "0x%02X", value);
    return text;
}

// A name: ASCII without a terminator. Its length byte stands in the fixed header.
Result<std::string> ReadAsciiBody(BinaryReader& reader, uint8_t len) {
    if (len == 0) return Result<std::string>::Ok(std::string());
    if (reader.Remaining() < len)
        return Result<std::string>::Fail("Truncated string bytes");
    return Result<std::string>::Ok(reader.ReadString(len));
}

// The game refuses any other playback byte too.
bool IsValidPlayback(uint8_t b) {
    return b == 'l' || b == 'n' || b == 'o';
}

// The fixed header by version, in byte order; the name and name2 follow it (BONES.md 5.2):
//   2-7    5 bytes: animBoneCount, unknown_b74, fps, playback, length of the name
//   8-9   13 bytes: ... then dataOffset u32, dataSize u32
//   10    14 bytes: `compressed` stands behind playback
//   11-12 15 bytes: the length of name2 stands behind that of the name
Result<AstAnimation> ParseOneAnimation(BinaryReader& reader, uint8_t version) {
    AstAnimation anim;
    uint8_t animBoneCount  = 0;
    uint8_t fps            = 30;
    uint8_t playback       = 0;
    uint8_t compressed     = 0;
    uint8_t string1_length = 0;
    uint8_t string2_length = 0;
    uint32_t dataOffset    = 0;
    uint32_t dataSize      = 0;

    if (version < 0x08) {
        if (reader.Remaining() < 5)
            return Result<AstAnimation>::Fail("Truncated v<8 header");
        animBoneCount  = reader.Read<uint8_t>();
        reader.Skip(1);   // unknown_b74
        fps            = reader.Read<uint8_t>();
        playback       = reader.Read<uint8_t>();
        string1_length = reader.Read<uint8_t>();
    } else if (version <= 0x09) {
        if (reader.Remaining() < 13)
            return Result<AstAnimation>::Fail("Truncated v8-9 header");
        animBoneCount  = reader.Read<uint8_t>();
        reader.Skip(1);   // unknown_b74
        fps            = reader.Read<uint8_t>();
        playback       = reader.Read<uint8_t>();
        string1_length = reader.Read<uint8_t>();
        dataOffset     = reader.Read<uint32_t>();
        dataSize       = reader.Read<uint32_t>();
    } else if (version == 0x0A) {
        if (reader.Remaining() < 14)
            return Result<AstAnimation>::Fail("Truncated v10 header");
        animBoneCount  = reader.Read<uint8_t>();
        reader.Skip(1);   // unknown_b74
        fps            = reader.Read<uint8_t>();
        playback       = reader.Read<uint8_t>();
        compressed     = reader.Read<uint8_t>();
        string1_length = reader.Read<uint8_t>();
        dataOffset     = reader.Read<uint32_t>();
        dataSize       = reader.Read<uint32_t>();
    } else {
        if (reader.Remaining() < 15)
            return Result<AstAnimation>::Fail("Truncated v11+ header");
        animBoneCount  = reader.Read<uint8_t>();
        reader.Skip(1);   // unknown_b74
        fps            = reader.Read<uint8_t>();
        playback       = reader.Read<uint8_t>();
        compressed     = reader.Read<uint8_t>();
        string1_length = reader.Read<uint8_t>();
        string2_length = reader.Read<uint8_t>();
        dataOffset     = reader.Read<uint32_t>();
        dataSize       = reader.Read<uint32_t>();
    }

    if (!reader.IsValid())
        return Result<AstAnimation>::Fail("Reader invalid after header");

    if (!IsValidPlayback(playback))
        return Result<AstAnimation>::Fail(
            "Invalid playback byte " + HexByte(playback));

    // Versions without the field leave it 0.
    if (version >= 0x0A && compressed > 1)
        return Result<AstAnimation>::Fail(
            "Invalid compressed byte " + HexByte(compressed));

    auto name1Result = ReadAsciiBody(reader, string1_length);
    if (!name1Result)
        return Result<AstAnimation>::Fail("name1: " + name1Result.error);

    std::string name2;
    if (version >= 0x0B && string2_length != 0) {
        auto name2Result = ReadAsciiBody(reader, string2_length);
        if (!name2Result)
            return Result<AstAnimation>::Fail("name2: " + name2Result.error);
        name2 = std::move(name2Result.value);
    }

    anim.name          = std::move(name1Result.value);
    anim.name2         = std::move(name2);
    anim.playbackType  = static_cast<char>(playback);
    anim.animBoneCount = animBoneCount;
    anim.fps           = fps;
    anim.compressed    = compressed;
    anim.dataOffset    = dataOffset;
    anim.dataSize      = dataSize;

    return Result<AstAnimation>::Ok(std::move(anim));
}

// The tail (BONES.md 5.3.5): [u32 unpacked size][u32 packed size][u32 index size][index][packed
// keyframes]. Nothing here needs the index.
Result<AstAnimationTail> ParseAnimationTail(BinaryReader& reader) {
    if (reader.Remaining() < 12)
        return Result<AstAnimationTail>::Fail("Truncated trailer");

    AstAnimationTail tail;
    tail.sizeUncompressedTotal = reader.Read<uint32_t>();
    const uint32_t sizeCompressed = reader.Read<uint32_t>();
    const uint32_t sizeIndex      = reader.Read<uint32_t>();

    if (!reader.IsValid())
        return Result<AstAnimationTail>::Fail("Reader invalid after trailer");

    if (reader.Remaining() < sizeIndex)
        return Result<AstAnimationTail>::Fail("Truncated index chunk");
    reader.Skip(sizeIndex);

    if (reader.Remaining() < sizeCompressed)
        return Result<AstAnimationTail>::Fail("Truncated compressed chunk");
    tail.compressedChunk = reader.ReadBytes(sizeCompressed);

    if (!reader.IsValid())
        return Result<AstAnimationTail>::Fail("Reader invalid after chunk copy");

    return Result<AstAnimationTail>::Ok(std::move(tail));
}

// Steps over the keyframe block behind a clip header (version 2 to 7): per track 29 bytes (flags,
// callbackArg, six counts) and six arrays. KeyframeDecoder::ParseTrack reads the same layout.
Result<void> SkipInlineKeyframeBlock(BinaryReader& reader, uint8_t animBoneCount) {
    constexpr size_t kFlagsByteSize     = 1;
    constexpr size_t kCallbackArgSize   = 4;
    constexpr size_t kPerBoneHeaderSize = kFlagsByteSize + kCallbackArgSize + 6 * sizeof(uint32_t); // = 29
    constexpr size_t kStride16 = 16;
    constexpr size_t kStride20 = 20;

    for (uint8_t b = 0; b < animBoneCount; ++b) {
        if (reader.Remaining() < kPerBoneHeaderSize)
            return Result<void>::Fail(
                "Truncated inline keyframe header (bone " + std::to_string(b) + ")");

        reader.Skip(kFlagsByteSize + kCallbackArgSize);
        uint32_t kfCountA = reader.Read<uint32_t>();
        uint32_t kfCountB = reader.Read<uint32_t>();
        uint32_t kfCountC = reader.Read<uint32_t>();
        uint32_t kfCountD = reader.Read<uint32_t>();
        uint32_t kfCountE = reader.Read<uint32_t>();
        uint32_t kfCountF = reader.Read<uint32_t>();

        if (!reader.IsValid())
            return Result<void>::Fail(
                "Reader invalid in inline keyframe header (bone " + std::to_string(b) + ")");

        // In 64 bits: the counts are the file's word and their sum can pass 4 GB.
        const uint64_t payloadSize =
            static_cast<uint64_t>(kfCountA) * kStride16 +
            static_cast<uint64_t>(kfCountB) * kStride20 +
            static_cast<uint64_t>(kfCountC) * kStride16 +
            static_cast<uint64_t>(kfCountD) * kStride16 +
            static_cast<uint64_t>(kfCountE) * kStride20 +
            static_cast<uint64_t>(kfCountF) * kStride16;

        if (payloadSize > static_cast<uint64_t>(reader.Remaining()))
            return Result<void>::Fail(
                "Truncated inline keyframe payload (bone " + std::to_string(b) + ")");

        reader.Skip(static_cast<size_t>(payloadSize));
    }
    return Result<void>::Ok();
}

} // anonymous namespace

Result<AstSkeleton> ParseAst(const uint8_t* data, size_t size) {
    if (!data || size < 8)
        return Result<AstSkeleton>::Fail("Data too small for AST header");

    BinaryReader reader(data, size);
    AstSkeleton result;

    // The header: BONES.md 1.1.
    uint8_t version          = reader.Read<uint8_t>();
    uint8_t boneCount        = reader.Read<uint8_t>();
    reader.Skip(1); // aux-bone count threshold (a safety check of the game)
    const uint32_t animationCount = reader.Read<uint32_t>();
    // The aux-bone records between the bones and the clips.
    uint8_t auxRecordCount   = reader.Read<uint8_t>();

    if (!reader.IsValid())
        return Result<AstSkeleton>::Fail("Failed to read AST header");

    // The game's own check: 0x02..0x0C, a smaller value wraps.
    if (static_cast<uint8_t>(version - 2) > 10)
        return Result<AstSkeleton>::Fail("Unknown AST version: " + HexByte(version));

    result.version = version;

    if (boneCount == 0)
        return Result<AstSkeleton>::Ok(std::move(result));

    const bool hasFlagByte = HasNameFlagByte(version);

    // Per bone: next sibling, first child, matrix (64 bytes), length of the name, a flag from
    // version 8 on, the name (BONES.md 1.2).
    result.bones.reserve(boneCount);
    for (uint8_t i = 0; i < boneCount; ++i) {
        size_t minRec = 67 + (hasFlagByte ? 1u : 0u);
        if (reader.Remaining() < minRec) {
            return Result<AstSkeleton>::Fail("Truncated bone record #" + std::to_string(i));
        }

        uint8_t nextSiblingIdx = reader.Read<uint8_t>();
        uint8_t firstChildIdx  = reader.Read<uint8_t>();

        float matrix[16];
        for (int k = 0; k < 16; ++k)
            matrix[k] = reader.Read<float>();

        uint8_t nameLen = reader.Read<uint8_t>();
        if (hasFlagByte)
            reader.Skip(1);

        if (reader.Remaining() < nameLen) {
            return Result<AstSkeleton>::Fail("Truncated bone name #" + std::to_string(i));
        }

        AstBone bone;
        bone.nextSiblingIndex = nextSiblingIdx;
        bone.firstChildIndex  = firstChildIdx;
        std::memcpy(bone.transform, matrix, sizeof(matrix));

        if (nameLen > 0) {
            std::string rawName = reader.ReadString(nameLen);
            auto pipePos = rawName.find('|');
            bone.name = (pipePos != std::string::npos) ? rawName.substr(0, pipePos) : rawName;
        }

        result.bones.push_back(std::move(bone));
    }

    // Behind the bones (BONES.md 5): aux-bone records, clip headers, and from version 8 on the tail.
    // Damage from here on ends the reading with a warning; the bones and the clips read so far stay.

    // The aux bones have no use here: their records are stepped over.
    if (auxRecordCount > 0) {
        const size_t fixedSize = AuxBoneFixedSize(version);
        for (uint8_t i = 0; i < auxRecordCount; ++i) {
            if (reader.Remaining() < fixedSize) {
                result.animationParseWarning =
                    "Truncated aux-bone fixed record #" + std::to_string(i);
                return Result<AstSkeleton>::Ok(std::move(result));
            }
            const uint8_t nameLen = *reader.CurrentPtr();
            const size_t recordSize = fixedSize + nameLen;
            if (reader.Remaining() < recordSize) {
                result.animationParseWarning =
                    "Truncated aux-bone name #" + std::to_string(i);
                return Result<AstSkeleton>::Ok(std::move(result));
            }
            reader.Skip(recordSize);
        }
    }

    const size_t animSectionStart = reader.Position();
    // The count is the file's word: never reserve more than the rest of the file can hold.
    result.animations.reserve((std::min)(static_cast<size_t>(animationCount),
                                         reader.Remaining() / kMinAnimationHeaderSize));
    for (uint32_t i = 0; i < animationCount; ++i) {
        auto animResult = ParseOneAnimation(reader, version);
        if (!animResult) {
            result.animationParseWarning =
                "Animation #" + std::to_string(i) + ": " + animResult.error;
            break;
        }

        if (version <= 7) {
            // The header of these versions names no data range: it is the block just behind it,
            // recorded relative to rawInlineKeyframeBytes.
            const size_t blockStart = reader.Position();
            auto skipResult = SkipInlineKeyframeBlock(reader, animResult.value.animBoneCount);
            if (skipResult) {
                animResult.value.dataOffset = static_cast<uint32_t>(blockStart - animSectionStart);
                animResult.value.dataSize   = static_cast<uint32_t>(reader.Position() - blockStart);
            }
            if (!skipResult) {
                result.animationParseWarning =
                    "Animation #" + std::to_string(i) + " inline keyframes: " + skipResult.error;
                // The header is good: the clip is listed without keys.
                result.animations.push_back(std::move(animResult.value));
                break;
            }
        }

        result.animations.push_back(std::move(animResult.value));
    }

    if (version <= 7 && !result.animations.empty()) {
        const size_t animSectionEnd = reader.Position();
        if (animSectionEnd >= animSectionStart && animSectionEnd <= size) {
            result.rawInlineKeyframeBytes.assign(
                data + animSectionStart,
                data + animSectionEnd);
        }
    }

    // What a tail means without a clip is not known: it is not read.
    if (version >= 0x08 && animationCount > 0 && result.animationParseWarning.empty()) {
        auto tailResult = ParseAnimationTail(reader);
        if (!tailResult) {
            result.animationParseWarning = "Tail block: " + tailResult.error;
        } else {
            result.animationTail = std::move(tailResult.value);
        }
    }

    return Result<AstSkeleton>::Ok(std::move(result));
}

}} // namespace GGPKExp::Parsers
