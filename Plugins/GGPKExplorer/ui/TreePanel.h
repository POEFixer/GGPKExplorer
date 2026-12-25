#pragma once
#include "../core/VirtualTree.h"
#include "SaveFormat.h"
#include "TreeSelection.h"
#include <string>
#include <vector>
#include <functional>

namespace GGPKExp {

class TreePanel {
public:
    /// The user picked this entry: open it.
    using SelectCallback = std::function<void(const SelectedEntry& entry)>;

    void SetTree(VirtualTree* tree) { m_tree = tree; }
    void SetOnSelect(SelectCallback cb) { m_onSelect = std::move(cb); }
    void Render(float width);

    /// Select exactly this entry (nothing when the tree has no such row).
    void SetSelectedPath(const std::string& path);
    /// The selected entries, a folder before what it holds.
    std::vector<SelectedEntry> GetSelection() const { return m_selection.Sorted(); }
    /// Nothing selected (the archive closes: the entries name records of it).
    void ClearSelection();

    /// The next render scrolls to the selected entry and flashes its row for 1.5 s: call it after
    /// SetSelectedPath().
    void RevealSelected();

    /// The entry the context menu was opened for: what its single-entry actions act on.
    const SelectedEntry& ContextTarget() const { return m_context; }

    bool wantsExtractFile = false;
    bool wantsReplaceFile = false;
    bool wantsCopyPath = false;
    bool wantsCopyName = false;
    bool wantsRemoveBookmark = false;
    bool wantsAddBookmark = false;
    int bookmarkIconChoice = 0;
    bool wantsExtractDir = false;
    bool wantsExtractSelectedFiles = false;
    bool wantsExpandAll = false;
    bool wantsCollapseAll = false;
    bool wantsSearch = false;
    bool wantsSearchFilesTab = false;
    bool wantsSaveAs = false;
    SaveFormat saveAsFormat = SaveFormat::Json;   // valid only when wantsSaveAs

private:
    VirtualTree* m_tree = nullptr;  // non-owning, lifetime guaranteed by GGPKExplorer
    SelectCallback m_onSelect;
    TreeSelection m_selection;

    // The context menu: its entry, and what the selection holds, gathered when it opens.
    SelectedEntry m_context;
    struct ContextFacts {
        bool tables = false;          // a .datc64, or a folder that may hold one
        bool textures = false;        // a .dds, or a folder
        bool bookmarked = false;
        bool notBookmarked = false;
    };
    ContextFacts m_contextFacts;

    std::string m_revealPath;         // scrolled to by the next render, "" = nothing
    std::string m_highlightPath;      // the row that flashes
    double m_highlightEndTime = 0.0;  // in ImGui::GetTime() seconds

    void OpenContextMenu(const TreeEntry& entry);
    void RenderContextMenu();
};

} // namespace GGPKExp
