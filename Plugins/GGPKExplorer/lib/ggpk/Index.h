#pragma once
#include "Bundle.h"
#include "BundleRecord.h"
#include "FileRecord.h"
#include "NameHash.h"
#include "ReadCache.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace GGPK {

class IBundleFactory;
class DirectoryNode;
class FileNode;

/// A directory of the index, as stored: which bytes of the directory bundle hold its paths.
#pragma pack(push, 4)
struct IndexDirectoryRecord {
    uint64_t pathHash;
    int32_t offset;
    int32_t size;
    int32_t recursiveSize;
};
#pragma pack(pop)
static_assert(sizeof(IndexDirectoryRecord) == 20, "IndexDirectoryRecord must be 20 bytes");

/// Options of Index::ReadFiles.
struct ReadFilesOptions {
    /// Worker threads; 0 = min(hardware threads, 4). With 1 everything (sink calls included)
    /// runs on the calling thread.
    unsigned workers = 0;
    /// Decoded bytes one worker holds per run of neighbouring files (a single larger file
    /// is read on its own into its own buffer).
    size_t maxRunBytes = 16u * 1024 * 1024;
    /// true: sink calls never overlap (the library serializes them); false: up to
    /// `workers` calls run at once on different threads.
    bool serializeSink = false;
};

/// Outcome of Index::ReadFiles.
struct ReadFilesResult {
    size_t delivered = 0;     // sink calls with data
    size_t failed = 0;        // sink calls with an error
    bool cancelled = false;   // stopped by the cancel flag; the rest was not delivered
};

/// sink(position in `records`, record, bytes, error). On success error == nullptr and
/// `bytes` holds the file (the sink may move it away); on failure `bytes` is empty and
/// *error says why. Called once per record unless cancelled.
using ReadFilesSink = std::function<void(size_t position, FileRecord* record,
                                         std::vector<uint8_t>&& bytes, const std::string* error)>;

/// Where an Index keeps its own bundle when that is not a file of its own (Content.ggpk).
class IIndexStorage {
public:
    virtual ~IIndexStorage() = default;

    /// The index bundle as it is stored now. Throws when it cannot be read whole.
    virtual std::vector<uint8_t> Read() = 0;

    /// Whether the storage still holds what the last Read or Replace of this object saw.
    virtual bool IsCurrent() const = 0;

    /// Puts a new index bundle in its place, all or nothing: on an exception the old one stays.
    virtual void Replace(const std::vector<uint8_t>& bundleBytes) = 0;
};

/// _.index.bin, the master index of all bundled files: a file of its own (Steam, Epic) or a
/// record of Content.ggpk (standalone client).
class Index {
public:
    /// Opens the _.index.bin at `filePath` (UTF-8). Without a factory the bundles are looked up
    /// in its folder. ReadWrite: when _.index.bin cannot be replaced (the running game holds it)
    /// the index is read-only (IsReadOnly). ReadOnly: never asks for write access. A read-only
    /// index refuses FileRecord::Write and Save with a clear error. No handle on _.index.bin is
    /// held once it is read; reads always open bundles read-only.
    explicit Index(const std::string& filePath, bool parsePaths = true,
                   std::unique_ptr<IBundleFactory> factory = nullptr,
                   OpenMode mode = OpenMode::ReadWrite);

    /// Opens an index kept in `storage` (BundledGGPK), which must outlive it.
    Index(IIndexStorage& storage, bool parsePaths, std::unique_ptr<IBundleFactory> factory,
          OpenMode mode = OpenMode::ReadWrite);

    ~Index();

    Index(const Index&) = delete;
    Index& operator=(const Index&) = delete;

    /// A custom bundle that reached this size gets no more writes.
    int32_t maxBundleSize = 200 * 1024 * 1024;

    const std::vector<std::unique_ptr<BundleRecord>>& GetBundles() const { return m_bundles; }

    /// The file records by path hash.
    const std::unordered_map<uint64_t, std::unique_ptr<FileRecord>>& GetFiles() const { return m_files; }

