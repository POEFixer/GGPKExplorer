#include "../CellEditorPanel.h"
#include "../DatViewer.h"
#include "../InputTextString.h"
#include <imgui.h>
#include <string>
#include <cfloat>

namespace GGPKExp {

// Numbers are typed as text (RenderValueText), so a value that does not fit the column stays in
// the field, red, instead of being cut to the type's width.
void CellEditorPanel::RenderPrimitive()
{
    if (!m_colDef) return;

    switch (m_colDef->type) {
    case ColumnType::Bool: {
        bool b = std::holds_alternative<bool>(m_buffer) ? std::get<bool>(m_buffer) : false;
        if (ImGui::Checkbox("Value", &b)) {
            m_buffer = b;
            m_dirty = true;
        }
        break;
    }
    case ColumnType::U8:
    case ColumnType::I16:
    case ColumnType::U16:
    case ColumnType::I32:
    case ColumnType::U32:
    case ColumnType::EnumRow: {
        RenderValueText("##val");
        const char* typeLabel =
            m_colDef->type == ColumnType::U8 ? "u8" :
            m_colDef->type == ColumnType::I16 ? "i16" :
            m_colDef->type == ColumnType::U16 ? "u16" :
            m_colDef->type == ColumnType::I32 ? "i32" :
            m_colDef->type == ColumnType::U32 ? "u32" : "enum(i32)";
        ImGui::TextDisabled("Type: %s", typeLabel);
        break;
    }
    case ColumnType::F32:
        RenderValueText("##val");
        ImGui::TextDisabled("Type: f32");
        break;
    case ColumnType::String: {
        if (!std::holds_alternative<std::string>(m_buffer)) m_buffer = std::string{};
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (InputTextMultilineString("##val", std::get<std::string>(m_buffer),
                                     ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 4)))
            m_dirty = true;
        ImGui::TextDisabled("Type: string");
        break;
    }
    default:
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "Unsupported primitive type");
        break;
    }
}

} // namespace GGPKExp
