#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include "DatViewer.h"
#include "CellText.h"
#include "DatTableOrder.h"
#include "FileRefPath.h"
#include "InputTextString.h"
#include "../ui/DialogWindow.h"
#include "../ui/FileDialogs.h"
#include "../core/GGPKManager.h"
#include "../core/DatExport.h"
#include "../core/PathUtils.h"
#include "../lib/json.hpp"
#include "../../../POEFixer/imgui/IconsFontAwesome6.h"
#include "editors/IconHelpers.h"
#include <imgui.h>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <limits>
#include <numeric>
#include <utility>

namespace GGPKExp {

namespace {

// Has a '/' and an extension of 2 to 8 letters or digits. Only a cheap filter before the archive
// lookup, which decides whether the text is a link.
bool IsLikelyGGPKPath(const std::string& s) {
    if (s.empty() || s.size() > 512) return false;
    if (s.find('/') == std::string::npos) return false;
    auto dot = s.rfind('.');
    if (dot == std::string::npos || dot == s.size() - 1) return false;
    size_t extLen = s.size() - dot - 1;
    if (extLen < 2 || extLen > 8) return false;
    for (size_t i = dot + 1; i < s.size(); ++i) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
            return false;
    }
    return true;
}

// The type of a cell in the clipboard format ("dat:<type>:<value>").
const char* ClipboardType(ColumnType type) {
    switch (type) {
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
    default:                     return "unknown";
    }
}

bool SameTable(const std::string& a, const std::string& b) {
    return FileRefPath::LowerCopy(a) == FileRefPath::LowerCopy(b);
}

// Values the inline field edits; the others open the side panel.
bool IsInlineEditable(const ColumnDef& col) {
    if (col.isArray) return false;
    return CellText::IsInteger(col.type) || col.type == ColumnType::Bool || col.type == ColumnType::F32 ||
           (col.type == ColumnType::String && !FileRefPath::HasHint(col));
}

} // anonymous namespace

bool DatViewer::ShowsHex(const ColumnDef& col)
{
    return col.isHash;
}

std::string DatViewer::TypeLabel(const ColumnDef& col)
{
    std::string label = col.refTable;
    if (label.empty()) {
        switch (col.type) {
        case ColumnType::Bool:       label = "bool";     break;
        case ColumnType::I16:        label = "i16";      break;
        case ColumnType::U16:        label = "u16";      break;
        case ColumnType::I32:        label = "i32";      break;
        case ColumnType::U8:         label = "u8";       break;
        case ColumnType::U32:        label = "u32";      break;
        case ColumnType::F32:        label = "f32";      break;
        case ColumnType::String:     label = "string";   break;
        case ColumnType::Row:        label = "row";      break;
        case ColumnType::ForeignRow: label = "rid";      break;
        case ColumnType::EnumRow:    label = "enum";     break;
        default:                     label = "?";        break;
        }
    }
    if (col.isArray)    label = "array<" + label + ">";
    if (col.isInterval) label += " interval";
    return label;
}

// The text of a cell of column `col` as the table shows it.
std::string DatViewer::DisplayText(const CellValue& val, int col) const
{
    return DatExport::CellToString(val, &m_table->columns[static_cast<size_t>(col)]);
}

void DatViewer::LoadData(std::vector<uint8_t> data, const std::string& path)
{
    Clear();

    m_tableName = ExtractTableName(path);
    m_dat = Parse(data);

    if (!m_dat.valid) {
        m_error = m_dat.error.empty() ? "Failed to parse DAT file" : m_dat.error;
        return;
    }

    m_table = m_schema ? m_schema->FindTable(m_tableName) : nullptr;

    if (!m_table) {
        m_error = "No schema for: " + m_tableName;
        // m_dat stays valid: Render then names the Hex tab instead of a parse error.
        return;
    }

    if (m_dat.rowCount > 0 && static_cast<uint32_t>(m_table->totalRowSize) != m_dat.rowLength) {
        m_layoutError = "the table definition does not match this file (" + std::to_string(m_dat.rowLength) +
            " bytes per row in the file, " + std::to_string(m_table->totalRowSize) +
            " in the definition). It is corrected by the next game data update.";
    }

    if (m_taskRunner) {
        m_decodeState = DecodeState::Decoding;
        m_decodeFuture = m_taskRunner->Submit<void>(
            [this](const std::atomic<bool>& cancelFlag) -> Result<void> {
                const uint32_t totalRows = m_dat.rowCount;
                std::vector<std::vector<CellValue>> decodedRows;
                decodedRows.reserve(totalRows);

                for (uint32_t rowIdx = 0; rowIdx < totalRows; ++rowIdx) {
                    if (cancelFlag.load(std::memory_order_relaxed) || m_decodeCancel.load(std::memory_order_relaxed))
                        return Result<void>::Fail("Cancelled");

                    std::vector<CellValue> row;
                    row.reserve(m_table->columns.size());

                    uint32_t columnOffset = 0;
                    for (const auto& col : m_table->columns) {
                        row.push_back(DecodeCell(m_dat, rowIdx, columnOffset, col));
                        columnOffset += static_cast<uint32_t>(GetColumnByteSize(col));
                    }
                    decodedRows.push_back(std::move(row));

                    if (rowIdx % 1000 == 0) {
                        float pct = static_cast<float>(rowIdx) / static_cast<float>(totalRows);
                        m_decodeProgress.store(pct, std::memory_order_relaxed);
                        {
                            std::lock_guard lock(m_decodeStatusMutex);
                            m_decodeStatus = "Decoding row " + std::to_string(rowIdx) + "/" + std::to_string(totalRows);
                        }
                    }
                }

                m_rows = std::move(decodedRows);
                m_decodeProgress.store(1.0f, std::memory_order_relaxed);
                return Result<void>::Ok();
            });
        m_loaded = true;
    } else {
        DecodeAllRows();
        FinalizeAfterDecode();
    }
}

void DatViewer::DecodeAllRows()
{
    m_rows.clear();
    if (!m_table || !m_dat.valid)
        return;

    m_rows.reserve(m_dat.rowCount);

    for (uint32_t rowIdx = 0; rowIdx < m_dat.rowCount; ++rowIdx) {
        std::vector<CellValue> row;
        row.reserve(m_table->columns.size());

        uint32_t columnOffset = 0;
        for (const auto& col : m_table->columns) {
            row.push_back(DecodeCell(m_dat, rowIdx, columnOffset, col));
            columnOffset += static_cast<uint32_t>(GetColumnByteSize(col));
        }

        m_rows.push_back(std::move(row));
    }
    m_decodeState = DecodeState::Ready;
}

bool DatViewer::ResolveFileRef(const std::string& value, const ColumnDef& col, std::string& path) const
{
    return m_ggpkManager && FileRefPath::Resolve(value, col,
        [this](const std::string& candidate) { return m_ggpkManager->FindNodeByPath(candidate) != nullptr; }, path);
}

std::string DatViewer::StoredFileRef(const std::string& path, int col) const
{
    const std::string_view ext = FileRefPath::Extension(path);
    size_t bare = 0;
    for (const auto& row : m_rows) {
        const std::string* value = static_cast<size_t>(col) < row.size()
            ? std::get_if<std::string>(&row[static_cast<size_t>(col)]) : nullptr;
        if (!value || value->empty() || *value == "null") continue;
        if (!FileRefPath::Extension(*value).empty()) return path;
        if (++bare == 100) break;
    }
    return bare > 0 ? path.substr(0, path.size() - ext.size()) : path;
}

// Columns with a file hint, and any text that looks like a path and is a file.
DatViewer::PathState DatViewer::ClassifyPath(const std::string& value, const ColumnDef& col, std::string& target) const
{
    const bool hint = FileRefPath::HasHint(col);
    if (value.empty() || value == "null" || (!hint && !IsLikelyGGPKPath(value))) return PathState::Plain;
    if (ResolveFileRef(value, col, target)) return PathState::Link;
    // Without an extension it is the name of an object type, not of a file that is missing.
    return hint && !FileRefPath::Extension(value).empty() ? PathState::Missing : PathState::Plain;
}

