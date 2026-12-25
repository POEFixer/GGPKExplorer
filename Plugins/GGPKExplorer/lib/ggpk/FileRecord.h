#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
#include <stdexcept>

namespace GGPK {

class BundleRecord;
class Bundle;
class Index;

/// A file entry in the Index, pointing to data inside a bundle.
class FileRecord {
public:
    /// One record in the index: uint64 path hash, then int32 bundle index, offset and size.
    static constexpr int32_t RECORD_LENGTH = sizeof(uint64_t) + sizeof(int32_t) * 3;

    FileRecord(uint64_t pathHash, BundleRecord* bundleRecord, int32_t offset, int32_t size)
        : m_pathHash(pathHash)
        , m_bundleRecord(bundleRecord)
        , m_offset(offset)
        , m_size(size) {}

    uint64_t GetPathHash() const { return m_pathHash; }

    BundleRecord* GetBundleRecord() const { return m_bundleRecord.load(std::memory_order_relaxed); }

    int32_t GetOffset() const { return m_offset; }
    int32_t GetSize() const { return m_size; }

    /// Empty until Index::ParsePaths, and for a record whose path the index does not hold.
    const std::string& GetPath() const { return m_path; }
    void SetPath(std::string path) { m_path = std::move(path); }

    /// The file's content: from `bundle` when given, else from the Index's pending write buffer
    /// (a file written since the last save) or the bundle on disk, through the Index's read
    /// cache. Thread-safe against other readers and against Write/Save on other threads (they
    /// wait for each other). Never call it while holding the Index's ioMutex.
    std::vector<uint8_t> Read(Bundle* bundle = nullptr) const;

    /// Puts the new content into a custom bundle and points the file at it. On an exception the
    /// file is as it was. Nothing is final before Index::Save(): call it after the last write.
    void Write(const std::vector<uint8_t>& newContent, bool saveIndex = false);
    void Write(const uint8_t* data, int32_t size, bool saveIndex = false);

    /// Points the record at another place. The caller holds the Index's locks as Write does.
    void Redirect(BundleRecord* bundle, int32_t offset, int32_t size);

private:
    uint64_t m_pathHash;
    // Atomic only so the hop to the Index (whose lock guards every change) is no data
    // race; every read and change of the file's location happens under that lock.
    std::atomic<BundleRecord*> m_bundleRecord;
    int32_t m_offset;
    int32_t m_size;
    std::string m_path;
};

} // namespace GGPK
