#include "BookmarkManager.h"
#include "QuickMatch.h"   // AsciiLowered
#include "UiText.h"
#include "../../../POEFixer/plugin_sdk/PluginUi.h"
#include <algorithm>

namespace GGPKExp {

std::string BookmarkManager::Render(VirtualTree& tree) {
    std::string navTarget;

    if (!m_showBookmarkManager) return navTarget;

    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 40.0f, em * 27.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(I18n::TrId("bookmarks_title"), &m_showBookmarkManager)) {
        ImGui::End();
        return navTarget;
    }
    if (EscapeClosesWindow()) m_showBookmarkManager = false;

    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##bmFilter", I18n::Tr("common_filter_by_path"), m_bookmarkFilter, sizeof(m_bookmarkFilter));

    ImGui::Spacing();

    const auto& bookmarks = tree.GetBookmarks();
    const std::string filterStr = AsciiLowered(m_bookmarkFilter);

    struct BmView { int idx; };
    std::vector<BmView> filtered;
    filtered.reserve(bookmarks.size());
    for (int i = 0; i < static_cast<int>(bookmarks.size()); ++i) {
        if (!filterStr.empty() && AsciiLowered(bookmarks[i].path).find(filterStr) == std::string::npos)
            continue;
        filtered.push_back({ i });
    }

    const char* goLabel = I18n::TrId("bookmarks_go");
    const char* removeLabel = I18n::TrId("bookmarks_remove");

    if (ImGui::BeginTable("##bmTable", 3,
            ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable,
            ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - 4))) {
        // Fixed columns fit their translated header and cells (width 0: the table is not resizable).
        ImGui::TableSetupColumn(I18n::TrId("bookmarks_col_icon"), ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultSort, 0.0f, 0);
        ImGui::TableSetupColumn(I18n::TrId("bookmarks_col_path"), ImGuiTableColumnFlags_WidthStretch, 0.0f, 1);
        ImGui::TableSetupColumn(I18n::TrId("bookmarks_col_actions"), ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoSort, 0.0f, 2);
        ImGui::TableHeadersRow();

        if (ImGuiTableSortSpecs* sortSpecs = ImGui::TableGetSortSpecs()) {
            if (sortSpecs->SpecsCount > 0) {
                const auto& spec = sortSpecs->Specs[0];
                bool ascending = (spec.SortDirection == ImGuiSortDirection_Ascending);
                if (spec.ColumnUserID == 0) {
                    std::sort(filtered.begin(), filtered.end(), [&](const BmView& a, const BmView& b) {
                        int va = bookmarks[a.idx].iconIndex, vb = bookmarks[b.idx].iconIndex;
                        return ascending ? (va < vb) : (va > vb);
                    });
                } else if (spec.ColumnUserID == 1) {
                    std::sort(filtered.begin(), filtered.end(), [&](const BmView& a, const BmView& b) {
                        int cmp = _stricmp(bookmarks[a.idx].path.c_str(), bookmarks[b.idx].path.c_str());
                        return ascending ? (cmp < 0) : (cmp > 0);
                    });
                }
            }
        }

        // The same ten glyphs as kBookmarkIcons in TreePanel.cpp.
        static const char* bmIcons[] = {
            "\xef\x80\x85", "\xef\x80\x84", "\xef\x80\xa4", "\xef\x83\xa7", "\xef\x81\xad",
            "\xef\x8e\xa5", "\xef\x84\x91", "\xef\x80\xae", "\xef\x83\xb3", "\xef\x81\xae"
        };

        std::string pathToRemove;
        for (const auto& v : filtered) {
            const auto& bm = bookmarks[v.idx];
            ImGui::TableNextRow();
            ImGui::PushID(bm.path.c_str());

            ImGui::TableNextColumn();
            if (bm.iconIndex >= 0 && bm.iconIndex < 10) {
                float colW = ImGui::GetColumnWidth();
                float textW = ImGui::CalcTextSize(bmIcons[bm.iconIndex]).x;
                float rowH = ImGui::GetTextLineHeightWithSpacing();
                float textH = ImGui::GetTextLineHeight();
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (colW - textW) * 0.5f);
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowH - textH) * 0.5f);
                ImGui::Text("%s", bmIcons[bm.iconIndex]);
            }

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(bm.path.c_str());

            ImGui::TableNextColumn();
            {
                float colW = ImGui::GetColumnWidth();
                float btnW = ImGui::CalcTextSize(goLabel, nullptr, true).x +
                             ImGui::CalcTextSize(removeLabel, nullptr, true).x +
                             ImGui::GetStyle().FramePadding.x * 4 + ImGui::GetStyle().ItemSpacing.x;
                float rowH = ImGui::GetTextLineHeightWithSpacing();
                float btnH = ImGui::GetFrameHeight();
                if (colW > btnW)
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (colW - btnW) * 0.5f);
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowH - btnH) * 0.5f);
                if (ImGui::SmallButton(goLabel)) {
                    navTarget = bm.path;
                    m_showBookmarkManager = false;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton(removeLabel)) {
                    pathToRemove = bm.path;
                }
            }

            ImGui::PopID();
        }

        ImGui::EndTable();

        if (!pathToRemove.empty()) {
            tree.RemoveBookmark(pathToRemove);
        }
    }

    ImGui::Separator();
    ImGui::BeginDisabled(bookmarks.empty());
    if (ImGui::Button(I18n::TrId("bookmarks_clear_all"))) ImGui::OpenPopup("##ClearAllBookmarks");
    ImGui::EndDisabled();

    ImGui::SameLine();
    const std::string count = Num("%d", static_cast<int>(bookmarks.size()));
    ImGui::TextDisabled("%s", I18n::TrF("bookmarks_count", { { "count", count } }).c_str());

    if (PluginUi::ConfirmPopup("##ClearAllBookmarks", I18n::TrF("bookmarks_clear_confirm", { { "count", count } }).c_str(),
                               I18n::Tr("common_yes"), I18n::Tr("common_cancel")))
        tree.SetBookmarks({});

    ImGui::End();

    return navTarget;
}

} // namespace GGPKExp
