#pragma once
#include "IViewer.h"
#include "CellEditorPanel.h"
#include "../core/DatParser.h"
#include "../core/DatSchema.h"
#include "../core/DatSearcher.h"
#include "../core/DatImporter.h"
#include "../core/AsyncTaskRunner.h"
#include "../core/Result.h"
#include <string>
#include <vector>
#include <set>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <future>
#include <atomic>
#include <unordered_map>

namespace GGPKExp { class GGPKManager; }

namespace GGPKExp {

// The field that edits a cell in the table itself.
struct CellEditState {
    int row = -1;
    int col = -1;
    std::string text;
    std::string initial;    // the text the field opened with: leaving it unchanged is no edit
    bool invalid = false;   // `text` was refused: the field stays open, framed red
    bool active = false;

    void Begin(int r, int c, std::string value) {
        row = r; col = c; active = true; invalid = false;
        initial = value;
        text = std::move(value);
    }
    void Cancel() { *this = {}; }
    bool HasChange() const { return active && text != initial; }
    bool IsEditing(int r, int c) const { return active && row == r && col == c; }
};

enum class DecodeState { Idle, Decoding, Ready, Error };

class DatViewer : public IViewer {
public:
    DatViewer() { m_editor.SetOwner(this); }

    void SetSchema(DatSchema* schema) { m_schema = schema; }
    void SetTaskRunner(AsyncTaskRunner* runner) { m_taskRunner = runner; }
    void SetGGPKManager(GGPKManager* mgr) { m_ggpkManager = mgr; }

    // Read-only accessors used by the editors of the side panel.
    DatSchema*   GetSchema() const       { return m_schema; }
    GGPKManager* GetGGPKManager() const  { return m_ggpkManager; }
    const std::string& GetTableName() const { return m_tableName; }
    const SchemaTable* GetTable() const  { return m_table; }
    const std::vector<std::vector<CellValue>>& GetRows() const { return m_rows; }
    // A column whose integers are shown as hex (the exports' rule: "hash" in its name).
    static bool ShowsHex(const ColumnDef& col);
    // "string", "array<Mods>", "i32 interval": the type as the table's headers show it.
    static std::string TypeLabel(const ColumnDef& col);

    // Writes the table's new bytes into the archive; false with the reason in *error.
    using SaveCallback = std::function<bool(const std::vector<uint8_t>& bytes, std::string* error)>;
    void SetOnSave(SaveCallback cb) { m_onSave = std::move(cb); }
    // Saves the edited cells or the applied import, a value still being typed included.
    // False when nothing was written: every edit stays, and the line under the toolbar says why.
    bool SaveChanges();
    // Whether the host's font atlas has the FontAwesome 6 glyphs; without them buttons show text.
    void SetFA6Available(bool available) { m_fa6Available = available; }
    bool IsFA6Available() const { return m_fa6Available; }

    // CellEditorPanel::width: the plugin sets it from its settings and reads it back to save them.
    void SetDatEditorPanelWidth(float w) { m_editor.width = w; }
    float GetDatEditorPanelWidth() const { return m_editor.width; }
    void LoadData(std::vector<uint8_t> data, const std::string& path) override;
    void Clear() override;
    void Render() override;
    void RenderSchemaTab();
    // Unsaved cell edits, a value typed in the table or in the side panel, an applied, previewed or
    // still read import: reloading the table would lose them.
    bool HasPendingEdits() const {
        return !m_modifiedCells.empty() || m_importMode || m_importConfirmOpen || m_importFuture.valid()
            || m_editState.HasChange() || m_editor.HasUnappliedEdit();
    }
    // Asks a running Find references scan to stop; what it found so far is shown.
    void CancelReferenceScan() {
        m_findRefsNextRow = -1;
        m_findRefsCancel.store(true);
    }
    // A Find references scan is reading the archive (Clear cancels it and waits for it).
    bool IsReferenceScanRunning() const {
        return m_findRefsFuture.valid()
            && m_findRefsFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
    }

