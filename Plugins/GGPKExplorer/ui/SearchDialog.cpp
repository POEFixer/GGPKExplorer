#include "SearchDialog.h"
#include "../core/SettingsFile.h"   // JsonValue
#include "UiRules.h"
#include <imgui.h>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <utility>

namespace GGPKExp {

template <size_t N>
static void SetText(char (&buffer)[N], const std::string& text) {
    std::snprintf(buffer, N, "%s", text.c_str());
}

void SearchDialog::Open(Tab tab, const std::vector<SelectedEntry>& scope) {
    m_isOpen = true;
    m_tabToSelect = tab;
    m_firstRender = true;
    m_userResizedHeight = false;

    m_scopePaths.clear();
    m_scopeText.clear();
    m_scopeFilesOnly = !scope.empty();
    constexpr size_t kNamed = 5;
    for (const SelectedEntry& entry : scope) {
        if (entry.isDirectory) m_scopeFilesOnly = false;
        if (m_scopePaths.size() < kNamed)
            m_scopeText += (m_scopeText.empty() ? "" : ", ") + entry.path;
        else if (m_scopePaths.size() == kNamed)
            m_scopeText += ", ...";
        m_scopePaths.push_back(entry.path);
    }
}

void SearchDialog::DiscardPending() {
    SearchResult result;
    ContentSearcher::ReplaceOutcome outcome;
    if (m_fileSearcher) m_fileSearcher->TakeResult(result);
    if (m_contentSearcher) {
        m_contentSearcher->TakeResult(result);
        if (m_contentSearcher->TakeReplaceOutcome(outcome)) {
            outcome.datPreviews.clear();
            TakeOutcome(std::move(outcome));   // what a stopped replace has written is still reported
        }
    }
    m_previewData.clear();
    m_cursor.Clear();
    m_searchIsFindNext = false;
}

void SearchDialog::Log(const char* category, const std::string& message) const {
    if (m_log) m_log(category, message.c_str());
}

void SearchDialog::Fail(const char* key, const std::string& reason) {
    if (m_statusBar) m_statusBar->Fail({ key, { { "reason", reason } } });
}

std::string SearchDialog::GetCurrentFilter() const {
    return m_filterPresetIndex < kCustomPreset ? FILTER_PRESETS[m_filterPresetIndex].value : m_customFilterBuf;
}

SearchOptions SearchDialog::BuildFindFileOptions() const {
    SearchOptions opts;
    opts.query = m_findFileBuf;
    opts.matchCase = m_ffMatchCase;
    opts.matchWholeWord = m_ffMatchWholeWord;
    opts.inSubFolders = m_ffInSubFolders;
    opts.mode = static_cast<SearchMode>(m_ffSearchMode);
    opts.filters = m_findFileFilterBuf;
    opts.scopePaths = m_scopePaths;
    return opts;
}

SearchOptions SearchDialog::BuildContentOptions() const {
    SearchOptions opts;
    opts.query = m_findContentBuf;
    opts.replaceWith = m_replaceBuf;
    opts.matchCase = m_frMatchCase;
    opts.matchWholeWord = m_frMatchWholeWord;
    opts.inSubFolders = m_frInSubFolders;
    opts.mode = static_cast<SearchMode>(m_frSearchMode);
    opts.filters = GetCurrentFilter();
    opts.scopePaths = m_scopePaths;
    return opts;
}

void SearchDialog::DoFindFiles() {
    if (!m_fileSearcher || !m_tree) return;
    auto opts = BuildFindFileOptions();
    if (opts.query.empty()) return;
    AddToHistoryList(m_searchHistory, opts.query);
    m_ffError.clear();
    m_fileSearcher->Start(opts, m_tree, m_searchFileNames, m_searchFolderNames, m_searchByPath);
}

void SearchDialog::DoFindInFiles(bool forFindNext) {
    if (!m_contentSearcher || !m_tree || !m_mgr || Replacing()) return;
    auto opts = BuildContentOptions();
    if (opts.query.empty()) return;
    AddToHistoryList(m_searchHistory, opts.query);
    const uint64_t writes = m_mgr->WriteCount();
    if (!m_contentSearcher->StartFind(opts, m_tree, m_mgr, m_datSearcher, m_schema)) return;
    m_frError.clear();
    m_searchOptions = std::move(opts);
    m_searchWrites = writes;
    m_searchIsFindNext = forFindNext;
}

// Steps through the matches of Find All, searching first when there are none for these options.
void SearchDialog::DoFindNext() {
    if (!m_mgr || Replacing()) return;
    const auto opts = BuildContentOptions();
    if (opts.query.empty()) return;
    if (m_cursor.Answers(opts, m_mgr->WriteCount()))
        GoToNextMatch();
    else if (m_contentSearcher && m_contentSearcher->IsRunning() && SameSearch(opts, m_searchOptions))
        m_searchIsFindNext = true;   // on its way: go there when it ends
    else
        DoFindInFiles(true);
}

void SearchDialog::GoToNextMatch() {
    const auto match = m_cursor.Next();
    if (!match) {
        if (m_statusBar) m_statusBar->Fail({ I18n::Key("search_no_matches"), { { "query", m_searchOptions.query } } });
        return;
    }
    if (match->wrapped && m_cursor.Total() > m_cursor.Listed()) {
        // The search keeps a limited number of matches: there are more than Find Next went through.
        Say({ I18n::Key("results_truncated"), { { "shown", Num("%d", m_cursor.Listed()) },
                                                { "total", Num("%d", m_cursor.Total()) } } });
    } else {
        Say({ match->wrapped ? I18n::Key("search_match_wrapped") : I18n::Key("search_match_position"),
              { { "number", Num("%zu", match->number) }, { "count", Num("%zu", m_cursor.Count()) } } });
    }
    if (m_onNavigate) m_onNavigate(*match->path, match->position, match->isRow);
}

void SearchDialog::DoReplaceInFiles() {
    if (!m_contentSearcher || !m_tree || !m_mgr || Replacing()) return;
    auto opts = BuildContentOptions();
    if (opts.query.empty()) return;
    AddToHistoryList(m_searchHistory, opts.query);
    AddToHistoryList(m_replaceHistory, opts.replaceWith);
    m_previewData.clear();   // of a replace before this one: its tables are read again
    m_frError.clear();
    m_contentSearcher->StartReplace(opts, m_tree, m_mgr, m_datSearcher, m_schema);
}

std::optional<JobProgress> SearchDialog::ReplaceProgress() const {
    if (!Replacing()) return std::nullopt;
    return JobProgress{ { I18n::Key("search_replacing"), {} },
                        static_cast<size_t>(m_contentSearcher->GetProgress() * 1000.0f), 1000 };
}

void SearchDialog::PollJobs() {
    // A cancelled search was cut short by the next one, by Cancel or by the archive closing: what
    // it had found is dropped.
    SearchResult result;
    if (m_fileSearcher && m_fileSearcher->TakeResult(result) && result.completed) {
        if (!result.error.empty()) {
            Log("Error", "GGPKExplorer: file search failed: " + result.error);
            m_ffError = result.error;
            Fail(I18n::Key("search_failed"), result.error);
        } else if (m_onResults) {
            m_onResults(std::move(result));
        }
    }
    if (!m_contentSearcher) return;
    result = SearchResult{};
    if (m_contentSearcher->TakeResult(result) && result.completed) {
        if (!result.error.empty()) {
            Log("Error", "GGPKExplorer: search in files failed: " + result.error);
            m_frError = result.error;
            Fail(I18n::Key("search_failed"), result.error);
        } else {
            m_cursor.Take(m_searchOptions, m_searchWrites, result);
            if (m_searchIsFindNext) GoToNextMatch();
            else if (m_onResults) m_onResults(std::move(result));
        }
        m_searchIsFindNext = false;
    }
    ContentSearcher::ReplaceOutcome outcome;
    if (m_contentSearcher->TakeReplaceOutcome(outcome)) TakeOutcome(std::move(outcome));
}

void SearchDialog::TakeOutcome(ContentSearcher::ReplaceOutcome outcome) {
    if (!outcome.error.empty()) Log("Error", "GGPKExplorer: replace in files stopped: " + outcome.error);
    for (const auto& error : outcome.writeErrors) Log("Error", "GGPKExplorer: replace not written: " + error);
    if (outcome.cancelled)
        Log("Info", "GGPKExplorer: replace in files cancelled, " + Num("%zu", outcome.replaced.size()) + " files rewritten");

    if (!outcome.error.empty()) {
        m_frError = outcome.error;
        Fail(I18n::Key("replace_job_failed"), outcome.error);
    } else if (!outcome.writeErrors.empty()) {
        if (m_statusBar)
            m_statusBar->Fail({ I18n::Key("replace_files_failed"), { { "count", Num("%zu", outcome.writeErrors.size()) },
                                                                    { "error", outcome.writeErrors.front() } } });
    } else if (outcome.cancelled) {
        Say({ I18n::Key("replace_cancelled"), { { "files", Num("%zu", outcome.replaced.size()) } } });
    } else if (!outcome.replaced.empty()) {
        Say({ I18n::Key("replace_files_done"), { { "files", Num("%zu", outcome.replaced.size()) } } });
    } else if (outcome.datPreviews.empty()) {
        Say({ I18n::Key("replace_nothing"), {} });
    }

    // Tables are only rewritten after a look at the preview.
    if (!outcome.datPreviews.empty()) {
        m_previewData = std::move(outcome.datPreviews);
        std::vector<int> entries;
        entries.reserve(m_previewData.size());
        for (const auto& preview : m_previewData) entries.push_back(static_cast<int>(preview.entries.size()));
        m_previewRows.Reset(std::move(entries));
        m_previewIsNew = true;
    }
    if (!outcome.replaced.empty() && m_onReplaceLog) m_onReplaceLog(std::move(outcome.replaced), outcome.cancelled);
}

void SearchDialog::Render() {
    if (!m_previewData.empty()) RenderReplacePreview();

    m_hadFocus = false;
    if (!m_isOpen) return;

    const float em = ImGui::GetFontSize();
    if (m_firstRender) {
        m_firstRender = false;
        m_lastWindowWidth = em * 41.0f;
        m_contentHeight = em * 26.0f;
        ImGui::SetNextWindowSize(ImVec2(m_lastWindowWidth, m_contentHeight), ImGuiCond_Always);
        ImGui::SetNextWindowFocus();
        m_lastRenderedHeight = m_contentHeight;
    } else if (!m_userResizedHeight) {
        ImGui::SetNextWindowSize(ImVec2(m_lastWindowWidth, m_contentHeight), ImGuiCond_Always);
        m_lastRenderedHeight = m_contentHeight;
    }

    const std::string windowTitle = LabelId(I18n::Tr("search_title"), "SearchDialog");
    if (!ImGui::Begin(windowTitle.c_str(), &m_isOpen)) {
        ImGui::End();
        return;
    }
    m_hadFocus = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (EscapeClosesWindow()) m_isOpen = false;

    if (ImGui::BeginTabBar("##SearchTabs")) {
        const auto flags = [this](Tab tab) {
            return m_tabToSelect == tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        };
        const ImGuiTabItemFlags findFileFlags = flags(FindFile);
        const ImGuiTabItemFlags findReplaceFlags = flags(FindReplace);
        m_tabToSelect = -1;

        if (ImGui::BeginTabItem(I18n::TrId("search_tab_find_file"), nullptr, findFileFlags)) {
            RenderFindFileTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(I18n::TrId("search_tab_find_replace"), nullptr, findReplaceFlags)) {
            RenderFindReplaceTab();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    // The height the content needs, for the next frame; a height the user dragged stays.
    const float needed = ImGui::GetCursorPosY() + ImGui::GetStyle().WindowPadding.y + 4.0f;
    const ImVec2 actual = ImGui::GetWindowSize();
    if (std::fabs(actual.y - m_contentHeight) > 3.0f && std::fabs(actual.y - m_lastRenderedHeight) > 3.0f)
        m_userResizedHeight = true;
    m_contentHeight = needed;
    m_lastWindowWidth = actual.x;
    m_lastRenderedHeight = actual.y;

    ImGui::End();
}

// The width of the widest of `labels` plus one em: the column the input fields start at.
static float LabelColumn(std::initializer_list<const char*> labels) {
    float widest = 0.0f;
    for (const char* label : labels) {
        const float w = ImGui::CalcTextSize(label, nullptr, true).x;
        if (w > widest) widest = w;
    }
    return ImGui::GetCursorPosX() + widest + ImGui::GetFontSize();
}

// The read-only scope line: the selected paths, or the whole tree.
static void ScopeRow(const char* label, float labelW, const std::string& scope) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(labelW);
    const char* text = scope.empty() ? I18n::Tr("search_scope_entire_tree") : scope.c_str();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(ImVec4(0.53f, 0.67f, 1.0f, 1.0f), "%s", text);
    ImGui::PopTextWrapPos();
}

// The "Extended" search mode label: its escape list is code, never translated.
static std::string ExtendedModeLabel(const char* id) {
    return LabelId((std::string(I18n::Tr("search_mode_extended")) + " (\\n, \\r, \\t, \\0, \\x...)").c_str(), id);
}

// "In all sub-folders", dimmed with the reason when the scope holds files only.
static void SubfoldersCheckbox(const char* id, bool* value, bool filesOnly) {
    ImGui::BeginDisabled(filesOnly);
    ImGui::Checkbox(LabelId(I18n::Tr("search_in_subfolders"), id).c_str(), value);
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    ImGui::EndDisabled();
    if (filesOnly && hovered) ImGui::SetTooltip("%s", I18n::Tr("search_subfolders_not_applicable"));
}

// Why the last search or replace did not run (a pattern that does not compile, ...).
static void ErrorLine(const std::string& error) {
    if (error.empty()) return;
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.3f, 0.3f, 1.0f));
    ImGui::TextWrapped("%s", I18n::TrF("error_detail", { { "detail", error } }).c_str());
    ImGui::PopStyleColor();
}

