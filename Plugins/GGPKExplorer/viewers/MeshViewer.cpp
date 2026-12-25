#include "MeshViewer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "../core/GGPKManager.h"
#include "../core/parsers/AocTokenizer.h"
#include "../core/parsers/AocParser.h"
#include "../core/parsers/AocResolver.h"
#include "animation/MatrixMath.h"
#include "animation/SkinningPalette.h"
#include "animation/AnimationSidePanel.h"
#include "../core/GGPKExplorerSettings.h"

namespace GGPKExp {

namespace {
// For a viewer the plugin gave no settings: one for all of them, not saved.
GGPKExp::MeshViewSettings& FallbackViewSettings() {
    static GGPKExp::MeshViewSettings s_fallback;
    return s_fallback;
}

// A bone position worth drawing: finite and not absurdly far away (false for NaN).
bool IsDrawable(const float pos[3]) {
    constexpr float kMaxCoord = 1e6f;
    return std::fabs(pos[0]) < kMaxCoord && std::fabs(pos[1]) < kMaxCoord && std::fabs(pos[2]) < kMaxCoord;
}
} // anonymous namespace

void MeshViewer::Initialize(ID3D11Device* device) {
    m_renderer.Initialize(device);
    m_material.Initialize(device);
}

void MeshViewer::Clear() {
    m_mesh = {};
    m_renderer.ClearMeshBuffers();
    m_skeleton = {};
    m_resolvedSkeleton = {};
    m_smData = {};
    m_isSmFile = false;
    m_path.clear();
    m_filename.clear();
    m_isAoc = false;
    m_aocNoMesh = false;
    m_aocSkinPath.clear();
    m_aocSkeletonPath.clear();
    m_aocWarnings.clear();
    m_isStaticPropMesh = false;
    m_rigSourceName.clear();
    m_skeletonError.clear();
    m_skeletonOnlyNote.clear();

    // The next model may have no skeleton: a palette left here would skin it with the old bones.
    m_skinningMatrices.clear();
    m_bindInverseWorld.clear();
    m_paletteStale = false;

    m_animPlayer.Reset();

    m_loaded = false;
    m_error.clear();

    m_camera.Reset();
    m_renderMode = 0;
    // Grid and Bones stay: they are settings of the user, not of the model.

    m_material.Clear();

    m_loadState = MeshLoadState::Idle;
    m_prepareFrameDrawn = false;
    m_pending = {};
    m_keptView = {};   // LoadData re-sets it after Clear() for a reload
    m_smdBytes.clear();
    m_rigAstBytes.clear();
}

void MeshViewer::LoadData(std::vector<uint8_t> data, const std::string& path) {
    // Loading the open file again (its .ao saved in the Text tab) keeps the
    // view the user set up: camera, render mode and clip by name. While no
    // model is shown (the reload is not drawn yet, or an edit broke it) the
    // view kept last time carries on to the next reload. Another file
    // (ContentPanel clears the viewer on a file switch) starts fitted.
    KeptView kept;
    if (!path.empty() && path == m_path) {
        if (m_loadState == MeshLoadState::Ready && !m_aocNoMesh) {
            kept.valid = true;
            kept.camera = m_camera;
            kept.renderMode = m_renderMode;
            const std::size_t clip = m_animPlayer.SelectedAnimIndex();
            if (clip < m_animPlayer.AnimNames().size()) {
                kept.clip = m_animPlayer.AnimNames()[clip];
                kept.time = m_animPlayer.CurrentTime();
                kept.playing = m_animPlayer.IsPlaying();
            }
        } else {
            kept = std::move(m_keptView);
        }
    }
    Clear();
    m_keptView = std::move(kept);
    // Reset() keeps the player's speed, but the first load has only the saved one.
    if (m_playbackSpeed) {
        m_animPlayer.SetSpeed(*m_playbackSpeed);
    }
    m_pending.inputData = std::move(data);
    m_pending.path = path;
    m_path = path;
    const auto slash = path.find_last_of("/\\");
    m_filename = (slash != std::string::npos) ? path.substr(slash + 1) : path;

    std::string ext;
    auto dot = path.rfind('.');
    if (dot != std::string::npos) ext = path.substr(dot);
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    m_pending.ext = ext;

    m_prepareFrameDrawn = false;
    m_loadState = MeshLoadState::Preparing;
}

bool MeshViewer::ResolveAocModel() {
    const auto lines = Parsers::TokenizeAoc(m_pending.inputData.data(), m_pending.inputData.size());
    if (!lines) {
        m_error = "Cannot read " + m_filename + ": " + lines.error;
        return false;
    }
    const Parsers::AocReadFile readFile = [this](const std::string& path) {
        Parsers::AocFileBytes file;
        void* node = m_mgr->FindNodeByPath(path);
        if (!node) return Result<Parsers::AocFileBytes>::Ok(std::move(file));
        auto r = m_mgr->ReadFile(node);
        if (!r) return Result<Parsers::AocFileBytes>::Fail(r.error);
        file.found = true;
        file.bytes = std::move(r.value);
        return Result<Parsers::AocFileBytes>::Ok(std::move(file));
    };
    Parsers::AocModelRefs refs =
        Parsers::ResolveModelRefs(Parsers::ParseAoc(lines.value), m_pending.path, readFile);

    // A parent that is missing or cannot be read may have named the skin or the
    // skeleton that is absent now. Kept for the view and the Info text.
    m_aocWarnings = std::move(refs.warnings);
    m_aocSkeletonPath = std::move(refs.skeletonPath);
    if (refs.skinPath.empty()) {
        m_aocNoMesh = true;
        return true;
    }

    // The skin may be named with or without its extension: always <base>.sm.
    std::string base = refs.skinPath;
    const size_t dot = base.find_last_of('.');
    const size_t slash = base.find_last_of("/\\");
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) base.resize(dot);
    m_aocSkinPath = base + ".sm";

