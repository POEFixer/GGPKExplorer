// Plugins/GGPKExplorer/core/SearchQuery.cpp
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include "SearchQuery.h"
#include <algorithm>
#include <array>
#include <iterator>
#include <memory>
#include <utility>

namespace GGPKExp {

namespace {

// ---------------------------------------------------------------------------
// Characters
// ---------------------------------------------------------------------------

constexpr int Utf8Length(char32_t c) {
    return c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
}

// What a search needs to know about the characters below 0x10000 (the languages of the game have
// their letters there), read from Windows once.
struct CharTable {
    std::array<char16_t, 0x10000> lower;
    std::array<bool, 0x10000> word;      // a digit, or a letter with an upper and a lower case

    CharTable() {
        std::vector<wchar_t> all(0x10000), lowered(0x10000);
        std::vector<WORD> kinds(0x10000);
        for (size_t c = 0; c < all.size(); ++c) all[c] = static_cast<wchar_t>(c);
        const int count = static_cast<int>(all.size());
        if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, all.data(), count, lowered.data(), count,
                          nullptr, nullptr, 0) != count)
            lowered = all;
        if (!GetStringTypeW(CT_CTYPE1, all.data(), count, kinds.data()))
            kinds.assign(kinds.size(), WORD{0});
        for (size_t c = 0; c < all.size(); ++c) {
            const bool surrogate = c >= 0xD800 && c < 0xE000;
            const char16_t low = static_cast<char16_t>(lowered[c]);
            const bool usable = !surrogate && Utf8Length(low) == Utf8Length(static_cast<char32_t>(c));
            lower[c] = usable ? low : static_cast<char16_t>(c);
            word[c] = (kinds[c] & (C1_UPPER | C1_LOWER | C1_DIGIT)) != 0;
        }
    }
};

const CharTable& Chars() {
    static const std::unique_ptr<const CharTable> table = std::make_unique<const CharTable>();
    return *table;
}

bool IsContinuation(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; }

// The 2- or 3-byte character at `at`; its length, or 0 when there is none (ASCII, a 4-byte
// character, invalid bytes).
int DecodeAt(std::string_view s, size_t at, char32_t& c) {
    const auto byte = [&](size_t i) { return static_cast<unsigned char>(s[i]); };
    const unsigned char lead = byte(at);
    if (lead >= 0xC2 && lead < 0xE0 && at + 1 < s.size() && IsContinuation(s[at + 1])) {
        c = static_cast<char32_t>((lead & 0x1F) << 6 | (byte(at + 1) & 0x3F));
        return 2;
    }
    if (lead >= 0xE0 && lead < 0xF0 && at + 2 < s.size() && IsContinuation(s[at + 1]) && IsContinuation(s[at + 2])) {
        c = static_cast<char32_t>((lead & 0x0F) << 12 | (byte(at + 1) & 0x3F) << 6 | (byte(at + 2) & 0x3F));
        return c >= 0x800 ? 3 : 0;
    }
    return 0;
}

bool IsWordAscii(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

// The character that starts at `at` belongs to a word.
bool IsWordCharAt(std::string_view s, size_t at) {
    const unsigned char lead = static_cast<unsigned char>(s[at]);
    if (lead < 0x80) return IsWordAscii(lead);
    char32_t c = 0;
    return DecodeAt(s, at, c) > 0 && Chars().word[c];
}

char LowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }

// The regex names a line end itself: "\n", "\r", or the character.
bool NamesLineEnd(const std::string& pattern) {
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] == '\n' || pattern[i] == '\r') return true;
        if (pattern[i] != '\\' || i + 1 >= pattern.size()) continue;
        ++i;
        if (pattern[i] == 'n' || pattern[i] == 'r') return true;
    }
    return false;
}

} // namespace

std::string SearchToLower(const std::string& s) {
    std::string r = s;
    size_t i = 0;
    while (i < r.size()) {
        if (static_cast<unsigned char>(r[i]) < 0x80) {
            r[i] = LowerAscii(r[i]);
            ++i;
            continue;
        }
        char32_t c = 0;
        const int length = DecodeAt(r, i, c);
        if (length == 0) { ++i; continue; }
        const char32_t low = Chars().lower[c];   // as many bytes as c
        if (length == 2) {
            r[i] = static_cast<char>(0xC0 | (low >> 6));
        } else {
            r[i] = static_cast<char>(0xE0 | (low >> 12));
            r[i + 1] = static_cast<char>(0x80 | ((low >> 6) & 0x3F));
        }
        r[i + static_cast<size_t>(length) - 1] = static_cast<char>(0x80 | (low & 0x3F));
        i += static_cast<size_t>(length);
    }
    return r;
}

