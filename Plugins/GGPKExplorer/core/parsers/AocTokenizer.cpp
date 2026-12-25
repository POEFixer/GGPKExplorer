#include "AocTokenizer.h"

#include <windows.h>
#include <cctype>
#include <cstring>
#include <sstream>

namespace GGPKExp { namespace Parsers {

namespace {

std::string Utf16LeToUtf8(const uint8_t* data, std::size_t byteCount) {
    if (byteCount == 0) return {};
    const int wideChars = static_cast<int>(byteCount / 2);
    const wchar_t* wide = reinterpret_cast<const wchar_t*>(data);
    int utf8Len = ::WideCharToMultiByte(CP_UTF8, 0, wide, wideChars, nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return {};
    std::string out(static_cast<std::size_t>(utf8Len), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wide, wideChars, out.data(), utf8Len, nullptr, nullptr);
    return out;
}

// Cuts a // comment and what is left of /* */ comments, outside "..." and '...'. TokenizeAoc has
// cut the block comments before, but a quote inside a // comment can hide a later one from it.
std::string StripLineComment(const std::string& line) {
    std::string out;
    out.reserve(line.size());
    bool inDouble = false;
    bool inSingle = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '\\' && (inDouble || inSingle)) {
            out.push_back(c);
            if (i + 1 < line.size()) { out.push_back(line[i + 1]); ++i; }
            continue;
        }
        if (!inSingle && c == '"') { inDouble = !inDouble; out.push_back(c); continue; }
        if (!inDouble && c == '\'') { inSingle = !inSingle; out.push_back(c); continue; }
        if (!inDouble && !inSingle && c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
            return out;
        }
        if (!inDouble && !inSingle && c == '/' && i + 1 < line.size() && line[i + 1] == '*') {
            std::size_t j = i + 2;
            while (j + 1 < line.size() && !(line[j] == '*' && line[j + 1] == '/')) ++j;
            if (j + 1 < line.size()) {
                i = j + 1;
                continue;
            } else {
                // Not closed on this line: the rest is dropped.
                return out;
            }
        }
        out.push_back(c);
    }
    return out;
}

std::string RTrim(const std::string& s) {
    std::size_t end = s.size();
    while (end > 0 && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) --end;
    return s.substr(0, end);
}

// The indent level (a tab or four spaces in a row each; 1 to 3 spaces left over count nothing)
// and the line without it.
std::pair<int, std::string> ParseIndent(const std::string& line) {
    int indent = 0;
    std::size_t i = 0;
    while (i < line.size()) {
        if (line[i] == '\t') { ++indent; ++i; }
        else if (line[i] == ' ') {
            std::size_t spaceStart = i;
            while (i < line.size() && line[i] == ' ') ++i;
            std::size_t spaceCount = i - spaceStart;
            indent += static_cast<int>(spaceCount / 4);
        }
        else break;
    }
    return {indent, line.substr(i)};
}

std::string Trim(const std::string& s) {
    std::size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) ++start;
    std::size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t')) --end;
    return s.substr(start, end - start);
}

// Splits at the first '=' and takes paired quotes off the value. An empty key: a malformed line.
std::pair<std::string, std::string> ParseKeyValue(const std::string& body) {
    auto eq = body.find('=');
    if (eq == std::string::npos) return {{}, {}};

    std::string key = Trim(body.substr(0, eq));
    std::string valueRaw = Trim(body.substr(eq + 1));

    if (valueRaw.size() >= 2) {
        if (valueRaw.front() == '"' && valueRaw.back() == '"') {
            return {key, valueRaw.substr(1, valueRaw.size() - 2)};
        }
        if (valueRaw.front() == '\'' && valueRaw.back() == '\'') {
            return {key, valueRaw.substr(1, valueRaw.size() - 2)};
        }
    }
    return {key, valueRaw};
}

// `key = "value"}`: the brace after the closing quote ends the block (some shipped files are
// written so). Strips the quotes and the brace from `value`; false when it is no such value.
bool TakeClosingBrace(std::string& value) {
    if (value.size() < 3 || value.back() != '}') return false;
    const char quote = value.front();
    if (quote != '"' && quote != '\'') return false;
    const std::size_t end = value.find_last_of(quote);
    if (end == 0 || value.find_first_not_of(" \t", end + 1) != value.size() - 1) return false;
    value = value.substr(1, end - 1);
    return true;
}

// What a value that spans several lines still has open, carried from line to line.
//
// The three counts look at quotes in three ways on purpose: a single quote inside "..." and a
// double quote inside '...' are text, and each count decides that by its own kind of string.
// A backslash skips the character after it; a line's last character is followed by the line
// break, so nothing is carried over for it.
class LineBalance {
public:
    void Feed(const std::string& line) {
        for (std::size_t k = 0; k < line.size(); ++k) {
            const char c = line[k];
            if (c == '\\' && k + 1 < line.size()) { ++k; continue; }
            if (c == '"') {
                if (!m_doubleCountInSingle) m_oddDouble = !m_oddDouble;
                m_singleCountInDouble = !m_singleCountInDouble;
                if (!m_braceInSingle) m_braceInDouble = !m_braceInDouble;
            } else if (c == '\'') {
                if (!m_singleCountInDouble) m_oddSingle = !m_oddSingle;
                m_doubleCountInSingle = !m_doubleCountInSingle;
                if (!m_braceInDouble) m_braceInSingle = !m_braceInSingle;
            } else if (!m_braceInDouble && !m_braceInSingle) {
                if (c == '{') ++m_depth;
                else if (c == '}') --m_depth;
            }
        }
    }

