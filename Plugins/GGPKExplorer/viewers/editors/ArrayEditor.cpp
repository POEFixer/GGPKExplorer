#include "../CellEditorPanel.h"
#include "../CellText.h"
#include "../DatViewer.h"
#include "../InputTextString.h"
#include "IconHelpers.h"
#include <imgui.h>
#include <map>
#include <string>
#include <utility>

namespace GGPKExp {

// The array editor of the side panel. Row and ForeignRow elements are plain row numbers; an empty
// field is "no row" (std::monostate, the one null of a row reference).

static CellValue DefaultElement(ColumnType t)
{
    switch (t) {
    case ColumnType::Bool:       return false;
    case ColumnType::I16:        return int16_t{0};
    case ColumnType::U16:        return uint16_t{0};
    case ColumnType::I32:
    case ColumnType::EnumRow:    return int32_t{0};
    case ColumnType::U8:
    case ColumnType::U32:        return uint32_t{0};
    case ColumnType::F32:        return 0.0f;
    case ColumnType::String:     return std::string{};
    default:                     return std::monostate{};   // Row and ForeignRow: no row
    }
}

static const char* TypeName(ColumnType t)
{
    switch (t) {
    case ColumnType::Bool:       return "bool";
    case ColumnType::I16:        return "i16";
    case ColumnType::U16:        return "u16";
    case ColumnType::I32:
    case ColumnType::EnumRow:    return "i32";
    case ColumnType::U8:         return "u8";
    case ColumnType::U32:        return "u32";
    case ColumnType::F32:        return "f32";
    case ColumnType::String:     return "string";
    case ColumnType::Row:        return "row";
    case ColumnType::ForeignRow: return "foreignrow";
    default:                     return "?";
    }
}

// The number field of element `index`. A text that is no value of the column stays in it as typed
// (m_refusedElements), red, and keeps Apply disabled; the element then holds what it held before
// the typing, not the last beginning of the text that happened to fit.
void CellEditorPanel::RenderElementText(size_t index, CellValue& item, bool hex)
{
    const auto refused = m_refusedElements.find(index);
    const bool wasRefused = refused != m_refusedElements.end();
    std::string text = wasRefused ? refused->second : CellText::EditText(item, hex);

    if (wasRefused) ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.5f, 0.1f, 0.1f, 0.6f));
    const bool typed = InputTextString("##v", text, ImGuiInputTextFlags_AutoSelectAll);
    if (wasRefused) ImGui::PopStyleColor();
    if (ImGui::IsItemActivated()) m_elementBefore = item;
    if (!typed) return;

    CellValue value;
    if (CellText::Parse(m_colDef->type, text, value)) {
        m_refusedElements.erase(index);
        item = std::move(value);
    } else {
        m_refusedElements[index] = std::move(text);
        item = m_elementBefore;
    }
    m_valueTextValid = m_refusedElements.empty();
    m_dirty = true;
}

// Takes element `index` out; the texts of the elements behind it move up with them.
void CellEditorPanel::RemoveElement(CellArray& arr, size_t index)
{
    arr.items.erase(arr.items.begin() + static_cast<ptrdiff_t>(index));
    std::map<size_t, std::string> left;
    for (auto& [at, text] : m_refusedElements)
        if (at != index) left.emplace(at > index ? at - 1 : at, std::move(text));
    m_refusedElements = std::move(left);
    m_valueTextValid = m_refusedElements.empty();
    m_dirty = true;
}

