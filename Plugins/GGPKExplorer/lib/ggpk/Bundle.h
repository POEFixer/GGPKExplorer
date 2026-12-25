#pragma once
#include "FileAccess.h"
#include "Oodle.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace GGPK {

class BundleRecord;
class GGPKFile;

/// The reason of the last failed CRT/fstream open. Call it right after the failure: it reads
/// errno/_doserrno.
std::string DescribeLastOpenError();

/// The reason of the last failed CRT/fstream write or flush (errno/_doserrno, so call it right
/// after the failure) and the free space of the drive that holds `path` (UTF-8; empty: left out).
std::string DescribeWriteError(const std::string& path);

/// The same for a Win32 error code.
std::string DescribeWriteError(const std::string& path, unsigned long error);

/// Bundle file header, as stored.
#pragma pack(push, 4)
struct BundleHeader {
    int32_t uncompressed_size = 0;
    int32_t compressed_size = 0;
    int32_t head_size = 48;               // chunk_count * 4 + 48
    int32_t compressor = 13;              // Leviathan
    int32_t unknown = 1;
    int64_t uncompressed_size_long = 0;
    int64_t compressed_size_long = 0;
    int32_t chunk_count = 0;
    int32_t chunk_size = 256 * 1024;
    int32_t unknown3 = 0;
    int32_t unknown4 = 0;
    int32_t unknown5 = 0;
    int32_t unknown6 = 0;

    int32_t GetLastChunkSize() const {
        return uncompressed_size - (chunk_size * (chunk_count - 1));
    }
};
#pragma pack(pop)
static_assert(sizeof(BundleHeader) == 60, "BundleHeader must be exactly 60 bytes");

/// Largest chunk_size a header may declare. Game bundles and LibGGPK3 use 256 KiB; the
/// bound only refuses absurd values (a corrupt header) before they size any buffer.
constexpr int32_t kMaxBundleChunkSize = 16 * 1024 * 1024;

/// How many of `size` bytes belong to the bundle that starts at `data`, as its header says.
/// A record inside Content.ggpk or a backup made from one can be longer (an index written
/// over a larger one). Throws std::runtime_error when the bytes do not hold the whole bundle.
size_t BundleBytesSize(const uint8_t* data, size_t size);

/// Makes `fullPath` (UTF-8) a valid empty bundle file, its folders included, whatever was
/// there before.
void CreateBundleFile(const std::string& fullPath);

/// Deletes a bundle file, what an interrupted Save left beside it, and its folder once that is
/// empty. Best effort, never throws: the running game may still hold the file, and a leftover
/// the index does not name is harmless.
bool DeleteBundleFile(const std::string& fullPath);

/// A *.bundle.bin file: Oodle-compressed data split into chunks.
///
/// Thread safety: every storage (file, GGPK sub-stream, memory) is read positionally, so a
/// bundle may be read (Read / ReadAll / ReadInto / DecodeChunks) from any number of threads at
/// once. Save must not run beside a read of the same object.
class Bundle {
public:
    /// Open an existing bundle file from disk (path is UTF-8). It is read through a handle
    /// shared for read/write/delete in both modes. ReadWrite: Save() may replace the file; when
    /// the file cannot be replaced now (the running game holds it) the bundle is read-only
    /// (IsReadOnly) and says why. ReadOnly: never asks for write access; Save() throws.
    explicit Bundle(const std::string& filePath, BundleRecord* record = nullptr,
                    OpenMode mode = OpenMode::ReadWrite);

    /// Open an existing bundle from an in-memory buffer (the bundle owns it).
    Bundle(std::vector<uint8_t> data, BundleRecord* record = nullptr);

    /// A bundle stored inside Content.ggpk at [baseOffset, baseOffset + totalSize). Reads are
    /// positional on the GGPK's read-only handle and never leave that region. The GGPKFile is
    /// not owned and must outlive the bundle. Never writable.
    Bundle(const GGPKFile& parent, int64_t baseOffset, int64_t totalSize, BundleRecord* record = nullptr);

    ~Bundle() = default;

    Bundle(const Bundle&) = delete;
    Bundle& operator=(const Bundle&) = delete;
    Bundle(Bundle&&) = default;
    Bundle& operator=(Bundle&&) = default;

    BundleRecord* GetRecord() const { return m_record; }

    /// The stored bytes of a memory bundle (empty for the others).
    const std::vector<uint8_t>& GetRawMemoryData() const { return m_memoryData; }

    /// True when Save() refuses: the file cannot be replaced (e.g. locked by the running
    /// game), it was opened OpenMode::ReadOnly, or the bundle is a GGPK sub-stream (a custom
    /// bundle whose own file is missing, resolved from inside Content.ggpk).
    bool IsReadOnly() const { return m_readOnly; }

    /// Why a ReadWrite open fell back to read-only (empty otherwise).
    const std::string& GetReadOnlyReason() const { return m_readOnlyReason; }

