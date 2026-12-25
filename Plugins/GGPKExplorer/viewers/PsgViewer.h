#pragma once
#include "IViewer.h"
#include "../core/parsers/PsgParser.h"
#include "../core/AsyncTaskRunner.h"
#include "../core/Result.h"
#include "../core/DatSchema.h"
#include "../core/GGPKExplorerSettings.h"
#include "../core/parsers/CsdParser.h"
#include "PsgIconCache.h"
#include <d3d11.h>
#include <imgui.h>
#include <array>
#include <deque>
#include <future>
#include <string>
#include <vector>
#include <cstdint>
#include <unordered_map>

namespace GGPKExp {

class GGPKManager;
class DatSchema;
class AsyncTaskRunner;

// One row of PassiveSkills.datc64. int64_t fields are row numbers in other tables, -1 for none.
struct PassiveSkillInfo {
    std::string name;                         // "Armour and Evasion"
    std::string id;                           // "armour_and_evasion2"
    std::string iconPath;                     // "Art/2DArt/SkillIcons/passives/...dds"
    std::string flavourText;

    // Rows of Stats.datc64; statRows[i] has the value statValues[i].
    std::vector<int64_t> statRows;
    std::array<int32_t, 5> statValues = {0, 0, 0, 0, 0};

    bool isKeystone = false;
    bool isNotable = false;
    bool isJewelSocket = false;
    bool isAttribute = false;
    bool isAscendancyStartingNode = false;
    bool isJustIcon = false;
    bool isMultipleChoice = false;
    bool isMultipleChoiceOption = false;
    bool isExpansion = false;
    bool isProxyPassive = false;
    bool isAnointmentOnly = false;

    // Shown only while Ctrl is held
    int32_t skillType = 0;
    int32_t skillPointsGranted = 0;
    int32_t weaponPointsGranted = 0;
    int64_t ascendancy = -1;
    int64_t masteryGroup = -1;                // PassiveSkillMasteryGroups
    int64_t groupRow = -1;                    // the "Group" column
    int64_t keystoneId = -1;
    int64_t atlasSubTree = -1;
    std::vector<int64_t> characters;
};

// What the worker parses. It holds copies of everything, so the worker outlives a closed viewer or
// a replaced schema.
struct PsgAsyncInput {
    std::vector<uint8_t> psgBytes;
    std::vector<uint8_t> statsBytes;
    std::vector<uint8_t> passiveBytes;
    std::vector<std::vector<uint8_t>> csdBytes;   // every .csd file of Data/StatDescriptions
    SchemaTable statsTable;
    SchemaTable passiveTable;
};

struct PsgAsyncResult {
    Parsers::PsgData psg;
    std::unordered_map<uint32_t, PassiveSkillInfo> skillInfo;
    // Ascendancy node -> the class (root node hash) from which it is reached over ascendancy nodes only.
    std::unordered_map<uint32_t, uint32_t> ascNodeToClass;

    Parsers::CsdMultiLangFormatMap statFormatsByLang;
    std::unordered_map<int64_t, std::string> statRowToId;
};

class PsgViewer : public IViewer {
public:
    void SetContext(GGPKManager* mgr, DatSchema* schema, ID3D11Device* device,
                    AsyncTaskRunner* runner) {
        m_manager = mgr;
        m_schema = schema;
        m_device = device;
        m_taskRunner = runner;
    }
    // The plugin's stored settings (nullptr: the chosen language is not kept).
    void SetUiSettings(GGPKExplorerUiSettings* s) {
        m_settings = s;
        if (s && !s->statDescLanguage.empty()) {
            m_currentLang = s->statDescLanguage;
        }
    }
    // Whether the settings changed since the last call; GGPKExplorer asks every frame and saves
    // them a moment later.
    bool ConsumeUiSettingsDirty() {
        const bool was = m_settingsDirty;
        m_settingsDirty = false;
        return was;
    }
    void LoadData(std::vector<uint8_t> data, const std::string& path) override;
    void Clear() override;
    void Render() override;
    void RenderVisual();
    void RenderMetadata();

private:
    GGPKManager* m_manager = nullptr;
    DatSchema* m_schema = nullptr;
    ID3D11Device* m_device = nullptr;
    AsyncTaskRunner* m_taskRunner = nullptr;

    Parsers::PsgData m_psg;
    int m_selectedGroup = -1;

    std::unordered_map<uint32_t, PassiveSkillInfo> m_skillInfo;   // by node hash (PassiveSkillGraphId)
    bool m_skillInfoLoaded = false;

    // A stat's text: its row in Stats.datc64 -> its id -> the format of the chosen language.
    GGPKExp::Parsers::CsdMultiLangFormatMap m_statFormatsByLang;
    std::unordered_map<int64_t, std::string> m_statRowToId;

