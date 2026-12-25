#include "NavigationBar.h"
#include "UiText.h"
#include <string_view>
#include <vector>

namespace GGPKExp {

void NavigationBar::Go(const std::string* path, NavHistory::Step step) {
    if (path && m_onNavigate) m_onNavigate(std::string(*path), step);
}

void NavigationBar::Render() {
    const bool canBack = m_history.PeekBack() != nullptr;
    const bool canForward = m_history.PeekForward() != nullptr;

    ImGui::BeginDisabled(!canBack);
    if (ImGui::SmallButton("<##NavBack")) GoBack();
    ImGui::EndDisabled();
    ImGui::SameLine(0, 4);
    ImGui::BeginDisabled(!canForward);
    if (ImGui::SmallButton(">##NavFwd")) GoForward();
    ImGui::EndDisabled();
    ImGui::SameLine(0, 8);

    const std::string* current = m_history.Current();
    if (!current)
        ImGui::TextDisabled("%s", I18n::Tr("common_no_selection"));
    else
        RenderBreadcrumb(*current);
}

// Every segment but the last is a button to its folder. When the row is too narrow, middle
// segments go into the popup of a "..." button.
void NavigationBar::RenderBreadcrumb(const std::string& path) {
    struct Segment {
        std::string name;
        size_t end;   // where its folder's path ends in `path`
    };
    std::vector<Segment> segments;
    for (size_t at = 0; at < path.size();) {
        size_t slash = path.find('/', at);
        if (slash == std::string::npos) slash = path.size();
        if (slash > at) segments.push_back({ path.substr(at, slash - at), slash });
        at = slash + 1;
    }
    if (segments.empty()) {
        ImGui::TextDisabled("%s", I18n::Tr("nav_root"));
        return;
    }

    const float padding = ImGui::GetStyle().FramePadding.x * 2.0f;
    std::vector<float> widths;
    widths.reserve(segments.size());
    for (size_t i = 0; i < segments.size(); ++i)
        widths.push_back(ImGui::CalcTextSize(segments[i].name.c_str()).x + (i + 1 < segments.size() ? padding : 0.0f));
    const HiddenSegments hidden = FitBreadcrumb(widths, ImGui::CalcTextSize("/").x,
                                                ImGui::CalcTextSize("...").x + padding,
                                                ImGui::GetContentRegionAvail().x);

    size_t clicked = segments.size();
    for (size_t i = 0; i < segments.size(); ++i) {
        if (i > 0) {
            ImGui::SameLine(0, 0);
            ImGui::TextDisabled("/");
            ImGui::SameLine(0, 0);
        }
        if (hidden.Any() && i == hidden.begin) {
            if (ImGui::SmallButton("...##NavMore")) ImGui::OpenPopup("##NavHidden");
            if (ImGui::BeginPopup("##NavHidden")) {
                for (size_t h = hidden.begin; h < hidden.end; ++h) {
                    ImGui::PushID(static_cast<int>(h));
                    if (ImGui::Selectable(segments[h].name.c_str())) clicked = h;
                    ImGui::PopID();
                }
                ImGui::EndPopup();
            }
            i = hidden.end - 1;
            continue;
        }
        if (i + 1 == segments.size()) {
            ImGui::TextUnformatted(segments[i].name.c_str());
            break;
        }
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::SmallButton(segments[i].name.c_str())) clicked = i;
        ImGui::PopID();
    }
    if (clicked < segments.size()) {
        const std::string target = path.substr(0, segments[clicked].end);
        Go(&target, NavHistory::Step::Visit);
    }
}

} // namespace GGPKExp