    /// Gives every record its path. Returns the number of stored paths without a record. A
    /// read-only index opened without paths no longer holds the data for it: throws.
    int ParsePaths();

    /// The directory tree. Without ignoreNullPath every record needs a path (ParsePaths), else throws.
    std::unique_ptr<DirectoryNode> BuildTree(bool ignoreNullPath = false);

    /// The file at a full path (forward slashes, any letter case) or nullptr. Needs neither
    /// ParsePaths nor BuildTree.
    FileRecord* TryGetFile(const std::string& path);

    uint64_t ComputeNameHash(const std::string& path) const;

    /// Save every Write since the last Save: the custom bundles first, then the index in one
    /// step. Until that step the index on disk stays valid, and so does every byte it names;
    /// after an exception Save may be called again. Refused when another program changed the
    /// index since it was read. Does nothing when nothing was written.
    void Save();

    /// FileRecord::Read and ReadFiles keep up to 32 read-only bundles open and up to 64 MiB of
    /// decoded chunks (ReadCache): release them after a job.
    void TrimReadCache() { m_readCache.Clear(); }
    void SetReadCacheLimits(size_t maxBundles, size_t chunkBudgetBytes) {
        m_readCache.SetLimits(maxBundles, chunkBudgetBytes);
    }
    ReadCacheStats GetReadCacheStats() const { return m_readCache.Stats(); }
    /// ReadCache::SetRecheckInterval. This Index's own Write and Save never depend on it.
    void SetReadCacheRecheckInterval(std::chrono::nanoseconds interval) {
        m_readCache.SetRecheckInterval(interval);
    }

    /// Reads many files at once. Each worker takes whole bundles and decodes every run of
    /// neighbouring files once, within options.maxRunBytes. Files in the pending write buffer,
    /// files that move during the batch and the files of a run that failed to decode go
    /// through FileRecord::Read instead, last, on the calling thread; so every file has the
    /// outcome FileRecord::Read gives it.
    ///
    /// The sink gets the files in bundle order, not in `records` order, on the worker threads
    /// (see ReadFilesOptions). A file's error (missing bundle, corrupt chunk, bad range, null
    /// record) goes to the sink and the batch goes on. `cancel` is checked per run and per file.
    /// An exception of the sink stops the batch and is rethrown here once every worker has
    /// stopped.
    ///
    /// No library lock is held while the sink runs: it may Read, Write and Save (a Save may
    /// even remove a custom bundle the batch has still to read). A file written before its run
    /// is decoded is delivered with its new bytes. A file written after that and before its own
    /// sink call is delivered with its old ones: a later file of the same run, or with several
    /// workers a file of a run another worker has not handed out yet (serializeSink does not
    /// prevent this; workers 1 does). The record passed is the live one: its next
    /// FileRecord::Read gives the new bytes.
    ReadFilesResult ReadFiles(const std::vector<FileRecord*>& records, const ReadFilesSink& sink,
                              const std::atomic<bool>* cancel = nullptr, unsigned workers = 0);
    ReadFilesResult ReadFiles(const std::vector<FileRecord*>& records, const ReadFilesSink& sink,
                              const std::atomic<bool>* cancel, const ReadFilesOptions& options);

    IBundleFactory* GetFactory() const { return m_factory.get(); }

    /// True when writes are refused: opened ReadOnly, _.index.bin / Content.ggpk could
    /// only be opened read-only, or MarkReadOnly was called.
    bool IsReadOnly() const { return m_readOnly; }
    const std::string& GetReadOnlyReason() const { return m_readOnlyReason; }

    /// Refuse every later Write/Save with this reason (BundledGGPK: Content.ggpk read-only).
    void MarkReadOnly(std::string reason) {
        m_readOnly = true;
        m_readOnlyReason = std::move(reason);
    }

    /// Guards the pending write buffer and the write target (taken by FileRecord::Read,
    /// Write and Save; never hold it while calling them).
    std::mutex ioMutex;

private:
    friend class FileRecord;
    friend class BundleRecord;

