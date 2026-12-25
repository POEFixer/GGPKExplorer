#include "CellEditorPanel.h"
#include "CellText.h"
#include "DatViewer.h"
#include "InputTextString.h"
#include "editors/IconHelpers.h"
#include <imgui.h>
#include <cfloat>
#include <string>

namespace GGPKExp {

void CellEditorPanel::Open(int row, int col, Mode mode, const CellValue& initial, const ColumnDef& colDef)
{
    // The table stays clickable beside the Browse window: its choice is for the cell it was
    // opened for, never for this one.
    m_fileRefPicker.Close();

    m_row = row;
    m_col = col;
    m_mode = mode;
    m_colDef = &colDef;
    LoadBuffer(initial);
    m_switchConfirmOpen = false;
    m_pendingSwitchRow = -1;
    m_pendingSwitchCol = -1;
}

// Runs on every file change too, before the archive can close: the target load and the file list
// read the archive on workers, and both are stopped and waited for here.
void CellEditorPanel::Close()
{
    DropTarget();

    m_mode = Mode::Closed;
    m_row = -1;
    m_col = -1;
    m_colDef = nullptr;
    LoadBuffer(std::monostate{});
    m_switchConfirmOpen = false;
    m_pendingSwitchRow = -1;
    m_pendingSwitchCol = -1;

    m_fileRefPicker.Close();
    m_fileRefCompletions.Clear();
    m_fileRefFiles.Clear();
}

void CellEditorPanel::LoadBuffer(const CellValue& value)
{
    m_buffer = value;
    m_dirty = false;
    m_valueText = CellText::EditText(value, m_owner && m_colDef && m_owner->ShowsHex(*m_colDef));
    m_valueTextValid = true;
    m_refusedElements.clear();
    m_fileRefBound = false;
}

void CellEditorPanel::OnCellChanged(int row, int col, const CellValue& value)
{
    if (IsShowing(row, col) && !m_dirty) LoadBuffer(value);
}

// The number field: what is typed stays in it, also when it is no value of the column.
bool CellEditorPanel::RenderValueText(const char* label)
{
    if (!m_valueTextValid) ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.5f, 0.1f, 0.1f, 0.6f));
    const bool wasValid = m_valueTextValid;
    ImGui::SetNextItemWidth(-FLT_MIN);
    const bool typed = InputTextString(label, m_valueText);
    if (!wasValid) ImGui::PopStyleColor();

    if (typed) {
        CellValue value;
        m_valueTextValid = CellText::Parse(m_colDef->type, m_valueText, value);
        if (m_valueTextValid) m_buffer = value;
        m_dirty = true;
    }
    if (!m_valueTextValid)
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "Type %s", CellText::Expected(m_colDef->type).c_str());
    return typed && m_valueTextValid;
}

void CellEditorPanel::Apply()
{
    if (!m_owner) { m_dirty = false; return; }
    m_owner->ApplyCellEdit(m_row, m_col, m_buffer);
    m_dirty = false;
}

void CellEditorPanel::Cancel()
{
    if (!m_owner) { m_dirty = false; return; }
    LoadBuffer(m_owner->GetCellValue(m_row, m_col));
}

bool CellEditorPanel::CommitPendingEdit()
{
    if (!m_dirty) return true;
    if (!m_valueTextValid) return false;
    Apply();
    return true;
}

bool CellEditorPanel::PromptDirtyConfirm(int newRow, int newCol)
{
    if (!m_dirty) return true;
    m_pendingSwitchRow = newRow;
    m_pendingSwitchCol = newCol;
    m_switchConfirmOpen = true;
    return false;
}

void CellEditorPanel::Render(float availWidth)
{
    if (m_mode == Mode::Closed) return;

    ImGui::BeginChild("##CellEditor", ImVec2(availWidth, 0), true);

    std::string colName;
    std::string typeStr;
    if (m_colDef) {
        colName = m_colDef->name.empty()
            ? ("Col " + std::to_string(m_colDef->index))
            : m_colDef->name;
        typeStr = DatViewer::TypeLabel(*m_colDef);
    } else {
        colName = "?";
        typeStr = "?";
    }

    ImGui::Text("Row %d | Col: %s (%s)", m_row, colName.c_str(), typeStr.c_str());

    const bool fa6 = m_owner && m_owner->IsFA6Available();
    const std::string closeLbl = fa6 ? std::string(kIconClose) : std::string(">>");
    const float closeBtnW = ImGui::CalcTextSize(closeLbl.c_str()).x
                          + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - closeBtnW + ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button(closeLbl.c_str())) {
        Close();
        ImGui::EndChild();
        return;
    }

    ImGui::Separator();

    switch (m_mode) {
    case Mode::Primitive:  RenderPrimitive();  break;
    case Mode::Array:      RenderArray();      break;
    case Mode::ForeignRow: RenderForeignRow(); break;
    case Mode::FileRef:    RenderFileRef();    break;
    case Mode::Closed:     break;
    }

    ImGui::Separator();

    // Cancel has no icon: its glyph would be the one of the panel's close button.
    const std::string lblApply = IconLabel(fa6, kIconOk, "Apply");
    ImGui::BeginDisabled(!CanApply());
    if (ImGui::Button(lblApply.c_str())) {
        Apply();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_dirty);
    if (ImGui::Button("Cancel")) {
        Cancel();
    }
    ImGui::EndDisabled();
    if (m_dirty) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.9f, 0.3f, 1.0f), "(modified)");
    }

    ImGui::EndChild();

    // Drawn here, after EndChild: the picker is a window of its own, and a popup's id depends on the
    // window, so OpenPopup and BeginPopup must run in the same one.
    m_fileRefPicker.Render();

    // A click beside the question is "Stay".
    if (m_switchConfirmOpen) {
        ImGui::OpenPopup("Unsaved changes");
        m_switchConfirmOpen = false;
    }
    if (ImGui::BeginPopup("Unsaved changes")) {
        ImGui::Text("Cell has unsaved edits. Switch to another cell?");
        ImGui::Separator();
        ImGui::BeginDisabled(!m_valueTextValid);
        const bool applyAndSwitch = ImGui::Button("Apply and switch");
        ImGui::EndDisabled();
        if (applyAndSwitch) {
            Apply();
            if (m_owner) m_owner->RebindEditorTo(m_pendingSwitchRow, m_pendingSwitchCol);
            m_pendingSwitchRow = -1;
            m_pendingSwitchCol = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard and switch")) {
            m_dirty = false;
            if (m_owner) m_owner->RebindEditorTo(m_pendingSwitchRow, m_pendingSwitchCol);
            m_pendingSwitchRow = -1;
            m_pendingSwitchCol = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Stay")) {
            m_pendingSwitchRow = -1;
            m_pendingSwitchCol = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

} // namespace GGPKExp
