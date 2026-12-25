#include "SearchResultsPanel.h"
#include <imgui.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace GGPKExp {

void SearchResultsPanel::ShowSearchResults(SearchResult result) {
    m_result = std::move(result);
    m_replaceLog.clear();
    m_visible = true;
    m_collapsed = false;

    if (!m_result.fileMatches.empty()) {
        m_mode = Mode::FileSearch;
        int dirs = 0, files = 0;
        for (const auto& fm : m_result.fileMatches) {
            if (fm.isDirectory) dirs++; else files++;
        }
        m_headerFirst = files;
        m_headerSecond = dirs;
        m_listed = files + dirs;
    } else {
        m_mode = Mode::ContentSearch;
        m_headerFirst = m_result.totalMatches;
        m_headerSecond = m_result.totalFiles;
        std::vector<int> matches;
        matches.reserve(m_result.fileResults.size());
        m_listed = 0;
        for (const auto& fsr : m_result.fileResults) {
            matches.push_back(static_cast<int>(fsr.contentMatches.size() + fsr.datMatches.size()));
            m_listed += matches.back();
        }
        m_rows.Reset(std::move(matches));
    }
}

void SearchResultsPanel::ShowReplaceLog(std::vector<ReplaceResult> results, bool stopped) {
    m_replaceLog = std::move(results);
    m_replaceStopped = stopped;
    m_result = SearchResult{};
    m_mode = Mode::ReplaceLog;
    m_visible = true;
    m_collapsed = false;

    int total = 0;
    for (const auto& r : m_replaceLog) total += r.count;
    m_headerFirst = total;
    m_headerSecond = static_cast<int>(m_replaceLog.size());
}

void SearchResultsPanel::Clear() {
    m_visible = false;
    m_mode = Mode::None;
    m_result = SearchResult{};
    m_rows.Reset({});
    m_replaceLog.clear();
    m_headerFirst = 0;
    m_headerSecond = 0;
    m_listed = 0;
}

float SearchResultsPanel::HeaderHeight() {
    return ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f + 3.0f;
}

float SearchResultsPanel::GetHeight() const {
    if (!m_visible) return 0.0f;
    if (m_collapsed) return HeaderHeight();
    return m_height > 0.0f ? m_height : ImGui::GetFontSize() * 12.5f;
}

void SearchResultsPanel::Render(float height) {
    if (!m_visible) return;

    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.3f, 0.3f, 0.3f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.5f, 0.5f, 0.6f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.6f, 0.6f, 0.7f, 1.0f));
    ImGui::Button("##ResultsSplitter", ImVec2(-1, 3.0f));
    ImGui::PopStyleColor(3);
    if (ImGui::IsItemActive() && !m_collapsed) {
        // From the height it is drawn with, so that the edge stays under the cursor in a low page.
        const float em = ImGui::GetFontSize();
        m_height = std::clamp(height - ImGui::GetIO().MouseDelta.y, HeaderHeight() + em * 2.0f, em * 60.0f);
    }
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);

    RenderHeader();
    if (!m_visible || m_collapsed) return;

    const float listH = (std::max)(height - HeaderHeight(), ImGui::GetFontSize() * 2.0f);
    ImGui::BeginChild("##ResultsList", ImVec2(0, listH), ImGuiChildFlags_Borders);
    switch (m_mode) {
    case Mode::FileSearch:    RenderFileResults(); break;
    case Mode::ContentSearch: RenderContentResults(); break;
    case Mode::ReplaceLog:    RenderReplaceLog(); break;
    default: break;
    }
    ImGui::EndChild();
}

void SearchResultsPanel::RenderHeader() {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 8.0f);

    std::string headerText;
    switch (m_mode) {
    case Mode::FileSearch:
        headerText = I18n::TrF("results_found_files", { { "files", Num("%d", m_headerFirst) },
                                                        { "folders", Num("%d", m_headerSecond) } });
        break;
    case Mode::ContentSearch:
        headerText = I18n::TrF("results_content", { { "matches", Num("%d", m_headerFirst) },
                                                    { "files", Num("%d", m_headerSecond) } });
        break;
    case Mode::ReplaceLog:
        headerText = I18n::TrF("results_replaced", { { "occurrences", Num("%d", m_headerFirst) },
                                                     { "files", Num("%d", m_headerSecond) } });
        if (m_replaceStopped) headerText += "  " + std::string(I18n::Tr("results_replace_stopped"));
        break;
    default:
        break;
    }

    if (m_result.truncated)
        headerText += " (" + I18n::TrF("results_truncated", { { "shown", Num("%d", m_listed) },
                                                              { "total", Num("%d", m_result.totalMatches) } }) + ")";

    const char* icon = (m_mode == Mode::ReplaceLog) ? "\xe2\x9c\x85 " : "\xef\x80\x82 ";
    ImGui::TextColored(ImVec4(0.7f, 0.85f, 1.0f, 1.0f), "%s%s", icon, headerText.c_str());

    // The buttons at the right edge; a list of files to open and close has two more.
    const bool foldable = m_mode == Mode::ContentSearch;
    const float btnWidth = ImGui::CalcTextSize("\xef\x81\xb7").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    const float buttons = foldable ? 4.0f : 2.0f;
    const float totalBtns = btnWidth * buttons + ImGui::GetStyle().ItemSpacing.x * (buttons - 1.0f);
    ImGui::SameLine();
    ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - totalBtns);

    if (foldable) {
        if (ImGui::SmallButton("\xef\x81\xbc")) m_rows.SetAllOpen(true);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", I18n::Tr("results_expand_all"));
        ImGui::SameLine();
        if (ImGui::SmallButton("\xef\x85\x86")) m_rows.SetAllOpen(false);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", I18n::Tr("results_collapse_all"));
        ImGui::SameLine();
    }
    if (ImGui::SmallButton(m_collapsed ? "\xef\x81\xb8" : "\xef\x81\xb7")) m_collapsed = !m_collapsed;
    ImGui::SameLine();
    if (ImGui::SmallButton("\xef\x80\x8d")) Clear();
}