    /// Read and parse m_baseBundle, then release what only that needed.
    void Load(bool parsePaths);

    void ParseIndexData(const std::vector<uint8_t>& data);

    /// The uncompressed _.index.bin of the current records. Renumbers the bundles.
    std::vector<uint8_t> SerializeIndexData();

    /// Set m_bundleToWrite and m_writeBuffer: a custom bundle with room and its content, or a
    /// new one. On an exception neither is set.
    void OpenBundleToWrite();

    /// Save the write buffer to its bundle and close it. On an exception both stay, for
    /// another try.
    void SaveBundleToWrite();

    /// Save under the caller's locks (m_storageMutex exclusive + ioMutex).
    void SaveLocked();

    /// Throws when another program changed the index since it was read or last saved: its
    /// records would be overwritten by older ones, and bundles it names rewritten.
    void ThrowIfChangedOnDisk() const;

    /// Read [offset, offset + size) of `record`'s bundle on disk through the read cache.
    /// The caller holds m_storageMutex shared.
    std::vector<uint8_t> ReadFromBundle(BundleRecord* record, int32_t offset, int32_t size);

    /// The record's read-only bundle from the cache ("Failed to get bundle: ..." on error).
    std::shared_ptr<Bundle> AcquireReadBundle(BundleRecord* record);

    /// One decoded chunk of `bundle` (cache, else decoded and cached).
    std::shared_ptr<const DecodedChunk> GetChunk(Bundle& bundle, const BundleRecord* record, int32_t chunk);

    std::unique_ptr<IBundleFactory> m_factory;
    IIndexStorage* m_storage = nullptr;       // where m_baseBundle is kept; nullptr: its own file
    std::unique_ptr<Bundle> m_baseBundle;     // _.index.bin: header and chunk table, storage released

    /// Readers hold it shared while they read bundle files; Write and Save hold it
    /// exclusive (they rewrite bundle files, move records, erase BundleRecords). Taken
    /// before ioMutex.
    mutable std::shared_mutex m_storageMutex;
    ReadCache m_readCache;
    /// Moves (under m_storageMutex exclusive) whenever bundle files may be rewritten, so a
    /// batch holding a bundle across lock scopes knows to reopen it.
    uint64_t m_storageGeneration = 0;

    std::vector<std::unique_ptr<BundleRecord>> m_bundles;
    /// BundleRecords Save removed (emptied custom bundles): kept until the Index is
    /// destroyed, never freed, so a pointer taken before a Save (a FileRecord::Read on
    /// another thread, a ReadFiles snapshot) never dangles. A handful per session.
    std::vector<std::unique_ptr<BundleRecord>> m_retiredBundles;
    std::unordered_map<uint64_t, std::unique_ptr<FileRecord>> m_files;
    /// The records in the order of the index that was read, for Save: the game's own order
    /// compresses about 5 percent better than the map's. Empty when read-only.
    std::vector<FileRecord*> m_fileOrder;
    std::vector<IndexDirectoryRecord> m_directories;
    std::vector<uint8_t> m_directoryBundleData;   // empty when read-only, once the paths are parsed

    // The bundles made for changed files (BundleRecord::IsCustom).
    std::vector<BundleRecord*> m_customBundles;
    /// Files of the bundles Save dropped, which the index on disk still names: deleted, and
    /// their names free again, once the new index is in place.
    std::vector<std::string> m_deleteOnCommit;

    // The custom bundle that takes the writes, and its whole new content.
    std::unique_ptr<Bundle> m_bundleToWrite;
    std::vector<uint8_t> m_writeBuffer;

    bool m_unsaved = false;                   // a record changed since the last save
    bool m_pathsParsed = false;
    bool m_useMurmurHash = true;
    bool m_readOnly = false;
    std::string m_readOnlyReason;

    /// Throws a clear error when the index is read-only.
    void ThrowIfReadOnly() const;
};

} // namespace GGPK