    void* node = m_mgr->FindNodeByPath(m_aocSkinPath);
    if (!node) {
        FailMesh("Missing .sm at: " + m_aocSkinPath);
        return false;
    }
    auto r = m_mgr->ReadFile(node);
    if (!r || r.value.empty()) {
        FailMesh("Failed to read .sm: " + m_aocSkinPath + (r.error.empty() ? "" : " -- " + r.error));
        return false;
    }
    m_pending.inputData = std::move(r.value);
    m_pending.path = m_aocSkinPath;
    m_pending.ext = ".sm";
    return true;
}

void MeshViewer::FailMesh(const std::string& why) {
    m_error = m_isAoc ? "No renderable skin mesh: " + why : why;
    m_loadState = MeshLoadState::Error;
}

void MeshViewer::DoMainThreadRead() {
    if (m_pending.inputData.empty() || !m_mgr) {
        m_error = "No data to load";
        m_loadState = MeshLoadState::Error;
        return;
    }

    // An .ao: from here on it is the .sm it names, but with the skeleton of the .ao.
    if (m_pending.ext == ".ao" || m_pending.ext == ".aoc") {
        m_isAoc = true;
        if (!ResolveAocModel()) {
            m_loadState = MeshLoadState::Error;
            return;
        }
        if (m_aocNoMesh) {
            m_pending = {};
            m_loaded = true;
            m_loadState = MeshLoadState::Ready;
            return;
        }
    }

    const std::string& ext = m_pending.ext;
    const auto& data = m_pending.inputData;

    if (ext == ".ast") {
        auto astResult = Parsers::ParseAst(data.data(), data.size());
        if (!astResult) {
            m_error = astResult.error.empty() ? "Failed to parse skeleton" : astResult.error;
            m_loadState = MeshLoadState::Error;
            return;
        }
        m_skeleton = std::move(astResult.value);
        FinishLoad();
        return;
    }

    m_isSmFile = (ext == ".sm");

    if (m_isSmFile) {
        // The .sm names its mesh data (.smd); without it there is nothing to show.
        auto smResult = Parsers::ParseSm(data.data(), data.size());
        if (!smResult) {
            FailMesh("Failed to parse .sm: " + m_pending.path +
                     (smResult.error.empty() ? "" : " -- " + smResult.error));
            return;
        }
        m_smData = std::move(smResult.value);

        void* smdNode = m_mgr->FindNodeByPath(m_smData.smdPath);
        if (!smdNode) {
            FailMesh("Missing .smd at: " + m_smData.smdPath);
            return;
        }
        {
            auto r = m_mgr->ReadFile(smdNode);
            if (!r || r.value.empty()) {
                FailMesh("Failed to read .smd: " + m_smData.smdPath +
                         (r.error.empty() ? "" : " -- " + r.error));
                return;
            }
            m_smdBytes = std::move(r.value);
        }

        // The skeleton stands in the .smd's folder: <name of the .sm>.ast for a model with its own
        // (props, chests, effects), else the folder's rig.ast (characters, monsters). The .smd's own
        // name is no help, it ends in a hash.
        auto lastSlash = m_smData.smdPath.rfind('/');
        if (m_isAoc) {
            // The .ao's ClientAnimationController names the skeleton
            // (none: the mesh shows in bind pose).
            if (!m_aocSkeletonPath.empty()) {
                if (void* astNode = m_mgr->FindNodeByPath(m_aocSkeletonPath)) {
                    auto r = m_mgr->ReadFile(astNode);
                    if (r) {
                        m_rigAstBytes = std::move(r.value);
                        const auto s = m_aocSkeletonPath.find_last_of("/\\");
                        m_rigSourceName = (s != std::string::npos)
                            ? m_aocSkeletonPath.substr(s + 1) : m_aocSkeletonPath;
                    } else {
                        m_skeletonError = "read failed" + (r.error.empty() ? "" : ": " + r.error);
                    }
                }
            }
        } else if (lastSlash != std::string::npos) {
            const std::string dir = m_smData.smdPath.substr(0, lastSlash + 1);

            std::string smBase;
            {
                const auto smSlash = m_pending.path.rfind('/');
                std::string smName = (smSlash != std::string::npos)
                                     ? m_pending.path.substr(smSlash + 1)
                                     : m_pending.path;
                const auto smDot = smName.rfind('.');
                smBase = (smDot != std::string::npos) ? smName.substr(0, smDot) : smName;
            }

            bool loadedLocal = false;
            if (!smBase.empty()) {
                const std::string localAstPath = dir + smBase + ".ast";
                if (void* astNode = m_mgr->FindNodeByPath(localAstPath)) {
                    auto r = m_mgr->ReadFile(astNode);
                    if (r) {
                        m_rigAstBytes = std::move(r.value);
                        m_isStaticPropMesh = true;
                        m_rigSourceName = smBase + ".ast";
                        loadedLocal = true;
                    }
                }
            }

            if (!loadedLocal) {
                const std::string astPath = dir + "rig.ast";
                if (void* astNode = m_mgr->FindNodeByPath(astPath)) {
                    auto r = m_mgr->ReadFile(astNode);
                    if (r) {
                        m_rigAstBytes = std::move(r.value);
                        m_rigSourceName = "rig.ast";
                    }
                }
            }
        }
    } else if (ext == ".smd") {
        m_smdBytes = data;
    } else {
        m_error = "Unsupported extension: " + ext;
        m_loadState = MeshLoadState::Error;
        return;
    }

    m_loadState = MeshLoadState::UploadingGpu;
}

