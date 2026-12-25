#include "SmParser.h"
#include <cstring>
#include <sstream>
#include <cstdlib>

namespace GGPKExp { namespace Parsers {

namespace {

std::string Utf16LEToUtf8(const uint8_t* data, size_t size) {
    std::string result;
    result.reserve(size / 2);
    for (size_t i = 0; i + 1 < size; i += 2) {
        uint16_t ch = 0;
        std::memcpy(&ch, data + i, 2);

        if (ch == 0) {
            continue;
        } else if (ch == 0x000D) {
            continue;
        } else if (ch == 0x000A) {
            result.push_back('\n');
        } else if (ch < 0x80) {
            result.push_back(static_cast<char>(ch));
        } else if (ch < 0x800) {
            result.push_back(static_cast<char>(0xC0 | (ch >> 6)));
            result.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else {
            result.push_back(static_cast<char>(0xE0 | (ch >> 12)));
            result.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        }
    }
    return result;
}

// The text between the first and the last quote of the line.
std::string ExtractQuoted(const std::string& line) {
    size_t first = line.find('"');
    if (first == std::string::npos) return "";
    size_t last = line.rfind('"');
    if (last == first) return "";
    return line.substr(first + 1, last - first - 1);
}

std::string TrimWS(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

} // anonymous namespace

Result<SmData> ParseSm(const uint8_t* data, size_t size) {
    if (!data || size < 4)
        return Result<SmData>::Fail("Data too small for SM file");

    // The shipped files have no byte order mark; one would end up in the `version` line, unread.
    std::string text = Utf16LEToUtf8(data, size);
    if (text.empty())
        return Result<SmData>::Fail("Failed to decode UTF-16LE content");

    SmData result;
    std::istringstream stream(text);
    std::string line;

    while (std::getline(stream, line)) {
        line = TrimWS(line);
        if (line.empty()) continue;

        // SkinnedMeshData "path"
        if (line.rfind("SkinnedMeshData", 0) == 0) {
            result.smdPath = ExtractQuoted(line);
        }
        // Materials N, then N lines `"path.mat" submeshes`
        else if (line.rfind("Materials", 0) == 0) {
            uint32_t matCount = static_cast<uint32_t>(std::strtoul(line.c_str() + 9, nullptr, 10));
            for (uint32_t i = 0; i < matCount && std::getline(stream, line); i++) {
                line = TrimWS(line);
                std::string path = ExtractQuoted(line);
                uint32_t submeshCount = 1;
                size_t lastQuote = line.rfind('"');
                if (lastQuote != std::string::npos && lastQuote + 1 < line.size()) {
                    std::string tail = TrimWS(line.substr(lastQuote + 1));
                    // strtoul wraps a negative number: "-1" would give every submesh that is left to one
                    // material.
                    if (!tail.empty() && tail.front() != '-' && tail.front() != '+') {
                        char* endp = nullptr;
                        unsigned long parsed = std::strtoul(tail.c_str(), &endp, 10);
                        if (endp != tail.c_str() && parsed > 0 && parsed < 0x7FFFFFFFu)
                            submeshCount = static_cast<uint32_t>(parsed);
                    }
                }
                // The path can be empty (""): its submeshes count all the same.
                SmData::MaterialEntry entry;
                entry.path = std::move(path);
                entry.submeshCount = submeshCount;
                result.materialPaths.push_back(std::move(entry));
            }
        }
    }

    if (result.smdPath.empty())
        return Result<SmData>::Fail("No SkinnedMeshData path found");

    return Result<SmData>::Ok(std::move(result));
}

}} // namespace GGPKExp::Parsers