    /// False when the open file of a file bundle changed since it was opened (size,
    /// last-write time, or no longer at its name): its header and chunk table may be stale.
    /// One query on the held handle. Other storages report true.
    bool IsUnchangedOnDisk() const { return !m_readFile.IsOpen() || m_readFile.Unchanged(); }

    /// Whether the file at this bundle's path is still the one this object read or last
    /// saved: looks at the path afresh (file number, size, last-write time, header and chunk
    /// table), so it also answers after ReleaseStorage. File bundles only; throws when the
    /// file cannot be opened.
    bool IsCurrentOnDisk() const;

    int32_t GetUncompressedSize() const { return m_header.uncompressed_size; }
    int32_t GetChunkSize() const { return m_header.chunk_size; }
    int32_t GetChunkCount() const { return m_header.chunk_count; }

    /// Decoded size of chunk `index` (chunk_size, or the short last chunk).
    int32_t GetChunkDecodedSize(int32_t index) const {
        return index == m_header.chunk_count - 1 ? m_header.GetLastChunkSize() : m_header.chunk_size;
    }

    /// The whole decompressed content.
    std::vector<uint8_t> ReadAll();

    /// [offset, offset + length) of the decompressed content; throws like ReadInto.
    std::vector<uint8_t> Read(int32_t offset, int32_t length);

    /// Decode [offset, offset + length) into `out` (at least `length` bytes). Chunks fully
    /// inside the range decode straight into `out`, in parallel when there are many and
    /// `allowParallel`; the partial first/last chunk goes through a per-thread buffer.
    /// Throws std::out_of_range on a bad range, std::runtime_error on corrupt data.
    void ReadInto(int32_t offset, int32_t length, uint8_t* out, bool allowParallel = true);

    /// Decode chunks [first, end) into `out` laid out at chunk_size stride (the last chunk of
    /// the bundle may be short). One contiguous compressed read per window of chunks.
    void DecodeChunks(int32_t first, int32_t end, uint8_t* out, bool allowParallel = true);

    /// Release the file handle or the memory; the header and the chunk table stay. Later
    /// reads throw, Save still works.
    void ReleaseStorage();

    /// Take the bytes out of a memory bundle; the same as ReleaseStorage for its reads.
    std::vector<uint8_t> TakeMemoryData();

    /// Which file is or was open (all zero: none, or not a bundle file of its own).
    const FileIdentity& GetIdentity() const { return m_identity; }

    /// Save the bundle with new content, compressing it into chunks. All or nothing: a file
    /// bundle is written completely to "<file>.new" first, which then replaces the file in one
    /// step. On an exception the file, and this object, are as they were, and Save may be
    /// called again.
    void Save(const uint8_t* newContent, int32_t contentSize,
              Oodle::CompressionLevel level = Oodle::CompressionLevel::Normal);

    void Save(const std::vector<uint8_t>& newContent,
              Oodle::CompressionLevel level = Oodle::CompressionLevel::Normal) {
        Save(newContent.data(), static_cast<int32_t>(newContent.size()), level);
    }

private:
    /// Offset of chunk `start`'s compressed data (prefix sums of the size table).
    int64_t GetChunkDataOffset(int32_t start) const {
        return m_chunkOffsets[static_cast<size_t>(start)];
    }

    /// Build m_chunkOffsets (after the table is read or saved).
    void BuildChunkOffsets();

    /// Compress `content` into chunks and hand them to `write` in order, with their offset in
    /// the new bundle. Returns the new header and fills `sizes`.
    BundleHeader CompressChunks(const uint8_t* content, int32_t contentSize, Oodle::CompressionLevel level,
                                std::vector<int32_t>& sizes,
                                const std::function<void(int64_t, const uint8_t*, size_t)>& write) const;

    /// Read the header + size table from positional storage and validate them.
    void LoadHeaderAndTable(int64_t storageSize, const std::string& source);

    BundleRecord* m_record = nullptr;
    BundleHeader m_header{};
    std::vector<int32_t> m_compressedChunkSizes;
    std::vector<int64_t> m_chunkOffsets;      // chunk_count + 1 entries

    // Storage: a file, memory (m_isMemoryBased) or a region of Content.ggpk (m_isSubStream).
    ReadOnlyFile m_readFile;
    FileIdentity m_identity;                   // the file read or last saved (all zero: unknown)
    std::vector<uint8_t> m_memoryData;
    bool m_isMemoryBased = false;
    bool m_readOnly = false;
    std::string m_readOnlyReason;
    std::string m_filePath;

    // The region of Content.ggpk.
    const GGPKFile* m_parent = nullptr;
    int64_t m_parentBaseOffset = 0;
    int64_t m_subSize = 0;
    bool m_isSubStream = false;

    /// Stored bytes, from whichever storage this bundle has.
    void ReadRaw(int64_t offset, void* buffer, size_t size);
};

} // namespace GGPK
