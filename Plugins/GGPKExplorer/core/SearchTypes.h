#pragma once
#include <cstddef>
#include <string>
#include <vector>
#include <cstdint>

namespace GGPKExp {

enum class SearchMode { Normal, Extended, Regex };

struct SearchOptions {
    std::string query;
    std::string replaceWith;
    SearchMode mode = SearchMode::Normal;
    bool matchCase = false;
    bool matchWholeWord = false;        // Normal and Extended (a regex says \b itself)
    bool inSubFolders = true;
    std::string filters;
    std::vector<std::string> scopePaths;
};

/// What a result list keeps. Matches beyond a limit are counted, not stored
/// (SearchResult::truncated); a replace has no limit.
inline constexpr size_t kMaxMatchesPerFile = 1000;
inline constexpr size_t kMaxMatches = 100000;
inline constexpr size_t kMaxPathMatches = 200000;
/// Characters of the line or cell stored with a match, around the hit.
inline constexpr size_t kMaxExcerptChars = 200;

struct FileMatch {
    std::string fullPath;
    std::string name;
    bool isDirectory = false;
    uint64_t fileSize = 0;
};

struct ContentMatch {
    int lineNumber = 0;
    std::string lineText;
};

struct DatMatch {
    int row = 0;
    int columnIndex = 0;        // in the schema table: many text columns have no name
    std::string columnName;     // ColumnLabel: "Col<index>" for those
    std::string cellValue;
};

struct FileSearchResult {
    std::string fullPath;
    bool isDatc64 = false;
    std::vector<ContentMatch> contentMatches;   // at most kMaxMatchesPerFile
    std::vector<DatMatch> datMatches;
    int totalMatches = 0;                       // all of them
};

struct SearchResult {
    std::vector<FileMatch> fileMatches;
    std::vector<FileSearchResult> fileResults;
    int totalMatches = 0;       // all matches and files, also those the lists left out
    int totalFiles = 0;
    bool truncated = false;     // the lists hold only a part of them
    bool completed = false;
    bool cancelled = false;
    std::string error;
};

struct ReplacementPreview {
    std::string fullPath;       // a .datc64 file: text files are rewritten without a preview
    struct Entry {
        int line = 0;           // the row
        int columnIndex = -1;   // in the schema table; `column` is only for display
        std::string column;
        std::string before;
        std::string after;
    };
    std::vector<Entry> entries;
};

struct ReplaceResult {
    std::string path;
    int count = 0;
    int64_t newSize = -1;       // of the rewritten file (-1: unknown)
};

} // namespace GGPKExp