void DatViewer::RenderPathCell(PathState state, const std::string& value, const std::string& target, const ColumnDef& col)
{
    if (state == PathState::Link) {
        ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", value.c_str());
        if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip("Ctrl+Click to navigate to %s", target.c_str());
        }
        if (ImGui::IsItemClicked() && ImGui::GetIO().KeyCtrl) {
            pendingNavPath = target;
            pendingNavRow  = -1;
        }
        return;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
    ImGui::Text("%s%s", m_fa6Available ? ICON_FA_TRIANGLE_EXCLAMATION " " : "[!] ", value.c_str());
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) RenderMissingFileRefTooltip(value, col);
}

void DatViewer::FollowRow(const std::string& table, int64_t row, const std::string& path)
{
    if (row < 0 || row > (std::numeric_limits<int>::max)()) return;
    if (SameTable(table, m_tableName)) {
        ScrollToRow(static_cast<int>(row));
        return;
    }
    pendingNavPath = path.empty() ? table + ".datc64" : path;
    pendingNavRow = static_cast<int>(row);
}

void DatViewer::RenderArrayItem(const CellValue& item, const ColumnDef& col, int row, int cIdx, int itemIdx)
{
    if (col.type == ColumnType::Row || col.type == ColumnType::ForeignRow) {
        const int64_t rowRef = std::holds_alternative<int64_t>(item) ? std::get<int64_t>(item) : int64_t{-1};
        if (rowRef < 0) {
            ImGui::TextDisabled("<null>");
            return;
        }
        if (!col.refTable.empty()) {
            const std::string label = std::to_string(rowRef);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f, 0.8f, 1.0f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.4f, 0.8f, 1.0f, 0.15f));
            char linkId[256];
            snprintf(linkId, sizeof(linkId), "%s##fkarr_%d_%d_%d",
                     label.c_str(), row, cIdx, itemIdx);
            if (ImGui::Selectable(linkId, false, ImGuiSelectableFlags_None,
                                  ImVec2(ImGui::CalcTextSize(label.c_str()).x, 0)))
                FollowRow(col.refTable, rowRef);
            ImGui::PopStyleColor(3);
            if (ImGui::IsItemHovered()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("Navigate to %s row %lld",
                                  col.refTable.c_str(), (long long)rowRef);
            }
            return;
        }
    }

    if (const auto* text = std::get_if<std::string>(&item)) {
        std::string target;
        const PathState state = ClassifyPath(*text, col, target);
        if (state == PathState::Plain) ImGui::TextUnformatted(text->c_str());
        else RenderPathCell(state, *text, target, col);
        return;
    }

    ImGui::TextUnformatted(DisplayText(item, cIdx).c_str());
}

void DatViewer::RenderCellArray(const CellArray& arr, const ColumnDef& col, int row, int cIdx)
{
    if (arr.items.empty()) {
        ImGui::TextDisabled("[]");
        return;
    }

    const uint64_t key = CellKey(row, cIdx);
    auto it = m_expandedArrays.find(key);
    const bool expanded = (it != m_expandedArrays.end()) && it->second;

    const char* toggleLabel = expanded
        ? (m_fa6Available ? ICON_FA_CARET_DOWN : "v")
        : (m_fa6Available ? ICON_FA_CARET_RIGHT : ">");
    ImGui::PushID(row);
    ImGui::PushID(cIdx);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    if (ImGui::SmallButton(toggleLabel)) {
        m_expandedArrays[key] = !expanded;
    }
    ImGui::PopStyleColor();
    ImGui::PopID();
    ImGui::PopID();
    ImGui::SameLine(0.0f, 2.0f);

    const size_t total = arr.items.size();
    const size_t kMaxInline = 5;
    const size_t shown = expanded ? total : (std::min)(total, kMaxInline);

    ImGui::TextUnformatted("[");
    ImGui::SameLine(0.0f, 0.0f);

    for (size_t i = 0; i < shown; ++i) {
        if (i > 0) {
            ImGui::TextUnformatted(", ");
            ImGui::SameLine(0.0f, 0.0f);
        }
        RenderArrayItem(arr.items[i], col, row, cIdx, static_cast<int>(i));
        ImGui::SameLine(0.0f, 0.0f);
    }

    if (!expanded && total > shown) {
        char suffix[32];
        snprintf(suffix, sizeof(suffix), ", ...+%zu", total - shown);
        ImGui::TextDisabled("%s", suffix);
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            for (size_t i = 0; i < arr.items.size(); ++i) {
                ImGui::TextUnformatted(DisplayText(arr.items[i], cIdx).c_str());
            }
            ImGui::EndTooltip();
        }
        ImGui::SameLine(0.0f, 0.0f);
    }

    ImGui::TextUnformatted("]");
}

void DatViewer::ExportCSV(const std::string& path)
{
    if (!m_table) return;
    ReportExport(DatExport::WriteCsv(PathUtils::FromUtf8(path), m_dat, *m_table, m_rows), path);
}

void DatViewer::ExportJSON(const std::string& path)
{
    if (!m_table) return;
    ReportExport(DatExport::WriteJson(PathUtils::FromUtf8(path), m_dat, *m_table, m_rows), path);
}

void DatViewer::ReportExport(bool written, const std::string& path)
{
    if (written) SetStatus("Exported to " + path, false);
    else SetStatus("Could not write " + path + ". Close it in the other program or choose another folder.", true);
}

// An applied import is already what m_dat holds (ApplyPendingImport), so an import and edited
// cells are saved the same way: the edits patched into those bytes.
std::vector<uint8_t> DatViewer::BuildSaveBytes() const
{
    if (m_modifiedCells.empty()) return m_dat.rawData;
    std::vector<DatEdit> edits;
    edits.reserve(m_modifiedCells.size());
    for (uint64_t key : m_modifiedCells) {
        DatEdit e;
        e.rowIndex = static_cast<uint32_t>(key >> 32);
        e.columnIndex = static_cast<uint32_t>(key & 0xFFFFFFFFu);
        if (e.rowIndex >= m_rows.size() || e.columnIndex >= m_rows[e.rowIndex].size()) continue;
        e.newValue = m_rows[e.rowIndex][e.columnIndex];
        edits.push_back(std::move(e));
    }
    return ApplyEdits(m_dat, m_table->columns, edits);
}

bool DatViewer::SaveChanges()
{
    if (!m_table || !m_onSave || m_decodeState == DecodeState::Decoding) return false;
    if (!CommitInlineEdit()) return false;
    if (!m_editor.CommitPendingEdit()) {
        SetStatus("Not saved: the value in the side panel does not fit its column. Correct it or press Cancel there.", true);
        return false;
    }
    if (!m_importMode && m_modifiedCells.empty()) return true;   // only an import that is not applied
    const std::vector<uint8_t> bytes = BuildSaveBytes();
    DatFile saved = Parse(bytes);
    if (bytes.empty() || !saved.valid) {
        SetStatus("Not saved: " + (m_layoutError.empty() ? std::string("the table could not be rebuilt.") : m_layoutError), true);
        return false;
    }
    std::string why;
    if (!m_onSave(bytes, &why)) {
        SetStatus("Not saved: " + (why.empty() ? std::string("the archive refused the write.") : why) +
                  " Your edits stay in the table; to take them over a new Load, use Export JSON and import that file.", true);
        return false;
    }
    // What the archive holds now is what the next save patches and what Revert goes back to.
    m_dat = std::move(saved);
    m_modifiedCells.clear();
    m_importMode = false;
    SetStatus({}, false);
    return true;
}

