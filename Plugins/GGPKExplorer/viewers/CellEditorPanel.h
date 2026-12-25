#pragma once
#include "../core/DatParser.h"
#include "../core/DatSchema.h"
#include "editors/GgpkTreePicker.h"
#include <atomic>
#include <future>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace GGPKExp {

class DatViewer;

// The cell editor on the right side of DatViewer. A value typed here stays in the panel's buffer
// until Apply writes it into the table; choosing another cell before that asks first
// (PromptDirtyConfirm). Drawing thread only; two workers read the archive for it: the target
// table's rows (BindTarget) and the file list (ArchiveFileList).
class CellEditorPanel {
public:
    enum class Mode { Closed, Primitive, Array, ForeignRow, FileRef };

    void SetOwner(DatViewer* owner) { m_owner = owner; }
    bool IsOpen() const { return m_mode != Mode::Closed; }
    bool IsShowing(int row, int col) const { return IsOpen() && m_row == row && m_col == col; }
    void Open(int row, int col, Mode mode, const CellValue& initial, const ColumnDef& colDef);
    void Close();

    void Render(float availWidth);

    // The width the user chose (stored in the plugin's settings); a narrow pane draws it narrower.
    // GGPKExplorer::ReadSettings clamps to the same two limits.
    float width = 400.0f;
    static constexpr float kMinWidth = 300.0f;
    static constexpr float kMaxWidth = 800.0f;

    // True when the panel may show another cell at once. False when it holds an unapplied value: it
    // then asks (apply / discard / stay) and itself moves to the new cell when the user agrees.
    bool PromptDirtyConfirm(int newRow, int newCol);

    // The table changed a cell (inline edit, paste, clear, revert): an unchanged panel that shows
    // it takes the new value, so Apply cannot write the old one back. A typed value stays.
    void OnCellChanged(int row, int col, const CellValue& value);

    // A value typed here and not applied yet.
    bool HasUnappliedEdit() const { return m_dirty; }
    // Applies that value, if there is one. False when the typed text is no value of the column.
    bool CommitPendingEdit();

private:
    DatViewer* m_owner = nullptr;
    Mode m_mode = Mode::Closed;
    int m_row = -1;
    int m_col = -1;
    const ColumnDef* m_colDef = nullptr;

    CellValue m_buffer;
    bool m_dirty = false;

    // The text of the number field (integers, floats, row numbers). It is kept as typed while it
    // is no value of the column: the field is red then, and Apply waits.
    std::string m_valueText;
    bool m_valueTextValid = true;

    // The array editor: the texts typed into its number fields that are no value of the column, by
    // element (m_valueTextValid is false while there is one), and what the element held when its
    // field was entered.
    std::map<size_t, std::string> m_refusedElements;
    CellValue m_elementBefore;
    void RenderElementText(size_t index, CellValue& item, bool hex);
    void RemoveElement(CellArray& arr, size_t index);

    // Takes `value` as the unchanged content of the panel.
    void LoadBuffer(const CellValue& value);
    // The number field over m_valueText; true when m_buffer took a new value.
    bool RenderValueText(const char* label);
    bool CanApply() const { return m_dirty && m_valueTextValid; }

    // The question about an unapplied value, and the cell it is about to move to
    bool m_switchConfirmOpen = false;
    int m_pendingSwitchRow = -1;
    int m_pendingSwitchCol = -1;

    // Each in its own file: editors/PrimitiveEditor.cpp, ArrayEditor.cpp, ForeignRowEditor.cpp,
    // FileRefEditor.cpp.
    void RenderPrimitive();
    void RenderArray();
    void RenderForeignRow();
    void RenderFileRef();

    void Apply();
    void Cancel();

    // Row reference editor: the rows of the target table, loaded on a worker when the panel first
    // shows a column of that table (m_targetName). A reference into the open table lists the
    // viewer's own rows instead (m_targetIsOwnTable), unsaved edits included.
    std::future<std::pair<std::vector<std::vector<CellValue>>, const SchemaTable*>> m_targetLoadFuture;
    std::atomic<bool> m_targetCancel{false};
    std::vector<std::vector<CellValue>> m_targetRows;
    const SchemaTable* m_targetTable = nullptr;
    bool m_targetLoading = false;
    bool m_targetIsOwnTable = false;
    std::string m_targetName;
    std::string m_targetSearchQuery;
    // The rows whose label holds m_targetSearchQuery, for the query they were built for.
    std::vector<int> m_targetFiltered;
    std::string m_targetFilterKey;

    void BindTarget(const std::string& table);
    void DropTarget();

    // File reference editor. The path is m_buffer itself; m_fileRefBound is false when the panel
    // shows another value than the one looked up.
    ArchiveFileList m_fileRefFiles;            // the archive's files the column can name
    ArchivePathSearch m_fileRefCompletions;
    double m_fileRefLastTypeTime = 0.0;
    std::string m_fileRefTarget;               // the archive file the value names, "" when none
    bool m_fileRefBound = false;
    bool m_fileRefNeedsRescan = false;
    GgpkTreePicker m_fileRefPicker;

    void SetFileRef(const std::string& path);
};

} // namespace GGPKExp