    // Another file to open (and the row to go to, -1: none): set by a click, taken by ContentPanel.
    std::string pendingNavPath;
    int pendingNavRow = -1;
    void ScrollToRow(int row);
    // Goes to a row of `table`: scrolls when it is the open one, asks ContentPanel otherwise
    // (for the file `path` when it is known).
    void FollowRow(const std::string& table, int64_t row, const std::string& path = {});

    bool HasPendingNavigation() const override { return !pendingNavPath.empty(); }
    std::string TakePendingNavigation() override {
        std::string p = std::move(pendingNavPath);
        pendingNavPath.clear();
        return p;
    }
    int TakePendingNavRow() override {
        int r = pendingNavRow;
        pendingNavRow = -1;
        return r;
    }

    // For CellEditorPanel.
    void ApplyCellEdit(int row, int col, const CellValue& v) { SetCell(row, col, v, true); }
    CellValue GetCellValue(int row, int col) const {
        if (static_cast<size_t>(row) >= m_rows.size()) return std::monostate{};
        if (static_cast<size_t>(col) >= m_rows[static_cast<size_t>(row)].size()) return std::monostate{};
        return m_rows[static_cast<size_t>(row)][static_cast<size_t>(col)];
    }
    // Shows the cell in the side panel with the editor its column needs, dropping what the panel held.
    void RebindEditorTo(int row, int col);

