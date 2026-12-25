// Plugins/GGPKExplorer/ui/TreeSelection.h
// What is selected in the file tree, by path and never by row number: a new sort order, a bookmark
// or an opened folder moves rows, and a selection kept as rows then names other files. STL only:
// tests/UiLogicTests.cpp checks it without ImGui.
//
// The callbacks take `Rows`: what the tree shows now.
//     int Count() const;                       rows on screen
//     SelectedEntry Entry(int row) const;      the entry of a row
//     int RowOf(const std::string& path) const;   its row, -1 when its folder is closed
#pragma once
#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace GGPKExp {

struct SelectedEntry {
    std::string path;
    bool isDirectory = false;
    void* node = nullptr;   // the file's record; null for a folder
};

class TreeSelection {
public:
    // The entry single-file actions and the content panel go by; empty when nothing is selected.
    const std::string& Primary() const { return m_primary; }
    bool Contains(const std::string& path) const { return m_entries.find(path) != m_entries.end(); }
    size_t Size() const { return m_entries.size(); }
    bool AnyDirectory() const { return m_directories > 0; }
    bool AnyFile() const { return m_directories < m_entries.size(); }

    // Every selected entry, a folder before what it holds.
    std::vector<SelectedEntry> Sorted() const {
        std::vector<SelectedEntry> out;
        out.reserve(m_entries.size());
        for (const auto& [path, what] : m_entries) out.push_back({ path, what.isDirectory, what.node });
        std::sort(out.begin(), out.end(), [](const SelectedEntry& a, const SelectedEntry& b) { return a.path < b.path; });
        return out;
    }

    void Clear() {
        m_entries.clear();
        m_directories = 0;
        m_primary.clear();
        m_anchor.clear();
    }

    void SelectOnly(const SelectedEntry& entry) {
        m_entries.clear();
        m_directories = 0;
        Add(entry);
        m_primary = entry.path;
        m_anchor = entry.path;
    }

    // A left click: plain selects one, Ctrl toggles one, Shift selects from the last clicked entry
    // to this one, Ctrl+Shift adds that range. True when the clicked entry is to be opened; false
    // when Ctrl took it out of the selection (the nearest entry still selected is the primary then).
    template <class Rows>
    bool Click(const Rows& rows, int row, bool ctrl, bool shift) {
        const SelectedEntry entry = rows.Entry(row);
        if (shift) {
            if (!ctrl) {
                m_entries.clear();
                m_directories = 0;
            }
            const int anchor = m_anchor.empty() ? -1 : rows.RowOf(m_anchor);
            const int from = anchor >= 0 ? anchor : row;
            for (int i = (std::min)(from, row); i <= (std::max)(from, row); ++i) Add(rows.Entry(i));
            m_primary = entry.path;
            return true;
        }
        if (!ctrl) {
            SelectOnly(entry);
            return true;
        }
        m_anchor = entry.path;
        if (!Remove(entry.path)) {
            Add(entry);
            m_primary = entry.path;
            return true;
        }
        m_primary = NearestSelected(rows, row);
        return false;
    }

    // A right click: the row under the cursor becomes the primary. Inside a selection the rest
    // stays selected and nothing is opened (false); outside it replaces the selection (true).
    bool ContextClick(const SelectedEntry& entry) {
        if (Contains(entry.path)) {
            m_primary = entry.path;
            return false;
        }
        SelectOnly(entry);
        return true;
    }

private:
    struct What {
        bool isDirectory;
        void* node;
    };

    void Add(const SelectedEntry& entry) {
        if (m_entries.emplace(entry.path, What{ entry.isDirectory, entry.node }).second && entry.isDirectory)
            ++m_directories;
    }

    bool Remove(const std::string& path) {
        const auto it = m_entries.find(path);
        if (it == m_entries.end()) return false;
        if (it->second.isDirectory) --m_directories;
        m_entries.erase(it);
        return true;
    }

    // By rows; an entry in a closed folder when none is on screen; "" when nothing is selected.
    template <class Rows>
    std::string NearestSelected(const Rows& rows, int row) const {
        if (m_entries.empty()) return {};
        const int count = rows.Count();
        for (int distance = 1; row - distance >= 0 || row + distance < count; ++distance) {
            for (const int at : { row - distance, row + distance }) {
                if (at < 0 || at >= count) continue;
                SelectedEntry entry = rows.Entry(at);
                if (Contains(entry.path)) return std::move(entry.path);
            }
        }
        return m_entries.begin()->first;
    }

    std::unordered_map<std::string, What> m_entries;
    size_t m_directories = 0;
    std::string m_primary;
    std::string m_anchor;   // where a Shift range starts
};

} // namespace GGPKExp
