// Plugins/GGPKExplorer/ui/NavHistory.h
// Where the user has been in the archive (Back / Forward), and which breadcrumb segments fit a
// row. STL only: tests/UiLogicTests.cpp checks it without ImGui.
#pragma once
#include <cstddef>
#include <deque>
#include <string>
#include <vector>

namespace GGPKExp {

class NavHistory {
public:
    // How an entry is reached: a new visit, or a step through the history.
    enum class Step { Visit, Back, Forward };
    static constexpr size_t kMax = 100;

    const std::string* PeekBack() const { return m_pos > 0 ? &m_entries[static_cast<size_t>(m_pos - 1)] : nullptr; }
    const std::string* PeekForward() const {
        return m_pos + 1 < static_cast<int>(m_entries.size()) ? &m_entries[static_cast<size_t>(m_pos + 1)] : nullptr;
    }
    const std::string* Current() const { return m_pos >= 0 ? &m_entries[static_cast<size_t>(m_pos)] : nullptr; }

    // `path` is shown now. The position moves here and not when Back is pressed: a jump the user
    // calls off (unsaved edits) leaves the history as it was. The path already shown adds nothing.
    void Arrive(const std::string& path, Step step) {
        if (path.empty()) return;
        const std::string* target = step == Step::Back ? PeekBack() : step == Step::Forward ? PeekForward() : nullptr;
        if (target && *target == path) {
            m_pos += step == Step::Back ? -1 : 1;
            return;
        }
        if (const std::string* current = Current(); current && *current == path) return;
        m_entries.erase(m_entries.begin() + (m_pos + 1), m_entries.end());
        m_entries.push_back(path);
        while (m_entries.size() > kMax) m_entries.pop_front();
        m_pos = static_cast<int>(m_entries.size()) - 1;
    }

    void Clear() {
        m_entries.clear();
        m_pos = -1;
    }

private:
    std::deque<std::string> m_entries;
    int m_pos = -1;
};

// The segments a "..." button stands for: [begin, end) of the path's segments; empty when all fit.
struct HiddenSegments {
    size_t begin = 0;
    size_t end = 0;
    bool Any() const { return end > begin; }
};

// A breadcrumb wider than its row leaves out middle segments. The first one stays while there is
// room for it, the last one always stays.
inline HiddenSegments FitBreadcrumb(const std::vector<float>& widths, float separator, float more, float room) {
    HiddenSegments hidden;
    if (widths.size() < 2) return hidden;
    const size_t last = widths.size() - 1;
    float all = separator * static_cast<float>(last);
    for (const float w : widths) all += w;
    if (all <= room) return hidden;

    float used = widths[last] + separator + more;
    if (last >= 2 && used + separator + widths[0] <= room) {
        used += separator + widths[0];
        hidden.begin = 1;
    }
    hidden.end = last;
    while (hidden.end > hidden.begin + 1 && used + separator + widths[hidden.end - 1] <= room) {
        used += separator + widths[hidden.end - 1];
        --hidden.end;
    }
    return hidden;
}

} // namespace GGPKExp