    // The archive file a cell of `col` names, also when the column stores its paths without the
    // extension. False (and `path` untouched) when there is none.
    bool ResolveFileRef(const std::string& value, const ColumnDef& col, std::string& path) const;
    // `path` as column `col` stores it: without its extension when the column's other values have none.
    std::string StoredFileRef(const std::string& path, int col) const;

private:
    // Owned by GGPKExplorer, which keeps every schema it loaded: m_table stays valid when
    // SetSchema brings a newer one.
    DatSchema* m_schema = nullptr;
    AsyncTaskRunner* m_taskRunner = nullptr;   // owned by GGPKExplorer
    bool m_fa6Available = false;
    SaveCallback m_onSave;
    // The bytes the archive holds (or an applied import): saves patch them, Revert reads them.
    DatFile m_dat;
    const SchemaTable* m_table = nullptr;
    std::string m_tableName;
    std::vector<std::vector<CellValue>> m_rows;
    std::set<uint64_t> m_modifiedCells;   // CellKey of every unsaved edit
    static uint64_t CellKey(int row, int col) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(row)) << 32) | static_cast<uint32_t>(col);
    }
    // The one place that changes a cell; `modified` false = back to the saved value.
    void SetCell(int row, int col, CellValue value, bool modified);

    // What a schema row and a file row weigh when they differ (a game patch changed the table and
    // the definitions are older): "" when they match. Nothing can be saved or imported then.
    std::string m_layoutError;

    // The last export, import, save or paste, shown under the toolbar until the next one.
    std::string m_status;
    bool m_statusIsError = false;
    void SetStatus(std::string text, bool isError) { m_status = std::move(text); m_statusIsError = isError; }

    std::vector<uint8_t> BuildSaveBytes() const;

    CellEditState m_editState;
    // Per column of m_table, built when a table is decoded.
    std::vector<float> m_columnWidths;
    std::vector<std::string> m_columnHeaders;
    int m_pendingScrollRow = -1;

    int m_sortColumn = -1;         // -1 = by row index
    bool m_sortAscending = true;
    std::vector<int> m_sortedIndices; // maps display row -> original row index
    void RebuildSortOrder();
    // A table was just loaded or replaced: take the sort its ImGui table remembers.
    bool m_adoptTableSort = false;

    // Row highlight (blink for 3 seconds after navigation)
    int m_highlightRow = -1;
    float m_highlightTimer = 0.0f;

    // While m_decodeState is Decoding a worker reads m_dat and m_table and fills m_rows: until
    // m_decodeFuture is ready nothing else may change them or read m_rows (Clear stops it and waits).
    DecodeState m_decodeState = DecodeState::Idle;
    std::atomic<float> m_decodeProgress{0.0f};
    std::string m_decodeStatus;
    std::mutex m_decodeStatusMutex;    // guards m_decodeStatus
    std::future<Result<void>> m_decodeFuture;
    std::atomic<bool> m_decodeCancel{false};    // the table is being closed: stop decoding it

    // Array cells drawn with all their elements, by CellKey.
    std::unordered_map<uint64_t, bool> m_expandedArrays;

    struct SelectedCell { int row = -1; int col = -1; };
    SelectedCell m_selectedCell;

    CellEditorPanel m_editor;

    void RenderTable();
    void RenderInlineEdit(int row, int col, const CellValue& cell, const ColumnDef& colDef);
    bool CommitInlineEdit();
    void ShowInPanel(int row, int col);
    void BeginEdit(int row, int col, const CellValue& cell, const ColumnDef& colDef);
    void DecodeAllRows();
    void FinalizeAfterDecode();
    void MeasureColumns();
    std::string DisplayText(const CellValue& val, int col) const;
    // A string cell that names an archive file: a link, a red warning, or neither.
    enum class PathState { Plain, Link, Missing };
    PathState ClassifyPath(const std::string& value, const ColumnDef& col, std::string& target) const;
    void RenderPathCell(PathState state, const std::string& value, const std::string& target, const ColumnDef& col);
    void RenderCellArray(const CellArray& arr, const ColumnDef& col, int row, int cIdx);
    void RenderArrayItem(const CellValue& item, const ColumnDef& col, int row, int cIdx, int itemIdx);
    void ExportCSV(const std::string& path);
    void ExportJSON(const std::string& path);
    void ReportExport(bool written, const std::string& path);

    void RenderCellContextMenu(int row, int col, const CellValue& val, const ColumnDef& colDef);
    void CopyCellToClipboard(const CellValue& val, const ColumnDef& colDef);
    // "" when the clipboard's value was pasted, else why it was not.
    std::string PasteCellFromClipboard(int row, int col, const ColumnDef& colDef);
    void ClearCell(int row, int col, const ColumnDef& colDef);
    void RevertCell(int row, int col);
    void CopyRowAsJson(int row);
    void OpenFindReferencesModal(int row);
    void StartReferenceScan(int row);
    void RenderFindReferencesModal();

    // The tooltip of a red file reference: the path and up to three files that start like it.
    void RenderMissingFileRefTooltip(const std::string& s, const ColumnDef& col);
    std::string m_missingRefQuery;                 // the path m_missingRefSimilar was found for
    std::vector<std::string> m_missingRefSimilar;

    GGPKManager* m_ggpkManager = nullptr;  // owned by GGPKExplorer

    // "Find references": a worker (m_findRefsFuture) scans the archive and writes m_findRefsResults,
    // which the drawing thread reads only once the future is ready.
    bool m_findRefsModalOpen = false;
    std::vector<GGPKExp::RowReference> m_findRefsResults;
    std::atomic<bool> m_findRefsCancel{false};
    std::atomic<size_t> m_findRefsCurrent{0};
    std::atomic<size_t> m_findRefsTotal{0};
    std::future<void> m_findRefsFuture;
    int m_findRefsTargetRow = -1;
    int m_findRefsNextRow = -1;   // asked for while a scan ran: it starts when that one has stopped
    std::string m_findRefsTargetTable;

    bool m_importMode = false;                  // an import was applied and not saved yet
    bool m_importConfirmOpen = false;           // the "Import preview" window
    std::future<Result<ImportResult>> m_importFuture;   // the file being read, if any
    ImportResult m_pendingImport;               // shown in the preview, not applied yet
    std::string m_pendingImportFormat;          // "csv" or "json"
    bool m_importShowLog = false;               // the preview lists the warnings

    void StartImport(const std::filesystem::path& path, const char* format);
    void PollImport();
    void OfferImport(ImportResult result);
    void RenderImportModal();
    bool ApplyPendingImport();
};

} // namespace GGPKExp
