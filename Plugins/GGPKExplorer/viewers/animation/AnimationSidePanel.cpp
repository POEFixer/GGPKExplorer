#include "AnimationSidePanel.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace GGPKExp { namespace Animation {

namespace {

// Font Awesome 6 glyphs; the host's font atlas has them.
constexpr const char* ICON_PLAY  = "\xef\x81\x8b";
constexpr const char* ICON_PAUSE = "\xef\x81\x8c";

// 1.0x is the clip's own speed (its fps).
constexpr float kSpeedVals[]   = {0.05f, 0.1f, 0.5f, 1.0f, 1.5f, 2.0f, 2.5f};
constexpr const char* kSpeedLabels[] = {"0.05x", "0.1x", "0.5x", "1.0x", "1.5x", "2.0x", "2.5x"};
constexpr int kSpeedCount = 7;

int ClosestSpeedIndex(float speed) {
    int best = 3;
    float bestDiff = std::fabs(speed - kSpeedVals[3]);
    for (int i = 0; i < kSpeedCount; ++i) {
        const float d = std::fabs(speed - kSpeedVals[i]);
        if (d < bestDiff) { bestDiff = d; best = i; }
    }
    return best;
}

bool RenderChevron(AnimationPanelState& state, float panelHeight) {
    const char* glyph = state.collapsed ? "\xe2\x80\xba" : "\xe2\x80\xb9"; // U+203A right, U+2039 left
    const ImVec2 size(kCollapsedWidth, panelHeight);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 4));
    const bool clicked = ImGui::Button(glyph, size);
    ImGui::PopStyleVar();
    if (clicked) state.collapsed = !state.collapsed;
    return clicked;
}

bool RenderPlayPause(AnimationPlayer& player) {
    const bool playing = player.IsPlaying();
    const ImVec4 bgIdle   (0.20f, 0.20f, 0.22f, 1.0f);
    const ImVec4 bgActive (0.20f, 0.55f, 0.85f, 1.0f);
    const ImVec4 bgHover  = playing
        ? ImVec4(0.30f, 0.65f, 0.95f, 1.0f)
        : ImVec4(0.28f, 0.28f, 0.30f, 1.0f);
    const ImVec4 bgPress  = playing
        ? ImVec4(0.15f, 0.45f, 0.75f, 1.0f)
        : ImVec4(0.14f, 0.14f, 0.16f, 1.0f);

    ImGui::PushStyleColor(ImGuiCol_Button,        playing ? bgActive : bgIdle);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bgHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,  bgPress);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));

    const ImVec2 btnSize(28.0f, 28.0f);
    const char* icon = playing ? ICON_PAUSE : ICON_PLAY;

    const ImVec2 cur = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::Button("##playpause", btnSize);

    // Drawn over the button to stand in its middle.
    const ImVec2 iconSize = ImGui::CalcTextSize(icon);
    const ImVec2 iconPos(cur.x + (btnSize.x - iconSize.x) * 0.5f,
                         cur.y + (btnSize.y - iconSize.y) * 0.5f);
    ImGui::GetWindowDrawList()->AddText(iconPos, IM_COL32_WHITE, icon);

    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);

    if (pressed) {
        if (playing) player.Pause();
        else         player.Play();
    }
    return pressed;
}

