// Plugins/GGPKExplorer/ui/ResultRows.h
// A list of files with their matches as flat rows, so that a clipper draws only the rows on
// screen: a header row per file, the rows of its matches while it is open. STL only:
// tests/UiLogicTests.cpp checks it.
#pragma once
#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace GGPKExp {

class ResultRows {
public:
    struct Row {
        size_t file = 0;
        int match = -1;   // -1: the file's header row
    };

    // One file per element: its number of matches. Every file starts open.
    void Reset(std::vector<int> matchesPerFile) {
        m_matches = std::move(matchesPerFile);
        m_open.assign(m_matches.size(), true);
        Rebuild();
    }

    int Count() const { return m_start.empty() ? 0 : m_start.back(); }
    bool IsOpen(size_t file) const { return m_open[file]; }

    void SetOpen(size_t file, bool open) {
        if (m_open[file] == open) return;
        m_open[file] = open;
        Rebuild();
    }

    void SetAllOpen(bool open) {
        m_open.assign(m_matches.size(), open);
        Rebuild();
    }

    // `row` is in [0, Count()).
    Row At(int row) const {
        const auto next = std::upper_bound(m_start.begin(), m_start.end(), row);
        const size_t file = static_cast<size_t>(next - m_start.begin()) - 1;
        return { file, row - m_start[file] - 1 };
    }

private:
    void Rebuild() {
        m_start.assign(1, 0);
        m_start.reserve(m_matches.size() + 1);
        for (size_t i = 0; i < m_matches.size(); ++i)
            m_start.push_back(m_start.back() + 1 + (m_open[i] ? m_matches[i] : 0));
        if (m_matches.empty()) m_start.clear();
    }

    std::vector<int> m_matches;
    std::vector<bool> m_open;
    std::vector<int> m_start;   // the row of each file's header, and the row count at the end
};

} // namespace GGPKExp
