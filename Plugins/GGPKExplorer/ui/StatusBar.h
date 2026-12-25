#pragma once
#include "UiText.h"
#include <imgui.h>
#include <string>
#include <vector>
#include <cstdint>

namespace GGPKExp {

/// A running extraction or Save As, as the status bar shows it.
struct JobProgress {
    LocText label;
    size_t done = 0;
    size_t total = 0;
};

/// The drawing thread's: a job hands its outcome over when it is asked, never writes here itself.
struct StatusBarState {
    uint32_t fileCount = 0;
    uint32_t dirCount = 0;
    int64_t totalSize = 0;
    std::string selectedName;
    int64_t selectedSize = -1;

    // What the last action did, until the next one.
    LocText message;
    bool messageIsError = false;

    void Say(LocText text) { message = std::move(text); messageIsError = false; }
    void Fail(LocText text) { message = std::move(text); messageIsError = true; }
    void ClearMessage() { message = {}; messageIsError = false; }

    // The archive refused a write because it was opened while the game was running.
    bool IsReadOnlyError() const {
        for (const auto& [name, value] : message.args)
            if (IsReadOnlyReason(value)) return messageIsError;
        return false;
    }
};

/// The start of `text` that fits `width` pixels, "..." added when something was left out.
inline std::string FitWidth(const std::string& text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    const float dots = ImGui::CalcTextSize("...").x;
    const char* end = text.c_str();
    ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), width > dots ? width - dots : 0.0f, 0.0f,
                                    text.c_str(), text.c_str() + text.size(), &end);
    return std::string(text.c_str(), end) + "...";
}

inline void RenderStatusBar(const StatusBarState& state, const std::vector<JobProgress>& jobs) {
    float height = ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("##GGPKStatusBar", ImVec2(0, height), ImGuiChildFlags_None);

    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 8.0f);

    const float em = ImGui::GetFontSize();
    const float gap = em * 0.75f;
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    auto separator = [gap]() {
        ImGui::SameLine(0.0f, gap);
        ImGui::TextDisabled("|");
        ImGui::SameLine(0.0f, gap);
    };

    // The right side first, as widths: the message and the running jobs keep their place when a
    // long file name is selected.
    const std::string message = TextOf(state.message);
    float reserved = 0.0f;
    float messageW = 0.0f;
    if (!message.empty()) {
        messageW = ImGui::CalcTextSize(message.c_str()).x;
        const float most = right * (jobs.empty() ? 0.45f : 0.3f);
        if (messageW > most) messageW = most;
        reserved += messageW + gap * 2.0f;
    }
    const float barW = jobs.size() > 1 ? em * 9.0f : em * 15.0f;
    reserved += static_cast<float>(jobs.size()) * (barW + gap);

    ImGui::TextUnformatted(I18n::TrF("status_files", { { "count", Num("%u", state.fileCount) } }).c_str());
    separator();
    ImGui::TextUnformatted(I18n::TrF("status_dirs", { { "count", Num("%u", state.dirCount) } }).c_str());

    if (state.totalSize > 0) {
        separator();
        ImGui::TextUnformatted(I18n::TrF("status_total", { { "size", SizeText(state.totalSize) } }).c_str());
    }

    if (!state.selectedName.empty()) {
        separator();
        const std::string selected = state.selectedSize >= 0
            ? I18n::TrF("status_selected_size", { { "name", state.selectedName },
                                                  { "size", SizeText(state.selectedSize) } })
            : I18n::TrF("status_selected", { { "name", state.selectedName } });
        const std::string shown = FitWidth(selected, right - reserved - gap - ImGui::GetCursorPosX());
        ImGui::TextUnformatted(shown.c_str());
        if (shown.size() < selected.size() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", selected.c_str());
    }

    if (reserved > 0.0f) {
        ImGui::SameLine();
        if (const float at = right - reserved + gap; ImGui::GetCursorPosX() < at) ImGui::SetCursorPosX(at);
    }

    for (const JobProgress& job : jobs) {
        const std::string label = TextOf(job.label);
        ImGui::ProgressBar(job.total ? static_cast<float>(job.done) / static_cast<float>(job.total) : 0.0f,
                           ImVec2(barW, 0), label.c_str());
        ImGui::SameLine(0.0f, gap);
    }

    // The last action's outcome: the whole text in the tooltip, a click copies it.
    if (!message.empty()) {
        const ImVec4 color = state.messageIsError ? ImVec4(1.0f, 0.4f, 0.4f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_Text);
        ImGui::TextColored(color, "%s", FitWidth(message, messageW).c_str());
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(em * 35.0f);
            ImGui::TextUnformatted(message.c_str());
            if (state.IsReadOnlyError()) ImGui::TextUnformatted(I18n::Tr("read_only_hint"));
            ImGui::TextDisabled("%s", I18n::Tr("status_click_to_copy"));
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        if (ImGui::IsItemClicked()) ImGui::SetClipboardText(message.c_str());
    }

    ImGui::EndChild();
}

} // namespace GGPKExp