// "Match whole word" for the texts of the Normal and Extended modes; a regex says \b itself.
static void WholeWordBox(const char* id, bool* value, int searchMode) {
    ImGui::BeginDisabled(searchMode == static_cast<int>(SearchMode::Regex));
    ImGui::Checkbox(LabelId(I18n::Tr("search_match_whole_word"), id).c_str(), value);
    ImGui::EndDisabled();
}

// The progress of a running search or replace, and the button that stops it.
template <class Searcher>
static void ProgressRow(Searcher& searcher, const char* text, const char* id) {
    const std::string cancel = LabelId(I18n::Tr("common_cancel"), id);
    const float cancelW = ButtonWidth(cancel.c_str(), 5.0f);
    ImGui::ProgressBar(searcher.GetProgress(), ImVec2(-(cancelW + ImGui::GetStyle().ItemSpacing.x), 0), text);
    ImGui::SameLine();
    if (ImGui::Button(cancel.c_str(), ImVec2(cancelW, 0))) searcher.Cancel();
}

void SearchDialog::RenderFindFileTab() {
    const char* findWhat = I18n::Tr("search_find_what");
    const char* filters = I18n::Tr("search_filters");
    const char* scope = I18n::Tr("search_scope");
    const std::string findAll = LabelId(I18n::Tr("search_find_all"), "ff_find_all");
    const float labelW = LabelColumn({ findWhat, filters, scope });
    const float btnW = ButtonWidth(findAll.c_str(), 6.0f);
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const float inputW = (std::max)(right - labelW - btnW - ImGui::GetStyle().ItemSpacing.x, ImGui::GetFontSize() * 6.0f);

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(findWhat);
    ImGui::SameLine(labelW);
    bool enterPressed = RenderHistoryInput("##FFQuery", m_findFileBuf, sizeof(m_findFileBuf),
                                            m_searchHistory, inputW);
    ImGui::SameLine();
    if (ImGui::Button(findAll.c_str(), ImVec2(btnW, 0)) || enterPressed)
        DoFindFiles();
    ErrorLine(m_ffError);

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(filters);
    ImGui::SameLine(labelW);
    ImGui::SetNextItemWidth(inputW);
    ImGui::InputText("##FFFilter", m_findFileFilterBuf, sizeof(m_findFileFilterBuf));

    ScopeRow(scope, labelW, m_scopeText);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::BeginTable("##FFOptions", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableNextColumn();
        ImGui::Checkbox(I18n::TrId("search_file_names"), &m_searchFileNames);
        ImGui::Checkbox(I18n::TrId("search_folder_names"), &m_searchFolderNames);
        ImGui::Checkbox(I18n::TrId("search_by_path"), &m_searchByPath);
        WholeWordBox("ff_match_whole_word", &m_ffMatchWholeWord, m_ffSearchMode);
        ImGui::Checkbox(LabelId(I18n::Tr("search_match_case"), "ff_match_case").c_str(), &m_ffMatchCase);
        SubfoldersCheckbox("ff_in_subfolders", &m_ffInSubFolders, m_scopeFilesOnly);

        ImGui::TableNextColumn();
        ImGui::TextUnformatted(I18n::Tr("search_mode"));
        ImGui::RadioButton(LabelId(I18n::Tr("search_mode_normal"), "ff_mode_normal").c_str(), &m_ffSearchMode, 0);
        ImGui::RadioButton(ExtendedModeLabel("ff_mode_extended").c_str(), &m_ffSearchMode, 1);
        ImGui::RadioButton(LabelId(I18n::Tr("search_mode_regex"), "ff_mode_regex").c_str(), &m_ffSearchMode, 2);
        ImGui::EndTable();
    }

    if (m_fileSearcher && m_fileSearcher->IsRunning()) {
        ImGui::Spacing();
        ProgressRow(*m_fileSearcher, I18n::Tr("search_searching"), "ff_cancel");
    }
}

