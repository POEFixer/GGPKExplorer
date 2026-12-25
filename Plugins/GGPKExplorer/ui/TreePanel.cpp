#include "TreePanel.h"
#include "QuickMatch.h"  // AsciiLowered
#include "UiText.h"      // SizeText, translated labels
#include <imgui.h>
#include <cstdio>
#include <cctype>

// A saved bookmark holds the index (BookmarkEntry::iconIndex): never reorder. BookmarkManager.cpp has
// the same ten.
static constexpr int kBookmarkIconCount = 10;
static const char* kBookmarkIcons[kBookmarkIconCount] = {
    "\xef\x80\x85",  // 0: star     U+F005
    "\xef\x80\x84",  // 1: heart    U+F004
    "\xef\x80\xa4",  // 2: flag     U+F024
    "\xef\x83\xa7",  // 3: bolt     U+F0E7
    "\xef\x81\xad",  // 4: fire     U+F06D
    "\xef\x8e\xa5",  // 5: gem      U+F3A5
    "\xef\x84\x91",  // 6: circle   U+F111
    "\xef\x80\xae",  // 7: bookmark U+F02E
    "\xef\x83\xb3",  // 8: bell     U+F0F3
    "\xef\x81\xae",  // 9: eye      U+F06E
};

static const char* GetBookmarkIconStr(int index) {
    if (index >= 0 && index < kBookmarkIconCount)
        return kBookmarkIcons[index];
    return "";
}

