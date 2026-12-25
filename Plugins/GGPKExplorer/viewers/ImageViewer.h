#pragma once
#include "IViewer.h"
#include <string>
#include <vector>
#include <cstdint>
#include <memory>
#include <d3d11.h>
#include <wrl/client.h>
#include <imgui.h>

namespace DirectX { class ScratchImage; }

namespace GGPKExp {

class ImageViewer : public IViewer {
public:
    ImageViewer();
    ~ImageViewer();

    void Initialize(ID3D11Device* device);
    void LoadData(std::vector<uint8_t> data, const std::string& path) override;
    void Clear() override;
    void Render() override;
    // Writes the picture on screen as a PNG; the line under the toolbar says how it went.
    bool ExportPNG(const std::string& outputPath);

private:
    ID3D11Device* m_device = nullptr;  // the host's, not owned
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_srv;
    int m_width = 0;
    int m_height = 0;
    float m_zoom = 1.0f;
    ImVec2 m_pan{0, 0};
    bool m_fitRequested = false;       // resolved in the image area, whose size it needs
    bool m_dragging = false;
    ImGuiMouseButton m_dragButton = ImGuiMouseButton_Left;
    ImVec2 m_dragStart{0, 0};
    ImVec2 m_panStart{0, 0};
    std::string m_formatName;

    std::vector<uint8_t> m_rawData;    // the picture on screen: the file, or one slice of it as a .dds
    bool m_isDDS = false;

    // Cube maps, texture arrays and volume textures hold several pictures, and the screen shows
    // one plain texture: the file is kept decoded here and one face / layer / slice is shown.
    std::unique_ptr<DirectX::ScratchImage> m_slices;
    const char* m_sliceKind = "";
    int m_sliceCount = 0;
    int m_slice = 0;

    std::string m_exportStatus;
    bool m_exportFailed = false;

    void ReleaseTexture();
    bool LoadDDS();
    bool LoadSlices();
    bool ShowSlice(int index);
    bool LoadRaster(const uint8_t* data, size_t size);
    bool CreateTextureFromRGBA(const uint8_t* pixels, int w, int h);

    static std::string DXGIFormatToString(DXGI_FORMAT fmt);
};

} // namespace GGPKExp
