#pragma once
#include "UiRules.h"
#include <functional>
#include <vector>
#include <imgui.h>

namespace GGPKExp {

/// The explorer tab's hotkeys. When each fires is ChordFires (UiRules.h).
class KeyboardShortcuts {
public:
    void Register(ImGuiKey key, KeyChord chord, std::function<void()> action);

    /// Once a frame, from the tab's own window. `editorFocused`: the text editor had the keyboard
    /// in the frame before (it is no ImGui item, so ImGui does not report it);
    /// `searchDialogFocused`: the search dialog had.
    void ProcessInput(bool editorFocused, bool searchDialogFocused);

private:
    struct Binding {
        ImGuiKey key;
        KeyChord chord;
        std::function<void()> action;
    };
    std::vector<Binding> m_bindings;
};

} // namespace GGPKExp