void MeshViewer::DoMainThreadUpload() {
    if (!m_rigAstBytes.empty()) {
        auto r = Parsers::ParseAst(m_rigAstBytes.data(), m_rigAstBytes.size());
        if (r) m_skeleton = std::move(r.value);
        else m_skeletonError = r.error.empty() ? std::string("does not parse") : r.error;
    }

    // The mesh first: LoadAllMaterials needs its number of submeshes.
    const std::string& smdPath = m_isSmFile ? m_smData.smdPath : m_pending.path;
    if (!m_smdBytes.empty()) {
        auto r = Parsers::ParseSmd(m_smdBytes.data(), m_smdBytes.size());
        if (r) {
            m_mesh = std::move(r.value);
        } else {
            FailMesh("Failed to parse .smd: " + smdPath + (r.error.empty() ? "" : " -- " + r.error));
            return;
        }
    }
    // An .smd can declare no geometry at all (rigs of effects): then the skeleton found for
    // the .sm is what there is to show.
    if (m_mesh.vertices.empty()) {
        if (m_skeleton.bones.empty()) {
            FailMesh("No geometry in .smd: " + smdPath);
            return;
        }
        m_skeletonOnlyNote = "No geometry in " + smdPath + ": showing its skeleton.";
        FinishLoad();
        return;
    }

    // The materials: their small textures now, the full ones as they are read (Update).
    if (m_isSmFile)
        m_material.LoadAllMaterials(m_smData, m_mesh.submeshRanges.size(), m_mgr);

    if (!m_renderer.CreateMeshBuffers(m_mesh, m_error)) {
        m_loadState = MeshLoadState::Error;
        return;
    }

    FinishLoad();
}

