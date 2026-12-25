#pragma once
#include "FileTypeDetector.h"
#include "GGPKManager.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace GGPKExp {

struct TreeEntry {
    std::string name;
    std::string fullPath;
    uint32_t depth = 0;
    uint32_t childCount = 0;
    int64_t fileSize = -1;
    FileType type = FileType::Unknown;
    bool isDirectory = false;
    bool isExpanded = false;
    bool isBookmarked = false;
    int bookmarkIcon = -1;
    void* nodePtr = nullptr;
    const FileEntry* node = nullptr;   // its place in the archive's tree: the same until Clear()
};

// Saved as numbers in config/settings.json ("sortMode"): never renumber.
enum class SortMode {
    Name      = 0,   // ignoring letter case
    Size      = 1,   // largest first
    Type      = 2,   // by FileTypeToString, then name
    None      = 3,   // the order of the archive's tree: by name in byte order, upper case first
    Bookmarks = 4    // bookmarked files first within each folder, then by name
};

struct BookmarkEntry {
    std::string path;
    int iconIndex = 0;  // 0-9
};

/// The archive's tree as it is shown: which folders are open, in which order their files stand,
/// the bookmarks. The tree itself is the manager's (FileTree) and is never touched here.
/// Everything belongs to the drawing thread; only Walk and ForEachFileUnder may run on others,
/// at any time between BuildFromManager and Clear.
class VirtualTree {
public:
    void BuildFromManager(const GGPKManager& mgr) { Build(mgr.GetTree()); }
    void Build(std::shared_ptr<const FileTree> tree);
    void Clear();

    void ToggleExpand(uint32_t flatIndex);
    void ExpandNode(uint32_t flatIndex);
    void CollapseNode(uint32_t flatIndex);
    void ExpandTo(const std::string& path);   // every folder of `path`, itself too when it is one

    // Expand All / Collapse All: `path`, every folder below it and, for Expand, its ancestors. The
    // list is built once at the end.
    void ExpandSubtree(const std::string& path);
    void CollapseSubtree(const std::string& path);

    // Bookmarks: they stay through Clear and Build.
    void SetBookmark(const std::string& path, int iconIndex) { SetBookmarks({ path }, iconIndex); }
    void SetBookmarks(const std::vector<std::string>& paths, int iconIndex);
    void SetBookmarks(std::vector<BookmarkEntry> bookmarks);   // replaces them all
    void RemoveBookmark(const std::string& path) { RemoveBookmarks({ path }); }
    void RemoveBookmarks(const std::vector<std::string>& paths);
    bool IsBookmarked(const std::string& path) const { return m_bookmarkIcons.count(path) != 0; }
    int GetBookmarkIcon(const std::string& path) const; // -1 if not bookmarked
    const std::vector<BookmarkEntry>& GetBookmarks() const { return m_bookmarks; }

    // Sorting: the files of each folder; folders stand first, in the archive's order.
    void SetSortMode(SortMode mode);
    SortMode GetSortMode() const { return m_sortMode; }

    // The visible rows, top to bottom.
    const std::vector<TreeEntry>& GetFlatList() const { return m_flat; }

    // The index in GetFlatList(), UINT32_MAX when `path` is not a visible row. Whether the archive
    // holds a file is GGPKManager::FindNodeByPath.
    uint32_t FindByPath(const std::string& path) const;

    /// Visits everything below the folder `path` ("" = the whole tree), or the file `path`
    /// itself, whatever is expanded and in the archive's order whatever the sort mode. The
    /// visitor takes a const FileEntry& and may return false to stop. False when it did.
    template <typename Visitor>
    bool Walk(const std::string& path, Visitor&& visitor) const {
        const FileEntry* target = FindEntry(path);
        if (!target) return true;
        return target->isDirectory ? WalkEntries(*target, visitor) : detail::KeepsGoing(visitor, *target);
    }

    /// Walk for the files alone: visitor(fullPath, name, fileSize, nodePtr), which may return
    /// false to stop. `fullPath` and `name` are the tree's own strings: they stay valid (same
    /// address) until Clear() or the next Build (an extraction job keeps pointers to them).
    template <typename Visitor>
    void ForEachFileUnder(const std::string& path, Visitor&& visitor) const {
        Walk(path, [&visitor](const FileEntry& entry) {
            return entry.isDirectory ||
                   detail::KeepsGoing(visitor, entry.fullPath, entry.name, entry.Size(), entry.nodePtr);
        });
    }

    /// A file was rewritten: its size, its row's and the total. With the order by size it takes
    /// its new place when the list is built the next time, not under the cursor.
    void SetFileSize(const std::string& path, int64_t size);

    uint32_t GetFileCount() const { return m_tree->fileCount; }
    uint32_t GetDirCount() const { return m_tree->dirCount; }
    int64_t GetTotalSize() const { return m_totalSize; }

private:
    const FileEntry* FindEntry(std::string_view path) const;
    bool MarkAncestorsExpanded(const std::string& path);
    const std::vector<uint32_t>* DisplayOrder(const FileEntry& folder);
    std::vector<uint32_t> SortedChildren(const FileEntry& folder) const;
    template <typename Visit>
    void ForEachShownChild(const FileEntry& folder, Visit&& visit);
    void Relinearize();
    void Linearize(const FileEntry& folder, uint32_t depth, std::vector<TreeEntry>& out);
    TreeEntry MakeRow(const FileEntry& entry, uint32_t depth) const;
    size_t CountVisibleDescendants(uint32_t flatIndex) const;
    void RebuildPathIndex();
    void BookmarksChanged();   // sorts and lists again

    std::shared_ptr<const FileTree> m_tree = std::make_shared<FileTree>();
    std::unordered_set<const FileEntry*> m_expanded;
    // How the children of a folder stand in the list, per folder shown so far under the current
    // sort mode. Order "None" needs none.
    std::unordered_map<const FileEntry*, std::vector<uint32_t>> m_orders;
    std::vector<TreeEntry> m_flat;
    std::unordered_map<std::string_view, uint32_t> m_pathIndex;   // the tree's strings -> row
    std::vector<BookmarkEntry> m_bookmarks;                       // in the order they were made
    std::unordered_map<std::string, int> m_bookmarkIcons;         // the same by path
    SortMode m_sortMode = SortMode::None;
    int64_t m_totalSize = 0;
};

} // namespace GGPKExp
