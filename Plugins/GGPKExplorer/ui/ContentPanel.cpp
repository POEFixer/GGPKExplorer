#include "ContentPanel.h"
#include "QuickMatch.h"   // AsciiLowered
#include "SchemaGate.h"
#include "UiText.h"
#include "../core/TextEncoding.h"
#include "../viewers/HexViewer.h"
#include "../viewers/TextViewer.h"
#include "../viewers/ImageViewer.h"
#include "../viewers/DatViewer.h"
#include "../viewers/AudioViewer.h"
#include "../viewers/TerrainViewer.h"
#include "../viewers/MtpViewer.h"
#include "../viewers/MatTableViewer.h"
#include "../viewers/MeshViewer.h"
#include "../viewers/PsgViewer.h"
#include <imgui.h>

namespace GGPKExp {

// Returns at once when the viewers exist.
void ContentPanel::InitViewers()
{
    if (m_viewersInitialized)
        return;

    m_viewers[FileType::Binary]      = std::make_unique<HexViewer>();
    m_viewers[FileType::Text]        = std::make_unique<TextViewer>();
    m_viewers[FileType::Audio]       = std::make_unique<AudioViewer>();
    m_viewers[FileType::MatTable]    = std::make_unique<MatTableViewer>();
    m_viewers[FileType::TerrainMeta] = std::make_unique<MtpViewer>();

    auto imgViewer = std::make_unique<ImageViewer>();
    if (m_device)
        imgViewer->Initialize(m_device);
    m_viewers[FileType::Image] = std::move(imgViewer);

    auto datViewer = std::make_unique<DatViewer>();
    if (m_schema)
        datViewer->SetSchema(m_schema);
    if (m_taskRunner)
        datViewer->SetTaskRunner(m_taskRunner);
    if (m_manager)
        datViewer->SetGGPKManager(m_manager);
    datViewer->SetFA6Available(m_fa6Available);
    datViewer->SetDatEditorPanelWidth(m_cachedDatEditorPanelWidth);
    m_viewers[FileType::Dat] = std::move(datViewer);

    m_viewers[FileType::Terrain] = std::make_unique<TerrainViewer>();

    auto psgViewer = std::make_unique<PsgViewer>();
    psgViewer->SetContext(m_manager, m_schema, m_device, m_taskRunner);
    if (m_uiSettings) psgViewer->SetUiSettings(m_uiSettings);
    m_viewers[FileType::SkillTree] = std::move(psgViewer);

    // The model view: .sm / .smd / .ast and .ao (FileType::Aoc uses it too).
    auto meshViewer = std::make_unique<MeshViewer>();
    if (m_device)
        meshViewer->Initialize(m_device);
    meshViewer->SetManager(m_manager);
    if (m_animPanelState)
        meshViewer->SetAnimPanelState(m_animPanelState);
    if (m_viewSettings)
        meshViewer->SetViewSettings(m_viewSettings);
    if (m_playbackSpeedPtr)
        meshViewer->SetPlaybackSpeedPtr(m_playbackSpeedPtr);
    if (m_hasInitialPlaybackSpeed)
        meshViewer->SetPlaybackSpeed(m_initialPlaybackSpeed);
    m_viewers[FileType::Mesh] = std::move(meshViewer);

    GetTextViewer()->SetOnSave([this](const std::string& text, std::string* error) {
        const TextViewer* tv = GetTextViewer();
        return WriteShown(EncodeFromUtf8(text, tv->GetOriginalEncoding(), tv->OriginalHadBom()), FileType::Text, error);
    });
    GetDatViewer()->SetOnSave([this](const std::vector<uint8_t>& data, std::string* error) {
        return WriteShown(data, FileType::Dat, error);
    });

    m_viewersInitialized = true;
}

void ContentPanel::SetAnimPanelState(GGPKExp::AnimationPanelState* state)
{
    m_animPanelState = state;
    if (auto* mv = dynamic_cast<MeshViewer*>(GetViewer(FileType::Mesh)))
        mv->SetAnimPanelState(state);
}

void ContentPanel::SetViewSettings(GGPKExp::MeshViewSettings* state)
{
    m_viewSettings = state;
    if (auto* mv = dynamic_cast<MeshViewer*>(GetViewer(FileType::Mesh)))
        mv->SetViewSettings(state);
}

bool ContentPanel::ConsumeUiSettingsDirty()
{
    bool m = false, p = false;
    if (auto* mv = dynamic_cast<MeshViewer*>(GetViewer(FileType::Mesh)))
        m = mv->ConsumeUiSettingsDirty();
    if (auto* pv = dynamic_cast<PsgViewer*>(GetViewer(FileType::SkillTree)))
        p = pv->ConsumeUiSettingsDirty();
    return m || p;
}

void ContentPanel::SetInitialPlaybackSpeed(float s)
{
    m_initialPlaybackSpeed = s;
    m_hasInitialPlaybackSpeed = true;
    if (auto* mv = dynamic_cast<MeshViewer*>(GetViewer(FileType::Mesh)))
        mv->SetPlaybackSpeed(s);
}

void ContentPanel::SetPlaybackSpeedPtr(float* ptr)
{
    m_playbackSpeedPtr = ptr;
    if (auto* mv = dynamic_cast<MeshViewer*>(GetViewer(FileType::Mesh)))
        mv->SetPlaybackSpeedPtr(ptr);
}

void ContentPanel::SetUiSettings(GGPKExp::GGPKExplorerUiSettings* settings)
{
    m_uiSettings = settings;
    if (auto* pv = dynamic_cast<PsgViewer*>(GetViewer(FileType::SkillTree))) {
        pv->SetUiSettings(settings);
    }
}

void ContentPanel::SetDatSchema(DatSchema* schema)
{
    const bool changed = schema != m_schema;
    m_schema = schema;
    // A replaced schema stays alive (GGPKExplorer keeps every one), so a viewer's or a worker's
    // table from it stays valid.
    if (auto* pv = dynamic_cast<PsgViewer*>(GetViewer(FileType::SkillTree))) {
        pv->SetContext(m_manager, m_schema, m_device, m_taskRunner);
    }
    DatViewer* dv = GetDatViewer();
    if (dv) dv->SetSchema(m_schema);
    // Reopen what is on screen with the new schema: the table (unless it holds edits) and the
    // Skill Tree, which reads Stats and PassiveSkills through it and stays failed otherwise.
    if (changed) SchemaGate::OnSchemaChanged(m_viewerLoaded, dv && dv->HasPendingEdits());
}

void ContentPanel::SetTaskRunner(AsyncTaskRunner* runner)
{
    m_taskRunner = runner;
    if (auto* dv = GetDatViewer())
        dv->SetTaskRunner(runner);
    if (auto* pv = dynamic_cast<PsgViewer*>(GetViewer(FileType::SkillTree)))
        pv->SetContext(m_manager, m_schema, m_device, runner);
}

bool ContentPanel::SchemaReady() const
{
    return m_schema && m_schema->IsLoaded();
}

void ContentPanel::SetFA6Available(bool available)
{
    m_fa6Available = available;
    if (auto* dv = GetDatViewer())
        dv->SetFA6Available(available);
}

void ContentPanel::SetDatEditorPanelWidth(float w)
{
    m_cachedDatEditorPanelWidth = w;
    if (auto* dv = GetDatViewer())
        dv->SetDatEditorPanelWidth(w);
}

float ContentPanel::GetDatEditorPanelWidth() const
{
    if (const auto it = m_viewers.find(FileType::Dat); it != m_viewers.end()) {
        if (auto* dv = dynamic_cast<DatViewer*>(it->second.get()))
            return dv->GetDatEditorPanelWidth();
    }
    return m_cachedDatEditorPanelWidth;
}

void ContentPanel::SetD3DDevice(ID3D11Device* device)
{
    m_device = device;
    InitViewers();

    // The viewers of an earlier call have the device of that time.
    if (auto* iv = dynamic_cast<ImageViewer*>(GetViewer(FileType::Image)))
        iv->Initialize(device);
    if (auto* mv = dynamic_cast<MeshViewer*>(GetViewer(FileType::Mesh))) {
        mv->Initialize(device);
        mv->SetManager(m_manager);
    }
}

TextViewer* ContentPanel::GetTextViewer()
{
    auto it = m_viewers.find(FileType::Text);
    return it != m_viewers.end() ? static_cast<TextViewer*>(it->second.get()) : nullptr;
}

bool ContentPanel::IsDatReferenceScanRunning() const
{
    auto it = m_viewers.find(FileType::Dat);
    return it != m_viewers.end() && static_cast<const DatViewer*>(it->second.get())->IsReferenceScanRunning();
}

void ContentPanel::CancelDatReferenceScan()
{
    if (IsDatReferenceScanRunning()) GetDatViewer()->CancelReferenceScan();
}

DatViewer* ContentPanel::GetDatViewer()
{
    auto it = m_viewers.find(FileType::Dat);
    return it != m_viewers.end() ? static_cast<DatViewer*>(it->second.get()) : nullptr;
}

IViewer* ContentPanel::GetViewer(FileType type)
{
    if (type == FileType::Shader)
        type = FileType::Text;

    auto it = m_viewers.find(type);
    if (it != m_viewers.end())
        return it->second.get();

    it = m_viewers.find(FileType::Binary);
    return it != m_viewers.end() ? it->second.get() : nullptr;
}

void ContentPanel::LoadFile(const std::string& path, const std::string& name,
                             int64_t size, FileType type, void* nodePtr)
{
    m_currentPath    = path;
    m_currentName    = name;
    m_currentType    = type;
    m_currentNodePtr = nodePtr;

    m_fileData.clear();
    m_dataLoaded = false;
    m_loadError.clear();
    m_loadErrorKey = nullptr;

    m_viewerLoaded.clear();

    for (auto& [ft, viewer] : m_viewers)
        viewer->Clear();

    // What is known without reading the file
    m_properties             = FileProperties{};
    m_properties.name        = name;
    m_properties.fullPath    = path;
    m_properties.uncompressedSize = size >= 0 ? size : 0;
    m_properties.type        = type;

    m_tabSelectionApplied = false;
    m_isLikelyText = false;
    m_editorFocused = false;
    m_deferredScrollLine = -1;
    m_deferredScrollRow = -1;
    m_deferredTopLine = -1;
    switch (type) {
    case FileType::Image:         m_defaultTab = DefaultTab::Image; break;
    case FileType::Dat:           m_defaultTab = DefaultTab::Dat;   break;
    case FileType::Text:
    case FileType::Shader:        m_defaultTab = DefaultTab::Text;  break;
    case FileType::Audio:         m_defaultTab = DefaultTab::Audio; break;
    case FileType::Mesh:          m_defaultTab = DefaultTab::Mesh; break;
    case FileType::Terrain:       m_defaultTab = DefaultTab::Terrain; break;
    case FileType::TerrainMeta:   m_defaultTab = DefaultTab::TerrainMeta; break;
    case FileType::MatTable:      m_defaultTab = DefaultTab::MatTable; break;
    case FileType::SkillTree:     m_defaultTab = DefaultTab::SkillTree; break;
    // Half of the .ao files name no model: they open as text, with the Model tab beside it.
    case FileType::Aoc:           m_defaultTab = DefaultTab::Text; break;
    default:                      m_defaultTab = DefaultTab::Hex;   break;
    }

    // mat_table.dat is no DAT table, whatever its extension says.
    if (m_currentType == FileType::Dat) {
        std::string lower = name;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        if (lower == "mat_table.dat") {
            m_currentType = FileType::MatTable;
            m_defaultTab = DefaultTab::MatTable;
        }
    }
}

void ContentPanel::Clear()
{
    m_currentPath.clear();
    m_currentName.clear();
    m_currentType    = FileType::Unknown;
    m_currentNodePtr = nullptr;
    m_fileData.clear();
    m_dataLoaded  = false;
    m_isLikelyText = false;
    m_editorFocused = false;
    m_deferredScrollLine = -1;
    m_deferredScrollRow = -1;
    m_deferredTopLine = -1;
    m_defaultTab = DefaultTab::None;
    m_tabSelectionApplied = false;
    m_loadError.clear();
    m_loadErrorKey = nullptr;
    m_properties  = FileProperties{};
    pendingNavigatePath.clear();
    pendingNavigateRow = -1;

    for (auto& [ft, viewer] : m_viewers)
        viewer->Clear();
    m_viewerLoaded.clear();
}

void ContentPanel::EnsureDataLoaded()
{
    if (m_dataLoaded)
        return;

    if (!m_manager || !m_currentNodePtr) {
        SetOwnLoadError(I18n::Key("content_no_file_data"));
        m_dataLoaded = true;
        return;
    }

    auto readResult = m_manager->ReadFile(m_currentNodePtr);

    if (!readResult) {
        m_loadError = readResult.error;
    } else {
        m_fileData = std::move(readResult.value);
        // The record's size now, not at the open: a file may have been replaced by an empty one.
        if (m_fileData.empty() && GGPKManager::GetFileSize(m_currentNodePtr) > 0)
            SetOwnLoadError(I18n::Key("content_decompress_failed"));
    }

    m_dataLoaded = true;
}

// A tab's viewer gets the file the first time it is drawn.
void ContentPanel::EnsureViewerLoaded(FileType type)
{
    if (m_viewerLoaded[type])
        return;
    m_viewerLoaded[type] = true;

    EnsureDataLoaded();
    IViewer* viewer = GetViewer(type);
    if (!m_loadError.empty() || !viewer)
        return;

    if (type == FileType::Mesh)
        static_cast<MeshViewer*>(viewer)->SetManager(m_manager);
    try {
        // A model finds its other files next to its own path.
        viewer->LoadData(std::vector<uint8_t>(m_fileData), type == FileType::Mesh ? m_currentPath : m_currentName);
    } catch (...) {
        SetOwnLoadError(type == FileType::Text ? I18n::Key("content_text_load_failed")
                                               : I18n::Key("content_view_failed"));
        return;
    }

    // A jump that came before the file was read.
    if (type == FileType::Text) {
        auto* tv = static_cast<TextViewer*>(viewer);
        if (m_deferredScrollLine >= 0) tv->ScrollToLine(m_deferredScrollLine);
        else if (m_deferredTopLine >= 0) tv->ShowFromLine(m_deferredTopLine);
        m_deferredScrollLine = -1;
        m_deferredTopLine = -1;
    } else if (type == FileType::Dat && m_deferredScrollRow >= 0) {
        static_cast<DatViewer*>(viewer)->ScrollToRow(m_deferredScrollRow);
        m_deferredScrollRow = -1;
    }
}

bool ContentPanel::HasUnsavedEdits() const
{
    const auto text = m_viewers.find(FileType::Text);
    if (text != m_viewers.end() && static_cast<const TextViewer*>(text->second.get())->HasUnsavedChanges())
        return true;
    const auto dat = m_viewers.find(FileType::Dat);
    return dat != m_viewers.end() && static_cast<const DatViewer*>(dat->second.get())->HasPendingEdits();
}

bool ContentPanel::SaveEdits()
{
    if (auto* tv = GetTextViewer(); tv && tv->HasUnsavedChanges() && !tv->SaveChanges())
        return false;
    auto* dv = GetDatViewer();
    return !dv || !dv->HasPendingEdits() || dv->SaveChanges();
}

bool ContentPanel::TextSaveRefused() const
{
    const auto text = m_viewers.find(FileType::Text);
    if (text == m_viewers.end()) return false;
    const auto& tv = static_cast<const TextViewer&>(*text->second);
    return tv.HasUnsavedChanges() && !tv.GetSaveError().empty();
}

bool ContentPanel::WriteShown(std::vector<uint8_t> bytes, FileType savedIn, std::string* error)
{
    if (!m_manager || !m_currentNodePtr) {
        *error = "no file is open";
    } else if (m_manager->WriteFile(m_currentNodePtr, bytes, error)) {
        m_fileData = std::move(bytes);
        m_properties.uncompressedSize = static_cast<int64_t>(m_fileData.size());
        // The other tabs of the file (Hex, the model of an .ao or .sm) read it again when drawn.
        for (auto& [type, loaded] : m_viewerLoaded)
            if (type != savedIn) loaded = false;
        if (m_onWritten) m_onWritten(m_currentPath, m_properties.uncompressedSize);
        return true;
    }
    if (m_onSaveFailed) m_onSaveFailed(*error);
    if (m_log) m_log("Error", "GGPKExplorer: " + m_currentPath + " not saved: " + *error);
    return false;
}

void ContentPanel::ReloadShown()
{
    if (m_currentPath.empty()) return;
    if (const auto it = m_viewerLoaded.find(FileType::Text); it != m_viewerLoaded.end() && it->second)
        m_deferredTopLine = GetTextViewer()->FirstVisibleLine();
    m_fileData.clear();
    m_dataLoaded = false;
    m_loadError.clear();
    m_loadErrorKey = nullptr;
    m_viewerLoaded.clear();
    // The edits of the version that is gone; each viewer is filled again when its tab is drawn.
    if (auto* tv = GetTextViewer()) tv->Clear();
    if (auto* dv = GetDatViewer()) dv->Clear();
    m_properties.uncompressedSize = GGPKManager::GetFileSize(m_currentNodePtr);
}

void ContentPanel::ShowLinkNotFound(const std::string& path)
{
    if (auto* tv = GetTextViewer()) tv->ShowNotFound(path);
}

bool ContentPanel::HasTextTab() const
{
    switch (m_currentType) {
    case FileType::Text:
    case FileType::Shader:
    case FileType::Aoc:
        return true;
    case FileType::Mesh:   // .sm is text; .smd and .ast are binary
        return AsciiLowered(m_currentName).ends_with(".sm");
    default:
        return m_isLikelyText;
    }
}

void ContentPanel::Render()
{
    // No file is shown: the hotkeys and the file formats.
    if (m_currentPath.empty()) {
        const float winW = ImGui::GetContentRegionAvail().x;
        const float winH = ImGui::GetContentRegionAvail().y;

        // Sizes in em: the translated texts wrap inside their columns.
        const float em      = ImGui::GetFontSize();
        const float kColW   = em * 24.0f;
        const float kColGap = em * 2.0f;
        const float kPanelW = kColW * 2.0f + kColGap;
        const float kPanelH = em * 55.0f;

        float panelX = (winW - kPanelW) * 0.5f;
        float panelY = (winH - kPanelH) * 0.5f;
        if (panelX < 10.0f) panelX = 10.0f;
        if (panelY < 10.0f) panelY = 10.0f;

        ImGui::SetCursorPos(ImVec2(panelX, panelY));
        ImGui::BeginChild("##WelcomePanel",
                          ImVec2(kPanelW, kPanelH),
                          ImGuiChildFlags_None);

        if (ImGui::BeginTable("##welcomecols", 2,
                              ImGuiTableFlags_SizingFixedFit
                              | ImGuiTableFlags_NoBordersInBody)) {
            ImGui::TableSetupColumn("##hotkeys", ImGuiTableColumnFlags_WidthFixed, kColW);
            ImGui::TableSetupColumn("##formats", ImGuiTableColumnFlags_WidthFixed, kColW);
            ImGui::TableNextRow();

            ImGui::TableNextColumn();
            {
                const char* title = I18n::Tr("welcome_shortcuts_title");
                const ImVec2 titleSize = ImGui::CalcTextSize(title);
                if (titleSize.x < kColW)
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX()
                                         + (kColW - titleSize.x) * 0.5f);
                ImGui::TextDisabled("%s", title);
                ImGui::Spacing();

                // Each row: the key chord (code, or a translated text) and its translated action.
                auto renderGroup = [&](const char* groupName,
                    std::initializer_list<std::pair<const char*, const char*>> items) {
                    ImGui::SeparatorText(groupName);
                    if (ImGui::BeginTable("##hk_tbl", 2,
                                          ImGuiTableFlags_None,
                                          ImVec2(kColW, 0))) {
                        ImGui::TableSetupColumn("##key", ImGuiTableColumnFlags_WidthFixed, em * 8.5f);
                        ImGui::TableSetupColumn("##action", ImGuiTableColumnFlags_WidthStretch);
                        for (auto& [key, action] : items) {
                            ImGui::TableNextRow();
                            ImGui::TableNextColumn();
                            ImGui::TextDisabled("%s", key);
                            ImGui::TableNextColumn();
                            ImGui::TextWrapped("%s", action);
                        }
                        ImGui::EndTable();
                    }
                };

                renderGroup(I18n::Tr("welcome_group_navigation"), {
                    {"Ctrl+P",                          I18n::Tr("hotkey_quick_jump")},
                    {"Alt+\xe2\x86\x90",                I18n::Tr("hotkey_navigate_back")},
                    {"Alt+\xe2\x86\x92",                I18n::Tr("hotkey_navigate_forward")},
                    {I18n::Tr("hotkey_ctrl_click"),     I18n::Tr("hotkey_follow_link")},
                });
                renderGroup(I18n::Tr("welcome_group_search"), {
                    {"Ctrl+F",       I18n::Tr("hotkey_find_in_scope")},
                    {"Ctrl+R",       I18n::Tr("hotkey_replace_in_files")},
                    {"Ctrl+Shift+F", I18n::Tr("hotkey_global_search")},
                });
                renderGroup(I18n::Tr("welcome_group_file_operations"), {
                    {"Ctrl+D", I18n::Tr("hotkey_toggle_bookmark")},
                    {"F5",     I18n::Tr("hotkey_reload")},
                    {"Escape", I18n::Tr("hotkey_close_dialog")},
                });
            }

            ImGui::TableNextColumn();
            {
                const char* title = I18n::Tr("welcome_formats_title");
                const ImVec2 titleSize = ImGui::CalcTextSize(title);
                if (titleSize.x < kColW)
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX()
                                         + (kColW - titleSize.x) * 0.5f);
                ImGui::TextDisabled("%s", title);
                ImGui::Spacing();

                // Rows hold keys (I18n::Key), looked up when drawn.
                struct FmtRow {
                    const char* icon;   // a FontAwesome glyph
                    const char* ext;    // an extension list, or a key when extIsKey
                    bool        extIsKey;
                    ImVec4      color;  // alpha > 0 => use color; else default text
                    const char* descKey;
                };
                auto renderFmtGroup = [&](const char* groupName,
                                           const FmtRow* rows, size_t count) {
                    ImGui::SeparatorText(groupName);
                    if (ImGui::BeginTable("##fmt_tbl", 3,
                                          ImGuiTableFlags_None,
                                          ImVec2(kColW, 0))) {
                        ImGui::TableSetupColumn("##icon", ImGuiTableColumnFlags_WidthFixed, em * 2.0f);
                        ImGui::TableSetupColumn("##ext", ImGuiTableColumnFlags_WidthFixed, em * 8.5f);
                        ImGui::TableSetupColumn("##desc", ImGuiTableColumnFlags_WidthStretch);
                        for (size_t i = 0; i < count; ++i) {
                            const auto& r = rows[i];
                            const char* ext = r.extIsKey ? I18n::Tr(r.ext) : r.ext;
                            ImGui::TableNextRow();
                            ImGui::TableNextColumn();
                            if (r.color.w > 0.0f) ImGui::TextColored(r.color, "%s", r.icon);
                            else                  ImGui::Text("%s", r.icon);
                            ImGui::TableNextColumn();
                            if (r.color.w > 0.0f) ImGui::TextColored(r.color, "%s", ext);
                            else                  ImGui::Text("%s", ext);
                            ImGui::TableNextColumn();
                            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                            ImGui::TextWrapped("%s", I18n::Tr(r.descKey));
                            ImGui::PopStyleColor();
                        }
                        ImGui::EndTable();
                    }
                };

                static const FmtRow kCore[] = {
                    {"\xef\x84\xae", ".ao",          false, ImVec4(0.95f, 0.55f, 0.75f, 1.0f), I18n::Key("format_aoc")},
                    {"\xef\x86\xb2", ".sm",          false, ImVec4(0.75f, 0.65f, 0.95f, 1.0f), I18n::Key("format_sm")},
                    {"\xef\x83\xa8", ".psg",         false, ImVec4(0.70f, 0.85f, 0.55f, 1.0f), I18n::Key("format_psg")},
                    {"\xef\x86\xb2", ".smd",         false, ImVec4(0.55f, 0.80f, 0.95f, 1.0f), I18n::Key("format_smd")},
                    {"\xef\x97\x97", ".ast",         false, ImVec4(0.95f, 0.80f, 0.50f, 1.0f), I18n::Key("format_ast")},
                    {"\xef\x83\x8e", ".dat/.datc64", false, ImVec4(0.50f, 0.75f, 0.90f, 1.0f), I18n::Key("format_dat")},
                };
                static const FmtRow kViewers[] = {
                    {"\xef\x89\xb9", ".amd",       false, ImVec4(0, 0, 0, 0), I18n::Key("format_amd")},
                    {"\xef\x89\xb9", ".mtp",       false, ImVec4(0, 0, 0, 0), I18n::Key("format_mtp")},
                    {"\xef\x80\x8a", ".tdt",       false, ImVec4(0, 0, 0, 0), I18n::Key("format_tdt")},
                    {"\xef\x87\x85", ".dds/.png",  false, ImVec4(0, 0, 0, 0), I18n::Key("format_image")},
                    {"\xef\x87\x87", ".ogg/.wav",  false, ImVec4(0, 0, 0, 0), I18n::Key("format_audio")},
                    {"\xef\x80\x93", ".fx/.hlsl",  false, ImVec4(0, 0, 0, 0), I18n::Key("format_shader")},
                    {"\xef\x85\x9c", ".txt/.json", false, ImVec4(0, 0, 0, 0), I18n::Key("format_text")},
                    {"\xef\x85\x9b", I18n::Key("format_binary_ext"), true, ImVec4(0, 0, 0, 0), I18n::Key("format_binary")},
                };

                renderFmtGroup(I18n::Tr("welcome_group_core"), kCore, sizeof(kCore) / sizeof(kCore[0]));
                renderFmtGroup(I18n::Tr("welcome_group_viewers"), kViewers, sizeof(kViewers) / sizeof(kViewers[0]));
            }

            ImGui::EndTable();
        }

