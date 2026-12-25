#include "MeshMaterial.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <DDSTextureLoader11.h>
#include <json.hpp>

#include "../../core/GGPKManager.h"

namespace GGPKExp {

void MeshMaterial::Initialize(ID3D11Device* device) {
    if (m_device == device && m_white) return;
    m_device = device;
    m_white.Reset();
    if (!m_device) return;

    const uint32_t whitePixel = 0xFFFFFFFF;
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = 1;
    desc.Height = 1;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA initData = {};
    initData.pSysMem = &whitePixel;
    initData.SysMemPitch = 4;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    if (FAILED(m_device->CreateTexture2D(&desc, &initData, tex.GetAddressOf()))) return;
    m_device->CreateShaderResourceView(tex.Get(), nullptr, m_white.GetAddressOf());
}

MeshMaterial::~MeshMaterial() {
    if (!m_reader.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
    }
    m_changed.notify_all();
    m_reader.join();
}

void MeshMaterial::Clear() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ++m_load;
        m_jobs.clear();
        m_ready.clear();
    }
    m_unread = 0;
    m_materials.clear();
    m_submeshMaterial.clear();
}

const MaterialTex* MeshMaterial::ForSubmesh(size_t submesh) const {
    return submesh < m_submeshMaterial.size() ? &m_materials[m_submeshMaterial[submesh]] : nullptr;
}

bool MeshMaterial::HasTexture() const {
    return std::any_of(m_materials.begin(), m_materials.end(),
                       [](const MaterialTex& m) { return m.srv != nullptr; });
}

Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> MeshMaterial::CreateTexture(
    const std::vector<uint8_t>& dds) const {
    // Mips above 2048 are left out: more than the view can show, and a bigger upload.
    constexpr size_t kMaxTextureSize = 2048;
    // Half of the color textures carry an sRGB format, half do not, with the same kind of
    // values in both. The view is lit and shown without a gamma step: read as sRGB, the
    // first half would come out far too dark.
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    DirectX::CreateDDSTextureFromMemoryEx(m_device, dds.data(), dds.size(), kMaxTextureSize,
                                          D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0,
                                          DirectX::DDS_LOADER_IGNORE_SRGB, nullptr, srv.GetAddressOf());
    return srv;
}

void MeshMaterial::LoadAllMaterials(const Parsers::SmData& smData, size_t submeshCount, GGPKManager* mgr) {
    Clear();
    if (!mgr || !m_device) return;

    // Each texture is read once, however many materials share it.
    std::deque<TextureJob> wanted;
    m_materials.resize(smData.materialPaths.size());
    for (size_t i = 0; i < m_materials.size(); ++i) {
        MaterialTex& mat = m_materials[i];
        mat.matPath = smData.materialPaths[i].path;
        ReadMaterialFile(mgr, mat);
        if (mat.ddsPath.empty()) continue;

        mat.pending = true;
        const auto first = std::find_if(wanted.begin(), wanted.end(),
                                        [&](const TextureJob& w) { return w.path == mat.ddsPath; });
        if (first != wanted.end()) {
            mat.srv = m_materials[first->material].srv;
            mat.quality = m_materials[first->material].quality;
            continue;
        }
        wanted.push_back({ 0, i, mgr, mat.ddsPath });
        if (const auto smallCopy = mgr->ReadSmallTexture(mat.ddsPath)) {
            mat.srv = CreateTexture(smallCopy.value);
            if (mat.srv) mat.quality = MaterialTex::Quality::Small;
        }
    }

    // Each entry covers its count of consecutive submeshes; what a damaged file counts beyond
    // the mesh is dropped.
    m_submeshMaterial.reserve(submeshCount);
    for (size_t i = 0; i < m_materials.size(); ++i) {
        const size_t count = (std::max)(smData.materialPaths[i].submeshCount, 1u);
        const size_t take = (std::min)(count, submeshCount - m_submeshMaterial.size());
        m_submeshMaterial.insert(m_submeshMaterial.end(), take, static_cast<uint32_t>(i));
    }

    if (wanted.empty()) return;
    m_unread = wanted.size();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (TextureJob& job : wanted) job.load = m_load;
        m_jobs = std::move(wanted);
    }
    if (!m_reader.joinable()) m_reader = std::thread(&MeshMaterial::ReaderLoop, this);
    m_changed.notify_all();
}

// The reading thread. Nothing may leave it as an exception: that would end the program.
void MeshMaterial::ReaderLoop() {
    std::unique_lock<std::mutex> lock(m_mutex);
    for (;;) {
        m_changed.wait(lock, [this] { return m_quit || (!m_jobs.empty() && m_ready.size() < kMaxWaiting); });
        if (m_quit) return;
        const TextureJob job = std::move(m_jobs.front());
        m_jobs.pop_front();
        lock.unlock();

        FullTexture texture;
        texture.material = job.material;
        try {
            auto r = job.mgr->ReadTexture(job.path);
            if (r) texture.dds = std::move(r.value);
        } catch (...) {
            // Reported as not read, like every other failure.
        }

        lock.lock();
        if (job.load == m_load) m_ready.push_back(std::move(texture));
    }
}

