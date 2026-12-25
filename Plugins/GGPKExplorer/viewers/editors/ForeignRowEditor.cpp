#include "../CellEditorPanel.h"
#include "../CellText.h"
#include "../DatViewer.h"
#include "../FileRefPath.h"
#include "../InputTextString.h"
#include "../../core/DatParser.h"
#include "../../core/DatSchema.h"
#include "../../core/GGPKManager.h"
#include "IconHelpers.h"
#include <imgui.h>
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace GGPKExp {

// The row reference editor of the side panel (Row and ForeignRow columns). The number field is
// always there: a column whose definition names no target has no row list. A click on a row and
// Clear fill the same buffer; Apply writes it.

namespace {

using RowList = std::vector<std::vector<CellValue>>;

// Every row, or an empty list when cancelled.
RowList DecodeAll(const DatFile& d, const SchemaTable& t, const std::atomic<bool>& cancel) {
    RowList rows;
    rows.reserve(d.rowCount);
    for (uint32_t r = 0; r < d.rowCount; ++r) {
        if (cancel.load(std::memory_order_relaxed)) return {};
        std::vector<CellValue> row;
        row.reserve(t.columns.size());
        uint32_t colOff = 0;
        for (const auto& col : t.columns) {
            row.push_back(DecodeCell(d, r, colOff, col));
            colOff += static_cast<uint32_t>(GetColumnByteSize(col));
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

// The rows of `table` in its base file (English labels), not one of the copies in the language
// folders: a row index is the same in every copy. {.., nullptr} when it cannot be loaded.
std::pair<RowList, const SchemaTable*> LoadTarget(const GGPKManager& mgr, const DatSchema& schema,
                                                  const std::string& table, const std::atomic<bool>& cancel) {
    void* node = mgr.FindNodeByPath("Data/Balance/" + table + ".datc64");
    if (!node) node = mgr.FindNodeByPath("Data/" + table + ".datc64");
    if (!node) return { {}, nullptr };

    const auto bytes = mgr.ReadFile(node);
    if (!bytes || bytes.value.empty()) return { {}, nullptr };
    const DatFile dat = Parse(bytes.value);
    const SchemaTable* definition = schema.FindTable(table);
    if (!dat.valid || !definition) return { {}, nullptr };
    return { DecodeAll(dat, *definition, cancel), definition };
}

// The first scalar String column: the label of a row in the list and in the filter.
int LabelColumn(const SchemaTable& table) {
    for (size_t c = 0; c < table.columns.size(); ++c)
        if (table.columns[c].type == ColumnType::String && !table.columns[c].isArray) return static_cast<int>(c);
    return -1;
}

const std::string* Label(const RowList& rows, size_t row, int column) {
    if (column < 0 || row >= rows.size() || static_cast<size_t>(column) >= rows[row].size()) return nullptr;
    return std::get_if<std::string>(&rows[row][static_cast<size_t>(column)]);
}

} // namespace

// Starts loading the rows of `table` for the picker; "" is a column without a known target.
void CellEditorPanel::BindTarget(const std::string& table)
{
    DropTarget();
    m_targetName = table;
    if (table.empty()) return;

    if (FileRefPath::LowerCopy(table) == FileRefPath::LowerCopy(m_owner->GetTableName())) {
        m_targetIsOwnTable = true;
        m_targetTable = m_owner->GetTable();
        return;
    }
    const DatSchema* schema = m_owner->GetSchema();
    const GGPKManager* mgr = m_owner->GetGGPKManager();
    if (!schema || !mgr) return;

    m_targetLoading = true;
    m_targetLoadFuture = std::async(std::launch::async, [this, schema, mgr, table]()
        -> std::pair<RowList, const SchemaTable*> {
        try {
            return LoadTarget(*mgr, *schema, table, m_targetCancel);
        } catch (...) {
            return { {}, nullptr };
        }
    });
}

// Stops a load that still runs and forgets the target.
void CellEditorPanel::DropTarget()
{
    if (m_targetLoadFuture.valid()) {
        m_targetCancel.store(true);
        m_targetLoadFuture.wait();
        m_targetLoadFuture = {};
    }
    m_targetCancel.store(false);
    m_targetLoading = false;
    m_targetIsOwnTable = false;
    m_targetName.clear();
    m_targetTable = nullptr;
    m_targetRows.clear();
    m_targetSearchQuery.clear();
    m_targetFiltered.clear();
    m_targetFilterKey.clear();
}

void CellEditorPanel::RenderForeignRow()
{
    if (!m_colDef || !m_owner) return;

    const bool fa6 = m_owner->IsFA6Available();

    // A Row column refers to its own table unless the definition says otherwise.
    const std::string& target = m_colDef->refTable.empty() && m_colDef->type == ColumnType::Row
        ? m_owner->GetTableName() : m_colDef->refTable;
    if (target != m_targetName) BindTarget(target);

    if (m_targetLoading && m_targetLoadFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto result = m_targetLoadFuture.get();
        m_targetRows = std::move(result.first);
        m_targetTable = result.second;
        m_targetLoading = false;
    }

    auto setRow = [this](const CellValue& value) {
        m_buffer = value;
        m_valueText = CellText::EditText(value, false);
        m_valueTextValid = true;
        m_dirty = true;
    };
    auto currentRow = [this]() {
        return std::holds_alternative<int64_t>(m_buffer) ? std::get<int64_t>(m_buffer) : int64_t{-1};
    };

    if (target.empty()) {
        ImGui::TextUnformatted("Target: (not known)");
    } else {
        ImGui::Text("Target: %s.datc64", target.c_str());
    }
    if (currentRow() < 0) {
        ImGui::Text("Current: <null>");
    } else {
        ImGui::Text("Current: row %lld", static_cast<long long>(currentRow()));
    }

    ImGui::TextDisabled("Row number (empty: no row)");
    RenderValueText("##row_number");
    const RowList& rows = m_targetIsOwnTable ? m_owner->GetRows() : m_targetRows;
    if (m_targetTable && currentRow() >= static_cast<int64_t>(rows.size())) {
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "%s has only %zu rows", target.c_str(), rows.size());
    }

    const std::string lblClear = IconLabel(fa6, kIconClear, "Clear (null)");
    const std::string lblGoto = IconLabel(fa6, kIconNavigate, "Go to current");
    auto buttons = [&]() {
        if (ImGui::Button(lblClear.c_str())) setRow(std::monostate{});
        ImGui::SameLine();
        ImGui::BeginDisabled(currentRow() < 0 || target.empty());
        if (ImGui::Button(lblGoto.c_str())) m_owner->FollowRow(target, currentRow());
        ImGui::EndDisabled();
    };

    ImGui::Separator();
    if (m_targetLoading) {
        ImGui::TextUnformatted("Loading target table...");
        float sweep = std::fmod(static_cast<float>(ImGui::GetTime()) * 0.5f, 1.0f);
        ImGui::ProgressBar(sweep, ImVec2(-FLT_MIN, 0), "");
        return;
    }
    if (!m_targetTable) {
        if (!target.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "%s.datc64 could not be loaded", target.c_str());
        }
        buttons();
        return;
    }

    ImGui::SetNextItemWidth(-FLT_MIN);
    InputTextStringWithHint("##target_search", "Filter rows...", m_targetSearchQuery);

    const int labelCol = LabelColumn(*m_targetTable);
    const bool filtering = !m_targetSearchQuery.empty();
    if (m_targetSearchQuery != m_targetFilterKey) {
        m_targetFilterKey = m_targetSearchQuery;
        m_targetFiltered.clear();
        const std::string needle = FileRefPath::LowerCopy(m_targetSearchQuery);
        for (size_t r = 0; filtering && r < rows.size(); ++r) {
            const std::string* label = Label(rows, r, labelCol);
            if (label && FileRefPath::ContainsNoCase(*label, needle)) m_targetFiltered.push_back(static_cast<int>(r));
        }
    }
    const int listCount = static_cast<int>(filtering ? m_targetFiltered.size() : rows.size());

    // The list leaves room for its own buttons and for the panel's Apply row below them.
    const float footerH = ImGui::GetFrameHeightWithSpacing() * 2.0f + 8.0f;
    ImGui::BeginChild("##target_rows", ImVec2(0, -footerH), true);
    ImGuiListClipper clipper;
    clipper.Begin(listCount);
    while (clipper.Step()) {
        for (int k = clipper.DisplayStart; k < clipper.DisplayEnd; ++k) {
            const int r = filtering ? m_targetFiltered[static_cast<size_t>(k)] : k;
            const std::string* label = Label(rows, static_cast<size_t>(r), labelCol);
            char line[512];
            std::snprintf(line, sizeof(line), "%d  %s", r, label ? label->c_str() : "");

            ImGui::PushID(r);
            if (ImGui::Selectable(line, r == currentRow())) setRow(int64_t{ r });
            ImGui::PopID();
        }
    }
    ImGui::EndChild();

    buttons();
    ImGui::SameLine();
    if (filtering) {
        ImGui::TextDisabled("(%zu rows, %zu matching)", rows.size(), m_targetFiltered.size());
    } else {
        ImGui::TextDisabled("(%zu rows)", rows.size());
    }
}

} // namespace GGPKExp