        ImGui::EndChild();
        return;
    }

    m_editorFocused = false;

    // A file of no known type may be text: it is read here already, because the answer decides
    // which tabs there are.
    if (!m_isLikelyText && !m_dataLoaded &&
        (m_currentType == FileType::Binary || m_currentType == FileType::Unknown) &&
        m_currentNodePtr)
    {
        EnsureDataLoaded();
    }
    if (!m_isLikelyText && m_dataLoaded &&
        (m_currentType == FileType::Binary || m_currentType == FileType::Unknown) &&
        !m_fileData.empty())
    {
        m_isLikelyText = GGPKExp::IsLikelyText(m_fileData);
        if (m_isLikelyText)
            m_defaultTab = DefaultTab::Text;
    }

    // The load error line: our own message (a key) or the reader's English detail.
    auto showLoadError = [this]() {
        const std::string detail = m_loadErrorKey ? std::string(I18n::Tr(m_loadErrorKey)) : m_loadError;
        ImGui::TextColored(ImVec4(1, 0.3f, 0.3f, 1), "%s",
                           I18n::TrF("error_detail", { { "detail", detail } }).c_str());
    };

    // The tab a new file (or a jump) opens with, selected on this frame only.
    const DefaultTab queued = m_tabSelectionApplied ? DefaultTab::None : m_defaultTab;

    if (!ImGui::BeginTabBar("##ContentTabs"))
        return;
    m_tabSelectionApplied = true;

    // One tab: its viewer is filled on first use, then `draw`. ImGui selects a queued tab one frame
    // late, so on that frame the tab of the file before may still be the visible one: it stays
    // empty, and the new file is not read and decoded for it.
    const auto tab = [&](const char* label, DefaultTab id, FileType type, auto&& draw) {
        const bool selected = queued != DefaultTab::None && queued == id;
        if (!ImGui::BeginTabItem(label, nullptr, selected ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None))
            return;
        if (selected || queued == DefaultTab::None) {
            if (SchemaGate::NeedsSchema(type) && !SchemaReady()) {
                // Game data the host may still be downloading; SetDatSchema reopens the tab.
                SchemaNotReadyLine(m_schema ? m_schema->GetError() : std::string());
            } else {
                EnsureViewerLoaded(type);
                IViewer* viewer = GetViewer(type);
                if (!m_loadError.empty()) {
                    showLoadError();
                } else if (viewer) {
                    draw(*viewer);
                    if (viewer->HasPendingNavigation()) {
                        pendingNavigatePath = viewer->TakePendingNavigation();
                        pendingNavigateRow = viewer->TakePendingNavRow();
                    }
                }
            }
        }
        ImGui::EndTabItem();
    };
    const auto render = [](IViewer& viewer) { viewer.Render(); };

    if (HasTextTab()) {
        tab(I18n::TrId("tab_text"), DefaultTab::Text, FileType::Text, [this](IViewer& viewer) {
            viewer.Render();
            // The editor draws in a child window of its own.
            m_editorFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::IsWindowFocused();
        });
    }
    switch (m_currentType) {
    case FileType::Image:
        tab(I18n::TrId("tab_image"), DefaultTab::Image, FileType::Image, render);
        break;
    case FileType::Dat:
        tab("DAT", DefaultTab::Dat, FileType::Dat, render);
        tab(I18n::TrId("tab_schema"), DefaultTab::None, FileType::Dat,
            [](IViewer& viewer) { static_cast<DatViewer&>(viewer).RenderSchemaTab(); });
        break;
    case FileType::Audio:
        tab(I18n::TrId("tab_audio"), DefaultTab::Audio, FileType::Audio, render);
        break;
    case FileType::Mesh:   // meshes, skeletons and .ao models
    case FileType::Aoc:
        tab(I18n::TrId("tab_model"), DefaultTab::Mesh, FileType::Mesh, render);
        break;
    case FileType::Terrain:
        tab(I18n::TrId("tab_terrain"), DefaultTab::Terrain, FileType::Terrain, render);
        break;
    case FileType::TerrainMeta:
        tab(I18n::TrId("tab_metadata"), DefaultTab::TerrainMeta, FileType::TerrainMeta, render);
        break;
    case FileType::MatTable:
        tab(I18n::TrId("tab_materials"), DefaultTab::MatTable, FileType::MatTable, render);
        break;
    case FileType::SkillTree:
        tab(I18n::TrId("tab_skill_tree"), DefaultTab::SkillTree, FileType::SkillTree,
            [](IViewer& viewer) { static_cast<PsgViewer&>(viewer).RenderVisual(); });
        tab(I18n::TrId("tab_metadata"), DefaultTab::None, FileType::SkillTree,
            [](IViewer& viewer) { static_cast<PsgViewer&>(viewer).RenderMetadata(); });
        break;
    default:
        break;
    }
    tab(I18n::TrId("tab_hex"), DefaultTab::Hex, FileType::Binary, render);

    if (ImGui::BeginTabItem(I18n::TrId("tab_properties"))) {
        RenderPropertiesViewer(m_properties);
        ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
}

// A jump into the shown file: its tab comes to the front (nothing else selects it when the file
// was open already) and scrolls, or waits until the file is read.
void ContentPanel::ScrollToLine(int line) {
    m_deferredScrollLine = line;
    if (HasTextTab()) {
        m_defaultTab = DefaultTab::Text;
        m_tabSelectionApplied = false;
    }
    if (const auto it = m_viewerLoaded.find(FileType::Text); it != m_viewerLoaded.end() && it->second) {
        GetTextViewer()->ScrollToLine(line);
        m_deferredScrollLine = -1;
    }
}

void ContentPanel::ScrollToRow(int row) {
    m_deferredScrollRow = row;
    if (m_currentType == FileType::Dat) {
        m_defaultTab = DefaultTab::Dat;
        m_tabSelectionApplied = false;
    }
    if (const auto it = m_viewerLoaded.find(FileType::Dat); it != m_viewerLoaded.end() && it->second) {
        GetDatViewer()->ScrollToRow(row);
        m_deferredScrollRow = -1;
    }
}

} // namespace GGPKExp