void SearchResultsPanel::RenderFileResults() {
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(m_result.fileMatches.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto& fm = m_result.fileMatches[i];
            ImGui::PushID(i);

            const char* icon = fm.isDirectory ? "\xef\x81\xbc " : "\xef\x85\x9c ";
            ImVec4 color = fm.isDirectory
                ? ImVec4(0.3f, 0.6f, 1.0f, 1.0f)
                : ImGui::GetStyleColorVec4(ImGuiCol_Text);
            ImGui::PushStyleColor(ImGuiCol_Text, color);

            char label[512];
            if (fm.isDirectory) {
                snprintf(label, sizeof(label), "%s%s/", icon, fm.fullPath.c_str());
            } else {
                const std::string sizeText = SizeText(static_cast<int64_t>(fm.fileSize));
                snprintf(label, sizeof(label), "%s%s  (%s)", icon, fm.fullPath.c_str(), sizeText.c_str());
            }

            if (ImGui::Selectable(label)) {
                if (m_onNavigate)
                    m_onNavigate(fm.fullPath, -1, false);
            }
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
    }
}

// A row per file and, while it is open, one per match. Only the rows on screen are made: a common
// word gives hundreds of thousands.
void SearchResultsPanel::RenderContentResults() {
    // Acted on after the loop: both change what the loop walks.
    size_t toggled = SIZE_MAX;
    std::string target;
    int targetLine = -1;
    bool targetIsRow = false;

    ImGuiListClipper clipper;
    clipper.Begin(m_rows.Count());
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const ResultRows::Row row = m_rows.At(i);
            const FileSearchResult& file = m_result.fileResults[row.file];
            ImGui::PushID(i);
            if (row.match < 0) {
                const int matchCount = file.totalMatches;
                const std::string count = Num("%d", matchCount);
                const std::string matches = matchCount == 1 ? I18n::TrF("results_match_one", { { "count", count } })
                                                            : I18n::TrF("results_match_many", { { "count", count } });
                const char* arrow = m_rows.IsOpen(row.file) ? "\xef\x83\x97 " : "\xef\x83\x9a ";
                const char* icon = file.isDatc64 ? "\xef\x83\x8e " : "\xef\x85\x9c ";
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.3f, 0.6f, 1.0f, 1.0f));
                if (ImGui::Selectable((std::string(arrow) + icon + file.fullPath + " (" + matches + ")###file").c_str()))
                    toggled = row.file;
                ImGui::PopStyleColor();
            } else {
                const size_t at = static_cast<size_t>(row.match);
                const bool isText = at < file.contentMatches.size();
                std::string label;
                if (isText) {
                    // At most 200 characters of the line, cut by characters (a byte cut splits one).
                    const ContentMatch& match = file.contentMatches[at];
                    label = I18n::TrF("results_line", { { "line", Num("%d", match.lineNumber) },
                                                        { "text", OneLine(ShortenChars(match.lineText, 200)) } });
                } else {
                    const DatMatch& match = file.datMatches[at - file.contentMatches.size()];
                    label = I18n::TrF("results_dat_row", { { "row", Num("%d", match.row) },
                                                           { "column", match.columnName },
                                                           { "value", OneLine(ShortenChars(match.cellValue, 200)) } });
                }
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 2.0f);
                // Drawn as text: a "##" in the file's own line is no ImGui id.
                if (ImGui::Selectable("##match")) {
                    target = file.fullPath;
                    targetLine = isText ? file.contentMatches[at].lineNumber
                                        : file.datMatches[at - file.contentMatches.size()].row;
                    targetIsRow = !isText;
                }
                ImGui::SameLine(0, 0);
                ImGui::TextUnformatted(label.c_str());
            }
            ImGui::PopID();
        }
    }
    clipper.End();

    if (toggled != SIZE_MAX) m_rows.SetOpen(toggled, !m_rows.IsOpen(toggled));
    if (!target.empty() && m_onNavigate) m_onNavigate(target, targetLine, targetIsRow);
}

void SearchResultsPanel::RenderReplaceLog() {
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(m_replaceLog.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const ReplaceResult& r = m_replaceLog[static_cast<size_t>(i)];
            ImGui::PushID(i);
            const std::string label = std::string("\xef\x85\x9c ") +
                I18n::TrF("results_replace_entry", { { "path", r.path }, { "count", Num("%d", r.count) } });
            if (ImGui::Selectable(label.c_str()) && m_onNavigate) m_onNavigate(r.path, -1, false);
            ImGui::PopID();
        }
    }
}

} // namespace GGPKExp
