#include "VirtualTree.h"
#include <algorithm>
#include <cstring>
#include <iterator>
#include <numeric>

namespace GGPKExp {

namespace {

bool LessNoCase(const std::string& a, const std::string& b) {
    return _stricmp(a.c_str(), b.c_str()) < 0;
}

// Calls onSegment(name) for every folder and file name of a '/'-separated path, until it returns
// false.
template <typename OnSegment>
void ForEachSegment(std::string_view path, OnSegment&& onSegment) {
    for (size_t at = 0; at < path.size();) {
        const size_t slash = (std::min)(path.find('/', at), path.size());
        if (slash > at && !onSegment(path.substr(at, slash - at))) return;
        at = slash + 1;
    }
}

// The child of that name: a binary search in the folders, then in the files (each sorted).
const FileEntry* ChildNamed(const FileEntry& folder, std::string_view name) {
    const auto& children = folder.children;
    const auto files = std::partition_point(children.begin(), children.end(), [](const FileEntry& e) { return e.isDirectory; });
    for (const auto& [first, last] : { std::pair(children.begin(), files), std::pair(files, children.end()) }) {
        const auto found = std::lower_bound(first, last, name, [](const FileEntry& e, std::string_view n) { return e.name < n; });
        if (found != last && found->name == name) return &*found;
    }
    return nullptr;
}

const FileEntry* ChildNamedNoCase(const FileEntry& folder, std::string_view name) {
    if (const FileEntry* exact = ChildNamed(folder, name)) return exact;
    for (const FileEntry& child : folder.children) {
        if (child.name.size() == name.size() && _strnicmp(child.name.data(), name.data(), name.size()) == 0)
            return &child;
    }
    return nullptr;
}

} // namespace

void VirtualTree::Build(std::shared_ptr<const FileTree> tree) {
    Clear();
    m_tree = std::move(tree);
    m_totalSize = m_tree->totalSize;
    Relinearize();
}

void VirtualTree::Clear() {
    // New containers, moved in: clear() and "= {}" both keep the memory of a big tree.
    m_flat = decltype(m_flat)();
    m_pathIndex = decltype(m_pathIndex)();
    m_orders = decltype(m_orders)();
    m_expanded = decltype(m_expanded)();
    m_totalSize = 0;
    m_tree = std::make_shared<FileTree>();
}

void VirtualTree::ToggleExpand(uint32_t flatIndex) {
    if (flatIndex >= m_flat.size() || !m_flat[flatIndex].isDirectory) return;
    if (m_flat[flatIndex].isExpanded) CollapseNode(flatIndex);
    else ExpandNode(flatIndex);
}

// Inserts the children behind the row (they come collapsed).
void VirtualTree::ExpandNode(uint32_t flatIndex) {
    if (flatIndex >= m_flat.size()) return;
    TreeEntry& row = m_flat[flatIndex];
    if (!row.isDirectory || row.isExpanded || row.node->children.empty()) return;

    m_expanded.insert(row.node);
    row.isExpanded = true;

    std::vector<TreeEntry> children;
    children.reserve(row.node->children.size());
    Linearize(*row.node, row.depth + 1, children);
    m_flat.insert(m_flat.begin() + static_cast<ptrdiff_t>(flatIndex) + 1,
                  std::make_move_iterator(children.begin()), std::make_move_iterator(children.end()));
    RebuildPathIndex();
}

// Removes the visible descendants; those folders come back collapsed.
void VirtualTree::CollapseNode(uint32_t flatIndex) {
    if (flatIndex >= m_flat.size()) return;
    TreeEntry& row = m_flat[flatIndex];
    if (!row.isDirectory || !row.isExpanded) return;

    m_expanded.erase(row.node);
    row.isExpanded = false;

    const auto first = m_flat.begin() + static_cast<ptrdiff_t>(flatIndex) + 1;
    const auto last = first + static_cast<ptrdiff_t>(CountVisibleDescendants(flatIndex));
    if (first == last) return;
    for (auto it = first; it != last; ++it)
        if (it->isExpanded) m_expanded.erase(it->node);
    m_flat.erase(first, last);
    RebuildPathIndex();
}

void VirtualTree::ExpandTo(const std::string& path) {
    if (MarkAncestorsExpanded(path)) Relinearize();
}

void VirtualTree::ExpandSubtree(const std::string& path) {
    if (path.empty()) return;
    MarkAncestorsExpanded(path);
    Walk(path, [this](const FileEntry& entry) {
        if (!entry.children.empty()) m_expanded.insert(&entry);
    });
    Relinearize();
}

void VirtualTree::CollapseSubtree(const std::string& path) {
    const FileEntry* folder = path.empty() ? nullptr : FindEntry(path);
    if (!folder) return;
    m_expanded.erase(folder);
    Walk(path, [this](const FileEntry& entry) {
        if (entry.isDirectory) m_expanded.erase(&entry);
    });
    Relinearize();
}

// Marks every folder of `path` (in any letter case) expanded; false when they all were.
bool VirtualTree::MarkAncestorsExpanded(const std::string& path) {
    bool changed = false;
    const FileEntry* folder = &m_tree->root;
    ForEachSegment(path, [&](std::string_view name) {
        folder = ChildNamedNoCase(*folder, name);
        if (folder && !folder->children.empty()) changed = m_expanded.insert(folder).second || changed;
        return folder != nullptr;
    });
    return changed;
}

void VirtualTree::SetBookmarks(const std::vector<std::string>& paths, int iconIndex) {
    bool changed = false;
    for (const std::string& path : paths) {
        const auto [icon, isNew] = m_bookmarkIcons.try_emplace(path, iconIndex);
        if (isNew) {
            m_bookmarks.push_back({ path, iconIndex });
        } else if (icon->second != iconIndex) {
            icon->second = iconIndex;
            for (BookmarkEntry& bookmark : m_bookmarks)
                if (bookmark.path == path) bookmark.iconIndex = iconIndex;
        } else {
            continue;
        }
        changed = true;
    }
    if (changed) BookmarksChanged();
}

void VirtualTree::SetBookmarks(std::vector<BookmarkEntry> bookmarks) {
    m_bookmarks.clear();
    m_bookmarkIcons.clear();
    for (BookmarkEntry& bookmark : bookmarks)   // a path that is there twice counts once
        if (m_bookmarkIcons.try_emplace(bookmark.path, bookmark.iconIndex).second) m_bookmarks.push_back(std::move(bookmark));
    BookmarksChanged();
}

void VirtualTree::RemoveBookmarks(const std::vector<std::string>& paths) {
    for (const std::string& path : paths) m_bookmarkIcons.erase(path);
    if (std::erase_if(m_bookmarks, [this](const BookmarkEntry& bookmark) { return !IsBookmarked(bookmark.path); }) > 0)
        BookmarksChanged();
}

int VirtualTree::GetBookmarkIcon(const std::string& path) const {
    const auto it = m_bookmarkIcons.find(path);
    return it == m_bookmarkIcons.end() ? -1 : it->second;
}

void VirtualTree::BookmarksChanged() {
    if (m_sortMode == SortMode::Bookmarks) m_orders.clear();
    Relinearize();
}

void VirtualTree::SetSortMode(SortMode mode) {
    if (m_sortMode == mode) return;
    m_sortMode = mode;
    m_orders.clear();
    Relinearize();
}

// nullptr: the children stand as they are in the tree.
const std::vector<uint32_t>* VirtualTree::DisplayOrder(const FileEntry& folder) {
    if (m_sortMode == SortMode::None) return nullptr;
    const auto [order, isNew] = m_orders.try_emplace(&folder);
    if (isNew) order->second = SortedChildren(folder);
    return &order->second;
}

std::vector<uint32_t> VirtualTree::SortedChildren(const FileEntry& folder) const {
    const auto& children = folder.children;
    std::vector<uint32_t> order(children.size());
    std::iota(order.begin(), order.end(), 0u);
    const auto files = std::partition_point(order.begin(), order.end(), [&](uint32_t i) { return children[i].isDirectory; });
    const size_t firstFile = static_cast<size_t>(files - order.begin());

    // What decides before the name, worked out once per file: larger first, or nothing.
    std::vector<int64_t> rank(children.size() - firstFile, 0);
    for (size_t i = 0; i < rank.size(); ++i) {
        const FileEntry& file = children[firstFile + i];
        if (m_sortMode == SortMode::Size) rank[i] = file.Size();
        if (m_sortMode == SortMode::Bookmarks) rank[i] = IsBookmarked(file.fullPath);
    }
    std::vector<const char*> type(m_sortMode == SortMode::Type ? rank.size() : 0);
    for (size_t i = 0; i < type.size(); ++i) type[i] = FileTypeToString(DetectFileType(children[firstFile + i].name));

    std::stable_sort(files, order.end(), [&](uint32_t a, uint32_t b) {
        const size_t fa = a - firstFile, fb = b - firstFile;
        if (rank[fa] != rank[fb]) return rank[fa] > rank[fb];
        if (!type.empty()) {
            const int byType = _stricmp(type[fa], type[fb]);
            if (byType != 0) return byType < 0;
        }
        return LessNoCase(children[a].name, children[b].name);
    });
    return order;
}

template <typename Visit>
void VirtualTree::ForEachShownChild(const FileEntry& folder, Visit&& visit) {
    if (const std::vector<uint32_t>* order = DisplayOrder(folder)) {
        for (uint32_t i : *order) visit(folder.children[i]);
    } else {
        for (const FileEntry& child : folder.children) visit(child);
    }
}

TreeEntry VirtualTree::MakeRow(const FileEntry& entry, uint32_t depth) const {
    TreeEntry row;
    row.name = entry.name;
    row.fullPath = entry.fullPath;
    row.depth = depth;
    row.childCount = static_cast<uint32_t>(entry.children.size());
    row.fileSize = entry.Size();
    row.type = entry.isDirectory ? FileType::Directory : DetectFileType(entry.name);
    row.isDirectory = entry.isDirectory;
    row.isExpanded = entry.isDirectory && m_expanded.count(&entry) != 0;
    row.bookmarkIcon = GetBookmarkIcon(entry.fullPath);
    row.isBookmarked = row.bookmarkIcon >= 0;
    row.nodePtr = entry.nodePtr;
    row.node = &entry;
    return row;
}

// The rows of everything shown below `folder`.
void VirtualTree::Linearize(const FileEntry& folder, uint32_t depth, std::vector<TreeEntry>& out) {
    ForEachShownChild(folder, [&](const FileEntry& child) {
        out.push_back(MakeRow(child, depth));
        if (out.back().isExpanded) Linearize(child, depth + 1, out);
    });
}

void VirtualTree::Relinearize() {
    m_flat.clear();
    Linearize(m_tree->root, 0, m_flat);
    RebuildPathIndex();
}

size_t VirtualTree::CountVisibleDescendants(uint32_t flatIndex) const {
    const uint32_t baseDepth = m_flat[flatIndex].depth;
    size_t count = 0;
    for (size_t i = static_cast<size_t>(flatIndex) + 1; i < m_flat.size() && m_flat[i].depth > baseDepth; ++i)
        ++count;
    return count;
}

void VirtualTree::RebuildPathIndex() {
    m_pathIndex.clear();
    m_pathIndex.reserve(m_flat.size());
    for (uint32_t i = 0; i < static_cast<uint32_t>(m_flat.size()); ++i)
        m_pathIndex[m_flat[i].node->fullPath] = i;
}

uint32_t VirtualTree::FindByPath(const std::string& path) const {
    const auto it = m_pathIndex.find(path);
    return it != m_pathIndex.end() ? it->second : UINT32_MAX;
}

// The entry at `path` (exact letter case; "" is the root), nullptr when there is none.
const FileEntry* VirtualTree::FindEntry(std::string_view path) const {
    const FileEntry* entry = &m_tree->root;
    ForEachSegment(path, [&entry](std::string_view name) {
        entry = ChildNamed(*entry, name);
        return entry != nullptr;
    });
    return entry;
}

void VirtualTree::SetFileSize(const std::string& path, int64_t size) {
    const FileEntry* file = FindEntry(path);
    if (!file || file->isDirectory) return;
    m_totalSize += (std::max)(size, int64_t{0}) - (std::max)(file->Size(), int64_t{0});
    file->SetSize(size);

    const auto row = m_pathIndex.find(path);
    if (row != m_pathIndex.end()) m_flat[row->second].fileSize = size;
    if (m_sortMode == SortMode::Size) {
        const size_t slash = path.rfind('/');
        m_orders.erase(FindEntry(slash == std::string::npos ? std::string_view() : std::string_view(path).substr(0, slash)));
    }
}

} // namespace GGPKExp
