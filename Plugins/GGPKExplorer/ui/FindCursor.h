// Plugins/GGPKExplorer/ui/FindCursor.h
// Find Next: a position in the matches of the last finished search. It is good for one set of
// search options and until a file of the archive is written. STL only: tests/UiLogicTests.cpp
// checks it.
#pragma once
#include "../core/SearchTypes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace GGPKExp {

// Everything that decides which matches a search finds (the replacement text does not).
inline bool SameSearch(const SearchOptions& a, const SearchOptions& b) {
    return a.query == b.query && a.mode == b.mode && a.matchCase == b.matchCase &&
           a.matchWholeWord == b.matchWholeWord && a.inSubFolders == b.inSubFolders &&
           a.filters == b.filters && a.scopePaths == b.scopePaths;
}

class FindCursor {
public:
    struct Match {
        const std::string* path = nullptr;
        int position = 0;     // the text line, or the table row
        bool isRow = false;
        size_t number = 0;    // 1-based
        bool wrapped = false; // the last match was behind it: this is the first one again
    };

    // The matches of a finished search. `writes` is GGPKManager's write count at its start.
    void Take(const SearchOptions& options, uint64_t writes, const SearchResult& result) {
        Clear();
        m_options = options;
        m_writes = writes;
        m_valid = true;
        m_total = result.totalMatches;
        for (const auto& file : result.fileResults) {
            m_listed += static_cast<int>(file.contentMatches.size() + file.datMatches.size());
            const uint32_t at = static_cast<uint32_t>(m_paths.size());
            m_paths.push_back(file.fullPath);
            int last = -1;
            for (const auto& match : file.contentMatches) {
                if (match.lineNumber == last) continue;   // one stop per line: a jump goes to a line
                last = match.lineNumber;
                m_stops.push_back({ at, match.lineNumber, false });
            }
            last = -1;
            for (const auto& match : file.datMatches) {
                if (match.row == last) continue;
                last = match.row;
                m_stops.push_back({ at, match.row, true });
            }
        }
    }

    bool Answers(const SearchOptions& options, uint64_t writes) const {
        return m_valid && writes == m_writes && SameSearch(options, m_options);
    }

    size_t Count() const { return m_stops.size(); }
    // The matches the search kept, and all it found (SearchResult::truncated).
    int Listed() const { return m_listed; }
    int Total() const { return m_total; }

    // The next match; behind the last one the first again. Nothing when there is none.
    std::optional<Match> Next() {
        if (m_stops.empty()) return std::nullopt;
        const bool wrapped = m_next >= m_stops.size();
        if (wrapped) m_next = 0;
        const Stop& stop = m_stops[m_next++];
        return Match{ &m_paths[stop.path], stop.position, stop.isRow, m_next, wrapped };
    }

    void Clear() {
        m_valid = false;
        m_paths.clear();
        m_stops.clear();
        m_next = 0;
        m_listed = 0;
        m_total = 0;
    }

private:
    struct Stop {
        uint32_t path;
        int position;
        bool isRow;
    };
    SearchOptions m_options;
    uint64_t m_writes = 0;
    bool m_valid = false;
    std::vector<std::string> m_paths;
    std::vector<Stop> m_stops;
    size_t m_next = 0;
    int m_listed = 0;
    int m_total = 0;
};

} // namespace GGPKExp