void DatViewer::Clear()
{
    FileDialogs::Shared().CloseFor(this);   // its answer was for the table that goes

    // Stop a decode that still runs and wait for it: it writes into this object.
    if (m_decodeFuture.valid()) {
        m_decodeCancel.store(true);
        m_decodeFuture.wait();
        m_decodeFuture = {};
        m_decodeCancel.store(false);
    }
    // The same for a reference scan.
    if (m_findRefsFuture.valid()) {
        m_findRefsCancel.store(true);
        m_findRefsFuture.wait();
    }
    m_findRefsResults.clear();
    m_findRefsModalOpen = false;
    m_findRefsTargetTable.clear();
    m_findRefsTargetRow = -1;
    m_findRefsNextRow = -1;
    m_findRefsCurrent.store(0);
    m_findRefsTotal.store(0);
    m_findRefsCancel.store(false);

    m_decodeState = DecodeState::Idle;
    m_decodeProgress.store(0.0f, std::memory_order_relaxed);
    {
        std::lock_guard lock(m_decodeStatusMutex);
        m_decodeStatus.clear();
    }
    m_dat = DatFile{};
    m_table = nullptr;
    m_tableName.clear();
    m_error.clear();
    m_layoutError.clear();
    SetStatus({}, false);
    m_rows.clear();
    m_modifiedCells.clear();
    m_expandedArrays.clear();
    m_editState.Cancel();
    m_columnWidths.clear();
    m_columnHeaders.clear();
    m_pendingScrollRow = -1;
    m_highlightRow = -1;
    m_highlightTimer = 0.0f;
    m_missingRefQuery.clear();
    m_missingRefSimilar.clear();
    m_sortColumn = -1;
    m_sortAscending = true;
    m_sortedIndices.clear();
    pendingNavPath.clear();
    pendingNavRow = -1;
    m_selectedCell = {};
    m_editor.Close();
    m_loaded = false;

    m_importMode = false;
    m_pendingImport = {};
    m_importFuture = {};   // a file still being read: its task needs nothing of the viewer
    m_importConfirmOpen = false;
    m_importShowLog = false;
    m_pendingImportFormat.clear();
}

void DatViewer::FinalizeAfterDecode()
{
    MeasureColumns();
    RebuildSortOrder();
    m_adoptTableSort = true;
    m_loaded = true;
}

void DatViewer::Render()
{
    if (m_decodeState == DecodeState::Decoding && m_decodeFuture.valid()) {
        if (m_decodeFuture.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
            auto result = m_decodeFuture.get();
            if (result) {
                m_decodeState = DecodeState::Ready;
                FinalizeAfterDecode();
            } else {
                m_decodeState = DecodeState::Error;
                m_error = result.error;
            }
        }
    }

    PollImport();

    if (m_decodeState == DecodeState::Decoding) {
        float pct = m_decodeProgress.load(std::memory_order_relaxed);
        ImGui::ProgressBar(pct, ImVec2(-1, 0));
        {
            std::lock_guard lock(m_decodeStatusMutex);
            ImGui::TextUnformatted(m_decodeStatus.c_str());
        }
        return;
    }

    if (m_decodeState == DecodeState::Error) {
        ImGui::TextColored(ImVec4(1.0f, 0.0f, 0.0f, 1.0f), "Decode error: %s", m_error.c_str());
        return;
    }

    if (!m_dat.valid) {
        ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "Parse error: %s", m_error.c_str());
        return;
    }

    if (m_table) {
        ImGui::Text("Table: %s | %u rows | %zu columns",
                    m_tableName.c_str(),
                    m_dat.rowCount,
                    m_table->columns.size());
    } else {
        ImGui::Text("Table: %s | %u rows | no schema", m_tableName.c_str(), m_dat.rowCount);
    }

    // The next button of the row, on a line of its own when the pane is too narrow for it.
    const auto placeButton = [](const std::string& label) {
        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(label.c_str()).x + 2.0f * ImGui::GetStyle().FramePadding.x)
            ImGui::NewLine();
    };

    if (m_table) {
        const std::string lblExportCsv = IconLabel(m_fa6Available, kIconExport, "Export CSV");
        placeButton(lblExportCsv);
        if (ImGui::Button(lblExportCsv.c_str())) {
            FileDialogs::Shared().Show(
                FileDialogRequest::ForType(FileDialogRequest::Mode::Save, L"csv", L"CSV Files", this,
                                           PathUtils::Utf8ToWide(m_tableName + ".csv")),
                [this](const std::wstring& path) { ExportCSV(PathUtils::WideToUtf8(path)); });
        }

        const std::string lblExportJson = IconLabel(m_fa6Available, kIconExport, "Export JSON");
        placeButton(lblExportJson);
        if (ImGui::Button(lblExportJson.c_str())) {
            FileDialogs::Shared().Show(
                FileDialogRequest::ForType(FileDialogRequest::Mode::Save, L"json", L"JSON Files", this,
                                           PathUtils::Utf8ToWide(m_tableName + ".json")),
                [this](const std::wstring& path) { ExportJSON(PathUtils::WideToUtf8(path)); });
        }

        const bool reading = m_importFuture.valid();
        ImGui::BeginDisabled(reading);
        const std::string lblImportCsv = IconLabel(m_fa6Available, kIconImport, "Import CSV");
        placeButton(lblImportCsv);
        if (ImGui::Button(lblImportCsv.c_str())) {
            FileDialogs::Shared().Show(
                FileDialogRequest::ForType(FileDialogRequest::Mode::Open, L"csv", L"CSV Files", this),
                [this](const std::wstring& path) { StartImport(path, "csv"); });
        }

        const std::string lblImportJson = IconLabel(m_fa6Available, kIconImport, "Import JSON");
        placeButton(lblImportJson);
        if (ImGui::Button(lblImportJson.c_str())) {
            FileDialogs::Shared().Show(
                FileDialogRequest::ForType(FileDialogRequest::Mode::Open, L"json", L"JSON Files", this),
                [this](const std::wstring& path) { StartImport(path, "json"); });
        }
        ImGui::EndDisabled();
        if (reading) {
            placeButton("Reading the file...");
            ImGui::TextDisabled("Reading the file...");
        }

        if (!m_modifiedCells.empty() || m_importMode) {
            const std::string lblSave = IconLabel(m_fa6Available, kIconSave, "Save Changes");
            placeButton(lblSave);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.7f, 0.2f, 1.0f));
            if (ImGui::Button(lblSave.c_str())) SaveChanges();
            ImGui::PopStyleColor();
            ImGui::SameLine();
            if (m_importMode) {
                ImGui::TextColored(ImVec4(0.5f, 0.8f, 1.0f, 1.0f),
                                   "(imported %zu rows - Save to write)", m_rows.size());
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.9f, 0.3f, 1.0f),
                                   "(%zu cells modified)", m_modifiedCells.size());
            }
        }
    }

    if (!m_status.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, m_statusIsError ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                                                             : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", m_status.c_str());
        ImGui::PopStyleColor();
    }
    if (!m_layoutError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
        ImGui::TextWrapped("Columns can show wrong values, and nothing can be saved or imported: %s", m_layoutError.c_str());
        ImGui::PopStyleColor();
    }

    ImGui::Separator();

    if (!m_table) {
        ImGui::TextDisabled("No schema found for '%s' — use the Hex tab to inspect raw bytes.", m_tableName.c_str());
        return;
    }

    // The table (left) and the open side panel always fit into the pane, which does not scroll
    // sideways: a wide panel is drawn narrower (its stored width stays) and leaves the table
    // 200 px as long as it can.
    const float avail = ImGui::GetContentRegionAvail().x;
    const bool  panelOpen = m_editor.IsOpen();
    const float splitterW = 4.0f;
    float tableW = avail;
    float panelW = 0.0f;
    if (panelOpen) {
        const float room = avail - splitterW - 2.0f * ImGui::GetStyle().ItemSpacing.x;
        const float least = (std::min)(CellEditorPanel::kMinWidth, room * 0.6f);
        panelW = (std::min)(m_editor.width, (std::max)(room - 200.0f, least));
        tableW = room - panelW;
    }

    ImGui::BeginChild("##DatTableLeft", ImVec2(tableW, 0), false);
    RenderTable();
    ImGui::EndChild();

    if (panelOpen) {
        ImGui::SameLine();
        ImGui::InvisibleButton("##splitter", ImVec2(splitterW, -1));
        if (ImGui::IsItemActive()) {
            const float delta = ImGui::GetIO().MouseDelta.x;
            if (delta != 0.0f)
                m_editor.width = std::clamp(panelW - delta, CellEditorPanel::kMinWidth, CellEditorPanel::kMaxWidth);
        }
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
        const ImVec2 p0 = ImGui::GetItemRectMin();
        const ImVec2 p1 = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLineV(p0.x + 2.0f, p0.y, p1.y, IM_COL32(100, 100, 100, 255));

        ImGui::SameLine();
        m_editor.Render(panelW);
    }

    if (m_highlightTimer > 0.0f) {
        m_highlightTimer -= ImGui::GetIO().DeltaTime;
        if (m_highlightTimer <= 0.0f) {
            m_highlightRow = -1;
            m_highlightTimer = 0.0f;
        }
    }

    RenderFindReferencesModal();

    RenderImportModal();
}

