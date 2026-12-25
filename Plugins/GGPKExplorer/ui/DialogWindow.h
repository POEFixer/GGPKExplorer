// Plugins/GGPKExplorer/ui/DialogWindow.h
// A window over the page for what asks the user something at length (a list to choose from, a
// preview to confirm). Never a modal popup: the program's overlay cannot tell a click on a modal's
// dimmed page from one meant for the game (docs/PluginDevelopmentGuide.md, rule 9).
//
//     bool open = true;
//     if (BeginDialogWindow("Import preview", &open, 38.0f, 28.0f)) {
//         ...
//         EndDialogWindow();
//     }
//     if (!open) ...   // its X, or Escape
#pragma once
#include "UiText.h"

namespace GGPKExp {

inline bool BeginDialogWindow(const char* title, bool* open, float widthEm, float heightEm) {
    const float em = ImGui::GetFontSize();
    const ImVec2 page = ImGui::GetWindowPos();
    const ImVec2 pageSize = ImGui::GetWindowSize();
    ImGui::SetNextWindowPos(ImVec2(page.x + pageSize.x * 0.5f, page.y + pageSize.y * 0.5f), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(em * widthEm, em * heightEm), ImGuiCond_Appearing);
    if (!ImGui::Begin(title, open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return false;
    }
    if (EscapeClosesWindow()) *open = false;
    return true;
}

inline void EndDialogWindow() { ImGui::End(); }

} // namespace GGPKExp
