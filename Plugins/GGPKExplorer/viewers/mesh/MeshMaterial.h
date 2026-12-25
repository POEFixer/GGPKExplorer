#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <d3d11.h>
#include <wrl/client.h>
#include "../../core/parsers/SmParser.h"

namespace GGPKExp {

class GGPKManager;

/// How a material is drawn: Opaque forces alpha to 1, AlphaBlend blends by the texture's alpha.
enum class BlendMode : uint8_t {
    Opaque     = 0,
    AlphaBlend = 1,
};

/// One material line of the .sm and its diffuse texture
struct MaterialTex {
    enum class Quality : uint8_t {
        None,      // no texture is shown (yet)
        Small,     // the small copy; the full texture is on its way, or not installed
        Full,
    };
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    std::string matPath;
    std::string ddsPath;                       // the texture the .mat names, "" if none
    Quality     quality = Quality::None;
    bool        pending = false;               // the full texture is still being read
    BlendMode   blendMode = BlendMode::Opaque;
};

/// Loads the mesh's material textures from the archive.
///
/// The small copies are there at once; the full textures (0.7 MB on average, up to 22 MB) are
/// read on a thread of this object. Clear() cancels them without waiting for the read in
/// flight, whose result is dropped. Everything else runs on the drawing thread.
class MeshMaterial {
public:
    MeshMaterial() = default;
    ~MeshMaterial();
    MeshMaterial(const MeshMaterial&) = delete;
    MeshMaterial& operator=(const MeshMaterial&) = delete;

    /// Creates the white fallback texture on `device`; nothing when it exists.
    void Initialize(ID3D11Device* device);
    void Clear();

    /// Loads the materials of a .sm. Submeshes its lines do not reach stay without a material.
    void LoadAllMaterials(const Parsers::SmData& smData, size_t submeshCount, GGPKManager* mgr);

    /// Once per frame: puts one full texture that was read since on the GPU.
    void Update();

    /// One entry per material line of the .sm, in its order.
    const std::vector<MaterialTex>& GetMaterials() const { return m_materials; }
    /// The material of a submesh, nullptr when it has none.
    const MaterialTex* ForSubmesh(size_t submesh) const;
    bool HasTexture() const;

    ID3D11ShaderResourceView* GetFallbackSRV() const { return m_white.Get(); }

private:
    struct TextureJob {
        uint64_t     load = 0;                  // the model load it belongs to
        size_t       material = 0;              // the first material that uses the texture
        GGPKManager* mgr = nullptr;
        std::string  path;
    };
    struct FullTexture {
        size_t               material = 0;
        std::vector<uint8_t> dds;               // empty: it could not be read
    };

    void ReadMaterialFile(GGPKManager* mgr, MaterialTex& out) const;
    void ReaderLoop();
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> CreateTexture(const std::vector<uint8_t>& dds) const;

    ID3D11Device* m_device = nullptr;  // the host's, not owned

    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_white;   // 1x1, for submeshes without a texture
    std::vector<MaterialTex> m_materials;
    std::vector<uint32_t>    m_submeshMaterial;                 // index into m_materials per submesh

    size_t                   m_unread = 0;                      // full textures still to come

    // Shared with the reading thread, which starts with the first model that has a texture
    // and ends with this object.
    static constexpr size_t kMaxWaiting = 2;                    // textures read ahead of the GPU
    std::thread              m_reader;
    std::mutex               m_mutex;
    std::condition_variable  m_changed;
    std::deque<TextureJob>   m_jobs;
    std::deque<FullTexture>  m_ready;
    uint64_t                 m_load = 0;                        // moves with every Clear()
    bool                     m_quit = false;
};

} // namespace GGPKExp
