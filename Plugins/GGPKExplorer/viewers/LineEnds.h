// Plugins/GGPKExplorer/viewers/LineEnds.h
// The line endings of an edited text file. The editor keeps lines without "\r", and the game's
// own text files use "\r\n": a save must give the file back with the endings it had. No ImGui.
#pragma once
#include <cstddef>
#include <string>

namespace GGPKExp::LineEnds {

// True when most lines of the text end in "\r\n".
inline bool UsesCrLf(const std::string& text) {
    size_t crlf = 0, lf = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\n') continue;
        if (i > 0 && text[i - 1] == '\r') ++crlf;
        else ++lf;
    }
    return crlf > lf;
}

// `text` (lines ending in "\n") with every line ending in "\r\n".
inline std::string ToCrLf(const std::string& text) {
    std::string out;
    out.reserve(text.size() + text.size() / 32 + 16);
    for (const char c : text) {
        if (c == '\n') out.push_back('\r');
        out.push_back(c);
    }
    return out;
}

} // namespace GGPKExp::LineEnds