void MeshMaterial::Update() {
    if (m_unread == 0) return;
    FullTexture texture;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_ready.empty()) return;
        texture = std::move(m_ready.front());
        m_ready.pop_front();
    }
    m_changed.notify_all();
    --m_unread;

    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    if (!texture.dds.empty()) srv = CreateTexture(texture.dds);
    const std::string path = m_materials[texture.material].ddsPath;
    for (MaterialTex& mat : m_materials) {
        if (mat.ddsPath != path) continue;
        mat.pending = false;
        if (!srv) continue;   // the small copy stays
        mat.srv = srv;
        mat.quality = MaterialTex::Quality::Full;
    }
}

// Reads the .mat: how the material blends and which texture is its diffuse one. Without a
// readable .mat it stays opaque and untextured.
void MeshMaterial::ReadMaterialFile(GGPKManager* mgr, MaterialTex& out) const {
    void* matNode = mgr->FindNodeByPath(out.matPath);
    if (!matNode) return;

    const auto matFile = mgr->ReadFile(matNode);
    if (!matFile || matFile.value.empty()) return;
    const std::vector<uint8_t>& matData = matFile.value;

    std::string matText;
    {
        size_t start = 0;
        if (matData.size() >= 2 && matData[0] == 0xFF && matData[1] == 0xFE) start = 2;
        for (size_t i = start; i + 1 < matData.size(); i += 2) {
            uint16_t ch;
            std::memcpy(&ch, matData.data() + i, 2);
            if (ch < 128) matText += static_cast<char>(ch);
        }
    }
    if (matText.empty()) return;

    std::string ddsPath;
    std::string fallbackDds;

    try {
        auto matJson = nlohmann::json::parse(matText);

        // How the material blends: the .mat's own word (6% of them have one), else the shader
        // graphs it is built from, else its path. Shipped words (24.12.2026): "Opaque", and once
        // each "AlphaBlend" and "AlphaTestWithShadow", which leaves it to the other two signs.
        auto detectBlendMode = [&]() {
            auto it = matJson.find("defaultgraph");
            if (it != matJson.end() && it->is_object()) {
                auto ov = it->find("overriden_blend_mode");
                if (ov != it->end() && ov->is_string()) {
                    std::string v = ov->get<std::string>();
                    if (v == "Opaque") { out.blendMode = BlendMode::Opaque; return; }
                    if (v == "Alpha" || v == "AlphaBlend" || v == "Transparent")
                        { out.blendMode = BlendMode::AlphaBlend; return; }
                    if (v == "Additive") { out.blendMode = BlendMode::AlphaBlend; return; }
                }
            }
            auto gi = matJson.find("graphinstances");
            if (gi != matJson.end() && gi->is_array()) {
                for (const auto& inst : *gi) {
                    if (!inst.is_object()) continue;
                    auto p = inst.find("parent");
                    if (p == inst.end() || !p->is_string()) continue;
                    std::string parent = p->get<std::string>();
                    if (parent.find("ForceAdditive.fxgraph") != std::string::npos ||
                        parent.find("SoftAlphaParticle.fxgraph") != std::string::npos ||
                        parent.find("LuminanceAlpha.fxgraph") != std::string::npos ||
                        parent.find("DisableZWrites.fxgraph") != std::string::npos) {
                        out.blendMode = BlendMode::AlphaBlend;
                        return;
                    }
                }
            }
            std::string pathLower = out.matPath;
            std::transform(pathLower.begin(), pathLower.end(), pathLower.begin(), ::tolower);
            if (pathLower.find("/effects/") != std::string::npos ||
                pathLower.find("_glow") != std::string::npos ||
                pathLower.find("ghost") != std::string::npos ||
                pathLower.find("transparentobjects") != std::string::npos) {
                out.blendMode = BlendMode::AlphaBlend;
                return;
            }
        };
        detectBlendMode();

        std::function<void(const nlohmann::json&)> findDds = [&](const nlohmann::json& j) {
            if (j.is_object()) {
                for (auto& [key, val] : j.items()) {
                    if (key == "path" && val.is_string()) {
                        std::string p = val.get<std::string>();
                        std::string pLower = p;
                        std::transform(pLower.begin(), pLower.end(), pLower.begin(), ::tolower);
                        if (pLower.size() > 4 && pLower.substr(pLower.size() - 4) == ".dds") {
                            // For a .mat without a color texture: the first that is not plainly another kind.
                            bool isNonDiffuse =
                                pLower.find("_normal") != std::string::npos ||
                                pLower.find("_nrm")    != std::string::npos ||
                                pLower.find("_rough")  != std::string::npos ||
                                pLower.find("_mask")   != std::string::npos ||
                                pLower.find("_ao")     != std::string::npos ||
                                pLower.find("_spec")   != std::string::npos ||
                                pLower.find("_gloss")  != std::string::npos;
                            if (fallbackDds.empty() && !isNonDiffuse)
                                fallbackDds = p;
                            if (pLower.find("_colour") != std::string::npos ||
                                pLower.find("_color") != std::string::npos ||
                                pLower.find("_basecolour") != std::string::npos ||
                                pLower.find("_basecolor") != std::string::npos ||
                                pLower.find("_albedo") != std::string::npos ||
                                pLower.find("_diffuse") != std::string::npos ||
                                pLower.find("_diff") != std::string::npos) {
                                ddsPath = p;
                            }
                        }
                    }
                    findDds(val);
                }
            } else if (j.is_array()) {
                for (auto& elem : j) findDds(elem);
            }
        };
        findDds(matJson);
    } catch (...) {
        return;
    }

    out.ddsPath = ddsPath.empty() ? fallbackDds : ddsPath;
}

} // namespace GGPKExp
