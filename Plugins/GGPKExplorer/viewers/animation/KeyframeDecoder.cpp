#include "KeyframeDecoder.h"

#include "../../lib/ggpk/Oodle.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace GGPKExp { namespace Animation {

namespace {

// The header of one record: flags, callbackArg and six counts, from version 10 on one more
// number.
constexpr std::size_t kPerBoneHeaderV9  = 29;
constexpr std::size_t kPerBoneHeaderV10 = 33;

constexpr std::size_t kStrideA = 16;
constexpr std::size_t kStrideB = 20;
constexpr std::size_t kStrideC = 16;
constexpr std::size_t kStrideD = 16;
constexpr std::size_t kStrideE = 20;
constexpr std::size_t kStrideF = 16;

template <typename T>
bool ReadAt(const uint8_t* base, std::size_t& cursor, std::size_t limit, T& out) {
    if (cursor + sizeof(T) > limit) return false;
    std::memcpy(&out, base + cursor, sizeof(T));
    cursor += sizeof(T);
    return true;
}

} // anonymous namespace

bool KeyframeDecoder::DecodeBlobIfNeeded(const Parsers::AstSkeleton& skel,
                                        std::string* warning) {
    if (m_blobReady) return true;
    if (m_oodleAttempted) return false;
    m_oodleAttempted = true;

    if (skel.version < 5) {
        if (warning) *warning = "clips of format version " + std::to_string(skel.version) +
                                " are not supported (encoded rotation keys)";
        return false;
    }
    if (skel.version <= 7) {
        m_blobReady = true;
        return true;
    }

    if (skel.animationTail.compressedChunk.empty() ||
        skel.animationTail.sizeUncompressedTotal == 0) {
        // No clips.
        m_blob.clear();
        m_blobReady = true;
        return true;
    }

    // The blob is the clips' keyframes one after another. A size that says something else is
    // a damaged file: refused before it sizes a buffer.
    uint64_t clipBytes = 0;
    for (const auto& anim : skel.animations) clipBytes += anim.dataSize;
    if (clipBytes != skel.animationTail.sizeUncompressedTotal) {
        if (warning) *warning = "the keyframe data is " + std::to_string(skel.animationTail.sizeUncompressedTotal) +
                                " bytes, the clips need " + std::to_string(clipBytes);
        return false;
    }

    if (!GGPK::Oodle::IsLoaded()) {
        if (warning) *warning = "Oodle DLL not loaded; call EnsureOodleLoaded() first";
        return false;
    }

    GGPK::Oodle::Settings settings{};
    settings.chunkSize = 256 * 1024;
    settings.compressor = GGPK::Oodle::Compressor::Leviathan;  // for packing only: unpacking takes any
    settings.enableCompressing = false;
    GGPK::Oodle::Initialize(settings);

    try {
        m_blob.resize(skel.animationTail.sizeUncompressedTotal);
    } catch (const std::bad_alloc&) {
        if (warning) *warning = "no memory for " + std::to_string(clipBytes / (1024 * 1024)) + " MB of keyframes";
        return false;
    }
    intptr_t written = GGPK::Oodle::Decompress(
        skel.animationTail.compressedChunk.data(),
        static_cast<intptr_t>(skel.animationTail.compressedChunk.size()),
        m_blob.data(),
        static_cast<intptr_t>(m_blob.size()));

    if (written != static_cast<intptr_t>(m_blob.size())) {
        if (warning) {
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                          "Oodle decompress returned %lld, expected %zu",
                          (long long)written, m_blob.size());
            *warning = buf;
        }
        m_blob.clear();
        return false;
    }

    m_blobReady = true;
    return true;
}

bool KeyframeDecoder::ParseAnimation(const Parsers::AstSkeleton& skel,
                                    std::size_t animIndex,
                                    AnimationClip& out,
                                    std::string* warning) {
    out = AnimationClip{};

    if (!m_blobReady) {
        if (warning) *warning = "blob not decoded; call DecodeBlobIfNeeded first";
        return false;
    }
    if (animIndex >= skel.animations.size()) {
        if (warning) *warning = "animIndex out of range";
        return false;
    }

    const auto& anim = skel.animations[animIndex];
    out.name         = anim.name;
    out.baseName     = anim.name2;
    out.isDelta      = anim.compressed == 1 && !anim.name2.empty();
    out.playbackType = anim.playbackType;
    out.fps          = anim.fps != 0 ? anim.fps : 30;
    out.tracks.reserve(anim.animBoneCount);

    const std::vector<uint8_t>& blob = skel.version <= 7 ? skel.rawInlineKeyframeBytes : m_blob;
    const std::size_t start  = anim.dataOffset;
    const std::size_t length = anim.dataSize;
    if (start + length > blob.size()) {
        if (warning) *warning = "anim dataOffset+dataSize exceeds blob bounds";
        return false;
    }

    std::size_t cursor = start;
    const std::size_t limit  = start + length;
    const uint8_t*   base    = blob.data();

    for (std::size_t b = 0; b < anim.animBoneCount; ++b) {
        BoneTrack track;
        bool isBone = true;
        std::string boneWarn;
        if (!ParseTrack(base, cursor, limit, skel.version, static_cast<float>(out.fps),
                        track, isBone, &boneWarn)) {
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                          "bone %zu/%u parse failed: %s",
                          b, (unsigned)anim.animBoneCount, boneWarn.c_str());
            out.warnings.emplace_back(buf);
            break;
        }
        if (isBone) out.tracks.push_back(std::move(track));
    }

    if (cursor != limit && out.warnings.empty()) {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "cursor advance %zu != anim.dataSize %zu",
                      cursor - start, length);
        out.warnings.emplace_back(buf);
    }

    const auto extend = [&out](const auto& keys) {
        for (const auto& k : keys)
            if (k.time > out.duration && std::isfinite(k.time)) out.duration = k.time;
    };
    for (const auto& tr : out.tracks) {
        extend(tr.translation);
        extend(tr.rotation);
        extend(tr.scale);
    }

    return true;
}

