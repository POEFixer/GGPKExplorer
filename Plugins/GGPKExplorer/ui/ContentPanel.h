#pragma once
#include <d3d11.h>
#include "../core/FileTypeDetector.h"
#include "../core/GGPKManager.h"
#include "../core/DatSchema.h"
#include "../core/GGPKExplorerSettings.h"
#include "../viewers/IViewer.h"
#include "../viewers/PropertiesViewer.h"
#include <functional>
#include <string>
#include <vector>
#include <cstdint>
#include <unordered_map>
#include <memory>

namespace GGPKExp {

class AsyncTaskRunner;
class HexViewer;
class TextViewer;
class ImageViewer;
class DatViewer;
class AudioViewer;
class TerrainViewer;
class MtpViewer;
class MatTableViewer;
class MeshViewer;
class PsgViewer;

class ContentPanel {
public:
    void SetManager(GGPKManager* mgr) { m_manager = mgr; }
    void SetD3DDevice(ID3D11Device* device);
    void SetDatSchema(DatSchema* schema);
    // Handed on to the viewers that hold it. nullptr before the runner is destroyed (the plugin
    // is turned off): a table then decodes on the drawing thread, a skill tree reports it.
    void SetTaskRunner(AsyncTaskRunner* runner);
    /// Whether the host's fonts have the FontAwesome 6 icons (the DAT viewer's buttons).
    void SetFA6Available(bool available);

    /// The width of the DAT viewer's cell editor, saved in config/settings.json.
    void  SetDatEditorPanelWidth(float w);
    float GetDatEditorPanelWidth() const;

    /// Shows another file, or nothing. Unsaved edits are dropped: ask first (HasUnsavedEdits).
    void LoadFile(const std::string& path, const std::string& name,
                  int64_t size, FileType type, void* nodePtr);
    void Clear();
    void Render();

    /// The file shown ("" for none).
    const std::string& ShownPath() const { return m_currentPath; }
    /// It could not be read or shown.
    bool LoadFailed() const { return !m_loadError.empty(); }
    /// Edits of the shown file that are not in the archive: text, table cells, an import.
    bool HasUnsavedEdits() const;
    /// Writes them. On failure they stay, and the viewer says why.
    bool SaveEdits();
    /// The last save of the shown text was refused and its edits are still there.
    bool TextSaveRefused() const;
    /// The shown file was written by something else (Replace): its new bytes, the same tab and place.
    void ReloadShown();

    /// A save here wrote the shown file: its path and new size.
    using WrittenCallback = std::function<void(const std::string& path, int64_t size)>;
    void SetOnWritten(WrittenCallback cb) { m_onWritten = std::move(cb); }
    /// The archive refused a save: its reason.
    using SaveFailedCallback = std::function<void(const std::string& reason)>;
    void SetOnSaveFailed(SaveFailedCallback cb) { m_onSaveFailed = std::move(cb); }
    using LogCallback = std::function<void(const char* category, const std::string& message)>;
    void SetLogCallback(LogCallback cb) { m_log = std::move(cb); }

    // The DAT viewer's Find references scan is reading the archive (Clear stops it).
    bool IsDatReferenceScanRunning() const;
    void CancelDatReferenceScan();
    /// The text editor had the keyboard in the last frame.
    bool EditorFocused() const { return m_editorFocused; }
    /// A link of the shown file leads nowhere (the text view says so at the link).
    void ShowLinkNotFound(const std::string& path);

    void ScrollToLine(int line);
    void ScrollToRow(int row);

    /// A link the user followed in the shown file: a path in a text, or a table and its row (-1 for
    /// none). Render sets it, GGPKExplorer takes it.
    std::string pendingNavigatePath;
    int pendingNavigateRow = -1;

    // Settings of the model view and the skill tree. These setters may come before the viewers
    // exist: InitViewers hands the values on.
    void SetAnimPanelState(GGPKExp::AnimationPanelState* state);
    void SetPlaybackSpeedPtr(float* ptr);
    void SetUiSettings(GGPKExp::GGPKExplorerUiSettings* settings);
    void SetViewSettings(GGPKExp::MeshViewSettings* state);
    bool ConsumeUiSettingsDirty();
    void SetInitialPlaybackSpeed(float s);

private:
    GGPKManager* m_manager = nullptr;  // non-owning, lifetime guaranteed by GGPKExplorer
    std::string m_currentPath;
    std::string m_currentName;
    FileType m_currentType = FileType::Unknown;
    void* m_currentNodePtr = nullptr;

    std::vector<uint8_t> m_fileData;
    bool m_dataLoaded = false;
    std::string m_loadError;              // non-empty = failed: the reader's (English) detail
    const char* m_loadErrorKey = nullptr; // our own message instead: a lang/ key, drawn translated

    // Fails the load with our own message (m_loadError holds the key, so it reads as failed).
    void SetOwnLoadError(const char* key) { m_loadErrorKey = key; m_loadError = key; }

    FileProperties m_properties;

    std::unordered_map<FileType, std::unique_ptr<IViewer>> m_viewers;
    // The viewers that hold the shown file: each is filled when its tab is drawn first.
    std::unordered_map<FileType, bool> m_viewerLoaded;

    DatSchema* m_schema = nullptr;          // non-owning, lifetime guaranteed by GGPKExplorer
    AsyncTaskRunner* m_taskRunner = nullptr; // non-owning, lifetime guaranteed by GGPKExplorer
    ID3D11Device* m_device = nullptr;        // non-owning, lifetime guaranteed by host (ImGui D3D device)
    bool m_fa6Available = false;
    float m_cachedDatEditorPanelWidth = 400.0f; // until the DAT viewer exists, then its own counts

    bool m_viewersInitialized = false;
    bool m_isLikelyText = false;
    bool m_editorFocused = false;

    WrittenCallback m_onWritten;
    SaveFailedCallback m_onSaveFailed;
    LogCallback m_log;

    GGPKExp::AnimationPanelState* m_animPanelState = nullptr;
    GGPKExp::MeshViewSettings*    m_viewSettings = nullptr;
    float m_initialPlaybackSpeed = 1.0f;
    bool m_hasInitialPlaybackSpeed = false;
    float* m_playbackSpeedPtr = nullptr;
    GGPKExp::GGPKExplorerUiSettings* m_uiSettings = nullptr;

    enum class DefaultTab { None, Text, Image, Dat, Audio, Hex,
                            Mesh, Terrain, TerrainMeta, MatTable, SkillTree };
    DefaultTab m_defaultTab = DefaultTab::None;
    bool m_tabSelectionApplied = false;

    // Jumps that came before the file was read, -1 = none
    int m_deferredScrollLine = -1;
    int m_deferredScrollRow = -1;
    int m_deferredTopLine = -1;   // back to where the text was before ReloadShown

    // The text tab is offered for this file (text by its type, or by its content).
    bool HasTextTab() const;
    // First use of a tab: the file read, its viewer filled, a waiting jump done.
    void EnsureViewerLoaded(FileType type);
    // A viewer's Save: into the archive, and to the other tabs of this file.
    bool WriteShown(std::vector<uint8_t> bytes, FileType savedIn, std::string* error);
    void EnsureDataLoaded();
    void InitViewers();
    // The DAT schema is loaded (game data the host may still be downloading).
    bool SchemaReady() const;

    // nullptr before InitViewers
    TextViewer* GetTextViewer();
    DatViewer* GetDatViewer();

    // Shader files have the text viewer, a type without a viewer the hex one; nullptr before InitViewers.
    IViewer* GetViewer(FileType type);
};

} // namespace GGPKExp
