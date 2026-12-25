// Plugins/GGPKExplorer/ui/QuickMatch.h
// Quick Jump's matching: the letters of the query in their order anywhere in a path, and the best
// few of millions of paths without keeping the others. STL only: tests/UiLogicTests.cpp checks it.
#pragma once
#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace GGPKExp {

inline char AsciiLower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

inline std::string AsciiLowered(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = AsciiLower(c);
    return out;
}

// 0: no match. Letters next to each other and at the start of a path segment count more, a long
// path a little less. `queryLower` is lowered already; the path is compared in place.
inline int QuickMatchScore(std::string_view path, std::string_view queryLower) {
    if (queryLower.empty()) return 0;
    int score = 0;
    int run = 0;
    size_t at = 0;
    for (const char wanted : queryLower) {
        for (; at < path.size() && AsciiLower(path[at]) != wanted; ++at) run = 0;
        if (at == path.size()) return 0;
        score += 1 + run;
        ++run;
        if (at == 0 || path[at - 1] == '/') score += 3;
        ++at;
    }
    return (std::max)(score * 10 - static_cast<int>(path.size()) / 10, 1);
}

// The `limit` best matches. Equal scores keep the order they came in.
template <class T>
class BestMatches {
public:
    explicit BestMatches(size_t limit) : m_limit(limit) {}

    // Worth making a T for: this score would enter the list now.
    bool Wants(int score) const { return score > 0 && (m_items.size() < m_limit || score > m_items.back().score); }

    void Add(int score, T value) {
        if (!Wants(score)) return;
        const auto at = std::upper_bound(m_items.begin(), m_items.end(), score,
                                         [](int s, const Item& item) { return s > item.score; });
        m_items.insert(at, Item{ score, std::move(value) });
        if (m_items.size() > m_limit) m_items.pop_back();
    }

    std::vector<T> Take() {
        std::vector<T> out;
        out.reserve(m_items.size());
        for (Item& item : m_items) out.push_back(std::move(item.value));
        m_items.clear();
        return out;
    }

private:
    struct Item {
        int score;
        T value;
    };
    size_t m_limit;
    std::vector<Item> m_items;   // best first
};

} // namespace GGPKExp
