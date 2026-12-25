// One search, prepared ONCE per search (never per file, line or cell): the query with its lowered
// needle or compiled regex, the file filter and the scope. Shared by FileSearcher, ContentSearcher
// and DatSearcher, so Find and Replace see the same matches (the arrays of a table are found, but
// never replaced).
#pragma once
#include "SearchTypes.h"
#include <atomic>
#include <functional>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace GGPKExp {

/// Lower case for a case-insensitive search. The result has the length of `s`, so an offset in
/// one is an offset in the other: a letter whose lower case takes another number of UTF-8 bytes
/// stays as it is, as do invalid bytes.
std::string SearchToLower(const std::string& s);

/// The "Extended" escapes: \n \r \t \0 \xHH \\ (any other backslash stays literal, and so does
/// \x with fewer than two characters behind it). \x before a character that is no hex digit throws
/// (std::stoi); SearchQuery catches it.
std::string ExpandExtendedEscapes(const std::string& pattern);

/// Neither neighbour of [pos, pos + length) is a letter or a digit. Letters are those with an
/// upper and a lower case: in Chinese, Japanese or Thai text every hit is a whole word.
bool IsWholeWordAt(const std::string& haystack, size_t pos, size_t length);

/// At most `maxChars` characters of `line` around the hit at [start, start + length), "..." where
/// it was cut. Never splits a UTF-8 character.
std::string ExcerptAround(std::string_view line, size_t start, size_t length, size_t maxChars = kMaxExcerptChars);

class SearchQuery;

/// The matches of a query in a text file: the line each one starts on (1-based) and an excerpt of
/// it. `total` counts all, the list keeps the first kMaxMatchesPerFile.
std::vector<ContentMatch> FindInText(const std::string& text, const SearchQuery& query, int& total,
                                     const std::atomic<bool>* cancel = nullptr);

/// The const members are safe from several threads at once.
class SearchQuery {
public:
    SearchQuery() = default;

    /// Never throws: a regex that does not compile or a bad \x escape makes a query that matches
    /// nothing (Valid() false); a bad escape in the replacement only invalidates that.
    explicit SearchQuery(const SearchOptions& opts);

    bool Valid() const { return m_valid; }
    bool ReplacementValid() const { return m_valid && m_replacementValid; }
    /// Why the query (or else the replacement) is not valid.
    const std::string& Error() const { return m_error; }

    /// `text` (a name, a path, a DAT cell) holds a match.
    bool Matches(const std::string& text) const;

    /// Calls onHit(start, length) for every match in order, until it returns false or *cancel is
    /// set. A regex is matched line by line, each line without its line end, unless the pattern
    /// itself names \n or \r; it may throw std::regex_error (a pattern too complex for the text).
    void ForEachHit(const std::string& text, const std::function<bool(size_t start, size_t length)>& onHit,
                    const std::atomic<bool>* cancel = nullptr) const;

    /// `text` with every match ForEachHit finds replaced (a regex replacement may use $1, $&);
    /// `count` is their number. Cancelled: 0 and an empty text. May throw like ForEachHit.
    std::string Replace(const std::string& text, int& count, const std::atomic<bool>* cancel = nullptr) const;

private:
    using HitFn = std::function<bool(size_t start, size_t length, const std::cmatch* match)>;
    void Walk(const std::string& text, const HitFn& onHit, const std::atomic<bool>* cancel) const;

    std::string m_needle;             // expanded, lowered unless m_matchCase
    std::string m_replacement;
    std::optional<std::regex> m_regex;   // SearchMode::Regex
    bool m_matchCase = false;
    bool m_wholeWord = false;
    bool m_acrossLines = false;       // the regex names a line end: matched on the whole text
    bool m_valid = false;
    bool m_replacementValid = false;
    std::string m_error;
};

/// A file filter ("*.txt *.json"), parsed once. Only a mask's part from its last dot counts;
/// "", "*" and "*.*" take every file, a mask without a dot takes none.
class FileFilter {
public:
    explicit FileFilter(const std::string& masks);
    bool Matches(std::string_view name) const;

private:
    bool m_all = false;
    std::vector<std::string> m_extensions;   // lower case, with the dot
};

/// The selected paths of a search (none: the whole tree) and its "In all sub-folders" box.
class SearchScope {
public:
    explicit SearchScope(const SearchOptions& opts);
    SearchScope(const SearchScope&) = delete;
    SearchScope& operator=(const SearchScope&) = delete;

    /// The paths to walk: without those another selected folder holds, so every file is visited
    /// once. The whole tree is "".
    const std::vector<std::string>& Roots() const { return m_roots; }

    /// `path` was selected itself.
    bool IsSelected(std::string_view path) const { return m_selected.count(path) != 0; }

    /// With the box cleared only what lies directly in a selected folder (in the root of the
    /// tree without a selection) and what was selected itself.
    bool Contains(std::string_view path) const;

private:
    std::vector<std::string> m_paths;
    std::unordered_set<std::string_view> m_selected;   // of m_paths
    std::vector<std::string> m_roots;
    bool m_inSubFolders = true;
};

} // namespace GGPKExp
