#include "PsgIconCache.h"
#include "DdsTexture.h"
#include "../core/GGPKManager.h"

#include <cctype>

namespace GGPKExp {

void PsgIconCache::Initialize(ID3D11Device* device, GGPKManager* manager) {
    m_device = device;
    m_manager = manager;
}

std::string PsgIconCache::NormalizeKey(const std::string& path) {
    std::string out = path;
    for (auto& c : out) {
        if (c == '\\') c = '/';
        else c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

ImTextureID PsgIconCache::Load(const std::string& ggpkPath) {
    if (!m_device || !m_manager) return ImTextureID{};

    std::string key = NormalizeKey(ggpkPath);
    if (const auto it = m_textures.find(key); it != m_textures.end())
        return reinterpret_cast<ImTextureID>(it->second.Get());

    void* nodePtr = m_manager->FindNodeByPath(ggpkPath);
    if (!nodePtr) return ImTextureID{};
    const auto readResult = m_manager->ReadFile(nodePtr);
    if (!readResult || readResult.value.empty()) return ImTextureID{};

    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    if (FAILED(CreateDdsView(m_device, readResult.value.data(), readResult.value.size(), view.GetAddressOf())) || !view)
        return ImTextureID{};

    const ImTextureID id = reinterpret_cast<ImTextureID>(view.Get());
    m_textures.emplace(std::move(key), std::move(view));
    return id;
}

void PsgIconCache::Clear() {
    m_textures.clear();
}

} // namespace GGPKExp
