#include "KeyboardShortcuts.h"

namespace GGPKExp {

void KeyboardShortcuts::Register(ImGuiKey key, KeyChord chord, std::function<void()> action) {
    m_bindings.push_back({ key, chord, std::move(action) });
}

void KeyboardShortcuts::ProcessInput(bool editorFocused, bool searchDialogFocused) {
    const bool tabFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (!tabFocused && !searchDialogFocused) return;

    // Not io.WantTextInput: the text editor sets it while it draws, and a new frame clears it.
    const bool typing = editorFocused || ImGui::IsAnyItemActive();
    const ImGuiIO& io = ImGui::GetIO();
    KeyState state{ io.KeyCtrl, io.KeyShift, io.KeyAlt };
    for (const Binding& binding : m_bindings) {
        state.pressed = ImGui::IsKeyPressed(binding.key, false);
        state.repeated = ImGui::IsKeyPressed(binding.key, true);
        if (ChordFires(binding.chord, state, typing, tabFocused, searchDialogFocused)) binding.action();
    }
}

} // namespace GGPKExp
