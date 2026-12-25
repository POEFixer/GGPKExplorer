// Plugins/GGPKExplorer/viewers/InputTextString.h
// ImGui text fields over a std::string: the field grows with the text, so a long value is never
// cut (ImGui's own misc/cpp/imgui_stdlib is not in the tree).
#pragma once
#include <imgui.h>
#include <string>

namespace GGPKExp {

inline int ResizeStringCallback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

inline bool InputTextString(const char* label, std::string& text, ImGuiInputTextFlags flags = 0) {
    return ImGui::InputText(label, text.data(), text.capacity() + 1, flags | ImGuiInputTextFlags_CallbackResize,
                            ResizeStringCallback, &text);
}

inline bool InputTextStringWithHint(const char* label, const char* hint, std::string& text) {
    return ImGui::InputTextWithHint(label, hint, text.data(), text.capacity() + 1,
                                    ImGuiInputTextFlags_CallbackResize, ResizeStringCallback, &text);
}

inline bool InputTextMultilineString(const char* label, std::string& text, const ImVec2& size) {
    return ImGui::InputTextMultiline(label, text.data(), text.capacity() + 1, size,
                                     ImGuiInputTextFlags_CallbackResize, ResizeStringCallback, &text);
}

} // namespace GGPKExp