void MeshViewer::FinishLoad() {
    InitResolvedSkeleton();
    if (m_mesh.vertices.empty()) FitBoundsToBones();

    const auto bones = Animation::ComputeBoneBounds(m_resolvedSkeleton);
    if (bones.Valid()) {
        float center[3];
        bones.Center(center[0], center[1], center[2]);
        for (int i = 0; i < 3; ++i)
            m_followOffset[i] = 0.5f * (m_mesh.bboxMin[i] + m_mesh.bboxMax[i]) - center[i];
    }

    m_animPlayer.AttachSkeleton(&m_skeleton);
    m_camera.FitToBounds(m_mesh.bboxMin, m_mesh.bboxMax);

    m_loaded = true;
    m_loadState = MeshLoadState::Ready;
    ApplyKeptView();

    // Only the counts, the submesh ranges and the box of the mesh are read from here on.
    m_pending = {};
    m_smdBytes = {};
    m_rigAstBytes = {};
    m_mesh.vertices = {};
    m_mesh.indices = {};
}

void MeshViewer::TickLoadState() {
    if (m_loadState == MeshLoadState::Preparing) {
        if (!m_prepareFrameDrawn) {
            m_prepareFrameDrawn = true;
            return;
        }
        m_loadState = MeshLoadState::ReadingFiles;
        return;
    }
    try {
        if (m_loadState == MeshLoadState::ReadingFiles)
            DoMainThreadRead();
        else if (m_loadState == MeshLoadState::UploadingGpu)
            DoMainThreadUpload();
    } catch (const std::exception& e) {
        // The parsers refuse damaged files themselves; this is for what is left (no memory). An
        // exception that leaves Render ends the plugin.
        FailMesh(std::string("Loading failed: ") + e.what());
    }
}

void MeshViewer::ApplyKeptView() {
    if (!m_keptView.valid) return;
    m_camera = m_keptView.camera;
    m_renderMode = m_keptView.renderMode;
    if (!m_keptView.clip.empty()) {
        const auto& names = m_animPlayer.AnimNames();
        const auto it = std::find(names.begin(), names.end(), m_keptView.clip);
        if (it != names.end()) {
            const auto clip = static_cast<std::size_t>(it - names.begin());
            m_animPlayer.SelectAnimation(clip);
            if (m_animPlayer.SelectedAnimIndex() == clip) {
                if (m_keptView.time > 0.0f) m_animPlayer.SeekSeconds(m_keptView.time);
                if (m_keptView.playing) m_animPlayer.Play();
            }
        }
    }
    m_keptView = {};
}

void MeshViewer::DrawMeshLoadingSpinner(const char* status) {
    ImVec2 regionSize = ImGui::GetContentRegionAvail();
    if (regionSize.x < 10.0f || regionSize.y < 10.0f) return;

    ImVec2 cursor = ImGui::GetCursorScreenPos();
    ImVec2 center(cursor.x + regionSize.x * 0.5f, cursor.y + regionSize.y * 0.5f);
    float radius = 22.0f;
    float t = static_cast<float>(ImGui::GetTime());

    auto* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(cursor, ImVec2(cursor.x + regionSize.x, cursor.y + regionSize.y),
                      IM_COL32(0, 0, 0, 180));

    int segments = 12;
    for (int i = 0; i < segments; ++i) {
        float angle = t * 5.0f + static_cast<float>(i) * 3.14159265f * 2.0f / static_cast<float>(segments);
        float alpha = static_cast<float>(segments - i) / static_cast<float>(segments);
        ImVec2 p(center.x + cosf(angle) * radius, center.y + sinf(angle) * radius);
        dl->AddCircleFilled(p, 3.5f, IM_COL32(255, 255, 255, static_cast<int>(alpha * 255)));
    }

    if (status && status[0]) {
        ImVec2 tsz = ImGui::CalcTextSize(status);
        dl->AddText(ImVec2(center.x - tsz.x * 0.5f, center.y + radius + 10.0f),
                    IM_COL32(255, 255, 255, 255), status);
    }

    ImGui::Dummy(regionSize);
}

