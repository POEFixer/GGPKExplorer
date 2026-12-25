// Plugins/GGPKExplorer/viewers/DdsTexture.h
// Creating a texture from the bytes of a .dds file. NVIDIA's driver (nvwgf2umx.dll) has crashed in
// that call on some textures: the fault is caught here and reads as a failed load.
#pragma once
#include <Windows.h>
#include <DDSTextureLoader11.h>
#include <d3d11.h>
#include <cstddef>
#include <cstdint>

namespace GGPKExp {

// `view` is a new reference on success. Only the driver call is guarded: no destructor runs for a
// structured exception, so nothing that owns memory may live in this function.
inline HRESULT CreateDdsView(ID3D11Device* device, const uint8_t* bytes, size_t size, ID3D11ShaderResourceView** view) {
    *view = nullptr;
    __try {
        return DirectX::CreateDDSTextureFromMemory(device, bytes, size, nullptr, view);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        *view = nullptr;
        return E_FAIL;
    }
}

} // namespace GGPKExp
