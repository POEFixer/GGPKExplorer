#include "../CellEditorPanel.h"
#include "../DatViewer.h"
#include "../FileRefPath.h"
#include "../InputTextString.h"
#include "../../core/GGPKManager.h"
#include "IconHelpers.h"
#include <imgui.h>
#include <cfloat>
#include <string>
#include <variant>
#include <vector>

namespace GGPKExp {

// The file reference editor of the side panel. What the text names is looked up with every key (an
// index lookup). The completions (100 ms after the last key, from 3 characters) and the picker read
// m_fileRefFiles, which a worker collects when the panel first shows the column. The picker's window
// is drawn by CellEditorPanel::Render.

// A path chosen from a list instead of typed.
void CellEditorPanel::SetFileRef(const std::string& path)
{
    m_buffer = path;
    m_dirty = true;
    m_fileRefBound = false;   // looked up again, completions gone
}

void CellEditorPanel::RenderFileRef()
{
    if (!m_colDef || !m_owner) return;

    const bool fa6 = m_owner->IsFA6Available();
    GGPKManager* mgr = m_owner->GetGGPKManager();
    if (!mgr) {
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "GGPK not available");
        return;
    }

    if (!std::holds_alternative<std::string>(m_buffer)) m_buffer = std::string{};
    std::string& path = std::get<std::string>(m_buffer);

    m_fileRefFiles.Collect(mgr, FileRefPath::Hints(*m_colDef));

    auto lookUp = [&]() {
        m_fileRefTarget.clear();
        m_owner->ResolveFileRef(path, *m_colDef, m_fileRefTarget);
    };
    if (!m_fileRefBound) {
        m_fileRefBound = true;
        m_fileRefNeedsRescan = false;
        m_fileRefCompletions.Clear();
        lookUp();
    }

    if (!m_colDef->refFile.empty()) {
        ImGui::TextDisabled("file: %s", m_colDef->refFile.c_str());
    }
    if (!m_colDef->refFiles.empty()) {
        std::string joined;
        for (const auto& f : m_colDef->refFiles) {
            if (!joined.empty()) joined += ", ";
            joined += f;
        }
        ImGui::TextDisabled("files: [%s]", joined.c_str());
    }

    ImGui::SetNextItemWidth(-FLT_MIN);
    if (InputTextString("##filepath", path)) {
        m_dirty = true;
        lookUp();
        m_fileRefLastTypeTime = ImGui::GetTime();
        m_fileRefNeedsRescan = true;
    }

    if (m_fileRefFiles.Ready()) {
        if (m_fileRefNeedsRescan && ImGui::GetTime() - m_fileRefLastTypeTime > 0.1) {
            m_fileRefNeedsRescan = false;
            m_fileRefCompletions.Search(path.size() >= 3 ? FileRefPath::LowerCopy(path) : std::string());
        }
        m_fileRefCompletions.Run(m_fileRefFiles.Files(), 10);
    }

    if (!path.empty()) {
        if (m_fileRefTarget.empty()) {
            const std::string warnLbl = IconLabel(fa6, kIconWarn, "Not found in GGPK");
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "%s", warnLbl.c_str());
        } else {
            const std::string okLbl = IconLabel(fa6, kIconOk, "File exists");
            ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "%s", okLbl.c_str());
            // The column stores its paths without the extension: say which file it is.
            if (m_fileRefTarget.size() != path.size())
                ImGui::TextDisabled("%s", m_fileRefTarget.c_str());
        }
    }

    std::string chosen;
    if (!m_fileRefCompletions.Found().empty()) {
        ImGui::BeginChild("##ac_list", ImVec2(0, 150), true);
        for (const std::string* file : m_fileRefCompletions.Found()) {
            if (ImGui::Selectable(file->c_str())) chosen = *file;
        }
        ImGui::EndChild();
    }
    if (!chosen.empty()) SetFileRef(m_owner->StoredFileRef(chosen, m_col));

    ImGui::Separator();

    const std::string lblBrowse = IconLabel(fa6, kIconBrowse, "Browse...");
    if (ImGui::Button(lblBrowse.c_str())) {
        m_fileRefPicker.Open(&m_fileRefFiles, [this](const std::string& selected) {
            if (m_owner) SetFileRef(m_owner->StoredFileRef(selected, m_col));
        });
    }
    ImGui::SameLine();
    const std::string lblClearFR = IconLabel(fa6, kIconClear, "Clear");
    if (ImGui::Button(lblClearFR.c_str())) SetFileRef({});
}

} // namespace GGPKExp
