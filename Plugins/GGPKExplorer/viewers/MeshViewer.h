#pragma once
#include <array>
#include <string>
#include <vector>
#include <cstdint>
#include <memory>
#include <d3d11.h>
#include <imgui.h>
#include "IViewer.h"
#include "../core/parsers/SmdParser.h"
#include "../core/parsers/AstParser.h"
#include "../core/parsers/AstSkeletonBuilder.h"
#include "../core/parsers/SmParser.h"
#include "mesh/MeshCamera.h"
#include "mesh/MeshRenderer.h"
#include "mesh/MeshMaterial.h"
#include "animation/AnimationPlayer.h"
#include "animation/SkeletonBounds.h"
#include "../core/GGPKExplorerSettings.h"

namespace GGPKExp {
class GGPKManager;

// The model view: a .sm (with its .smd, textures and skeleton), a bare .smd,
// a skeleton-only .ast, or the main skin mesh and skeleton an .ao names.
class MeshViewer : public IViewer {
public:
    ~MeshViewer() override = default;

    void Initialize(ID3D11Device* device);
    void SetManager(GGPKManager* mgr) { m_mgr = mgr; }

    // IViewer interface. `path` is the file's full GGPK path (its companion
    // files are looked up next to it). Loading the open file's path again (an
    // .ao saved in the Text tab) keeps the camera, render mode and clip.
    void LoadData(std::vector<uint8_t> data, const std::string& path) override;
    void Clear() override;
    void Render() override;

    // The view settings all model views share; the plugin owns and saves them.
    void SetViewSettings(GGPKExp::MeshViewSettings* state) {
        m_viewSettings = state;
    }

    // The clip panel's settings, owned by the plugin like the view settings.
    void SetAnimPanelState(GGPKExp::AnimationPanelState* state) {
        m_animPanelState = state;
    }

    // GGPKExplorerUiSettings::playbackSpeed (1 = normal): applied on every load, written by the
    // panel's speed list.
    void SetPlaybackSpeedPtr(float* ptr) { m_playbackSpeed = ptr; }

    void SetPlaybackSpeed(float s) { m_animPlayer.SetSpeed(s); }

    bool ConsumeUiSettingsDirty() {
        const bool was = m_animPanelSettingsDirty;
        m_animPanelSettingsDirty = false;
        return was;
    }

private:
    // The load, one step per Render on the drawing thread.
    enum class MeshLoadState { Idle, Preparing, ReadingFiles, UploadingGpu, Ready, Error };

    MeshRenderer m_renderer;
    MeshCamera m_camera;
    MeshMaterial m_material;

    Parsers::SmdMesh m_mesh;
    Parsers::AstSkeleton m_skeleton;
    Parsers::ResolvedSkeleton m_resolvedSkeleton;
    Parsers::SmData m_smData;

    // Skinning (BuildSkinningPalette), one matrix per bone.
    std::vector<std::array<float, 16>> m_bindInverseWorld;     // inverses of the bind pose's worldTransforms
    std::vector<std::array<float, 16>> m_skinningMatrices;     // the pose on the screen
    bool m_paletteStale = false;                                // the pose changed since the palette was built

    // Bind pose: the mesh box's centre minus the bone box's (the Follow camera's target offset).
    float m_followOffset[3] = {};

    // .ao (.aoc before PoE2 1.0): the skin mesh (.sm) and skeleton (.ast) it names. The
    // model shown is that .sm with the skeleton of the .ao's ClientAnimationController.
    bool        m_isAoc = false;
    bool        m_aocNoMesh = false;   // it names no skin mesh
    std::string m_aocSkinPath;
    std::string m_aocSkeletonPath;
    // The resolver's warnings: what a missing or unreadable parent named (the
    // skin, the skeleton) is absent.
    std::vector<std::string> m_aocWarnings;

    bool m_isSmFile = false;
    std::string m_path;       // full GGPK path of the file opened
    std::string m_filename;   // its file name (shown above the view)

    // The .sm's own <name>.ast was found next to its mesh data: chests, corpses, props and effects
    // have a skeleton of their own, the others share the folder's rig.ast.
    bool m_isStaticPropMesh = false;
    std::string m_rigSourceName;   // file name of the skeleton read, "" if none
    std::string m_skeletonError;   // why the skeleton found did not load (read / parse), for Info

    std::string m_skeletonOnlyNote;   // shown above the view when the .smd has no geometry

    int m_renderMode = 0;  // 0=Solid, 1=Wire, 2=Solid+Wire

    GGPKExp::Animation::AnimationPlayer m_animPlayer;

    GGPKExp::AnimationPanelState* m_animPanelState = nullptr;

    float* m_playbackSpeed = nullptr;

    GGPKExp::MeshViewSettings*    m_viewSettings = nullptr;

    // A setting of the panel or the view changed; ContentPanel collects it, the plugin saves later.
    bool                          m_animPanelSettingsDirty = false;

    // Not owned; outlives the viewer.
    GGPKManager* m_mgr = nullptr;

    MeshLoadState m_loadState = MeshLoadState::Idle;
    bool m_prepareFrameDrawn = false;

    struct MeshPendingInput {
        std::vector<uint8_t> inputData;      // the .sm / .smd / .ast / .ao as read
        std::string path;
        std::string ext;                     // lower case, with the dot
    };
    MeshPendingInput m_pending;

    // The view a reload of the same file keeps: LoadData captures it from the
    // model shown, the next successful upload applies it, Clear() drops it.
    struct KeptView {
        bool        valid = false;
        MeshCamera  camera;
        int         renderMode = 0;
        std::string clip;            // the selected clip's name
        float       time = 0.0f;
        bool        playing = false;
    };
    KeptView m_keptView;
    void ApplyKeptView();

    // Read in ReadingFiles, parsed in UploadingGpu.
    std::vector<uint8_t> m_smdBytes;
    std::vector<uint8_t> m_rigAstBytes;

    void DrawMeshLoadingSpinner(const char* status);

    void DoMainThreadRead();
    void DoMainThreadUpload();

    void Render3DView();
    void RenderInfoTab();
    // Up to `maxShown` of m_aocWarnings as warning lines (kAllWarnings: all).
    static constexpr std::size_t kAllWarnings = static_cast<std::size_t>(-1);
    void RenderAocWarnings(std::size_t maxShown) const;
    std::string BuildInfoText() const;   // the Info tab's lines (also what Copy copies)
    void InitResolvedSkeleton();
    void FitBoundsToBones();
    void FinishLoad();

    // .ao: follows its parents and replaces m_pending with the skin mesh's .sm.
    // False with m_error set when the .ao cannot be read.
    bool ResolveAocModel();
    // Ends the load with one error line naming the file and the cause (an
    // .ao's line says it is its skin mesh that cannot be shown).
    void FailMesh(const std::string& why);
    void TickLoadState();
};

} // namespace GGPKExp