    bool QuotesOpen() const { return m_oddSingle || m_oddDouble; }
    int  BraceDepth() const { return m_depth; }

private:
    bool m_oddSingle = false;            // odd number of ' outside "..."
    bool m_singleCountInDouble = false;
    bool m_oddDouble = false;            // odd number of " outside '...'
    bool m_doubleCountInSingle = false;
    int  m_depth = 0;                    // { minus } outside both kinds of string
    bool m_braceInDouble = false;
    bool m_braceInSingle = false;
};

bool IsBlank(const std::string& s) {
    return s.find_first_not_of(" \t\r") == std::string::npos;
}

// `key =` with nothing after it: the value is on a following line.
bool EndsWithEqualsAwaitingValue(const std::string& s) {
    const std::size_t last = s.find_last_not_of(" \t\r");
    if (last == std::string::npos || s[last] != '=') return false;
    return s.find_first_not_of(" \t") < last;   // there is a key before the '='
}

// `key = {` whose brace is not closed on the same line: a value in braces over several lines.
bool HasOpenBraceValue(const std::string& s) {
    bool inDouble = false, inSingle = false;
    std::size_t eqPos = std::string::npos;
    for (std::size_t k = 0; k < s.size(); ++k) {
        const char c = s[k];
        if (c == '\\' && k + 1 < s.size()) { ++k; continue; }
        if (!inSingle && c == '"') inDouble = !inDouble;
        else if (!inDouble && c == '\'') inSingle = !inSingle;
        else if (!inDouble && !inSingle && c == '=') { eqPos = k; break; }
    }
    if (eqPos == std::string::npos) return false;
    const std::size_t brace = s.find_first_not_of(" \t", eqPos + 1);
    if (brace == std::string::npos || s[brace] != '{') return false;
    LineBalance balance;
    balance.Feed(s.substr(brace));
    return balance.BraceDepth() > 0;
}

} // anonymous namespace