// As wide as the selected label needs.
bool RenderSpeedCombo(AnimationPlayer& player, float* settingsSpeed) {
    const int curIdx = ClosestSpeedIndex(player.Speed());
    const char* label = kSpeedLabels[curIdx];

    const float labelW = ImGui::CalcTextSize(label).x;
    const float arrowW = ImGui::GetFrameHeight();
    const float pad    = ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth(labelW + arrowW + pad + 4.0f);

    bool changed = false;
    if (ImGui::BeginCombo("##speed", label, ImGuiComboFlags_None)) {
        for (int i = 0; i < kSpeedCount; ++i) {
            const bool sel = (i == curIdx);
            if (ImGui::Selectable(kSpeedLabels[i], sel)) {
                if (i != curIdx) {
                    player.SetSpeed(kSpeedVals[i]);
                    if (settingsSpeed) *settingsSpeed = kSpeedVals[i];
                    changed = true;
                }
            }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

void RenderAnimList(AnimationPlayer& player, float listHeight) {
    const auto& names = player.AnimNames();
    const auto& clips = player.Clips();
    if (names.empty() || listHeight < 32.0f) return;

    if (ImGui::BeginListBox("##animlist", ImVec2(-FLT_MIN, listHeight))) {
        const std::size_t sel = player.SelectedAnimIndex();
        ImGuiListClipper clipper;   // a rig can have over 500 clips
        clipper.Begin(static_cast<int>(names.size()));
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const auto i = static_cast<std::size_t>(row);
                const bool isSel = (i == sel);

                // The length is known once the clip was parsed (its first selection). The
                // text changes with it, the row's id does not.
                char length[32] = "";
                if (player.IsParsed(i))
                    std::snprintf(length, sizeof(length), "  %.2fs", clips[i].duration);
                char label[320];
                std::snprintf(label, sizeof(label), "%s%s%s###clip",
                              isSel ? "* " : "  ", names[i].c_str(), length);

                ImGui::PushID(row);
                if (ImGui::Selectable(label, isSel, ImGuiSelectableFlags_AllowDoubleClick)) {
                    player.SelectAnimation(i);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                        player.Play();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndListBox();
    }
}

void RenderWarnings(const std::vector<std::string>& warnings) {
    if (warnings.empty()) return;
    ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.30f, 1.0f),
                      "!  %zu warnings", warnings.size());
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        int maxShow = 10;
        for (const auto& w : warnings) {
            if (--maxShow < 0) { ImGui::Text("... (more)"); break; }
            ImGui::TextUnformatted(w.c_str());
        }
        ImGui::EndTooltip();
    }
}

void RenderStatusRow(AnimationPlayer& player) {
    const std::size_t sel = player.SelectedAnimIndex();
    const auto& clips = player.Clips();
    if (sel >= clips.size()) {
        // Nothing could be selected: the warnings say why (keyframes that do not decode).
        RenderWarnings(player.GetWarnings());
        return;
    }

    const auto& clip = clips[sel];
    ImGui::Text("frame %u/%ld", player.CurrentFrame(),
                std::lround(clip.duration * static_cast<float>(clip.fps)));

    ImGui::SameLine();
    ImVec4 pbColor(0.60f, 0.65f, 0.75f, 1.0f);
    const char* pbLabel = "[none]";
    switch (clip.playbackType) {
        case 'l': pbColor = ImVec4(0.35f, 0.60f, 0.95f, 1.0f); pbLabel = "[loop]"; break;
        case 'o': pbColor = ImVec4(0.95f, 0.65f, 0.30f, 1.0f); pbLabel = "[once]"; break;
        default:  break;
    }
    ImGui::TextColored(pbColor, "%s", pbLabel);

    if (!player.GetWarnings().empty()) {
        ImGui::SameLine();
        RenderWarnings(player.GetWarnings());
    }
}

void RenderScrubber(AnimationPlayer& player) {
    const std::size_t sel = player.SelectedAnimIndex();
    if (sel == static_cast<std::size_t>(-1)) return;
    const auto& clips = player.Clips();
    if (sel >= clips.size()) return;

    float t = player.CurrentTime();
    ImGui::SetNextItemWidth(-FLT_MIN);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2fs / %.2fs", t, clips[sel].duration);
    if (ImGui::SliderFloat("##scrub", &t, 0.0f, clips[sel].duration,
                          buf, ImGuiSliderFlags_NoInput)) {
        player.SeekSeconds(t);
    }
}

} // anonymous namespace

float Width(const AnimationPanelState& state) {
    if (state.collapsed) return kCollapsedWidth;
    float w = state.width;
    if (w < kMinWidth) w = kMinWidth;
    if (w > kMaxWidth) w = kMaxWidth;
    return w;
}

bool RenderAnimationSidePanel(AnimationPlayer& player,
                              AnimationPanelState& state,
                              float* playbackSpeed,
                              float panelHeight) {
    const float panelW = Width(state);
    bool changed = false;

    if (state.collapsed) {
        ImGui::BeginChild("##animpanel_collapsed",
                          ImVec2(panelW, panelHeight),
                          false,
                          ImGuiWindowFlags_NoScrollbar);
        changed |= RenderChevron(state, panelHeight);
        ImGui::EndChild();
        return changed;
    }

    ImGui::BeginChild("##animpanel_expanded",
                      ImVec2(panelW, panelHeight),
                      false,
                      ImGuiWindowFlags_NoScrollbar);

    const float contentW = panelW - kCollapsedWidth - 4.0f;

    ImGui::BeginChild("##animpanel_content",
                      ImVec2(contentW, panelHeight),
                      false,
                      ImGuiWindowFlags_NoScrollbar);

    const auto& names = player.AnimNames();
    if (names.empty()) {
        ImGui::TextDisabled("(no animations)");
    } else {
        RenderPlayPause(player);
        ImGui::SameLine();
        if (ImGui::Checkbox("Follow", &state.followModel)) {
            changed = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Camera follows the model during animation playback.");
        }
        ImGui::SameLine();
        if (RenderSpeedCombo(player, playbackSpeed)) changed = true;

        ImGui::Separator();
        ImGui::TextDisabled("Animations");

        // The list takes what the status row and the scrubber below it leave.
        const float bottomReserve = ImGui::GetFrameHeight() * 2.0f
                                  + ImGui::GetStyle().ItemSpacing.y * 3.0f;
        const float listH = ImGui::GetContentRegionAvail().y - bottomReserve;
        RenderAnimList(player, std::max(48.0f, listH));

        ImGui::Separator();
        RenderStatusRow(player);
        RenderScrubber(player);
    }

    ImGui::EndChild();

    ImGui::SameLine(0.0f, 4.0f);
    changed |= RenderChevron(state, panelHeight);

    ImGui::EndChild();
    return changed;
}

}} // namespace GGPKExp::Animation