void DatViewer::RenderTable()
{
    if (!m_table) return;

    const int colCount = static_cast<int>(m_table->columns.size());
    const int totalCols = colCount + 1;   // "Row" comes first

    ImGuiTableFlags flags =
        ImGuiTableFlags_SizingFixedFit |
        ImGuiTableFlags_Borders       |
        ImGuiTableFlags_RowBg         |
        ImGuiTableFlags_Resizable     |
        ImGuiTableFlags_ScrollX       |
        ImGuiTableFlags_ScrollY       |
        ImGuiTableFlags_Sortable;

    // One ImGui table per DAT table: each keeps its own column widths and sort.
    ImGui::PushID(m_tableName.c_str());
    ImVec2 tableSize(0.0f, ImGui::GetContentRegionAvail().y);
    if (!ImGui::BeginTable("##DatTable", totalCols, flags, tableSize)) {
        ImGui::PopID();
        return;
    }

    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn("Row", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultSort, 50.0f);
    for (int c = 0; c < colCount; ++c) {
        ImGui::TableSetupColumn(m_columnHeaders[static_cast<size_t>(c)].c_str(), ImGuiTableColumnFlags_WidthFixed,
                                m_columnWidths[static_cast<size_t>(c)]);
    }
    ImGui::TableHeadersRow();

    if (ImGuiTableSortSpecs* sortSpecs = ImGui::TableGetSortSpecs()) {
        if (sortSpecs->SpecsDirty || m_adoptTableSort) {
            m_adoptTableSort = false;
            if (sortSpecs->SpecsCount > 0) {
                int specCol = sortSpecs->Specs[0].ColumnIndex;
                if (specCol == 0) {
                    m_sortColumn = -1;
                } else {
                    m_sortColumn = specCol - 1;   // the first ImGui column is "Row"
                }
                m_sortAscending = (sortSpecs->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
            } else {
                m_sortColumn = -1;
                m_sortAscending = true;
            }
            RebuildSortOrder();
            sortSpecs->SpecsDirty = false;
        }
    }

    if (m_sortedIndices.size() != m_rows.size())
        RebuildSortOrder();

    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(m_dat.rowCount));

    // The clipper must draw the row to scroll to: SetScrollHereY is called beside it.
    if (m_pendingScrollRow >= 0 && m_pendingScrollRow < static_cast<int>(m_dat.rowCount)) {
        for (size_t di = 0; di < m_sortedIndices.size(); ++di) {
            if (m_sortedIndices[di] == m_pendingScrollRow) {
                clipper.IncludeItemByIndex(static_cast<int>(di));
                break;
            }
        }
    }

    while (clipper.Step()) {
        for (int displayIdx = clipper.DisplayStart; displayIdx < clipper.DisplayEnd; ++displayIdx) {
            int row = (static_cast<size_t>(displayIdx) < m_sortedIndices.size())
                ? m_sortedIndices[static_cast<size_t>(displayIdx)]
                : displayIdx;

            ImGui::TableNextRow();

            // The row a link went to blinks and fades out.
            if (m_highlightRow == row && m_highlightTimer > 0.0f) {
                float t = 3.0f - m_highlightTimer;
                float alpha = (0.3f + 0.2f * sinf(t * 6.0f)) * (m_highlightTimer / 3.0f);
                ImU32 hlColor = ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 0.0f, alpha));
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, hlColor);
            }

            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("%d", row);

            for (int c = 0; c < colCount; ++c) {
                if (!ImGui::TableSetColumnIndex(c + 1))
                    continue;

                const auto& col = m_table->columns[static_cast<size_t>(c)];
                static CellValue nullCell{std::monostate{}};
                bool cellInRange = static_cast<size_t>(c) < m_rows[static_cast<size_t>(row)].size();
                CellValue& cell = cellInRange
                    ? m_rows[static_cast<size_t>(row)][static_cast<size_t>(c)]
                    : nullCell;

                bool isForeignRow = (col.type == ColumnType::ForeignRow) && !col.refTable.empty();
                bool isRow = (col.type == ColumnType::Row);

                bool isEditing = m_editState.IsEditing(row, c);

                if (isEditing) {
                    RenderInlineEdit(row, c, cell, col);
                } else {
                    if (m_modifiedCells.count(CellKey(row, c))) {
                        ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg,
                            ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 0.0f, 0.15f)));
                    }

                    // Clicks are tested against the whole cell, after its content is drawn: an item
                    // test sees only the last widget, for example the closing "]" of an array. The
                    // widgets inside keep their own clicks (links, the array toggle).
                    const ImVec2 cellStartPos = ImGui::GetCursorScreenPos();
                    const float cellAvailW = ImGui::GetContentRegionAvail().x;

                    PathState pathState = PathState::Plain;
                    std::string pathTarget;
                    if (const auto* text = std::get_if<std::string>(&cell))
                        pathState = ClassifyPath(*text, col, pathTarget);

                    if (isForeignRow && std::holds_alternative<int64_t>(cell)) {
                        int64_t rowRef = std::get<int64_t>(cell);
                        if (rowRef >= 0) {
                            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f, 0.8f, 1.0f, 1.0f));
                            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
                            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.4f, 0.8f, 1.0f, 0.15f));
                            char linkId[256];
                            snprintf(linkId, sizeof(linkId), "%lld##fk_%d_%d", (long long)rowRef, row, c);
                            if (ImGui::Selectable(linkId, false, ImGuiSelectableFlags_None))
                                FollowRow(col.refTable, rowRef);
                            ImGui::PopStyleColor(3);

                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("Navigate to %s row %lld", col.refTable.c_str(), (long long)rowRef);
                                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                            }
                        } else {
                            ImGui::TextDisabled("<null>");
                        }
                    } else if (isRow && std::holds_alternative<int64_t>(cell)) {
                        int64_t rowRef = std::get<int64_t>(cell);
                        if (rowRef >= 0) {
                            ImGui::TextColored(ImVec4(0.9f, 0.8f, 0.5f, 1.0f), "%lld", (long long)rowRef);
                        } else {
                            ImGui::TextDisabled("<null>");
                        }
                    } else if (std::holds_alternative<std::monostate>(cell)) {
                        ImGui::TextDisabled("<null>");
                    } else if (std::holds_alternative<std::string>(cell) &&
                               std::get<std::string>(cell) == "null") {
                        ImGui::TextDisabled("null");
                    } else if (pathState != PathState::Plain) {
                        RenderPathCell(pathState, std::get<std::string>(cell), pathTarget, col);
                    } else if (std::holds_alternative<CellArray>(cell)) {
                        RenderCellArray(std::get<CellArray>(cell), col, row, c);
                    } else if (const auto* text = std::get_if<std::string>(&cell)) {
                        ImGui::TextUnformatted(text->c_str());
                    } else {
                        ImGui::TextUnformatted(DisplayText(cell, c).c_str());
                    }

                    const float cellEndY = ImGui::GetCursorScreenPos().y;
                    const float cellRectY1 = (std::max)(cellEndY,
                        cellStartPos.y + ImGui::GetTextLineHeightWithSpacing());
                    const ImVec2 cellRectMin = cellStartPos;
                    const ImVec2 cellRectMax(cellStartPos.x + cellAvailW, cellRectY1);

                    // The rectangle test alone would also answer through a popup or window on top.
                    const bool cellHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)
                        && ImGui::IsMouseHoveringRect(cellRectMin, cellRectMax);

                    char popupId[64];
                    snprintf(popupId, sizeof(popupId), "##cellctx_%d_%d", row, c);
                    if (cellHovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)
                        && !ImGui::IsPopupOpen(popupId))
                    {
                        ImGui::OpenPopup(popupId);
                    }
                    RenderCellContextMenu(row, c, cell, col);

                    // A click selects, also on a row link or an array toggle. Ctrl+Click only
                    // follows a path link (RenderPathCell).
                    if (cellHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)
                        && !ImGui::GetIO().KeyCtrl)
                    {
                        m_selectedCell = { row, c };
                        if (m_editor.IsOpen()) ShowInPanel(row, c);
                    }
                    if (cellHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        BeginEdit(row, c, cell, col);
                    }

                    if (m_selectedCell.row == row && m_selectedCell.col == c) {
                        ImGui::GetWindowDrawList()->AddRect(
                            cellRectMin, cellRectMax,
                            IM_COL32(120, 180, 255, 255),
                            0.0f, 2.0f, ImDrawFlags_StrokeCenter);
                    }
                }
            }

            if (m_pendingScrollRow == row) {
                ImGui::SetScrollHereY(0.5f);
                m_pendingScrollRow = -1;
            }
        }
    }

    clipper.End();
    ImGui::EndTable();
    ImGui::PopID();
}

