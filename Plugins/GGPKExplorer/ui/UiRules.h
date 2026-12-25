// Plugins/GGPKExplorer/ui/UiRules.h
// Small decisions of the explorer's chrome: when a hotkey fires, how the panes share the page,
// where a table reference may point, which masks the Custom filter starts from. STL only:
// tests/UiLogicTests.cpp checks them without ImGui.
#pragma once
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace GGPKExp {

// ---------------------------------------------------------------------------
// Hotkeys
// ---------------------------------------------------------------------------

struct KeyChord {
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
    bool whileTyping = true;        // also while a text field or the text editor has the keyboard
    bool repeat = false;            // again and again while the key is held
    bool inSearchDialog = false;    // also while the search dialog has the focus
};

struct KeyState {
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
    bool pressed = false;           // went down in this frame
    bool repeated = false;          // went down, or the keyboard repeats it
};

inline bool ChordFires(const KeyChord& chord, const KeyState& key, bool typing, bool tabFocused, bool searchDialogFocused) {
    if (!tabFocused && !(chord.inSearchDialog && searchDialogFocused)) return false;
    if (chord.ctrl != key.ctrl || chord.shift != key.shift || chord.alt != key.alt) return false;
    if (typing && !chord.whileTyping) return false;
    return chord.repeat ? key.repeated : key.pressed;
}

// ---------------------------------------------------------------------------
// The page: tree | content above, the results panel and the status bar below
// ---------------------------------------------------------------------------

struct PaneHeights {
    float panes = 0.0f;     // the tree and the content
    float results = 0.0f;   // the results panel, 0 while it is closed
};

// The results panel gives way when the page is lower than what the user dragged it to; the panes
// keep `minPanes`. ImGui reads a height of zero or less as "all that is left", so `panes` never is.
inline PaneHeights SharePage(float page, float statusBar, float wantedResults, float resultsHeader, float minPanes) {
    PaneHeights out;
    if (wantedResults > 0.0f) {
        const float room = (std::max)(page - statusBar - minPanes, resultsHeader);
        out.results = (std::min)(wantedResults, room);
    }
    out.panes = (std::max)(page - statusBar - out.results, minPanes);
    return out;
}

// The tree's width for the saved share of the page: `minPane` on both sides, and in a page too
// narrow for two of them half each.
inline float TreeWidth(float page, float splitter, float ratio, float minPane) {
    const float room = page - splitter;
    if (room < minPane * 2.0f) return (std::max)(room * 0.5f, 1.0f);
    return std::clamp(page * ratio, minPane, room - minPane);
}

// The tree's share of the page as read from the settings file.
inline float SavedSplitterRatio(float saved, float fallback) {
    if (!std::isfinite(saved)) return fallback;
    return std::clamp(saved, 0.05f, 0.95f);
}

// ---------------------------------------------------------------------------
// Links from a table or a text to another file
// ---------------------------------------------------------------------------

// The archive paths a link may mean, the likeliest first. A path with folders names its file. A
// file name alone (a table's row reference) means the copy next to the open file; a language
// folder holds only the translated tables, so its parent comes next, then the tables' folders.
inline std::vector<std::string> LinkCandidates(std::string_view link, std::string_view openPath) {
    if (link.find('/') != std::string_view::npos) return { std::string(link) };
    std::vector<std::string> out;
    const auto add = [&](std::string_view folder) {
        std::string path(folder);
        if (!path.empty()) path += '/';
        path += link;
        if (std::find(out.begin(), out.end(), path) == out.end()) out.push_back(std::move(path));
    };
    for (int level = 0; level < 2; ++level) {
        const size_t slash = openPath.rfind('/');
        if (slash == std::string_view::npos) break;
        openPath = openPath.substr(0, slash);
        add(openPath);
    }
    add("data/balance");
    add("data");
    return out;
}

// ---------------------------------------------------------------------------
// The file filter of Find in Files
// ---------------------------------------------------------------------------

// The masks the Custom field starts with when the user picks "Custom..." while `current` is
// selected: the masks of that preset. `custom` is the index of "Custom..." itself, whose field
// keeps its text.
template <class Preset>
std::string CustomMasksFrom(const Preset* presets, int custom, int current, const std::string& typed) {
    if (current >= 0 && current < custom) return presets[current].value;
    return typed;
}

} // namespace GGPKExp
