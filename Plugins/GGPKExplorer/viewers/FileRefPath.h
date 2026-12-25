// Plugins/GGPKExplorer/viewers/FileRefPath.h
// File references in DAT cells. A schema column with a file hint (".dds", ".ot" / ".otc") holds
// archive paths, and many columns store them without the extension the hint names. Case rules are
// the archive's: A-Z only. No ImGui, no archive access (the caller passes its lookup).
#pragma once
#include "../core/DatParser.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace GGPKExp::FileRefPath {

inline char Lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }

inline std::string LowerCopy(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), Lower);
    return out;
}

// `suffix`, `prefix` and `needle` in lower case; no copy of the path is made (they run over every file).
inline bool EndsWithNoCase(std::string_view path, std::string_view suffix) {
    if (path.size() < suffix.size()) return false;
    const std::string_view end = path.substr(path.size() - suffix.size());
    return std::equal(end.begin(), end.end(), suffix.begin(), [](char a, char b) { return Lower(a) == b; });
}

inline bool StartsWithNoCase(std::string_view path, std::string_view prefix) {
    return path.size() >= prefix.size() &&
           std::equal(prefix.begin(), prefix.end(), path.begin(), [](char a, char b) { return a == Lower(b); });
}

inline bool ContainsNoCase(std::string_view path, std::string_view needle) {
    if (needle.empty()) return true;
    if (path.size() < needle.size()) return false;
    // Most characters are only compared with the first one of the needle.
    const char first = needle[0];
    const char fold = first >= 'a' && first <= 'z' ? 'a' - 'A' : 0;
    const char* at = path.data();
    const char* const end = at + (path.size() - needle.size()) + 1;
    for (;; ++at) {
        while (at != end && static_cast<char>(*at | fold) != first) ++at;
        if (at == end) return false;
        size_t same = 1;
        while (same < needle.size() && Lower(at[same]) == needle[same]) ++same;
        if (same == needle.size()) return true;
    }
}

inline bool HasHint(const ColumnDef& col) { return !col.refFile.empty() || !col.refFiles.empty(); }

// The column's extensions in lower case, the first one first.
inline std::vector<std::string> Hints(const ColumnDef& col) {
    std::vector<std::string> out;
    if (!col.refFile.empty()) out.push_back(LowerCopy(col.refFile));
    for (const std::string& ext : col.refFiles) out.push_back(LowerCopy(ext));
    return out;
}

inline bool MatchesAny(std::string_view path, const std::vector<std::string>& extensions) {
    return std::any_of(extensions.begin(), extensions.end(),
                       [path](const std::string& ext) { return EndsWithNoCase(path, ext); });
}

// ".dds" of ".../Foo.dds"; "" when the last part of the path has no extension.
inline std::string_view Extension(std::string_view path) {
    const size_t dot = path.rfind('.');
    if (dot == std::string_view::npos || path.find('/', dot) != std::string_view::npos) return {};
    const std::string_view ext = path.substr(dot);
    if (ext.size() < 2 || ext.size() > 11 || Lower(ext[1]) < 'a' || Lower(ext[1]) > 'z') return {};
    for (const char c : ext.substr(1))
        if (!((Lower(c) >= 'a' && Lower(c) <= 'z') || (c >= '0' && c <= '9'))) return {};
    return ext;
}

// The archive file a cell names: the value itself, or, when it has no extension, the value with
// one of the column's (an object type's item form, .it / .itc, beside .ot / .otc). `path` is set
// only on success. `exists` is the archive's lookup.
template <class Exists>
bool Resolve(const std::string& value, const ColumnDef& col, const Exists& exists, std::string& path) {
    if (value.empty() || value == "null") return false;
    if (exists(value)) { path = value; return true; }
    if (!HasHint(col) || !Extension(value).empty()) return false;

    const auto tryWith = [&](std::string_view ext) {
        std::string candidate = value;
        candidate += ext;
        if (!exists(candidate)) return false;
        path = std::move(candidate);
        return true;
    };
    const auto tryHint = [&](const std::string& hint) {
        if (tryWith(hint)) return true;
        if (EndsWithNoCase(hint, ".ot")) return tryWith(".it");
        if (EndsWithNoCase(hint, ".otc")) return tryWith(".itc");
        return false;
    };
    if (!col.refFile.empty() && tryHint(col.refFile)) return true;
    return std::any_of(col.refFiles.begin(), col.refFiles.end(), tryHint);
}

} // namespace GGPKExp::FileRefPath