// A dimmed note that wraps inside the tree column: the column can be narrow, and a
// translation is often longer than the English text.
static void DisabledWrapped(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

namespace GGPKExp {

struct ExtensionAppearance {
    const char* icon;       // UTF-8 FontAwesome escape with trailing space, or nullptr
    ImVec4 color;           // alpha == 0 means use default
};

static ExtensionAppearance GetExtensionAppearance(const std::string& name) {
    auto dot = name.rfind('.');
    if (dot == std::string::npos) return {nullptr, ImVec4(0,0,0,0)};
    std::string ext = name.substr(dot);
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    if (ext == ".ao" || ext == ".aoc") return {"\xef\x84\xae ", ImVec4(0.95f, 0.55f, 0.75f, 1.0f)};  // U+F12E puzzle-piece
    if (ext == ".psg")  return {"\xef\x83\xa8 ", ImVec4(0.70f, 0.85f, 0.55f, 1.0f)};  // U+F0E8 sitemap
    if (ext == ".sm")   return {"\xef\x86\xb2 ", ImVec4(0.75f, 0.65f, 0.95f, 1.0f)};  // U+F1B2 cube
    if (ext == ".smd")  return {"\xef\x86\xb2 ", ImVec4(0,0,0,0)};                    // U+F1B2 cube
    if (ext == ".ast")  return {"\xef\x97\x97 ", ImVec4(0,0,0,0)};                    // U+F5D7 bone
    if (ext == ".mtp")  return {"\xef\x89\xb9 ", ImVec4(0,0,0,0)};                    // U+F279 map
    if (ext == ".tdt")  return {"\xef\x80\x8a ", ImVec4(0,0,0,0)};                    // U+F00A th (grid)
    return {nullptr, ImVec4(0,0,0,0)};
}

static const char* GetFileTypeIcon(FileType type) {
    switch (type) {
    case FileType::Text:      return "\xef\x85\x9c ";  // fa-file-alt U+F15C
    case FileType::Image:     return "\xef\x87\x85 ";  // fa-file-image U+F1C5
    case FileType::Dat:       return "\xef\x83\x8e ";  // fa-table U+F0CE
    case FileType::Audio:     return "\xef\x87\x87 ";  // fa-file-audio U+F1C7
    case FileType::Video:     return "\xef\x87\x88 ";  // fa-file-video U+F1C8
    case FileType::Shader:    return "\xef\x80\x93 ";  // fa-cog U+F013
    case FileType::Binary:    return "\xef\x85\x9b ";  // fa-file U+F15B
    case FileType::Directory: return "";
    default:                  return "\xef\x85\x9b ";  // fa-file U+F15B
    }
}

static SelectedEntry EntryOf(const TreeEntry& entry) {
    return { entry.fullPath, entry.isDirectory, entry.nodePtr };
}

// The tree's rows as TreeSelection reads them.
namespace {
struct TreeRows {
    const VirtualTree& tree;
    int Count() const { return static_cast<int>(tree.GetFlatList().size()); }
    SelectedEntry Entry(int row) const { return EntryOf(tree.GetFlatList()[static_cast<size_t>(row)]); }
    int RowOf(const std::string& path) const {
        const uint32_t row = tree.FindByPath(path);
        return row == UINT32_MAX ? -1 : static_cast<int>(row);
    }
};
} // namespace

void TreePanel::ClearSelection() {
    m_selection.Clear();
    m_context = {};
    m_contextFacts = {};
    m_revealPath.clear();
    m_highlightPath.clear();
}

void TreePanel::SetSelectedPath(const std::string& path) {
    const uint32_t row = m_tree ? m_tree->FindByPath(path) : UINT32_MAX;
    if (row == UINT32_MAX)
        m_selection.Clear();
    else
        m_selection.SelectOnly(EntryOf(m_tree->GetFlatList()[row]));
}

void TreePanel::RevealSelected() {
    if (m_selection.Primary().empty()) return;
    m_revealPath       = m_selection.Primary();
    m_highlightPath    = m_selection.Primary();
    m_highlightEndTime = ImGui::GetTime() + 1.5;
}

void TreePanel::Render(float width) {
    if (!m_tree) {
        ImGui::BeginChild("##GGPKTree", ImVec2(width, 0), ImGuiChildFlags_Borders);
        DisabledWrapped(I18n::Tr("tree_no_data"));
        ImGui::EndChild();
        return;
    }

    const auto& flatList = m_tree->GetFlatList();
    int itemCount = static_cast<int>(flatList.size());

    ImGui::BeginChild("##GGPKTree", ImVec2(width, 0), ImGuiChildFlags_Borders);

    if (itemCount == 0) {
        DisabledWrapped(I18n::Tr("tree_empty"));
        ImGui::EndChild();
        return;
    }

    ImGuiListClipper clipper;
    clipper.Begin(itemCount);

    // The row to reveal is drawn even when it is off screen: SetScrollHereY needs it as its anchor.
    const TreeRows rows{ *m_tree };
    const int revealRow = m_revealPath.empty() ? -1 : rows.RowOf(m_revealPath);
    m_revealPath.clear();
    if (revealRow >= 0) clipper.IncludeItemByIndex(revealRow);
    if (!m_highlightPath.empty() && ImGui::GetTime() >= m_highlightEndTime) m_highlightPath.clear();

    bool openContextMenu = false;
    uint32_t toggleRow = UINT32_MAX;   // the folder clicked: opened or closed after the loop
    auto& io = ImGui::GetIO();

    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            uint32_t idx = static_cast<uint32_t>(row);
            const auto& entry = flatList[idx];

            ImGui::PushID(row);

            if (row == revealRow) ImGui::SetScrollHereY(0.5f);

            bool isSelected = m_selection.Contains(entry.fullPath);

            float indent = entry.depth * 16.0f;
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);

            char label[512];
            const char* bmPrefix = "";
            char bmBuf[16] = {};
            if (entry.isBookmarked && entry.bookmarkIcon >= 0) {
                snprintf(bmBuf, sizeof(bmBuf), "%s ", GetBookmarkIconStr(entry.bookmarkIcon));
                bmPrefix = bmBuf;
            }

            ExtensionAppearance extApp{nullptr, ImVec4(0,0,0,0)};
            if (!entry.isDirectory)
                extApp = GetExtensionAppearance(entry.name);

            if (entry.isDirectory) {
                const char* icon = entry.isExpanded ? "\xef\x81\xbc " : "\xef\x81\xbb ";
                if (entry.childCount > 0)
                    snprintf(label, sizeof(label), "%s%s%s (%u)", bmPrefix, icon, entry.name.c_str(), entry.childCount);
                else
                    snprintf(label, sizeof(label), "%s%s%s", bmPrefix, icon, entry.name.c_str());
            } else {
                const char* icon = extApp.icon ? extApp.icon : GetFileTypeIcon(entry.type);
                if (entry.fileSize >= 0) {
                    const std::string sizeText = SizeText(entry.fileSize);
                    snprintf(label, sizeof(label), "%s%s%s (%s)", bmPrefix, icon, entry.name.c_str(), sizeText.c_str());
                } else {
                    snprintf(label, sizeof(label), "%s%s%s", bmPrefix, icon, entry.name.c_str());
                }
            }

            ImVec4 textColor;
            if (isSelected) {
                textColor = ImVec4(1.0f, 1.0f, 0.4f, 1.0f);
            } else if (entry.isDirectory) {
                textColor = ImVec4(0.7f, 0.85f, 1.0f, 1.0f);
            } else if (extApp.color.w > 0.0f) {
                textColor = extApp.color;
            } else {
                textColor = ImGui::GetStyleColorVec4(ImGuiCol_Text);
            }
            ImGui::PushStyleColor(ImGuiCol_Text, textColor);

            bool clicked = ImGui::Selectable(label, isSelected, ImGuiSelectableFlags_None);
            ImGui::PopStyleColor();

            if (!m_highlightPath.empty() && entry.fullPath == m_highlightPath) {
                double remaining = m_highlightEndTime - ImGui::GetTime();
                float  alpha = static_cast<float>(remaining / 1.5) * 0.55f;
                if (alpha < 0.0f) alpha = 0.0f;
                ImVec2 rmin = ImGui::GetItemRectMin();
                ImVec2 rmax = ImGui::GetItemRectMax();
                ImU32  col  = ImGui::GetColorU32(ImVec4(1.0f, 0.75f, 0.15f, alpha));
                ImGui::GetWindowDrawList()->AddRectFilled(rmin, rmax, col, 2.0f);
            }

            // A plain left click also opens or closes a folder.
            if (clicked) {
                if (entry.isDirectory && !io.KeyCtrl && !io.KeyShift) toggleRow = idx;
                if (m_selection.Click(rows, row, io.KeyCtrl, io.KeyShift) && m_onSelect)
                    m_onSelect(EntryOf(entry));
            }

            // The menu's single-entry actions act on the row under the cursor.
            if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                if (m_selection.ContextClick(EntryOf(entry)) && m_onSelect)
                    m_onSelect(EntryOf(entry));
                OpenContextMenu(entry);
                openContextMenu = true;
            }

            ImGui::PopID();
        }
    }

    clipper.End();

    // Not inside the loop: it changes the list the loop walks.
    if (toggleRow != UINT32_MAX) m_tree->ToggleExpand(toggleRow);

    // Outside the PushID of the row, so that the id is the one RenderContextMenu asks for.
    if (openContextMenu) {
        ImGui::OpenPopup("##GGPKTreeCtx");
    }

    RenderContextMenu();

    ImGui::EndChild();
}