// The box of a file without geometry: around the bones in bind pose, never flat, so the camera
// has something to frame.
void MeshViewer::FitBoundsToBones() {
    const auto b = Animation::ComputeBoneBounds(m_resolvedSkeleton);
    const bool valid = b.Valid();
    const float lo[3] = { b.minX, b.minY, b.minZ };
    const float hi[3] = { b.maxX, b.maxY, b.maxZ };
    for (int i = 0; i < 3; ++i) {
        m_mesh.bboxMin[i] = valid ? lo[i] : -1.0f;
        m_mesh.bboxMax[i] = valid ? hi[i] :  1.0f;
        if (m_mesh.bboxMax[i] - m_mesh.bboxMin[i] < 0.01f) {
            m_mesh.bboxMin[i] -= 0.5f;
            m_mesh.bboxMax[i] += 0.5f;
        }
    }
}

void MeshViewer::InitResolvedSkeleton() {
    if (m_skeleton.bones.empty()) return;

    auto built = Parsers::BuildResolvedSkeleton(m_skeleton);
    if (!built.success) return;
    m_resolvedSkeleton = std::move(built.value);

    // The worldTransforms are the bind pose only now: from the first UpdatePose on they are the
    // clip's.
    {
        const auto& bones = m_resolvedSkeleton.bones;
        m_bindInverseWorld.resize(bones.size());
        m_skinningMatrices.resize(bones.size());
        for (std::size_t i = 0; i < bones.size(); ++i) {
            if (!Animation::MatrixMath::Inverse4x4(bones[i].worldTransform,
                                                    m_bindInverseWorld[i].data())) {
                // A singular bind matrix: the identity skins this bone wrong, but makes no NaN.
                std::memset(m_bindInverseWorld[i].data(), 0, 64);
                m_bindInverseWorld[i][0]  = 1.0f;
                m_bindInverseWorld[i][5]  = 1.0f;
                m_bindInverseWorld[i][10] = 1.0f;
                m_bindInverseWorld[i][15] = 1.0f;
            }
        }
    }
    m_paletteStale = true;
}