void DatViewer::SetCell(int row, int col, CellValue value, bool modified)
{
    if (static_cast<size_t>(row) >= m_rows.size()) return;
    if (static_cast<size_t>(col) >= m_rows[static_cast<size_t>(row)].size()) return;
    CellValue& cell = m_rows[static_cast<size_t>(row)][static_cast<size_t>(col)];
    cell = std::move(value);
    if (modified) m_modifiedCells.insert(CellKey(row, col));
    else m_modifiedCells.erase(CellKey(row, col));
    m_editor.OnCellChanged(row, col, cell);
}

// Shows the cell in the side panel, after the panel's question when it holds another cell's edit.
void DatViewer::ShowInPanel(int row, int col)
{
    if (m_editor.IsShowing(row, col)) return;
    if (m_editor.IsOpen() && !m_editor.PromptDirtyConfirm(row, col)) return;
    RebindEditorTo(row, col);
}

void DatViewer::BeginEdit(int row, int col, const CellValue& cell, const ColumnDef& colDef)
{
    if (IsInlineEditable(colDef))
        m_editState.Begin(row, col, CellText::EditText(cell, ShowsHex(colDef)));
    else
        ShowInPanel(row, col);
}

// The field drawn in place of the edited cell. Enter and a click elsewhere take the text.
void DatViewer::RenderInlineEdit(int row, int col, const CellValue& cell, const ColumnDef& colDef)
{
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (colDef.type == ColumnType::Bool) {
        bool value = std::holds_alternative<bool>(cell) && std::get<bool>(cell);
        if (ImGui::Checkbox("##edit", &value)) {
            SetCell(row, col, value, true);
            m_editState.Cancel();
        } else if (escape) {
            m_editState.Cancel();
        }
        return;
    }

    ImGui::SetNextItemWidth(-1);
    // In the first frame, and again when a refused text was left.
    if (!ImGui::IsAnyItemActive())
        ImGui::SetKeyboardFocusHere();
    const bool invalid = m_editState.invalid;
    if (invalid) ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.5f, 0.1f, 0.1f, 0.6f));
    const bool entered = InputTextString("##editcell", m_editState.text,
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if (invalid) ImGui::PopStyleColor();

    if (escape) {
        m_editState.text = m_editState.initial;
        CommitInlineEdit();
    } else if (entered || ImGui::IsItemDeactivated()) {
        CommitInlineEdit();
    }
}

// Ends the inline edit: a changed text becomes the cell's value. False when it is no value of the
// column: the field stays open then.
bool DatViewer::CommitInlineEdit()
{
    if (m_editState.HasChange()) {
        const ColumnDef& colDef = m_table->columns[static_cast<size_t>(m_editState.col)];
        CellValue value;
        if (!CellText::Parse(colDef.type, m_editState.text, value)) {
            m_editState.invalid = true;
            SetStatus("\"" + m_editState.text + "\" does not fit this column: type " + CellText::Expected(colDef.type) +
                      ", or press Esc to keep the old value.", true);
            return false;
        }
        SetCell(m_editState.row, m_editState.col, std::move(value), true);
    }
    if (m_editState.invalid) SetStatus({}, false);
    m_editState.Cancel();
    return true;
}

void DatViewer::MeasureColumns()
{
    if (!m_table) return;
    m_columnWidths.resize(m_table->columns.size());
    m_columnHeaders.resize(m_table->columns.size());
    for (size_t col = 0; col < m_table->columns.size(); ++col) {
        const auto& colDef = m_table->columns[col];

        const std::string name = colDef.name.empty() ? ("Col " + std::to_string(col)) : colDef.name;
        const std::string& headerText = m_columnHeaders[col] = name + "  (" + TypeLabel(colDef) + ")";

        float maxW = ImGui::CalcTextSize(headerText.c_str()).x + 32.0f;

        size_t sampleLimit = std::min(m_rows.size(), static_cast<size_t>(200));
        for (size_t row = 0; row < sampleLimit; ++row) {
            if (col < m_rows[row].size()) {
                std::string text = DisplayText(m_rows[row][col], static_cast<int>(col));
                float w = ImGui::CalcTextSize(text.c_str()).x + 16.0f;
                if (w > maxW) maxW = w;
            }
        }
        m_columnWidths[col] = std::clamp(maxW, 60.0f, 400.0f);
    }
}

void DatViewer::ScrollToRow(int row) {
    if (row >= 0 && row < static_cast<int>(m_dat.rowCount)) {
        m_pendingScrollRow = row;
        m_highlightRow = row;
        m_highlightTimer = 3.0f;
    }
}

void DatViewer::RebuildSortOrder()
{
    if (m_sortColumn < 0 || !m_table || static_cast<size_t>(m_sortColumn) >= m_table->columns.size()) {
        m_sortedIndices.resize(m_rows.size());
        std::iota(m_sortedIndices.begin(), m_sortedIndices.end(), 0);
        if (!m_sortAscending)
            std::reverse(m_sortedIndices.begin(), m_sortedIndices.end());
        return;
    }
    const size_t col = static_cast<size_t>(m_sortColumn);
    m_sortedIndices = DatTableOrder::Sorted(m_rows, col, m_table->columns[col], ShowsHex(m_table->columns[col]), m_sortAscending);
}

