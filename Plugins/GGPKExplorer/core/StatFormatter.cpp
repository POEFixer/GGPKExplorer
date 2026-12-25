#include "StatFormatter.h"

#include <charconv>
#include <system_error>

namespace GGPKExp {

std::string FormatStat(const std::string& fmt, const std::vector<int32_t>& values) {
    std::string out;
    out.reserve(fmt.size() + 16);
    size_t next = 0;   // the value a placeholder without an index takes

    for (size_t i = 0; i < fmt.size(); ++i) {
        char c = fmt[i];

        if (c == '{') {
            size_t close = fmt.find('}', i);
            if (close == std::string::npos) {
                out.push_back(c);
                continue;
            }
            std::string spec = fmt.substr(i + 1, close - i - 1);
            i = close;

            // <index>[:<modifier>]
            size_t colon = spec.find(':');
            std::string idxPart = (colon == std::string::npos) ? spec : spec.substr(0, colon);
            std::string modPart = (colon == std::string::npos) ? std::string() : spec.substr(colon + 1);

            size_t idx = 0;
            const char* const end = idxPart.data() + idxPart.size();
            if (idxPart.empty())
                idx = next++;
            else if (const auto parsed = std::from_chars(idxPart.data(), end, idx); parsed.ec != std::errc{} || parsed.ptr != end)
                continue;   // no index: the placeholder is dropped
            if (idx >= values.size()) continue;   // no such value: dropped too

            // Every modifier but the sign ("d", "%") is the plain decimal.
            const int32_t value = values[idx];
            if (modPart.find('+') != std::string::npos && value >= 0) out.push_back('+');
            out += std::to_string(value);
            continue;
        }

        if (c == '[') {
            size_t close = fmt.find(']', i);
            if (close == std::string::npos) {
                out.push_back(c);
                continue;
            }
            std::string inner = fmt.substr(i + 1, close - i - 1);
            i = close;

            size_t pipe = inner.find('|');
            if (pipe != std::string::npos) {
                out.append(inner.substr(pipe + 1));
            } else {
                out.append(inner);
            }
            continue;
        }

        out.push_back(c);
    }

    return out;
}

} // namespace GGPKExp
