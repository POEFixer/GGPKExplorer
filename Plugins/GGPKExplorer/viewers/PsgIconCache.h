#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <imgui.h>

#include <string>
#include <unordered_map>

namespace GGPKExp {

class GGPKManager;

// The skill tree's icon textures by archive path. PsgViewer loads them a few per frame and keeps
// the texture ids it draws; the cache owns the views, so Clear() must not run between drawing a
// frame and rendering it.
class PsgIconCache {
public:
    void Initialize(ID3D11Device* device, GGPKManager* manager);

    // The icon's texture id, loaded on the first call for its path; 0 when it cannot be loaded.
    ImTextureID Load(const std::string& ggpkPath);

    void Clear();

    size_t LoadedCount() const { return m_textures.size(); }

private:
    ID3D11Device* m_device = nullptr;
    GGPKManager* m_manager = nullptr;
    // Keyed by lowercase path for case-insensitive lookup.
    std::unordered_map<std::string, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> m_textures;

    static std::string NormalizeKey(const std::string& path);
};

} // namespace GGPKExp