void DatViewer::RenderSchemaTab()
{
    if (!m_table) {
        ImGui::TextDisabled("No schema available for %s", m_tableName.c_str());
        return;
    }

    static const ImVec4 colKeyword  = ImVec4(0.88f, 0.42f, 0.46f, 1.0f); // the "type" keyword, red
    static const ImVec4 colTypeName = ImVec4(0.38f, 0.69f, 0.94f, 1.0f); // type names, blue
    static const ImVec4 colRef      = ImVec4(0.90f, 0.75f, 0.48f, 1.0f); // references to other tables, yellow
    static const ImVec4 colPunct    = ImVec4(0.42f, 0.45f, 0.52f, 1.0f); // punctuation, grey
    static const ImVec4 colDimmed   = ImVec4(0.50f, 0.50f, 0.50f, 1.0f); // "(interval)"

    ImGui::TextColored(colKeyword, "type");
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::TextColored(colTypeName, "%s", m_table->name.c_str());
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::TextColored(colPunct, "{");

    ImGui::Indent(16.0f);

    for (const auto& col : m_table->columns) {
        std::string typeStr;
        if (!col.refTable.empty()) {
            typeStr = col.refTable;
        } else {
            switch (col.type) {
            case ColumnType::Bool:       typeStr = "bool";     break;
            case ColumnType::I16:        typeStr = "i16";      break;
            case ColumnType::U16:        typeStr = "u16";      break;
            case ColumnType::I32:        typeStr = "i32";      break;
            case ColumnType::U8:         typeStr = "u8";      break;
            case ColumnType::U32:        typeStr = "u32";      break;
            case ColumnType::F32:        typeStr = "f32";      break;
            case ColumnType::String:     typeStr = "string";   break;
            case ColumnType::Row:        typeStr = "row";      break;
            case ColumnType::ForeignRow: typeStr = "rid";      break;
            case ColumnType::EnumRow:    typeStr = "enumrow";  break;
            default:                     typeStr = "unknown";  break;
            }
        }

        const std::string& fieldName = col.name.empty()
            ? ("_col" + std::to_string(col.index))
            : col.name;
        ImGui::TextUnformatted(fieldName.c_str());
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextColored(colPunct, ":");
        ImGui::SameLine(0.0f, 4.0f);

        if (col.isArray) {
            ImGui::TextColored(colPunct, "array<");
            ImGui::SameLine(0.0f, 0.0f);
            if (!col.refTable.empty())
                ImGui::TextColored(colRef, "%s", typeStr.c_str());
            else
                ImGui::TextColored(colTypeName, "%s", typeStr.c_str());
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::TextColored(colPunct, ">");
        } else {
            if (!col.refTable.empty())
                ImGui::TextColored(colRef, "%s", typeStr.c_str());
            else
                ImGui::TextColored(colTypeName, "%s", typeStr.c_str());
        }

        if (col.isInterval) {
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::TextColored(colDimmed, "(interval)");
        }
    }

    ImGui::Unindent(16.0f);
    ImGui::TextColored(colPunct, "}");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::Text("Row size: %d bytes", m_table->totalRowSize);
    ImGui::Text("Columns: %zu", m_table->columns.size());
}

void DatViewer::CopyCellToClipboard(const CellValue& val, const ColumnDef& colDef)
{
    // "dat:<type>:<value>". An array is "[a,b,c]" without escaping: paste takes only single values.
    std::string out = std::string("dat:") + ClipboardType(colDef.type) + ":";
    const auto* rowRef = std::get_if<int64_t>(&val);
    if (std::holds_alternative<std::monostate>(val) || (rowRef && *rowRef < 0)) {
        out = "dat:null:";
    } else if (const auto* arr = std::get_if<CellArray>(&val)) {
        out = std::string("dat:array<") + ClipboardType(colDef.type) + ">:[";
        for (size_t i = 0; i < arr->items.size(); ++i) {
            if (i > 0) out += ",";
            out += DatExport::CellToString(arr->items[i], &colDef);
        }
        out += "]";
    } else {
        if (colDef.type == ColumnType::ForeignRow) out += "table=" + colDef.refTable + ";row=";
        out += CellText::EditText(val, false);
    }
    ImGui::SetClipboardText(out.c_str());
}

std::string DatViewer::PasteCellFromClipboard(int row, int col, const ColumnDef& colDef)
{
    const char* raw = ImGui::GetClipboardText();
    const std::string s = raw ? raw : "";
    const size_t typeEnd = s.rfind("dat:", 0) == 0 ? s.find(':', 4) : std::string::npos;
    if (typeEnd == std::string::npos) return "the clipboard holds no copied cell";
    const std::string type = s.substr(4, typeEnd - 4);
    std::string payload    = s.substr(typeEnd + 1);

    if (colDef.isArray || type.rfind("array<", 0) == 0) return "arrays cannot be pasted";

    const std::string wanted = ClipboardType(colDef.type);
    CellValue value;
    if (type == "null") {
        // Only a row reference has a null of its own: any other column would save it as 0.
        if (colDef.type != ColumnType::Row && colDef.type != ColumnType::ForeignRow)
            return "this column (" + wanted + ") cannot be empty";
    } else {
        if (type != wanted) return "the copied value (" + type + ") does not fit this column (" + wanted + ")";
        if (colDef.type == ColumnType::ForeignRow) {
            // "table=<name>;row=<n>"
            const size_t rowPos = payload.find(";row=");
            if (payload.rfind("table=", 0) != 0 || rowPos == std::string::npos) return "the copied value is not complete";
            const std::string table = payload.substr(6, rowPos - 6);
            if (!table.empty() && !colDef.refTable.empty() && !SameTable(table, colDef.refTable))
                return "it is a row of " + table + ", this column refers to " + colDef.refTable;
            payload.erase(0, rowPos + 5);
        }
        if (!CellText::Parse(colDef.type, payload, value)) return "\"" + payload + "\" does not fit this column (" + wanted + ")";
    }
    SetCell(row, col, std::move(value), true);
    return {};
}

void DatViewer::ClearCell(int row, int col, const ColumnDef& colDef)
{
    CellValue v;   // Row and ForeignRow: no row
    if (colDef.isArray) {
        v = CellArray{};
    } else {
        switch (colDef.type) {
        case ColumnType::Bool:       v = false; break;
        case ColumnType::I16:        v = int16_t(0); break;
        case ColumnType::U16:        v = uint16_t(0); break;
        case ColumnType::I32: case ColumnType::EnumRow: v = int32_t(0); break;
        case ColumnType::U8:
        case ColumnType::U32:        v = uint32_t(0); break;
        case ColumnType::F32:        v = 0.0f; break;
        case ColumnType::String:     v = std::string{}; break;
        default: break;
        }
    }
    SetCell(row, col, std::move(v), true);
}

void DatViewer::RevertCell(int row, int col)
{
    if (!m_table) return;
    if (static_cast<size_t>(col) >= m_table->columns.size()) return;
    if (static_cast<size_t>(row) >= m_rows.size()) return;

    // Re-decode the value from m_dat: the bytes of the last save (or of the load or the import).
    uint32_t colOff = 0;
    for (size_t k = 0; k < static_cast<size_t>(col); ++k)
        colOff += static_cast<uint32_t>(GetColumnByteSize(m_table->columns[k]));
    SetCell(row, col, DecodeCell(m_dat, static_cast<uint32_t>(row), colOff, m_table->columns[static_cast<size_t>(col)]), false);
}

// The tooltip of a red file reference. Up to three files that start like the path help to see what
// it should have been; the archive is searched for them once per path, when the mouse has rested
// on the cell (a path nothing starts like takes a walk over every file).
void DatViewer::RenderMissingFileRefTooltip(const std::string& s, const ColumnDef& col)
{
    const std::string prefix = FileRefPath::LowerCopy(std::string_view(s).substr(0, 12));
    if (s != m_missingRefQuery && m_ggpkManager &&
        ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_NoSharedDelay)) {
        m_missingRefQuery = s;
        m_missingRefSimilar.clear();
        m_ggpkManager->ForEachFile([&](const std::string& fullPath, int64_t /*fileSize*/, void* /*nodePtr*/) {
            if (FileRefPath::StartsWithNoCase(fullPath, prefix)) m_missingRefSimilar.push_back(fullPath);
            return m_missingRefSimilar.size() < 3;
        });
    }

    ImGui::BeginTooltip();
    ImGui::TextUnformatted("File not found in GGPK");
    ImGui::Text("(schema expects: %s)", (col.refFile.empty() ? col.refFiles.front() : col.refFile).c_str());
    ImGui::Separator();
    ImGui::TextDisabled("Path: %s", s.c_str());
    if (s == m_missingRefQuery) {
        if (m_missingRefSimilar.empty()) {
            ImGui::TextDisabled("No file starts with '%s'.", prefix.c_str());
        } else {
            ImGui::TextDisabled("Files that start with '%s':", prefix.c_str());
            for (const auto& k : m_missingRefSimilar) ImGui::TextDisabled("  %s", k.c_str());
        }
    }
    ImGui::EndTooltip();
}

