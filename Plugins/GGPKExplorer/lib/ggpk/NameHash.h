#pragma once
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <string>

namespace GGPK {

/// The hashes of file paths in the Index. Their results must equal those of the C# LibGGPK3.
namespace NameHash {

    /// MurmurHash64A, used since PoE 3.21.2. The input is lowercased UTF-8; a trailing '/' does
    /// not count.
    inline uint64_t MurmurHash64A(const uint8_t* data, size_t length, uint64_t seed = 0x1337B33F) {
        if (length == 0)
            return 0xF42A94E69CFF42FEull;

        while (length > 0 && data[length - 1] == '/')
            --length;
        if (length == 0)
            return 0xF42A94E69CFF42FEull;

        constexpr uint64_t m = 0xC6A4A7935BD1E995ull;
        constexpr int r = 47;

        seed ^= static_cast<uint64_t>(length) * m;

        const uint8_t* p = data;
        const uint8_t* end = data + (length / 8) * 8;

        while (p < end) {
            uint64_t k;
            std::memcpy(&k, p, 8); // little-endian safe on x64
            k *= m;
            seed = (seed ^ (k ^ (k >> r)) * m) * m;
            p += 8;
        }

        size_t remaining = length % 8;
        if (remaining != 0) {
            uint64_t k = 0;   // the bytes left, zero-extended
            std::memcpy(&k, p, remaining);
            seed = (seed ^ k) * m;
        }

        seed = (seed ^ (seed >> r)) * m;
        return seed ^ (seed >> r);
    }

    /// FNV1a, used before PoE 3.21.2: over the path with A-Z lowered and "++" appended; a
    /// trailing '/' does not count.
    inline uint64_t FNV1a64Hash(const uint8_t* data, size_t length) {
        uint64_t hash = 0xCBF29CE484222325ull;
        constexpr uint64_t FNV_prime = 0x100000001B3ull;

        while (length > 0 && data[length - 1] == '/')
            --length;

        for (size_t i = 0; i < length; ++i) {
            uint64_t ch = data[i];
            if (ch >= 'A' && ch <= 'Z')
                ch = ch + ('a' - 'A');
            hash = (hash ^ ch) * FNV_prime;
        }

        hash = (hash ^ static_cast<uint64_t>('+')) * FNV_prime;
        hash = (hash ^ static_cast<uint64_t>('+')) * FNV_prime;

        return hash;
    }

    /// The lowering before MurmurHash64A, one rule for both callers (Index::ParsePaths and
    /// ComputeHash): A-Z only, every other byte unchanged, as std::tolower does in the "C"
    /// locale. Gate: tools/ggpk_bundle_test hash_lowering.
    inline constexpr uint8_t AsciiLower(uint8_t c) {
        return (c >= 'A' && c <= 'Z') ? static_cast<uint8_t>(c + ('a' - 'A')) : c;
    }

    /// The hash of a path in any letter case. Index::ParseIndexData finds out `useMurmur`.
    inline uint64_t ComputeHash(const std::string& path, bool useMurmur) {
        if (useMurmur) {
            uint8_t local[512];
            std::string heap;
            uint8_t* lower = local;
            if (path.size() > sizeof(local)) {
                heap.resize(path.size());
                lower = reinterpret_cast<uint8_t*>(heap.data());
            }
            for (size_t i = 0; i < path.size(); ++i)
                lower[i] = AsciiLower(static_cast<uint8_t>(path[i]));
            return MurmurHash64A(lower, path.size());
        } else {
            return FNV1a64Hash(reinterpret_cast<const uint8_t*>(path.data()), path.size());
        }
    }

    /// The hash of the empty path: tells an index with MurmurHash64A from an older one.
    constexpr uint64_t MURMUR_EMPTY_HASH = 0xF42A94E69CFF42FEull;

} // namespace NameHash

} // namespace GGPK