std::string ExpandExtendedEscapes(const std::string& pattern) {
    std::string result;
    result.reserve(pattern.size());
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] == '\\' && i + 1 < pattern.size()) {
            char next = pattern[i + 1];
            switch (next) {
            case 'n': result += '\n'; i++; break;
            case 'r': result += '\r'; i++; break;
            case 't': result += '\t'; i++; break;
            case '0': result += '\0'; i++; break;
            case 'x':
                if (i + 3 < pattern.size()) {
                    result += static_cast<char>(std::stoi(pattern.substr(i + 2, 2), nullptr, 16));
                    i += 3;
                } else {
                    result += pattern[i];
                }
                break;
            case '\\': result += '\\'; i++; break;
            default: result += pattern[i]; break;
            }
        } else {
            result += pattern[i];
        }
    }
    return result;
}

bool IsWholeWordAt(const std::string& haystack, size_t pos, size_t length) {
    if (pos > 0) {
        size_t before = pos - 1;
        while (before > 0 && pos - before < 4 && IsContinuation(haystack[before])) --before;
        if (IsWordCharAt(haystack, before)) return false;
    }
    return pos + length >= haystack.size() || !IsWordCharAt(haystack, pos + length);
}

std::string ExcerptAround(std::string_view line, size_t start, size_t length, size_t maxChars) {
    auto chars = [&](size_t from, size_t to) {
        size_t n = 0;
        for (size_t i = from; i < to; ++i) n += !IsContinuation(line[i]);
        return n;
    };
    auto back = [&](size_t at, size_t n) {
        while (at > 0 && n > 0) { --at; n -= !IsContinuation(line[at]); }
        return at;
    };
    auto forth = [&](size_t at, size_t n) {
        while (at < line.size() && n > 0) {
            ++at;
            while (at < line.size() && IsContinuation(line[at])) ++at;
            --n;
        }
        return at;
    };

    // Short enough whole (most lines). A character is at most 4 bytes, so a longer line needs no count.
    if (line.size() <= maxChars || (line.size() <= maxChars * 4 && chars(0, line.size()) <= maxChars))
        return std::string(line);

    constexpr std::string_view cut = "...";
    const size_t room = maxChars - 2 * cut.size();
    const size_t hitChars = chars(start, (std::min)(line.size(), start + length));
    const size_t from = back(start, hitChars < room ? (std::min)(room - hitChars, room / 4) : 0);
    size_t to = forth(from, room);
    // The end of the line is closer than the window: show more of what stands before the hit.
    const size_t begin = to == line.size() ? back(from, room - chars(from, to)) : from;
    std::string out;
    if (begin > 0) out += cut;
    out += line.substr(begin, to - begin);
    if (to < line.size()) out += cut;
    return out;
}

// ---------------------------------------------------------------------------
// SearchQuery
// ---------------------------------------------------------------------------

SearchQuery::SearchQuery(const SearchOptions& opts) : m_matchCase(opts.matchCase), m_wholeWord(opts.matchWholeWord) {
    try {
        if (opts.mode == SearchMode::Regex) {
            auto flags = std::regex::ECMAScript | std::regex::optimize;
            if (!opts.matchCase) flags |= std::regex::icase;
            m_regex.emplace(opts.query, flags);
            m_acrossLines = NamesLineEnd(opts.query);
        } else {
            const std::string query = opts.mode == SearchMode::Extended ? ExpandExtendedEscapes(opts.query) : opts.query;
            m_needle = opts.matchCase ? query : SearchToLower(query);
        }
        m_valid = true;
    } catch (const std::exception& ex) {
        m_regex.reset();
        m_error = opts.mode == SearchMode::Extended ? "bad \\x escape in the search text" : ex.what();
    }
    try {
        m_replacement = opts.mode == SearchMode::Extended ? ExpandExtendedEscapes(opts.replaceWith) : opts.replaceWith;
        m_replacementValid = true;
    } catch (const std::exception&) {
        if (m_error.empty()) m_error = "bad \\x escape in the replacement";
    }
}

void SearchQuery::Walk(const std::string& text, const HitFn& onHit, const std::atomic<bool>* cancel) const {
    if (!m_valid) return;
    auto cancelled = [cancel]() { return cancel && cancel->load(std::memory_order_relaxed); };

    if (m_regex) {
        const char* const base = text.data();
        // False: stop.
        auto matchIn = [&](size_t from, size_t to) {
            for (std::cregex_iterator it(base + from, base + to, *m_regex), end; it != end; ++it) {
                if (cancelled()) return false;
                if (!onHit(static_cast<size_t>((*it)[0].first - base), static_cast<size_t>(it->length()), &*it)) return false;
            }
            return true;
        };
        if (m_acrossLines) {
            matchIn(0, text.size());
            return;
        }
        for (size_t line = 0; line < text.size() && !cancelled();) {
            const size_t end = (std::min)(text.find('\n', line), text.size());
            const bool crlf = end < text.size() && end > line && text[end - 1] == '\r';
            if (!matchIn(line, crlf ? end - 1 : end)) return;
            line = end + 1;
        }
        return;
    }

    if (m_needle.empty()) return;
    const std::string lowered = m_matchCase ? std::string() : SearchToLower(text);
    const std::string& haystack = m_matchCase ? text : lowered;
    size_t looked = 0;
    for (size_t pos = 0; (pos = haystack.find(m_needle, pos)) != std::string::npos;) {
        if ((++looked & 0xFFF) == 0 && cancelled()) return;
        if (m_wholeWord && !IsWholeWordAt(haystack, pos, m_needle.size())) {
            ++pos;
            continue;
        }
        if (!onHit(pos, m_needle.size(), nullptr)) return;
        pos += m_needle.size();
    }
}