// The filter presets, or the user's own masks with the way back to the presets: `width` in all.
void SearchDialog::RenderFilterField(float width) {
    if (m_filterPresetIndex < kCustomPreset) {
        ImGui::SetNextItemWidth(width);
        if (!ImGui::BeginCombo("##FRFilter", I18n::Tr(FILTER_PRESETS[m_filterPresetIndex].nameKey))) return;
        const int current = m_filterPresetIndex;
        for (int i = 0; i <= kCustomPreset; ++i) {
            if (ImGui::Selectable(LabelId(I18n::Tr(FILTER_PRESETS[i].nameKey), FILTER_PRESETS[i].nameKey).c_str(),
                                  i == current)) {
                if (i == kCustomPreset)
                    SetText(m_customFilterBuf, CustomMasksFrom(FILTER_PRESETS, kCustomPreset, current, m_customFilterBuf));
                m_filterPresetIndex = i;
            }
            if (i == current) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
        return;
    }
    const char* presets = I18n::TrId("search_presets");
    const ImGuiStyle& style = ImGui::GetStyle();
    const float presetsW = ImGui::CalcTextSize(presets, nullptr, true).x + style.FramePadding.x * 2.0f;
    ImGui::SetNextItemWidth((std::max)(width - presetsW - style.ItemSpacing.x, ImGui::GetFontSize() * 4.0f));
    ImGui::InputText("##FRCustomFilter", m_customFilterBuf, sizeof(m_customFilterBuf));
    ImGui::SameLine();
    if (ImGui::Button(presets, ImVec2(presetsW, 0))) m_filterPresetIndex = 1;
}

void SearchDialog::RenderFindReplaceTab() {
    const char* findWhat = I18n::Tr("search_find_what");
    const char* replaceWith = I18n::Tr("search_replace_with");
    const char* filters = I18n::Tr("search_filters");
    const char* scope = I18n::Tr("search_scope");
    const std::string findAll = LabelId(I18n::Tr("search_find_all"), "fr_find_all");
    const char* findNext = I18n::TrId("search_find_next");
    const char* replaceInFiles = I18n::TrId("search_replace_in_files");
    const float labelW = LabelColumn({ findWhat, replaceWith, filters, scope });
    const float btnW = (std::max)({ ButtonWidth(findAll.c_str(), 10.0f), ButtonWidth(findNext, 10.0f),
                                    ButtonWidth(replaceInFiles, 10.0f) });
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const float inputW = (std::max)(right - labelW - btnW - spacing, ImGui::GetFontSize() * 6.0f);
    const float btnX = labelW + inputW + spacing;

    // A running replace is neither repeated nor cut short: its buttons wait (Cancel stops it).
    const bool replacing = Replacing();

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(findWhat);
    ImGui::SameLine(labelW);
    const bool enterPressed = RenderHistoryInput("##FRQuery", m_findContentBuf, sizeof(m_findContentBuf),
                                                 m_searchHistory, inputW);
    ImGui::SameLine(btnX);
    ImGui::BeginDisabled(replacing);
    if (ImGui::Button(findAll.c_str(), ImVec2(btnW, 0)) || enterPressed) DoFindInFiles(false);
    ImGui::EndDisabled();

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(replaceWith);
    ImGui::SameLine(labelW);
    RenderHistoryInput("##FRReplace", m_replaceBuf, sizeof(m_replaceBuf), m_replaceHistory, inputW);
    ImGui::SameLine(btnX);
    ImGui::BeginDisabled(replacing);
    if (ImGui::Button(findNext, ImVec2(btnW, 0))) DoFindNext();
    ImGui::EndDisabled();

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(filters);
    ImGui::SameLine(labelW);
    RenderFilterField(inputW);
    ImGui::SameLine(btnX);
    ImGui::BeginDisabled(replacing);
    if (ImGui::Button(replaceInFiles, ImVec2(btnW, 0))) DoReplaceInFiles();
    ImGui::EndDisabled();
    ErrorLine(m_frError);

    ScopeRow(scope, labelW, m_scopeText);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::BeginTable("##FROptions", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableNextColumn();
        WholeWordBox("fr_match_whole_word", &m_frMatchWholeWord, m_frSearchMode);
        ImGui::Checkbox(LabelId(I18n::Tr("search_match_case"), "fr_match_case").c_str(), &m_frMatchCase);
        SubfoldersCheckbox("fr_in_subfolders", &m_frInSubFolders, m_scopeFilesOnly);

        ImGui::TableNextColumn();
        ImGui::TextUnformatted(I18n::Tr("search_mode"));
        ImGui::RadioButton(LabelId(I18n::Tr("search_mode_normal"), "fr_mode_normal").c_str(), &m_frSearchMode, 0);
        ImGui::RadioButton(ExtendedModeLabel("fr_mode_extended").c_str(), &m_frSearchMode, 1);
        ImGui::RadioButton(LabelId(I18n::Tr("search_mode_regex"), "fr_mode_regex").c_str(), &m_frSearchMode, 2);
        ImGui::EndTable();
    }

    ImGui::Spacing();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(ImVec4(1.0f, 1.0f, 0.4f, 0.8f), "%s",
        (std::string("\xef\x81\x9a ") + I18n::Tr("search_datc64_info")).c_str());
    ImGui::PopTextWrapPos();
    if (!m_schema || !m_schema->IsLoaded()) {
        // .datc64 values decode through the DAT schema (game data the host may still be downloading).
        SchemaNotReadyLine(m_schema ? m_schema->GetError() : std::string());
    }

    if (m_contentSearcher && m_contentSearcher->IsRunning()) {
        ImGui::Spacing();
        ProgressRow(*m_contentSearcher, replacing ? I18n::Tr("search_replacing") : I18n::Tr("search_searching"),
                    "fr_cancel");
    }
}

// Open until the user applies or cancels it, also while the dialog is closed.
void SearchDialog::RenderReplacePreview() {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 46.0f, em * 32.0f), ImGuiCond_FirstUseEver);
    const std::string windowTitle = LabelId(I18n::Tr("preview_title"), "ReplacePreview");
    if (std::exchange(m_previewIsNew, false)) ImGui::SetNextWindowFocus();
    bool keep = true;
    bool apply = false;
    if (ImGui::Begin(windowTitle.c_str(), &keep)) {
        if (EscapeClosesWindow()) keep = false;

        int totalEntries = 0;
        for (const auto& p : m_previewData)
            totalEntries += static_cast<int>(p.entries.size());

        ImGui::TextColored(ImVec4(1.0f, 1.0f, 0.4f, 1.0f), "%s",
            I18n::TrF("preview_summary", { { "replacements", Num("%d", totalEntries) },
                                           { "files", Num("%d", static_cast<int>(m_previewData.size())) } }).c_str());
        ImGui::Separator();

        // One table over all files: a row with the file's path, then its replacements.
        const ImVec2 tableSize(0, -(ImGui::GetFrameHeightWithSpacing() + 4.0f));
        if (ImGui::BeginTable("##PreviewEntries", 4,
            ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
            tableSize)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(I18n::TrId("preview_col_row"), ImGuiTableColumnFlags_WidthFixed, em * 5.0f);
            ImGui::TableSetupColumn(I18n::TrId("preview_col_column"), ImGuiTableColumnFlags_WidthFixed, em * 9.0f);
            ImGui::TableSetupColumn(I18n::TrId("preview_col_before"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(I18n::TrId("preview_col_after"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();

            // One line per value, the whole one in its tooltip.
            const auto value = [em](const ImVec4& color, const std::string& text) {
                const std::string line = OneLine(ShortenChars(text, 300));
                ImGui::TextColored(color, "%s", line.c_str());
                if (line != text && ImGui::BeginItemTooltip()) {
                    ImGui::PushTextWrapPos(em * 40.0f);
                    ImGui::TextUnformatted(text.c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
            };

            ImGuiListClipper clipper;
            clipper.Begin(m_previewRows.Count());
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const ResultRows::Row row = m_previewRows.At(i);
                    const ReplacementPreview& preview = m_previewData[row.file];
                    ImGui::TableNextRow();
                    if (row.match < 0) {
                        // The path runs over all columns: their cells in this row stay empty.
                        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(ImGuiCol_TableHeaderBg));
                        ImGui::TableSetColumnIndex(0);
                        const ImVec2 at = ImGui::GetCursorScreenPos();
                        ImGui::Dummy(ImVec2(0, ImGui::GetTextLineHeight()));
                        ImDrawList* list = ImGui::GetWindowDrawList();
                        const float rightEdge = ImGui::GetWindowPos().x + ImGui::GetWindowSize().x;
                        list->PushClipRect(list->GetClipRectMin(), ImVec2(rightEdge, list->GetClipRectMax().y));
                        list->AddText(at, ImGui::GetColorU32(ImVec4(0.3f, 0.6f, 1.0f, 1.0f)),
                                      ("\xef\x83\x8e " + preview.fullPath).c_str());
                        list->PopClipRect();
                        continue;
                    }
                    const auto& e = preview.entries[static_cast<size_t>(row.match)];
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", e.line);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(e.column.c_str());
                    ImGui::TableNextColumn();
                    value(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), e.before);
                    ImGui::TableNextColumn();
                    value(ImVec4(0.5f, 1.0f, 0.5f, 1.0f), e.after);
                }
            }
            ImGui::EndTable();
        }

        const char* cancelLabel = I18n::TrId("common_cancel");
        const std::string applyLabel = LabelId(
            I18n::TrF("preview_apply", { { "count", Num("%d", totalEntries) } }).c_str(), "preview_apply");
        const float btnWidth = (std::max)(ButtonWidth(cancelLabel, 11.5f), ButtonWidth(applyLabel.c_str(), 11.5f));
        const float spacing = 8.0f;
        ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(),
            ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - btnWidth * 2 - spacing));
        if (ImGui::Button(cancelLabel, ImVec2(btnWidth, 0))) keep = false;
        ImGui::SameLine(0, spacing);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.5f, 0.1f, 1.0f));
        ImGui::BeginDisabled(Replacing());
        apply = ImGui::Button(applyLabel.c_str(), ImVec2(btnWidth, 0));
        ImGui::EndDisabled();
        ImGui::PopStyleColor();
    }
    ImGui::End();

    // The tables are rebuilt on the content searcher's thread; PollJobs shows the outcome.
    if (apply && m_contentSearcher && m_mgr && m_datSearcher && m_schema)
        keep = !m_contentSearcher->StartApply(std::move(m_previewData), m_mgr, m_datSearcher, m_schema);
    if (!keep) m_previewData.clear();
}