void CellEditorPanel::RenderArray()
{
    if (!m_colDef) return;
    if (!std::holds_alternative<CellArray>(m_buffer)) {
        m_buffer = CellArray{};
    }
    auto& arr = std::get<CellArray>(m_buffer);

    const bool fa6 = m_owner && m_owner->IsFA6Available();

    if (!m_colDef->refTable.empty()) {
        ImGui::Text("Element type: %s -> %s", TypeName(m_colDef->type), m_colDef->refTable.c_str());
    } else {
        ImGui::Text("Element type: %s", TypeName(m_colDef->type));
    }
    if (!m_colDef->refFile.empty()) {
        ImGui::TextDisabled("refFile: %s", m_colDef->refFile.c_str());
    }
    if (!m_colDef->refFiles.empty()) {
        std::string joined;
        for (const auto& f : m_colDef->refFiles) {
            if (!joined.empty()) joined += ", ";
            joined += f;
        }
        ImGui::TextDisabled("refFiles: [%s]", joined.c_str());
    }
    if (m_colDef->type == ColumnType::Row || m_colDef->type == ColumnType::ForeignRow)
        ImGui::TextDisabled("Row numbers (empty: no row)");

    ImGui::Separator();

    // The table definition does not know what these elements are: they are shown as empty values,
    // and applying any change would write zeros over all of them.
    if (m_colDef->type == ColumnType::Array) {
        ImGui::TextWrapped("%zu elements of an unknown type: they cannot be edited here.", arr.items.size());
        return;
    }

    const float footerHeight = ImGui::GetFrameHeightWithSpacing() * 2.0f + 8.0f;
    ImGui::BeginChild("##arr_items", ImVec2(0.0f, -footerHeight), true);

    const bool hex = m_owner && m_owner->ShowsHex(*m_colDef);
    int removeIdx = -1;
    for (size_t i = 0; i < arr.items.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::Text("[%zu]", i);
        ImGui::SameLine();

        auto& item = arr.items[i];

        const float deleteBtnW = 30.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - deleteBtnW - 8.0f);

        switch (m_colDef->type) {
        case ColumnType::String: {
            if (!std::holds_alternative<std::string>(item)) item = std::string{};
            if (InputTextString("##v", std::get<std::string>(item))) m_dirty = true;
            break;
        }
        case ColumnType::U8:
        case ColumnType::I16:
        case ColumnType::U16:
        case ColumnType::I32:
        case ColumnType::U32:
        case ColumnType::EnumRow:
        case ColumnType::Row:
        case ColumnType::ForeignRow:
        case ColumnType::F32:
            RenderElementText(i, item, hex);
            break;
        case ColumnType::Bool: {
            bool b = std::holds_alternative<bool>(item) ? std::get<bool>(item) : false;
            if (ImGui::Checkbox("##v", &b)) {
                item = b;
                m_dirty = true;
            }
            break;
        }
        default:
            ImGui::TextDisabled("(unsupported element type)");
            break;
        }

        ImGui::SameLine();
        const std::string delLbl = fa6 ? std::string(kIconDelete) : std::string("X");
        if (ImGui::SmallButton(delLbl.c_str())) {
            removeIdx = static_cast<int>(i);
        }
        if (m_refusedElements.count(i) > 0)
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "Type %s", CellText::Expected(m_colDef->type).c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();

    if (removeIdx >= 0) RemoveElement(arr, static_cast<size_t>(removeIdx));

    const std::string lblAdd = IconLabel(fa6, kIconAdd, "Add item");
    if (ImGui::Button(lblAdd.c_str())) {
        arr.items.push_back(DefaultElement(m_colDef->type));
        m_dirty = true;
    }
    ImGui::SameLine();
    const std::string lblClearAll = IconLabel(fa6, kIconClear, "Clear all");
    if (ImGui::Button(lblClearAll.c_str()) && !arr.items.empty()) {
        ImGui::OpenPopup("Confirm clear array");
    }
    ImGui::SameLine();
    ImGui::Text("(%zu items)", arr.items.size());
    if (!m_refusedElements.empty()) {   // it may be scrolled out of sight, and Apply waits for it
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "[%zu] does not fit", m_refusedElements.begin()->first);
    }

    if (ImGui::BeginPopup("Confirm clear array")) {
        ImGui::Text("Clear all %zu items? This resets the array to [].", arr.items.size());
        if (ImGui::Button("Yes, clear")) {
            arr.items.clear();
            m_refusedElements.clear();
            m_valueTextValid = true;
            m_dirty = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

} // namespace GGPKExp