bool SearchQuery::Matches(const std::string& text) const {
    bool found = false;
    try {
        Walk(text, [&found](size_t, size_t, const std::cmatch*) { found = true; return false; }, nullptr);
    } catch (const std::regex_error&) { /* too complex for this text: no match */ }
    return found;
}

void SearchQuery::ForEachHit(const std::string& text, const std::function<bool(size_t, size_t)>& onHit,
                             const std::atomic<bool>* cancel) const {
    Walk(text, [&onHit](size_t start, size_t length, const std::cmatch*) { return onHit(start, length); }, cancel);
}

std::string SearchQuery::Replace(const std::string& text, int& count, const std::atomic<bool>* cancel) const {
    count = 0;
    std::string output;
    if (!ReplacementValid()) return text;
    size_t copied = 0;
    Walk(text, [&](size_t start, size_t length, const std::cmatch* match) {
        output.append(text, copied, start - copied);
        if (match) match->format(std::back_inserter(output), m_replacement);
        else output += m_replacement;
        copied = start + length;
        ++count;
        return true;
    }, cancel);
    if (cancel && cancel->load()) {
        count = 0;
        return {};
    }
    output.append(text, copied, std::string::npos);
    return output;
}

std::vector<ContentMatch> FindInText(const std::string& text, const SearchQuery& query, int& total,
                                     const std::atomic<bool>* cancel) {
    std::vector<ContentMatch> matches;
    total = 0;
    int number = 0;                        // the line [start, end) of the last hit
    size_t start = 0, end = 0, next = 0;   // next: where the line after it begins
    try {
        query.ForEachHit(text, [&](size_t hit, size_t length) {
            ++total;
            if (matches.size() >= kMaxMatchesPerFile) return true;
            while (number == 0 || (hit >= next && next < text.size())) {
                ++number;
                start = next;
                end = (std::min)(text.find('\n', start), text.size());
                next = end + 1;
                if (end > start && end < text.size() && text[end - 1] == '\r') --end;
            }
            const std::string_view line = std::string_view(text).substr(start, end - start);
            matches.push_back({ number, ExcerptAround(line, (std::min)(hit - start, line.size()), length) });
            return true;
        }, cancel);
    } catch (const std::regex_error&) { /* a line too complex for the pattern: what was found so far */ }
    return matches;
}

// ---------------------------------------------------------------------------
// FileFilter
// ---------------------------------------------------------------------------

FileFilter::FileFilter(const std::string& masks) : m_all(masks.empty()) {
    for (size_t at = 0; at < masks.size();) {
        const size_t end = (std::min)(masks.find(' ', at), masks.size());
        const std::string mask = masks.substr(at, end - at);
        at = end + 1;
        if (mask == "*" || mask == "*.*") m_all = true;
        const size_t dot = mask.rfind('.');
        if (dot == std::string::npos) continue;
        std::string extension = mask.substr(dot);
        for (char& c : extension) c = LowerAscii(c);
        m_extensions.push_back(std::move(extension));
    }
}

bool FileFilter::Matches(std::string_view name) const {
    if (m_all) return true;
    const size_t dot = name.rfind('.');
    if (dot == std::string_view::npos) return false;
    const std::string_view extension = name.substr(dot);
    for (const std::string& wanted : m_extensions) {
        if (wanted.size() == extension.size() &&
            std::equal(wanted.begin(), wanted.end(), extension.begin(), [](char w, char c) { return w == LowerAscii(c); }))
            return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// SearchScope
// ---------------------------------------------------------------------------

SearchScope::SearchScope(const SearchOptions& opts) : m_paths(opts.scopePaths), m_inSubFolders(opts.inSubFolders) {
    std::vector<const std::string*> distinct;
    for (const std::string& path : m_paths)
        if (m_selected.insert(path).second) distinct.push_back(&path);

    if (m_paths.empty() || m_selected.count("") != 0) {   // "" is the root: it holds everything
        m_roots.push_back("");
        return;
    }
    for (const std::string* path : distinct) {
        bool inside = false;
        for (size_t slash = path->find('/'); slash != std::string::npos && !inside; slash = path->find('/', slash + 1))
            inside = m_selected.count(std::string_view(*path).substr(0, slash)) != 0;
        if (!inside) m_roots.push_back(*path);
    }
}

bool SearchScope::Contains(std::string_view path) const {
    if (m_inSubFolders || IsSelected(path)) return true;
    const size_t slash = path.rfind('/');
    const std::string_view folder = slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
    return m_paths.empty() ? folder.empty() : IsSelected(folder);
}

} // namespace GGPKExp
