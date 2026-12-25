#pragma once
#include "FileTypeDetector.h"
#include "Result.h"
#include <atomic>
#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <memory>
#include <shared_mutex>

namespace GGPK {
    class Index;
    class BundledGGPK;
    class FileRecord;
    class DirectoryNode;
}

namespace GGPKExp {

class QualityTextures;

enum class SourceMode { None, StandaloneGGPK, SteamBundles };

/// One file or folder of the open archive.
/// nodePtr is the file's GGPK::FileRecord* (both modes read through the bundle index);
/// null for directories. The children are sorted: folders first, then files, by name (bytes).
struct FileEntry {
    std::string name;
    std::string fullPath;
    bool isDirectory = false;
    void* nodePtr = nullptr;
    std::vector<FileEntry> children;

    /// Bytes; -1 for a directory. The only thing that changes in a built tree (a file was
    /// rewritten), so it is read and set atomically.
    int64_t Size() const { return std::atomic_ref<int64_t>(m_size).load(std::memory_order_relaxed); }
    void SetSize(int64_t size) const { std::atomic_ref<int64_t>(m_size).store(size, std::memory_order_relaxed); }

private:
    alignas(std::atomic_ref<int64_t>::required_alignment) mutable int64_t m_size = -1;
};

/// Every file of the archive, built once when it opens. Nothing moves or changes in it after
/// that but the file sizes, so any thread may walk it without a lock while others do.
struct FileTree {
    FileEntry root;
    uint32_t fileCount = 0;
    uint32_t dirCount = 0;
    int64_t totalSize = 0;   // when it was built

    FileTree() { root.name = "Root"; root.isDirectory = true; }
};

namespace detail {
// Calls a visitor that returns whether to go on, or nothing (then the walk goes on).
template <typename Visitor, typename... Args>
bool KeepsGoing(Visitor& visit, Args&&... args) {
    if constexpr (std::is_void_v<std::invoke_result_t<Visitor&, Args...>>) {
        visit(std::forward<Args>(args)...);
        return true;
    } else {
        return visit(std::forward<Args>(args)...);
    }
}
} // namespace detail

/// Visits everything below `folder` depth first, in the order of the tree. The visitor takes a
/// const FileEntry& and may return false to stop; false when it did.
template <typename Visitor>
bool WalkEntries(const FileEntry& folder, Visitor& visit) {
    for (const FileEntry& child : folder.children) {
        if (!detail::KeepsGoing(visit, child) || !WalkEntries(child, visit)) return false;
    }
    return true;
}

/// Every path that crosses this class is UTF-8 (the library's convention: converted with
/// CP_UTF8, never the ANSI code page).
class GGPKManager {
public:
    GGPKManager();
    ~GGPKManager();

    Result<void> Open(const std::string& path);
    void Close();
    bool IsOpen() const { return m_mode != SourceMode::None; }
    SourceMode GetMode() const { return m_mode; }
    const std::string& GetOpenedPath() const { return m_openedPath; }

    /// The tree of all files (never null). A holder of the pointer keeps the names and paths;
    /// the records behind nodePtr live until Close().
    const std::shared_ptr<const FileTree>& GetTree() const { return m_tree; }
    const FileEntry& GetRoot() const { return m_tree->root; }

    /// Find a file by its tree path ('/'-separated, case-insensitive for A-Z). Returns the
    /// nodePtr or nullptr. A hash lookup in the index (no cache, safe from any thread).
    void* FindNodeByPath(const std::string& path) const;

    /// Visits every file in the order of the tree until the visitor returns false: its full path,
    /// its size and its nodePtr. The path keeps its address until Close(): file lists hold pointers
    /// to it. Safe on any thread between Open and Close.
    void ForEachFile(
        const std::function<bool(const std::string& fullPath, int64_t fileSize, void* nodePtr)>& visitor) const;

    Result<std::vector<uint8_t>> ReadFile(void* nodePtr) const;

    /// Read a texture (.dds) by its path in the best quality the installation has. The game
    /// streams model textures from bundles the main index does not list (QualityTextures).
    /// Can take a while (the first call reads two indexes): meant for a worker thread, which
    /// may call it at any time. Close() waits for a read in flight; without an open archive
    /// it fails.
    Result<std::vector<uint8_t>> ReadTexture(const std::string& ddsPath) const;

    /// The small copy of such a texture the main index keeps beside it (`<path>.header`,
    /// mostly 16x16): a complete .dds, quick to read.
    Result<std::vector<uint8_t>> ReadSmallTexture(const std::string& ddsPath) const;

    /// The open bundle index (nullptr when nothing is open): Index::ReadFiles batch reads and
    /// the read cache. Valid until Close().
    GGPK::Index* GetIndex() const;

    /// Releases the index's read cache (open bundle handles, decoded chunks): call it when a
    /// job that read many files ends.
    void TrimReadCache() const;

    /// Replaces a file's content. The index on disk still names the old content until FlushWrites()
    /// (a bundle that fills up is written earlier). On failure *error (when given) says why (e.g. the
    /// running game holds the files: the index is read-only).
    bool WriteFile(void* nodePtr, const std::vector<uint8_t>& data, std::string* error = nullptr);

    /// Saves the pending writes and the index: Index::Save(), for a Content.ggpk through
    /// BundledGGPK::SaveIndex(), which puts the index back into the file and renews its hashes.
    /// True when nothing was pending; on failure *error says why and the writes stay pending.
    bool FlushWrites(std::string* error = nullptr);

    bool HasPendingWrites() const { return m_hasPendingWrites.load(); }

    /// How many files WriteFile has written so far, never reset: whether anything was written
    /// since a search or a failed save.
    uint64_t WriteCount() const { return m_writeCount.load(); }

    /// The file's size now (-1 without a record): what it was at Open changes with a write.
    static int64_t GetFileSize(void* nodePtr);

    /// The file's path as the tree has it (FindNodeByPath finds a path in any letter case).
    static std::string GetFilePath(void* nodePtr);

    /// Loads the program's copy of the Oodle DLL (once).
    static bool InitOodle();

private:
    SourceMode m_mode = SourceMode::None;
    std::string m_openedPath;
    std::shared_ptr<const FileTree> m_tree = std::make_shared<FileTree>();

    std::unique_ptr<GGPK::Index> m_index;                // SourceMode::SteamBundles
    std::unique_ptr<GGPK::BundledGGPK> m_bundledGgpk;    // SourceMode::StandaloneGGPK, with its own index

    // Streamed textures of the open archive. ReadTexture holds the lock shared while it
    // reads; set at the end of Open and reset at the start of Close under the exclusive one.
    mutable std::shared_mutex m_textureLock;
    std::unique_ptr<QualityTextures> m_quality;

    // Set by WriteFile() on any thread, cleared by FlushWrites() / Close().
    std::atomic<bool> m_hasPendingWrites{false};
    std::atomic<uint64_t> m_writeCount{0};

    // bundles2Folder: of an installation in a folder; not read for a Content.ggpk.
    void BuildTreeFromIndex(GGPK::Index& index, const std::string& bundles2Folder);
};

} // namespace GGPKExp