void MeshViewer::Render() {
    TickLoadState();

    if (m_loadState == MeshLoadState::Preparing
     || m_loadState == MeshLoadState::ReadingFiles) {
        DrawMeshLoadingSpinner("Reading files...");
        return;
    }
    if (m_loadState == MeshLoadState::UploadingGpu) {
        DrawMeshLoadingSpinner("Uploading to GPU...");
        return;
    }

    if (!m_error.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "Error: %s", m_error.c_str());
        RenderAocWarnings(kAllWarnings);   // no Info tab here: all of them
        return;
    }
    if (!m_loaded) {
        ImGui::TextDisabled("No mesh data loaded");
        return;
    }
    if (m_aocNoMesh) {
        // A broken parent can be what lost the skin: then say so instead of
        // claiming the file names none.
        if (m_aocWarnings.empty())
            ImGui::TextDisabled("Neither this file nor its parents name a skin mesh.");
        else
            ImGui::TextDisabled("No skin mesh found: the file or its parents could not be fully read.");
        RenderAocWarnings(kAllWarnings);
        return;
    }

    if (!m_renderer.AreShadersReady()) {
        ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.0f, 1.0f), "The graphics device refused the model view's shaders.");
        return;
    }

    // Here and not in the 3D view: the Info tab lists what is still loading.
    m_material.Update();

    // Every loaded file has the 3D view, a skeleton without a mesh too.
    if (ImGui::BeginTabBar("##MeshViewerTabs")) {
        if (ImGui::BeginTabItem("3D View")) {
            Render3DView();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Info")) {
            RenderInfoTab();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

void MeshViewer::Render3DView() {
    // The pose of this frame, before anything is drawn from it.
    m_animPlayer.Tick(ImGui::GetIO().DeltaTime);
    if (m_animPlayer.UpdatePose(m_resolvedSkeleton)) m_paletteStale = true;

    // Camera follow: the view stays on the animated model. Its middle is the middle of the
    // bones, shifted by how far the mesh stood from them in bind pose, so ticking Follow
    // moves nothing by itself. Zoom and angle stay the user's.
    if (m_animPanelState && m_animPanelState->followModel) {
        const auto b = Animation::ComputeBoneBounds(m_resolvedSkeleton);
        if (b.Valid()) {
            float cx, cy, cz;
            b.Center(cx, cy, cz);
            m_camera.SetTarget(cx + m_followOffset[0], cy + m_followOffset[1], cz + m_followOffset[2]);
        }
    }

    uint32_t triCount = m_renderer.GetIndexCount() / 3;
    ImGui::Text("%u vertices | %u triangles | %s", m_renderer.GetVertexCount(), triCount, m_filename.c_str());
    if (m_mesh.detectedStride > 0) {
        ImGui::SameLine();
        ImGui::TextDisabled("(stride %u)", m_mesh.detectedStride);
    }
    if (m_mesh.version > 0) {
        ImGui::SameLine();
        ImGui::TextDisabled("[v%02u%s]", m_mesh.version, m_mesh.version >= 3 ? ", DOLm" : "");
    }

    if (m_material.HasTexture()) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "[textured]");
    }

    GGPKExp::MeshViewSettings& vs =
        m_viewSettings ? *m_viewSettings : FallbackViewSettings();

    ImGui::SetNextItemWidth(100.0f);
    ImGui::Combo("##Mode", &m_renderMode, "Solid\0Wireframe\0Solid+Wire\0");
    ImGui::SameLine();
    if (ImGui::Checkbox("Grid", &vs.showGrid)) m_animPanelSettingsDirty = true;
    ImGui::SameLine();
    if (!m_resolvedSkeleton.bones.empty()) {
        if (ImGui::Checkbox("Bones", &vs.showBones)) m_animPanelSettingsDirty = true;
        ImGui::SameLine();
    }
    if (ImGui::SmallButton("Reset View")) {
        m_camera.FitToBounds(m_mesh.bboxMin, m_mesh.bboxMax);
    }

    if (!m_skeletonOnlyNote.empty())
        ImGui::TextDisabled("%s", m_skeletonOnlyNote.c_str());

    // An .ao that names no skeleton shows its mesh in bind pose; when a parent
    // could not be read, the skeleton may have been named there.
    if (m_isAoc && m_aocSkeletonPath.empty())
        RenderAocWarnings(1);

    // The clip panel stands at the right of the canvas when the skeleton has clips.
    static GGPKExp::AnimationPanelState s_fallbackPanelState;
    GGPKExp::AnimationPanelState& panelState =
        m_animPanelState ? *m_animPanelState : s_fallbackPanelState;

    const bool  hasAnim = !m_skeleton.animations.empty();
    const float panelW  = hasAnim
        ? GGPKExp::Animation::Width(panelState) + 4.0f   // the gap
        : 0.0f;

    ImVec2 canvasSize = ImGui::GetContentRegionAvail();
    const float fullPanelH = (std::max)(64.0f, canvasSize.y);
    canvasSize.x = (std::max)(64.0f, canvasSize.x - panelW);
    canvasSize.y = fullPanelH;

    ImVec2 canvasPos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##MeshCanvas", canvasSize,
                           ImGuiButtonFlags_MouseButtonLeft |
                           ImGuiButtonFlags_MouseButtonRight |
                           ImGuiButtonFlags_MouseButtonMiddle);

    m_camera.ProcessInput();

    int cw = static_cast<int>(canvasSize.x);
    int ch = static_cast<int>(canvasSize.y);

    if (m_paletteStale) {
        Animation::BuildSkinningPalette(m_resolvedSkeleton, m_bindInverseWorld,
                                        /*maxBones*/ kMaxSkinBones, m_skinningMatrices);
        m_paletteStale = false;
    }

    const float* palettePtr = nullptr;
    std::size_t  paletteCount = 0;
    if (!m_skinningMatrices.empty()) {
        palettePtr   = m_skinningMatrices[0].data();
        paletteCount = m_skinningMatrices.size();
    }
    m_renderer.RenderScene(cw, ch, m_camera, m_material, m_mesh, m_renderMode,
                           palettePtr, paletteCount);

    if (m_renderer.GetRenderTargetSRV()) {
        ImGui::SetCursorScreenPos(canvasPos);
        ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(m_renderer.GetRenderTargetSRV())), canvasSize);
    }

    if (vs.showGrid || vs.showBones) {
        float vp[16];
        float aspect = canvasSize.x / canvasSize.y;
        m_camera.BuildVPMatrix(vp, aspect);

        const float nearPlane = m_camera.NearPlane();
        const auto toScreen = [&](const ImVec2& ndc) {
            return ImVec2(canvasPos.x + (ndc.x * 0.5f + 0.5f) * canvasSize.x,
                          canvasPos.y + (-ndc.y * 0.5f + 0.5f) * canvasSize.y);
        };

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const auto line = [&](const float (&from)[3], const float (&to)[3], ImU32 color, float thickness) {
            ImVec2 a, b;
            if (MeshCamera::ProjectSegment(vp, nearPlane, from, to, a, b))
                dl->AddLine(toScreen(a), toScreen(b), color, thickness);
        };

        // The lines stay on the canvas, off the rows above it.
        dl->PushClipRect(canvasPos, ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y), true);

        if (vs.showGrid) {
            float dx = m_mesh.bboxMax[0] - m_mesh.bboxMin[0];
            float dy = m_mesh.bboxMax[1] - m_mesh.bboxMin[1];
            float maxSpan = (std::max)(dx, dy);
            if (maxSpan < 1.0f) maxSpan = 1.0f;

            float gridStep = 1.0f;
            float target = maxSpan / 10.0f;
            if (target >= 100.0f) gridStep = 100.0f;
            else if (target >= 50.0f) gridStep = 50.0f;
            else if (target >= 20.0f) gridStep = 20.0f;
            else if (target >= 10.0f) gridStep = 10.0f;
            else if (target >= 5.0f) gridStep = 5.0f;
            else if (target >= 2.0f) gridStep = 2.0f;
            else if (target >= 1.0f) gridStep = 1.0f;
            else if (target >= 0.5f) gridStep = 0.5f;
            else gridStep = 0.1f;

            float gridExtent = gridStep * 10.0f;
            float gridZ = m_mesh.bboxMax[2];
            ImU32 gridCol = IM_COL32(255, 255, 255, 35);

            for (int i = -10; i <= 10; ++i) {
                const float at = gridStep * static_cast<float>(i);
                line({ at, -gridExtent, gridZ }, { at, gridExtent, gridZ }, gridCol, 1.0f);
                line({ -gridExtent, at, gridZ }, { gridExtent, at, gridZ }, gridCol, 1.0f);
            }

            const float axLen = gridExtent * 0.6f;
            line({ 0, 0, gridZ }, { axLen, 0, gridZ }, IM_COL32(220, 60, 60, 200), 2.0f);
            line({ 0, 0, gridZ }, { 0, axLen, gridZ }, IM_COL32(60, 200, 60, 200), 2.0f);
            line({ 0, 0, gridZ }, { 0, 0, gridZ - axLen }, IM_COL32(60, 100, 220, 200), 2.0f);
        }

        // Bone skeleton. A failed hierarchy walk draws the joints alone.
        if (vs.showBones) {
            const ImU32 boneCol = IM_COL32(0, 255, 200, 220);
            const ImU32 jointCol = IM_COL32(255, 255, 0, 255);
            const auto& bones = m_resolvedSkeleton.bones;
            for (const auto& bone : bones) {
                const float (&w)[16] = bone.worldTransform;
                const float pos[3] = { w[12], w[13], w[14] };
                if (!IsDrawable(pos)) continue;

                if (m_resolvedSkeleton.walkSucceeded && bone.arrayParent < bones.size()) {
                    const float (&p)[16] = bones[bone.arrayParent].worldTransform;
                    const float parent[3] = { p[12], p[13], p[14] };
                    if (IsDrawable(parent)) line(parent, pos, boneCol, 2.0f);
                }
                ImVec2 joint, same;
                if (MeshCamera::ProjectSegment(vp, nearPlane, pos, pos, joint, same))
                    dl->AddCircleFilled(toScreen(joint), 3.0f, jointCol);
            }
        }

        dl->PopClipRect();
    }

    // The image is the last item, so SameLine puts the panel beside it at the same height.
    if (hasAnim) {
        ImGui::SameLine(0.0f, 4.0f);
        const bool changed =
            GGPKExp::Animation::RenderAnimationSidePanel(m_animPlayer,
                                                         panelState,
                                                         m_playbackSpeed,
                                                         fullPanelH);
        if (changed) {
            m_animPanelSettingsDirty = true;
        }
    }
}

