#pragma once
#include "FileAccess.h"
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace GGPK {

namespace RecordTag {
    constexpr int32_t GGPK = 0x4B504747; // "GGPK"
    constexpr int32_t PDIR = 0x52494450; // "PDIR"
    constexpr int32_t FILE = 0x454C4946; // "FILE"
    constexpr int32_t FREE = 0x45455246; // "FREE"
}

/// How a replacement updates the FILE record's stored digest.
/// PreserveStored retains the existing baseline for patchers that compare record
/// digests; it does not make the modified payload match that digest on a rehash.
enum class RecordHashMode { Recompute, PreserveStored };

/// An entry of a PDIR record (12 bytes in the file), sorted by nameHash.
struct GGPKEntry {
    uint32_t nameHash;
    int64_t offset;
};

/// The head of a record; length and tag are 0 for one that cannot be read.
struct GGPKRecordInfo {
    int64_t offset;
    int32_t length;
    int32_t tag;
};

/// A file or directory of the archive, as its record was read.
struct GGPKTreeNode {
    std::string name;
    int64_t offset = 0;
    int32_t length = 0;
    bool isDirectory = false;

    // The SHA-256 digest its record stores.
    std::array<uint8_t, 32> hash{};

    GGPKTreeNode* parent = nullptr;   // nullptr: root

    // For files:
    int64_t dataOffset = 0;
    int32_t dataLength = 0;

    // For directories:
    int64_t entriesOffset = 0;   // where the entries start in the file
    std::vector<GGPKEntry> entries;
    std::unordered_map<std::string, std::unique_ptr<GGPKTreeNode>> children;

    GGPKTreeNode* FindChild(const std::string& childName) {
        auto it = children.find(childName);
        return (it != children.end()) ? it->second.get() : nullptr;
    }

    /// `path` like "Bundles2/_.index.bin"; nullptr when there is no such node.
    GGPKTreeNode* FindByPath(const std::string& path) {
        size_t start = 0;
        GGPKTreeNode* current = this;
        while (start < path.size() && current) {
            size_t slash = path.find('/', start);
            if (slash == std::string::npos) {
                return current->FindChild(path.substr(start));
            }
            current = current->FindChild(path.substr(start, slash - start));
            start = slash + 1;
        }
        return current;
    }
};

/// Content.ggpk of a standalone client: its file tree, reads, and the replacement of one file
/// (the bundle index).
///
/// Paths are UTF-8. Reads (the record walk at open, ReadAt / ReadFileContent and the bundles
/// read from inside it) go through a read-only handle with positional reads: thread-safe and
/// never blocking the game. A write opens its own handle for as long as it takes.
class GGPKFile {
public:
    /// ReadWrite: tries once whether write access is granted; when it is refused (the running
    /// game) the file is read-only and the write methods throw an error that names why.
    /// ReadOnly: never asks for write access.
    explicit GGPKFile(const std::string& filePath, OpenMode mode = OpenMode::ReadWrite);

    GGPKFile(const GGPKFile&) = delete;
    GGPKFile& operator=(const GGPKFile&) = delete;

    GGPKTreeNode* GetRoot() { return m_root.get(); }

    /// A file node's content; {} for a directory or on a read error.
    std::vector<uint8_t> ReadFileContent(const GGPKTreeNode* node) const;

    /// The bundle stored in a file node, as many bytes as its own header says: its record may
    /// be longer (an index written over a larger one by an older version). Throws when the
    /// record does not hold the whole bundle.
    std::vector<uint8_t> ReadBundleBytes(const GGPKTreeNode* node) const;

    /// Whether Content.ggpk still holds this node where it was read (every record and entry
    /// from the file header down to it). False once another program moved or replaced it.
    bool IsNodeCurrent(const GGPKTreeNode* node) const;

    /// Thread-safe positional read; a short read returns the bytes that exist, an error {}.
    std::vector<uint8_t> ReadAt(int64_t offset, int32_t size) const;

    /// Thread-safe positional read of exactly `size` bytes; throws std::runtime_error(what).
    void ReadExact(int64_t offset, void* buffer, size_t size,
                   const std::string& what = "Failed to read from GGPK file") const;

    /// True when opened ReadOnly or when write access was refused.
    bool IsReadOnly() const { return m_readOnly; }

    /// Why the file is read-only (empty when writable).
    const std::string& GetReadOnlyReason() const { return m_readOnlyReason; }

    const std::string& GetFilePath() const { return m_filePath; }

    /// Replace file content, all or nothing. The new record is written to free space (a FREE
    /// record of the archive, else its end) and is on the disk before the entry in `parentDir`
    /// (default: the node's parent) is switched to it; the old record, never touched until
    /// then, becomes free space. An archive that has to grow gets 1/16 more than the record
    /// needs, as a FREE record. A program that ends or a power cut in between leaves the old
    /// file or the new one. On an exception the old one stays, and the node with it.
    /// ASCII file names only (every name under Bundles2/ is). RenewHashes comes after it.
    void ReplaceFileContent(GGPKTreeNode* node, const uint8_t* data, int32_t size,
                            GGPKTreeNode* parentDir = nullptr,
                            RecordHashMode hashMode = RecordHashMode::Recompute);

    /// Renews the digests of the directories above replaced files. Without forceRenewRoot, Root
    /// and its direct children keep theirs: the official hash chain there stays intact, so the
    /// game does not patch the archive again.
    void RenewHashes(bool forceRenewRoot = false);

private:
    GGPKRecordInfo ReadRecordInfo(int64_t offset);

    /// Read one record (length, tag and the bytes its header needs) in one read where it
    /// fits m_scratch, a second read only for the rest of a long record.
    void LoadRecord(int64_t offset, size_t needAtLeast);

    /// Make sure m_scratch holds `size` bytes of the record at `offset` (reads the rest).
    void EnsureRecordBytes(int64_t offset, size_t size);

    void ReadDirectoryRecord(int64_t offset, GGPKTreeNode& node);

    /// Populate from the record bytes already in m_scratch.
    void ParseDirectoryRecord(int64_t offset, GGPKTreeNode& node);
    void ParseFileRecord(int64_t offset, GGPKTreeNode& node);

    /// Throws a clear error when the file is read-only.
    void ThrowIfReadOnly(const char* operation) const;

    void ReadTree(GGPKTreeNode& dirNode, int depth = 0);

    /// False when BCrypt fails.
    static bool ComputeSHA256(const uint8_t* data, size_t size, uint8_t outHash[32]);

    /// Content.ggpk for one write, locked against another writer of this library. Throws when
    /// it is no longer the file that was opened.
    WritableFile OpenForWriting() const;

    /// One record of the archive's chain of free space.
    struct FreeRecord {
        int64_t offset = 0;
        int64_t next = 0;      // the next FREE record, 0 at the end
        int64_t link = 0;      // where this record's offset is stored (file header or FREE record)
        int64_t length = 0;    // up to 4 GiB: an unsigned 32-bit number in the archive
    };

    /// The FREE records from the head of the chain up to one that can hold a record of `length`
    /// bytes (some more when the chain is short), or as far as the walk got.
    std::vector<FreeRecord> WalkFreeRecords(int64_t length, int64_t fileSize) const;

    /// Each keeps `chain` (what WalkFreeRecords read) as the archive is after the change.
    /// PushFree writes a FREE record and makes it the head of the chain; UnlinkFree takes
    /// chain[i] out; FreeSpace joins the space with a neighbour in the chain or pushes it.
    void PushFree(WritableFile& file, std::vector<FreeRecord>& chain, int64_t offset, int64_t length) const;
    static void UnlinkFree(WritableFile& file, std::vector<FreeRecord>& chain, size_t i);
    void FreeSpace(WritableFile& file, std::vector<FreeRecord>& chain, int64_t offset, int64_t length) const;

    /// Computes a directory's digest from its children's and writes it into its record.
    void RenewDirectoryHash(GGPKTreeNode* dirNode, WritableFile& file);

    ReadOnlyFile m_readFile;
    bool m_readOnly = false;
    std::string m_readOnlyReason;
    std::vector<uint8_t> m_scratch;     // record walk at open (single-threaded)
    size_t m_scratchValid = 0;
    std::string m_filePath;
    uint32_t m_version = 3;
    int64_t m_rootOffset = 0;
    std::unique_ptr<GGPKTreeNode> m_root;
    std::mutex m_writeMutex;

    /// Directories with a changed child, for RenewHashes.
    std::unordered_set<GGPKTreeNode*> m_dirtyHashes;
};

} // namespace GGPK