void DatViewer::RebindEditorTo(int row, int col)
{
    if (!m_table) return;
    if (row < 0 || col < 0) return;
    if (static_cast<size_t>(col) >= m_table->columns.size()) return;
    if (static_cast<size_t>(row) >= m_rows.size()) return;
    if (static_cast<size_t>(col) >= m_rows[static_cast<size_t>(row)].size()) return;

    const ColumnDef& cd = m_table->columns[static_cast<size_t>(col)];
    CellValue v = m_rows[static_cast<size_t>(row)][static_cast<size_t>(col)];

    CellEditorPanel::Mode mode;
    if (cd.isArray) {
        mode = CellEditorPanel::Mode::Array;
    } else if (cd.type == ColumnType::ForeignRow || cd.type == ColumnType::Row) {
        mode = CellEditorPanel::Mode::ForeignRow;
    } else if (cd.type == ColumnType::String &&
               (!cd.refFile.empty() || !cd.refFiles.empty())) {
        mode = CellEditorPanel::Mode::FileRef;
    } else {
        mode = CellEditorPanel::Mode::Primitive;
    }
    m_editor.Open(row, col, mode, v, cd);
}

void DatViewer::RenderCellContextMenu(int row, int col, const CellValue& val,
                                       const ColumnDef& colDef)
{
    char popupId[64];
    snprintf(popupId, sizeof(popupId), "##cellctx_%d_%d", row, col);

    if (!ImGui::BeginPopupContextItem(popupId)) return;

    if (ImGui::MenuItem(IconLabel(m_fa6Available, kIconEdit, "Edit").c_str())) {
        BeginEdit(row, col, val, colDef);
    }

    if (ImGui::MenuItem(IconLabel(m_fa6Available, kIconCopy, "Copy value").c_str())) {
        CopyCellToClipboard(val, colDef);
    }

    const char* cb = ImGui::GetClipboardText();
    const bool pastable = cb && std::string(cb).rfind("dat:", 0) == 0;
    if (ImGui::MenuItem(IconLabel(m_fa6Available, kIconPaste, "Paste value").c_str(),
                        nullptr, false, pastable)) {
        const std::string why = PasteCellFromClipboard(row, col, colDef);
        SetStatus(why.empty() ? why : "Not pasted: " + why + ".", true);
    }

    // Everything but a single value of an unknown type.
    if (ImGui::MenuItem(IconLabel(m_fa6Available, kIconClear, "Clear").c_str(),
                        nullptr, false, colDef.isArray || colDef.type != ColumnType::Array)) {
        ClearCell(row, col, colDef);
    }

    ImGui::Separator();

    // A row reference with a known table, or a text that names a file.
    const auto* rowRef = std::get_if<int64_t>(&val);
    const auto* text = std::get_if<std::string>(&val);
    std::string target;
    const bool canNav = (colDef.type == ColumnType::ForeignRow && rowRef && *rowRef >= 0 && !colDef.refTable.empty())
                     || (text && ResolveFileRef(*text, colDef, target));
    if (ImGui::MenuItem(IconLabel(m_fa6Available, kIconNavigate, "Navigate to...").c_str(),
                        nullptr, false, canNav)) {
        if (rowRef) {
            FollowRow(colDef.refTable, *rowRef);
        } else {
            pendingNavPath = target;
            pendingNavRow  = -1;
        }
    }

    ImGui::Separator();

    const bool modified = m_modifiedCells.count(CellKey(row, col)) > 0;
    if (ImGui::MenuItem(IconLabel(m_fa6Available, kIconRevert, "Revert cell").c_str(),
                        nullptr, false, modified)) {
        RevertCell(row, col);
    }

    ImGui::Separator();

    if (ImGui::MenuItem(IconLabel(m_fa6Available, kIconRowJson, "Copy row as JSON").c_str())) {
        CopyRowAsJson(row);
    }

    if (ImGui::MenuItem(IconLabel(m_fa6Available, kIconFindRef, "Find all references to this row").c_str())) {
        OpenFindReferencesModal(row);
    }

    ImGui::EndPopup();
}

// The row as Export JSON (DatExport.cpp) writes it: keep the two alike.
void DatViewer::CopyRowAsJson(int row)
{
    if (!m_table) return;
    if (row < 0 || static_cast<size_t>(row) >= m_rows.size()) return;

    nlohmann::ordered_json obj;
    obj["_rid"] = row;

    const auto& r = m_rows[static_cast<size_t>(row)];
    const std::vector<uint32_t> offsets = ColumnOffsets(m_table->columns);
    for (size_t c = 0; c < m_table->columns.size(); ++c) {
        const auto& cd = m_table->columns[c];
        const std::string name = ColumnLabel(cd);
        const bool isHash = cd.isHash;

        if (c >= r.size()) { obj[name] = nullptr; continue; }
        const auto& v = r[c];

        // DecodeCell gives only the first half of an interval; the second comes from the raw bytes.
        if (cd.isInterval && !cd.isArray) {
            obj[name] = DatExport::CellValueToJson(v, isHash);
            obj[name + "_range"] = DatExport::CellValueToJson(
                DecodeIntervalSecond(m_dat, static_cast<uint32_t>(row), offsets[c], cd), isHash);
            continue;
        }

        if (std::holds_alternative<CellArray>(v)) {
            nlohmann::ordered_json jArr = nlohmann::ordered_json::array();
            for (const auto& item : std::get<CellArray>(v).items)
                jArr.push_back(DatExport::CellValueToJson(item, isHash));
            obj[name] = jArr;
        } else {
            obj[name] = DatExport::CellValueToJson(v, isHash);
        }
    }

    // A text that is no valid UTF-8 (an import from an older version) must not throw here.
    const std::string text = obj.dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace);
    ImGui::SetClipboardText(text.c_str());
}

void DatViewer::OpenFindReferencesModal(int row)
{
    if (!m_schema || !m_ggpkManager || row < 0 || m_tableName.empty())
        return;

    // The table stays clickable beside the window, so a scan may still run. It fills m_findRefsResults
    // and ends with the file it is reading: the next one starts after that, nothing waits for it here.
    m_findRefsModalOpen = true;
    m_findRefsNextRow = row;
    if (IsReferenceScanRunning()) m_findRefsCancel.store(true);
}

void DatViewer::StartReferenceScan(int row)
{
    m_findRefsTargetRow = row;
    m_findRefsTargetTable = m_tableName;
    m_findRefsResults.clear();
    m_findRefsCancel = false;
    m_findRefsCurrent = 0;
    m_findRefsTotal = 0;

    m_findRefsFuture = std::async(std::launch::async,
        [this, mgr = m_ggpkManager, schema = m_schema, table = m_tableName, target = static_cast<uint32_t>(row)]() {
        auto res = FindReferencesToRow(
            mgr, schema, table, target,
            [this](size_t cur, size_t total) {
                m_findRefsCurrent.store(cur);
                m_findRefsTotal.store(total);
            },
            [this]() { return m_findRefsCancel.load(); });
        m_findRefsResults = std::move(res);
    });
}