    // The languages of the loaded .csd files, "English" first, the others in alphabetical order.
    std::vector<std::string> m_availableLangs;

    // m_settings->statDescLanguage, or "English" when the .csd files do not have that language.
    std::string m_currentLang = "English";

    GGPKExplorerUiSettings* m_settings = nullptr;   // the plugin's, may be nullptr
    bool m_settingsDirty = false;

    PsgIconCache m_icons;
    bool m_iconsLoaded = false;

    // What drawing needs of every node, in drawing order, built once when the tree is loaded: a
    // zoomed-out tree draws all of its nodes and edges in every frame.
    struct DrawNode {
        const Parsers::PsgNode* node = nullptr;     // in m_psg
        const PassiveSkillInfo* skill = nullptr;    // in m_skillInfo, or nullptr
        float baseRadius = 0.0f;
        bool isRoot = false;
        bool isJewel = false;
        // An ascendancy node: its edges show only while its class (this root node) is selected.
        bool isAscendancy = false;
        uint32_t ascendancyRoot = 0;
        bool matchesSearch = true;
        ImTextureID icon = ImTextureID{};           // of m_icons, set by PumpIconQueue
        std::vector<uint32_t> targets;              // its edges, as indices into m_drawNodes
    };
    std::vector<DrawNode> m_drawNodes;
    void BuildDrawNodes(const std::unordered_map<uint32_t, uint32_t>& ascNodeToClass);

    // The icons are loaded a few per frame while one of the viewer's tabs is shown: NVIDIA's driver
    // crashed when all of them were created at once (DdsTexture.h catches a fault that still happens).
    enum class IconLoadState { Idle, Loading, Done };
    IconLoadState m_iconLoadState = IconLoadState::Idle;
    // One icon to load and the nodes of m_drawNodes that show it.
    struct IconRequest {
        std::string path;
        std::vector<uint32_t> nodes;
    };
    std::deque<IconRequest> m_iconQueue;
    int m_iconsLoadedThisLoad = 0;
    int m_iconsTotalThisLoad = 0;
    static constexpr int kIconsPerFrame = 24;

    void PumpIconQueue();

    // Index into m_psg.rootNodes of the class whose ascendancy edges are drawn; -1: none are.
    int m_selectedClassIdx = -1;

    enum class LoadState { Idle, Preparing, Loading, Ready, Error };
    LoadState m_loadState = LoadState::Idle;
    std::future<Result<PsgAsyncResult>> m_loadFuture;
    std::string m_loadingPath;

    // Kept by LoadData for DoMainThreadPrep. Preparing takes two frames: the first only draws the
    // spinner (m_prepareFrameDrawn), because the reads of the second block the drawing thread.
    struct PsgPendingInput {
        std::vector<uint8_t> data;
        std::string path;
    };
    PsgPendingInput m_pending;
    bool m_prepareFrameDrawn = false;

    // Reads the tables and the .csd files on the drawing thread and starts the worker.
    void DoMainThreadPrep();

    float m_zoom = 1.0f;
    ImVec2 m_pan{0, 0};
    bool m_dragging = false;
    bool m_dragMoved = false;        // the press has moved the tree: its release is no click
    int m_dragButton = 0;
    ImVec2 m_dragStart{0, 0};
    ImVec2 m_panStart{0, 0};
    uint32_t m_selectedNodeHash = 0;
    uint32_t m_hoveredNodeHash = 0;
    bool m_needsFit = true;

    // World bounds of all nodes, for FitToView
    float m_minX = 0, m_maxX = 0, m_minY = 0, m_maxY = 0;

    char m_searchBuf[128] = {};
    std::vector<uint32_t> m_searchMatches;           // node hashes, in drawing order
    int m_searchIndex = -1;                          // the match shown; -1 before the first step
    std::unordered_map<uint32_t, std::string> m_searchableTextCache;
    ImVec2 m_canvasLastSize{0, 0};

    void BuildSearchableCache();
    void RebuildSearchMatches();
    void NavigateNext();
    void NavigatePrev();
    void PanToNode(uint32_t nodeHash);

    void ComputeBounds();
    void FitToView(ImVec2 availSize);
    ImVec2 WorldToScreen(float wx, float wy, ImVec2 origin, ImVec2 size) const;
    const PassiveSkillInfo* GetSkillInfo(uint32_t hash) const {
        auto it = m_skillInfo.find(hash);
        return (it != m_skillInfo.end()) ? &it->second : nullptr;
    }

    void QueueIcons();

    // Moves the load forward; called first by every tab's render. True: draw the spinner instead of
    // the content.
    bool PollLoadState();

    void DrawLoadingSpinner(const char* statusText);

    // Runs on an AsyncTaskRunner thread: no archive, D3D or ImGui access.
    static Result<PsgAsyncResult> DoParseWork(const PsgAsyncInput& input);
};

} // namespace GGPKExp