void SearchDialog::AddToHistoryList(std::vector<std::string>& history, const std::string& entry) {
    if (entry.empty()) return;
    history.erase(std::remove(history.begin(), history.end(), entry), history.end());
    history.insert(history.begin(), entry);
    if (history.size() > kHistoryLimit)
        history.resize(kHistoryLimit);
}

bool SearchDialog::RenderHistoryInput(const char* id, char* buf, int bufSize,
                                       std::vector<std::string>& history, float inputW) {
    float arrowW = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(inputW - arrowW);
    bool enterPressed = ImGui::InputText(id, buf, bufSize, ImGuiInputTextFlags_EnterReturnsTrue);

    ImGui::SameLine(0, 0);
    std::string popupId = std::string(id) + "_popup";
    if (ImGui::ArrowButton((std::string(id) + "_arrow").c_str(), ImGuiDir_Down)) {
        if (!history.empty())
            ImGui::OpenPopup(popupId.c_str());
    }

    if (ImGui::BeginPopup(popupId.c_str())) {
        for (size_t i = 0; i < history.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(history[i].c_str()))
                std::snprintf(buf, static_cast<size_t>(bufSize), "%s", history[i].c_str());
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }

    return enterPressed;
}

void SearchDialog::SaveState(nlohmann::json& j) const {
    j["filterPresetIndex"] = m_filterPresetIndex;
    j["customFilter"] = std::string(m_customFilterBuf);
    j["findFileFilter"] = std::string(m_findFileFilterBuf);
    j["frMatchWholeWord"] = m_frMatchWholeWord;
    j["frMatchCase"] = m_frMatchCase;
    j["frInSubFolders"] = m_frInSubFolders;
    j["frSearchMode"] = m_frSearchMode;
    j["ffMatchWholeWord"] = m_ffMatchWholeWord;
    j["ffMatchCase"] = m_ffMatchCase;
    j["ffInSubFolders"] = m_ffInSubFolders;
    j["ffSearchMode"] = m_ffSearchMode;
    j["searchFileNames"] = m_searchFileNames;
    j["searchFolderNames"] = m_searchFolderNames;
    j["searchByPath"] = m_searchByPath;
    j["searchHistory"] = m_searchHistory;
    j["replaceHistory"] = m_replaceHistory;
}