// What the menu offers depends on the whole selection: gathered once, when it opens.
void TreePanel::OpenContextMenu(const TreeEntry& entry) {
    m_context = EntryOf(entry);
    m_contextFacts = {};
    for (const SelectedEntry& selected : m_selection.Sorted()) {
        const std::string lower = AsciiLowered(selected.path);
        if (selected.isDirectory || lower.ends_with(".datc64")) m_contextFacts.tables = true;
        if (selected.isDirectory || lower.ends_with(".dds")) m_contextFacts.textures = true;
        if (m_tree->IsBookmarked(selected.path))
            m_contextFacts.bookmarked = true;
        else
            m_contextFacts.notBookmarked = true;
    }
}

void TreePanel::RenderContextMenu() {
    if (!ImGui::BeginPopup("##GGPKTreeCtx"))
        return;
    if (m_context.path.empty()) {   // the archive closed under the open menu
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }

    const bool hasDirs = m_selection.AnyDirectory();
    const bool hasFiles = m_selection.AnyFile();
    const bool multiSel = m_selection.Size() > 1;
    const SelectedEntry& entry = m_context;

    if (hasDirs || (hasDirs && hasFiles)) {
        if (ImGui::MenuItem(WithIcon("\xef\x80\x82", I18n::TrId("tree_search_in_selected")).c_str())) {
            wantsSearch = true;
            wantsSearchFilesTab = false;
            ImGui::CloseCurrentPopup();
        }
    } else if (hasFiles && !hasDirs) {
        if (ImGui::MenuItem(WithIcon("\xef\x80\x82", I18n::TrId("tree_find_replace_in_selected")).c_str())) {
            wantsSearch = true;
            wantsSearchFilesTab = true;
            ImGui::CloseCurrentPopup();
        }
    }

    ImGui::Separator();

    if (entry.isDirectory && !multiSel) {
        if (ImGui::MenuItem(WithIcon("\xef\x95\xae", I18n::TrId("tree_extract_directory")).c_str())) {
            wantsExtractDir = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::Separator();
        if (ImGui::MenuItem(WithIcon("\xef\x81\xbc", I18n::TrId("tree_expand_all")).c_str())) {
            wantsExpandAll = true;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::MenuItem(WithIcon("\xef\x81\xbb", I18n::TrId("tree_collapse_all")).c_str())) {
            wantsCollapseAll = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::Separator();
    }

    if (!entry.isDirectory && !multiSel) {
        if (ImGui::MenuItem(WithIcon("\xef\x95\xae", I18n::TrId("tree_extract_file")).c_str())) {
            wantsExtractFile = true;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::MenuItem(WithIcon("\xef\x95\xaf", I18n::TrId("tree_replace_file")).c_str())) {
            wantsReplaceFile = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::Separator();
    }

    if (multiSel && (hasFiles || hasDirs)) {
        if (ImGui::MenuItem(WithIcon("\xef\x95\xae", I18n::TrId("tree_extract_selected")).c_str())) {
            wantsExtractSelectedFiles = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::Separator();
    }

    {
        const bool showJsonCsv = m_contextFacts.tables;
        const bool showDdsPng  = m_contextFacts.textures;
        if (showJsonCsv || showDdsPng) {
            if (ImGui::BeginMenu(WithIcon("\xef\x83\x87", I18n::TrId("tree_save_as")).c_str())) {  // floppy-disk U+F0C7
                if (showJsonCsv) {
                    if (ImGui::MenuItem("JSON")) { wantsSaveAs = true; saveAsFormat = SaveFormat::Json; ImGui::CloseCurrentPopup(); }
                    if (ImGui::MenuItem("CSV"))  { wantsSaveAs = true; saveAsFormat = SaveFormat::Csv;  ImGui::CloseCurrentPopup(); }
                }
                if (showDdsPng) {
                    if (ImGui::MenuItem("DDS"))  { wantsSaveAs = true; saveAsFormat = SaveFormat::Dds;  ImGui::CloseCurrentPopup(); }
                    if (ImGui::MenuItem("PNG"))  { wantsSaveAs = true; saveAsFormat = SaveFormat::Png;  ImGui::CloseCurrentPopup(); }
                }
                ImGui::EndMenu();
            }
            ImGui::Separator();
        }
    }

    if (!multiSel) {
        if (ImGui::MenuItem(WithIcon("\xef\x83\x85", I18n::TrId("tree_copy_path")).c_str())) {
            wantsCopyPath = true;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::MenuItem(WithIcon("\xef\x83\x85", I18n::TrId("tree_copy_name")).c_str())) {
            wantsCopyName = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::Separator();
    }

    if (m_contextFacts.notBookmarked) {
        if (ImGui::BeginMenu(WithIcon("\xef\x80\x85", I18n::TrId("tree_add_bookmark")).c_str())) {
            const ImVec2 btnSize(24, 24);
            for (int i = 0; i < kBookmarkIconCount; ++i) {
                ImGui::PushID(i);
                ImVec2 pos = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##bm", false, ImGuiSelectableFlags_None, btnSize)) {
                    bookmarkIconChoice = i;
                    wantsAddBookmark = true;
                    ImGui::CloseCurrentPopup();
                }
                ImVec2 textSize = ImGui::CalcTextSize(kBookmarkIcons[i]);
                float offsetX = (btnSize.x - textSize.x) * 0.5f;
                float offsetY = (btnSize.y - textSize.y) * 0.5f;
                ImGui::GetWindowDrawList()->AddText(ImVec2(pos.x + offsetX, pos.y + offsetY),
                    ImGui::GetColorU32(ImGuiCol_Text), kBookmarkIcons[i]);
                ImGui::PopID();
                if ((i % 5) != 4) ImGui::SameLine();
            }
            ImGui::EndMenu();
        }
    }

    if (m_contextFacts.bookmarked) {
        if (ImGui::MenuItem(WithIcon("\xef\x80\x85", I18n::TrId("tree_remove_bookmark")).c_str())) {
            wantsRemoveBookmark = true;
            ImGui::CloseCurrentPopup();
        }
    }

    ImGui::EndPopup();
}

} // namespace GGPKExp
