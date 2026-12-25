#pragma once

#include "Result.h"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace GGPK {
    class Bundle;
    class GGPKFile;
}

namespace GGPKExp {

/// One quality level of the streamed textures: `_.index.high.bin` or `_.index.low.bin`.
///
/// Since PoE2 1.0 the main index holds no model texture any more, only its smallest mips as
/// `<path>.dds.header`. The complete .dds files stand in bundles of their own, listed by these
/// two indexes. An index is a bundle whose content is
///   u32 bundle count, per bundle { u32 length, path without ".bundle.bin", u32 size },
///   u32 file count, per file { u64 name hash of the path, u32 bundle, u32 offset, u32 size }.
class QualityIndex {
public:
    struct Location {
        std::string bundle;       // path under Bundles2, ".bundle.bin" included
        int32_t     offset = 0;   // in the bundle's decoded content
        int32_t     size = 0;
    };

    /// `data` is the decoded index. Fails, never reads past the end, on anything else and on
    /// a bundle path that could leave the Bundles2 folder.
    static Result<QualityIndex> Parse(const uint8_t* data, size_t size);

    /// Where the file of this path is; false when the index does not list it.
    bool Find(const std::string& path, Location& out) const;

    size_t FileCount() const { return m_files.size(); }

private:
    struct File {
        uint64_t hash;
        uint32_t bundle;
        int32_t  offset;
        int32_t  size;
    };
    std::vector<std::string> m_bundles;
    std::vector<File>        m_files;     // sorted by hash
};

/// Reads the streamed textures of one open archive. The indexes are read at the first call.
/// Thread-safe.
class QualityTextures {
public:
    /// Opens a file under Bundles2 for reading; nullptr when the archive does not have it.
    using OpenBundle = std::function<std::unique_ptr<GGPK::Bundle>(const std::string& path)>;

    explicit QualityTextures(OpenBundle open) : m_open(std::move(open)) {}

    /// Bundles2 inside Content.ggpk (which must outlive the result).
    static OpenBundle InsideGgpk(GGPK::GGPKFile& ggpk);
    /// Bundles2 as a folder (Steam, Epic); UTF-8. Opens nothing outside it.
    static OpenBundle OnDisk(std::string bundles2Folder);

    /// The .dds of this path in the best quality the installation has.
    Result<std::vector<uint8_t>> Read(const std::string& path);

private:
    void LoadIndexes();

    OpenBundle                  m_open;
    std::once_flag              m_once;
    std::array<QualityIndex, 2> m_levels;   // high, low; empty when missing or not readable
    std::string                 m_error;    // why a level that is there could not be used
};

} // namespace GGPKExp