void SearchDialog::LoadState(const nlohmann::json& j) {
    SetText(m_customFilterBuf, JsonValue(j, "customFilter", std::string(m_customFilterBuf)));
    SetText(m_findFileFilterBuf, JsonValue(j, "findFileFilter", std::string(m_findFileFilterBuf)));
    m_filterPresetIndex = JsonChoice(j, "filterPresetIndex", 0, kCustomPreset, 1);
    if (m_filterPresetIndex == kCustomPreset && m_customFilterBuf[0] == '\0') m_filterPresetIndex = 1;
    m_frMatchWholeWord = JsonValue(j, "frMatchWholeWord", m_frMatchWholeWord);
    m_frMatchCase = JsonValue(j, "frMatchCase", m_frMatchCase);
    m_frInSubFolders = JsonValue(j, "frInSubFolders", m_frInSubFolders);
    m_frSearchMode = JsonChoice(j, "frSearchMode", 0, 2, 0);
    m_ffMatchWholeWord = JsonValue(j, "ffMatchWholeWord", m_ffMatchWholeWord);
    m_ffMatchCase = JsonValue(j, "ffMatchCase", m_ffMatchCase);
    m_ffInSubFolders = JsonValue(j, "ffInSubFolders", m_ffInSubFolders);
    m_ffSearchMode = JsonChoice(j, "ffSearchMode", 0, 2, 0);
    m_searchFileNames = JsonValue(j, "searchFileNames", m_searchFileNames);
    m_searchFolderNames = JsonValue(j, "searchFolderNames", m_searchFolderNames);
    m_searchByPath = JsonValue(j, "searchByPath", m_searchByPath);

    const auto readHistory = [&j](const char* key, std::vector<std::string>& history) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_array()) return;
        history.clear();
        for (const auto& entry : *it)
            if (entry.is_string() && history.size() < kHistoryLimit) history.push_back(entry.get<std::string>());
    };
    readHistory("searchHistory", m_searchHistory);
    readHistory("replaceHistory", m_replaceHistory);
}

} // namespace GGPKExp