void MeshViewer::RenderAocWarnings(std::size_t maxShown) const {
    if (m_aocWarnings.empty() || maxShown == 0) return;
    const ImVec4 kWarnColor(1.0f, 0.75f, 0.3f, 1.0f);
    const std::size_t shown = (std::min)(maxShown, m_aocWarnings.size());
    ImGui::PushTextWrapPos(0.0f);
    for (std::size_t i = 0; i < shown; ++i)
        ImGui::TextColored(kWarnColor, "Warning: %s", m_aocWarnings[i].c_str());
    if (shown < m_aocWarnings.size())
        ImGui::TextDisabled("%zu more in the Info tab.", m_aocWarnings.size() - shown);
    ImGui::PopTextWrapPos();
}

void MeshViewer::RenderInfoTab() {
    const std::string text = BuildInfoText();
    if (ImGui::SmallButton("Copy")) {
        ImGui::SetClipboardText(text.c_str());
    }
    ImGui::Separator();
    ImGui::BeginChild("##InfoScroll", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::TextUnformatted(text.c_str(), text.c_str() + text.size());
    ImGui::EndChild();
}

std::string MeshViewer::BuildInfoText() const {
    std::string s;
    auto line = [&s](const std::string& text) {
        s += text;
        s += '\n';
    };

    line("File: " + m_path);
    if (m_isAoc) {
        line("Skin mesh: " + (m_aocSkinPath.empty() ? std::string("(none)") : m_aocSkinPath));
        if (!m_aocWarnings.empty()) {
            line("Warnings (" + std::to_string(m_aocWarnings.size()) + "):");
            for (const auto& w : m_aocWarnings) line("  " + w);
        }
    }
    if (m_isSmFile && !m_smData.smdPath.empty())
        line("Mesh data: " + m_smData.smdPath);

    if (m_mesh.vertexCount > 0) {
        line("Vertices: " + std::to_string(m_mesh.vertexCount));
        line("Triangles: " + std::to_string(m_mesh.triangleCount));
        line("Submeshes: " + std::to_string(m_mesh.submeshRanges.size()));
        if (m_mesh.levelCount > 1)
            line("Levels of detail: " + std::to_string(m_mesh.levelCount) + " (the finest is shown)");
    }

    // m_rigSourceName is set once the file was read, m_skeletonError when it does not parse
    // or an .ao's cannot be read.
    const std::string notLoaded = m_skeletonError.empty()
        ? std::string(m_rigSourceName.empty() ? " (not found)" : "")
        : " (not loaded: " + m_skeletonError + ")";
    if (m_isAoc) {
        line("Skeleton: " + (m_aocSkeletonPath.empty() ? std::string("(none named)")
                                                       : m_aocSkeletonPath + notLoaded));
    } else if (m_isSmFile) {
        if (m_rigSourceName.empty()) {
            const auto dot = m_filename.rfind('.');
            const std::string smBase = (dot != std::string::npos) ? m_filename.substr(0, dot) : m_filename;
            line("Skeleton: (not found: no " + smBase + ".ast or rig.ast next to the mesh data)");
        } else {
            line("Skeleton: " + m_rigSourceName + (m_isStaticPropMesh ? " (local)" : " (shared)") + notLoaded);
        }
    }
    if (!m_skeleton.bones.empty())
        line("Bones: " + std::to_string(m_skeleton.bones.size()));
    line("Animation clips: " + std::to_string(m_skeleton.animations.size()));
    // Clips behind a damaged record are missing from the list.
    if (!m_skeleton.animationParseWarning.empty())
        line("Animation warning: " + m_skeleton.animationParseWarning);

    const auto& materials = m_material.GetMaterials();
    if (!materials.empty()) {
        line("Textures (" + std::to_string(materials.size()) + "):");
        for (const MaterialTex& mat : materials) {
            if (mat.matPath.empty()) {
                line("  (no material)");
                continue;
            }
            std::string state;
            if (mat.ddsPath.empty())
                state = "  (no texture found in the material)";
            else if (mat.pending)
                state = "  (loading)";
            else if (mat.quality == MaterialTex::Quality::Small)
                state = "  (only its small copy is installed)";
            else if (mat.quality == MaterialTex::Quality::None)
                state = "  (not loaded)";
            line("  " + mat.matPath + (mat.ddsPath.empty() ? "" : "  -> " + mat.ddsPath) + state);
        }
    }
    return s;
}

} // namespace GGPKExp