void DatViewer::RenderFindReferencesModal()
{
    if (!m_findRefsModalOpen)
        return;
    if (m_findRefsNextRow >= 0 && !IsReferenceScanRunning())
        StartReferenceScan(std::exchange(m_findRefsNextRow, -1));

    bool stayOpen = true;
    if (BeginDialogWindow("Find references", &stayOpen, 44.0f, 31.0f)) {
        const bool done = m_findRefsFuture.valid() &&
                          m_findRefsFuture.wait_for(std::chrono::seconds(0))
                              == std::future_status::ready;

        ImGui::Text("Target: %s.datc64  |  row %d",
                    m_findRefsTargetTable.c_str(), m_findRefsTargetRow);
        ImGui::Separator();

        if (!done) {
            size_t cur = m_findRefsCurrent.load();
            size_t total = m_findRefsTotal.load();
            float frac = total > 0
                ? static_cast<float>(cur) / static_cast<float>(total)
                : 0.0f;
            ImGui::ProgressBar(frac, ImVec2(-1, 0));
            ImGui::Text("Scanning %zu / %zu files...", cur, total);
            if (ImGui::Button("Cancel")) CancelReferenceScan();
        } else {
            ImGui::Text("Found %zu references", m_findRefsResults.size());
            ImGui::BeginChild("##refs", ImVec2(0, -40), true);
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(m_findRefsResults.size()));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const auto& r = m_findRefsResults[static_cast<size_t>(i)];
                    char line[512];
                    snprintf(line, sizeof(line),
                             "%s.datc64  |  %s  |  row %u  |  %s",
                             r.table.c_str(), r.column.c_str(),
                             r.row, r.preview.c_str());
                    ImGui::PushID(i);
                    if (ImGui::Selectable(line)) {
                        FollowRow(r.table, r.row, r.path);
                        m_findRefsModalOpen = false;
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndChild();

            const std::string lblCloseRef = IconLabel(m_fa6Available, kIconClose, "Close");
            if (ImGui::Button(lblCloseRef.c_str())) m_findRefsModalOpen = false;
            ImGui::SameLine();
            const std::string lblCopyAll = IconLabel(m_fa6Available, kIconCopy, "Copy all");
            if (ImGui::Button(lblCopyAll.c_str()) && !m_findRefsResults.empty()) {
                std::string all;
                all.reserve(m_findRefsResults.size() * 64);
                for (const auto& r : m_findRefsResults) {
                    all += r.table + ".datc64\t" + r.column + "\t"
                         + std::to_string(r.row) + "\t" + r.preview + "\n";
                }
                ImGui::SetClipboardText(all.c_str());
            }
        }

        EndDialogWindow();
    }

    if (!stayOpen) {
        m_findRefsModalOpen = false;
        CancelReferenceScan();
    }
}

// Reads the chosen file off the drawing thread (a large table takes up to a second);
// PollImport opens the preview.
void DatViewer::StartImport(const std::filesystem::path& path, const char* format) {
    m_pendingImportFormat = format;
    auto read = [path, table = m_table, isCsv = m_pendingImportFormat == "csv"]() {
        return isCsv ? DatImporter::ImportCSV(path, *table) : DatImporter::ImportJSON(path, *table);
    };
    if (m_taskRunner) {
        m_importFuture = m_taskRunner->Submit<ImportResult>(
            [read](const std::atomic<bool>& /*stop*/) { return Result<ImportResult>::Ok(read()); });
    } else {
        OfferImport(read());
    }
}

void DatViewer::PollImport() {
    if (!m_importFuture.valid() ||
        m_importFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    Result<ImportResult> read = m_importFuture.get();
    if (!read) read.value.errors.push_back(read.error);
    OfferImport(std::move(read.value));
}

// Opens the preview of what was read.
void DatViewer::OfferImport(ImportResult result) {
    if (!m_layoutError.empty()) {
        result.errors.push_back(m_layoutError);
        result.valid = false;
    }
    m_pendingImport = std::move(result);
    m_importConfirmOpen = true;
    m_importShowLog = false;
    SetStatus({}, false);
}

void DatViewer::RenderImportModal() {
    if (!m_importConfirmOpen) return;

    bool stayOpen = true;
    if (BeginDialogWindow("Import preview", &stayOpen, 38.0f, 28.0f)) {
        ImGui::Text("Format: %s  |  File analyzed", m_pendingImportFormat.c_str());
        ImGui::Separator();

        if (!m_pendingImport.errors.empty()) {
            ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1),
                               "Import FAILED (%zu structural errors)",
                               m_pendingImport.errors.size());
            ImGui::Separator();
            ImGui::BeginChild("##errs", ImVec2(0, -40), true);
            for (const auto& e : m_pendingImport.errors) {
                ImGui::TextWrapped("- %s", e.c_str());
            }
            ImGui::EndChild();
            if (ImGui::Button("OK")) {
                m_pendingImport = {};
                m_importConfirmOpen = false;
            }
        } else {
            int currentRows = static_cast<int>(m_rows.size());
            int newRows = static_cast<int>(m_pendingImport.rows.size());
            int delta = newRows - currentRows;

            ImGui::Text("Current: %d rows", currentRows);
            ImGui::Text("Importing: %d rows (%+d)", newRows, delta);
            ImGui::Text("Warnings: %zu", m_pendingImport.warningCount);
            if (m_pendingImport.warningCount > m_pendingImport.warnings.size()) {
                ImGui::SameLine();
                ImGui::TextDisabled("(the log holds the first %zu)", m_pendingImport.warnings.size());
            }

            if (!m_modifiedCells.empty()) {
                ImGui::TextColored(ImVec4(1, 0.8f, 0.3f, 1),
                                   "WARNING: %zu pending manual edits will be replaced!",
                                   m_modifiedCells.size());
            }

            ImGui::Separator();

            if (!m_pendingImport.warnings.empty()) {
                if (ImGui::Checkbox("Show warning log", &m_importShowLog)) {
                }
                if (m_importShowLog) {
                    ImGui::BeginChild("##warns", ImVec2(0, -40), true);
                    for (const auto& w : m_pendingImport.warnings) {
                        ImGui::TextWrapped("- %s", w.c_str());
                    }
                    ImGui::EndChild();
                }
            } else {
                ImGui::Dummy(ImVec2(0, 0));
                // Keeps the buttons at the bottom, as the log does.
                ImGui::BeginChild("##spacer", ImVec2(0, -40), false);
                ImGui::TextDisabled("(no warnings)");
                ImGui::EndChild();
            }

            const std::string lblImpApply = IconLabel(m_fa6Available, kIconOk, "Apply");
            if (ImGui::Button(lblImpApply.c_str()) && ApplyPendingImport()) {
                m_importConfirmOpen = false;
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                m_pendingImport = {};
                m_importConfirmOpen = false;
            }
        }

        EndDialogWindow();
    }

    if (!stayOpen) {
        m_pendingImport = {};
        m_importConfirmOpen = false;
    }
}

// The imported rows become the open table: its bytes and the rows shown are those Save writes.
// False: the import was refused; the preview shows why.
bool DatViewer::ApplyPendingImport() {
    if (!m_pendingImport.valid || !m_table) return true;

    Result<std::vector<uint8_t>> built = BuildImportedFile(m_dat, *m_table, m_pendingImport);
    DatFile imported = Parse(std::move(built.value));
    if (!built || !imported.valid) {
        m_pendingImport.errors.push_back(built ? imported.error : built.error);
        m_pendingImport.valid = false;
        return false;
    }
    m_dat = std::move(imported);
    m_rows = DatExport::DecodeRows(m_dat, *m_table);

    m_importMode = true;
    m_editState.Cancel();
    m_modifiedCells.clear();
    m_sortedIndices.clear();
    m_expandedArrays.clear();
    m_selectedCell = {};
    m_editor.Close();
    m_pendingScrollRow = -1;
    m_highlightRow = -1;
    m_highlightTimer = 0.0f;

    m_pendingImport = {};

    RebuildSortOrder();
    return true;
}

} // namespace GGPKExp