Result<std::vector<AocLine>> TokenizeAoc(const uint8_t* bytes, std::size_t length) {
    if (length < 2 || bytes[0] != 0xFF || bytes[1] != 0xFE) {
        return Result<std::vector<AocLine>>::Fail("Expected UTF-16LE BOM (FF FE) at the start of the file");
    }
    if ((length - 2) % 2 != 0) {
        return Result<std::vector<AocLine>>::Fail("UTF-16LE payload has odd byte count (truncated file?)");
    }

    std::string utf8 = Utf16LeToUtf8(bytes + 2, length - 2);

    // Block comments go before the text is split into lines, as they can span several; their line
    // breaks stay, so the line numbers hold.
    {
        std::string out;
        out.reserve(utf8.size());
        bool inDouble = false, inSingle = false;
        for (std::size_t i = 0; i < utf8.size(); ++i) {
            char c = utf8[i];
            if (c == '\\' && (inDouble || inSingle)) {
                out.push_back(c);
                if (i + 1 < utf8.size()) { out.push_back(utf8[i + 1]); ++i; }
                continue;
            }
            if (!inSingle && c == '"')  { inDouble = !inDouble; out.push_back(c); continue; }
            if (!inDouble && c == '\'') { inSingle = !inSingle; out.push_back(c); continue; }
            if (!inDouble && !inSingle && c == '/' && i + 1 < utf8.size() && utf8[i + 1] == '*') {
                std::size_t j = i + 2;
                while (j + 1 < utf8.size()) {
                    if (utf8[j] == '*' && utf8[j + 1] == '/') break;
                    if (utf8[j] == '\n') out.push_back('\n');
                    ++j;
                }
                if (j + 1 < utf8.size()) i = j + 1;
                else                     i = utf8.size();  // not closed: the rest is dropped
                continue;
            }
            out.push_back(c);
        }
        utf8 = std::move(out);
    }

    std::vector<std::string> rawLines;
    {
        std::string cur;
        for (char c : utf8) {
            if (c == '\n') { rawLines.push_back(cur); cur.clear(); }
            else if (c == '\r') { /* skip CR */ }
            else cur.push_back(c);
        }
        if (!cur.empty()) rawLines.push_back(cur);
    }

    // A line that starts with `{` and goes on is split behind the brace: the merge below, which
    // balances the braces of a value, must not take a block's brace for a value's.
    {
        std::vector<std::string> split;
        split.reserve(rawLines.size());
        for (std::string& ln : rawLines) {
            std::size_t p = 0;
            while (p < ln.size() && (ln[p] == ' ' || ln[p] == '\t')) ++p;
            if (p < ln.size() && ln[p] == '{') {
                std::size_t q = p + 1;
                while (q < ln.size() && (ln[q] == ' ' || ln[q] == '\t' || ln[q] == '\r')) ++q;
                if (q < ln.size()) {
                    std::string head = ln.substr(0, p + 1);
                    std::string tail = ln.substr(p + 1);
                    split.push_back(std::move(head));
                    split.push_back(std::move(tail));
                    continue;
                }
            }
            split.push_back(std::move(ln));
        }
        rawLines = std::move(split);
    }

    // Line comments are stripped for the balance counting only (the original line is kept):
    // apostrophes, quotes and braces inside `// ...` must not trigger a merge.
    std::vector<std::string> strippedLines;
    strippedLines.reserve(rawLines.size());
    for (const auto& ln : rawLines) strippedLines.push_back(StripLineComment(ln));

    // Merge the lines of a value that spans several: a '...' or "..." string left open, a
    // `key =` whose value starts on the next line, a `key = {` block until its braces close.
    std::vector<std::string> merged;
    std::vector<std::size_t> mergedToRaw;  // index in rawLines, from 1, where each merged line starts
    merged.reserve(rawLines.size());
    mergedToRaw.reserve(rawLines.size());
    {
        std::size_t i = 0;
        while (i < rawLines.size()) {
            const std::size_t start = i;
            std::string acc = rawLines[i];
            LineBalance balance;
            balance.Feed(strippedLines[i]);
            bool isValueContinuation = false;  // a value: its braces are balanced too

            // `key =`: the value starts on the next line that is not blank.
            if (EndsWithEqualsAwaitingValue(strippedLines[i])) {
                std::size_t j = i + 1;
                while (j < rawLines.size() && IsBlank(rawLines[j])) ++j;
                if (j < rawLines.size()) {
                    for (std::size_t k = i + 1; k <= j; ++k) {
                        acc.push_back('\n');
                        acc.append(rawLines[k]);
                        balance.Feed(strippedLines[k]);
                    }
                    i = j;
                    isValueContinuation = true;
                }
            }

            if (!isValueContinuation && HasOpenBraceValue(strippedLines[start]))
                isValueContinuation = true;

            // Braces count only for a value: a block's own `{` must not pull its body into one line. The
            // balance is carried from line to line: a recount of the whole value for every line it grows
            // by is quadratic.
            while (i + 1 < rawLines.size() &&
                   (balance.QuotesOpen() || (isValueContinuation && balance.BraceDepth() > 0))) {
                ++i;
                acc.push_back('\n');
                acc.append(rawLines[i]);
                balance.Feed(strippedLines[i]);
            }
            merged.push_back(std::move(acc));
            mergedToRaw.push_back(start + 1);
            ++i;
        }
    }

    std::vector<AocLine> out;
    out.reserve(merged.size());

    for (std::size_t idx = 0; idx < merged.size(); ++idx) {
        const std::string& stripped = RTrim(StripLineComment(merged[idx]));

        AocLine line;
        line.lineNumber = mergedToRaw[idx];

        if (stripped.empty()) {
            line.kind = AocLine::Kind::Empty;
            out.push_back(std::move(line));
            continue;
        }

        auto [indent, body] = ParseIndent(stripped);
        line.indent = indent;
        std::string trimmed = Trim(body);
        if (trimmed.empty()) {
            line.kind = AocLine::Kind::Empty;
            out.push_back(std::move(line));
            continue;
        }

        if (trimmed == "{") {
            line.kind = AocLine::Kind::BraceOpen;
            out.push_back(std::move(line));
            continue;
        }
        if (trimmed == "}") {
            line.kind = AocLine::Kind::BlockClose;
            out.push_back(std::move(line));
            continue;
        }

        // `{ rest`: the brace, then the rest as a line of its own.
        if (!trimmed.empty() && trimmed.front() == '{') {
            AocLine braceOpen;
            braceOpen.lineNumber = line.lineNumber;
            braceOpen.indent = line.indent;
            braceOpen.kind = AocLine::Kind::BraceOpen;
            out.push_back(std::move(braceOpen));

            trimmed = Trim(trimmed.substr(1));
            if (trimmed.empty()) continue;
            if (trimmed == "}") {
                AocLine braceClose;
                braceClose.lineNumber = line.lineNumber;
                braceClose.indent = line.indent;
                braceClose.kind = AocLine::Kind::BlockClose;
                out.push_back(std::move(braceClose));
                continue;
            }
        }

        // Header lines have no '=': `version 2`, `extends "Metadata/Parent"`.
        if (indent == 0) {
            auto sepAt = trimmed.find_first_of(" \t");
            if (sepAt != std::string::npos) {
                std::string head = trimmed.substr(0, sepAt);
                if (head == "version" || head == "extends") {
                    std::string rest = Trim(trimmed.substr(sepAt + 1));
                    if (rest.size() >= 2 &&
                        ((rest.front() == '"' && rest.back() == '"') ||
                         (rest.front() == '\'' && rest.back() == '\''))) {
                        rest = rest.substr(1, rest.size() - 2);
                    }
                    line.key = std::move(head);
                    line.value = std::move(rest);
                    line.kind = AocLine::Kind::HeaderKV;
                    out.push_back(std::move(line));
                    continue;
                }
            }
            if (trimmed == "abstract") {
                line.key = trimmed;
                line.value.clear();
                line.kind = AocLine::Kind::HeaderKV;
                out.push_back(std::move(line));
                continue;
            }
        }

        if (trimmed.find('=') != std::string::npos) {
            auto [k, v] = ParseKeyValue(trimmed);
            if (k.empty()) {
                std::ostringstream os;
                os << "Malformed key=value at line " << line.lineNumber << ": " << stripped;
                return Result<std::vector<AocLine>>::Fail(os.str());
            }
            line.key = std::move(k);
            line.value = std::move(v);
            line.kind = (indent == 0 && (line.key == "version" || line.key == "extends"))
                      ? AocLine::Kind::HeaderKV
                      : AocLine::Kind::Property;
            const bool closesBlock = TakeClosingBrace(line.value);
            out.push_back(line);
            if (closesBlock) {
                AocLine braceClose;
                braceClose.lineNumber = line.lineNumber;
                braceClose.indent = line.indent;
                braceClose.kind = AocLine::Kind::BlockClose;
                out.push_back(std::move(braceClose));
            }
            continue;
        }

        {
            std::string t = trimmed;
            // `Name { }`
            if (!t.empty() && t.back() == '}') {
                std::size_t close = t.size() - 1;
                std::size_t k = close;
                while (k > 0 && (t[k - 1] == ' ' || t[k - 1] == '\t')) --k;
                if (k > 0 && t[k - 1] == '{') {
                    std::size_t open = k - 1;
                    std::string name = Trim(t.substr(0, open));
                    if (!name.empty() && name.find('=') == std::string::npos) {
                        line.key = name;
                        line.kind = AocLine::Kind::BlockOpen;
                        out.push_back(line);

                        AocLine braceOpen;
                        braceOpen.lineNumber = line.lineNumber;
                        braceOpen.indent = line.indent;
                        braceOpen.kind = AocLine::Kind::BraceOpen;
                        out.push_back(std::move(braceOpen));

                        AocLine braceClose;
                        braceClose.lineNumber = line.lineNumber;
                        braceClose.indent = line.indent;
                        braceClose.kind = AocLine::Kind::BlockClose;
                        out.push_back(std::move(braceClose));
                        continue;
                    }
                }
            }
            // `Name {`
            if (!t.empty() && t.back() == '{') {
                std::string name = Trim(t.substr(0, t.size() - 1));
                if (!name.empty() && name.find('=') == std::string::npos) {
                    line.key = name;
                    line.kind = AocLine::Kind::BlockOpen;
                    out.push_back(line);

                    AocLine braceOpen;
                    braceOpen.lineNumber = line.lineNumber;
                    braceOpen.indent = line.indent;
                    braceOpen.kind = AocLine::Kind::BraceOpen;
                    out.push_back(std::move(braceOpen));
                    continue;
                }
            }
        }

        // A string without a key: the key stands in a // comment on the line before it (shipped files
        // have such lines). Skipped.
        if (!trimmed.empty() && (trimmed.front() == '"' || trimmed.front() == '\'')) {
            line.kind = AocLine::Kind::Empty;
            out.push_back(std::move(line));
            continue;
        }

        line.key = trimmed;
        line.kind = AocLine::Kind::BlockOpen;
        out.push_back(std::move(line));
    }

    return Result<std::vector<AocLine>>::Ok(std::move(out));
}

}} // namespace GGPKExp::Parsers