bool KeyframeDecoder::ParseTrack(const uint8_t* base,
                                 std::size_t& cursor,
                                 std::size_t limit,
                                 uint8_t version,
                                 float fps,
                                 BoneTrack& out,
                                 bool& isBone,
                                 std::string* warn) {
    const std::size_t headerSize = (version >= 10) ? kPerBoneHeaderV10 : kPerBoneHeaderV9;
    if (cursor + headerSize > limit) {
        if (warn) *warn = "per-bone header truncated";
        return false;
    }

    uint8_t  flagsByte;
    uint32_t callbackArg, ca, cb, cc, cd, ce, cf;
    ReadAt(base, cursor, limit, flagsByte);
    ReadAt(base, cursor, limit, callbackArg);
    ReadAt(base, cursor, limit, ca);
    ReadAt(base, cursor, limit, cb);
    ReadAt(base, cursor, limit, cc);
    ReadAt(base, cursor, limit, cd);
    ReadAt(base, cursor, limit, ce);
    ReadAt(base, cursor, limit, cf);
    if (version >= 10) {
        uint32_t extra_float;
        ReadAt(base, cursor, limit, extra_float);   // not the clip's length: it equals it in 1 of 79,052 clips
        (void)extra_float;
    }

    const std::size_t needed =
          static_cast<std::size_t>(ca) * kStrideA
        + static_cast<std::size_t>(cb) * kStrideB
        + static_cast<std::size_t>(cc) * kStrideC
        + static_cast<std::size_t>(cd) * kStrideD
        + static_cast<std::size_t>(ce) * kStrideE
        + static_cast<std::size_t>(cf) * kStrideF;
    if (cursor + needed > limit) {
        if (warn) *warn = "per-bone arrays truncated";
        return false;
    }

    // flags 0: the track of bone `callbackArg`. Anything else (1 in every shipped file) is the
    // track of the file's aux record `callbackArg`; taken for a bone it moves the root by
    // hundreds of units.
    isBone = (flagsByte == 0);
    if (!isBone) {
        cursor += needed;
        return true;
    }
    out.boneIndex = static_cast<uint16_t>((std::min)(callbackArg, uint32_t{0xFFFF}));

    // The arrays, as the shipped clips show (24.12.2026; every B key is a unit quaternion):
    //   A scale, B rotation (xyzw), C translation; key times are frames.
    //   F one number per key in its third float, 0 to about 1.3 like an opacity, on bones of
    //     effect meshes whose flag byte is 1 (from version 8 on). Not shown.
    //   D and E are used by aux records alone.

    out.scale.reserve(ca);
    for (uint32_t i = 0; i < ca; ++i) {
        KeyS k;
        std::memcpy(&k.time,  base + cursor, 4);
        k.time /= fps;
        std::memcpy(k.value,  base + cursor + 4, 12);
        cursor += kStrideA;
        out.scale.push_back(k);
    }

    out.rotation.reserve(cb);
    for (uint32_t i = 0; i < cb; ++i) {
        KeyR k;
        std::memcpy(&k.time,  base + cursor, 4);
        k.time /= fps;
        std::memcpy(k.value,  base + cursor + 4, 16);
        cursor += kStrideB;
        out.rotation.push_back(k);
    }

    out.translation.reserve(cc);
    for (uint32_t i = 0; i < cc; ++i) {
        KeyT k;
        std::memcpy(&k.time,  base + cursor, 4);
        k.time /= fps;
        std::memcpy(k.value,  base + cursor + 4, 12);
        cursor += kStrideC;
        out.translation.push_back(k);
    }

    cursor += static_cast<std::size_t>(cd) * kStrideD;
    cursor += static_cast<std::size_t>(ce) * kStrideE;
    cursor += static_cast<std::size_t>(cf) * kStrideF;

    return true;
}

}} // namespace GGPKExp::Animation
