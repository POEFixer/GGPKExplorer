#include "ImageViewer.h"
#include "DdsTexture.h"

#include <DirectXTex.h>
#include <stb_image.h>

#include "../core/ImageExport.h"
#include "../core/PathUtils.h"
#include "../ui/FileDialogs.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace GGPKExp {

static std::string ToLowerExt(const std::string& filename) {
    auto dot = filename.rfind('.');
    if (dot == std::string::npos) return {};
    std::string ext = filename.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

static bool IsDDSData(const uint8_t* data, size_t size) {
    if (size < 4) return false;
    return data[0] == 'D' && data[1] == 'D' && data[2] == 'S' && data[3] == ' ';
}

std::string ImageViewer::DXGIFormatToString(DXGI_FORMAT fmt) {
    switch (fmt) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:       return "R8G8B8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:  return "R8G8B8A8_UNORM_SRGB";
    case DXGI_FORMAT_B8G8R8A8_UNORM:       return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:  return "B8G8R8A8_UNORM_SRGB";
    case DXGI_FORMAT_B8G8R8X8_UNORM:       return "B8G8R8X8_UNORM";
    case DXGI_FORMAT_R16G16B16A16_FLOAT:   return "R16G16B16A16_FLOAT";
    case DXGI_FORMAT_R32G32B32A32_FLOAT:   return "R32G32B32A32_FLOAT";
    case DXGI_FORMAT_R10G10B10A2_UNORM:    return "R10G10B10A2_UNORM";
    case DXGI_FORMAT_BC1_UNORM:            return "BC1 (DXT1)";
    case DXGI_FORMAT_BC1_UNORM_SRGB:       return "BC1 (DXT1) sRGB";
    case DXGI_FORMAT_BC2_UNORM:            return "BC2 (DXT3)";
    case DXGI_FORMAT_BC2_UNORM_SRGB:       return "BC2 (DXT3) sRGB";
    case DXGI_FORMAT_BC3_UNORM:            return "BC3 (DXT5)";
    case DXGI_FORMAT_BC3_UNORM_SRGB:       return "BC3 (DXT5) sRGB";
    case DXGI_FORMAT_BC4_UNORM:            return "BC4";
    case DXGI_FORMAT_BC4_SNORM:            return "BC4 Signed";
    case DXGI_FORMAT_BC5_UNORM:            return "BC5";
    case DXGI_FORMAT_BC5_SNORM:            return "BC5 Signed";
    case DXGI_FORMAT_BC6H_UF16:            return "BC6H (unsigned)";
    case DXGI_FORMAT_BC6H_SF16:            return "BC6H (signed)";
    case DXGI_FORMAT_BC7_UNORM:            return "BC7";
    case DXGI_FORMAT_BC7_UNORM_SRGB:       return "BC7 sRGB";
    case DXGI_FORMAT_R8_UNORM:             return "R8_UNORM";
    case DXGI_FORMAT_A8_UNORM:             return "A8_UNORM";
    case DXGI_FORMAT_R8G8_UNORM:           return "R8G8_UNORM";
    default: {
        char buf[32];
        snprintf(buf, sizeof(buf), "DXGI Format %d", static_cast<int>(fmt));
        return buf;
    }
    }
}

ImageViewer::ImageViewer() = default;

ImageViewer::~ImageViewer() {
    ReleaseTexture();
}

void ImageViewer::Initialize(ID3D11Device* device) {
    m_device = device;
}

void ImageViewer::ReleaseTexture() {
    m_srv.Reset();
    m_width = 0;
    m_height = 0;
}

void ImageViewer::Clear() {
    FileDialogs::Shared().CloseFor(this);   // its answer was for the picture that goes
    ReleaseTexture();
    m_rawData.clear();
    m_isDDS = false;
    m_slices.reset();
    m_sliceCount = 0;
    m_slice = 0;
    m_exportStatus.clear();
    m_zoom = 1.0f;
    m_pan = {0, 0};
    m_fitRequested = false;
    m_dragging = false;
    m_formatName.clear();
    m_loaded = false;
    m_error.clear();
}

bool ImageViewer::LoadDDS() {
    const HRESULT hr = CreateDdsView(m_device, m_rawData.data(), m_rawData.size(), m_srv.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        char buf[128];
        snprintf(buf, sizeof(buf), "Failed to load DDS texture (HRESULT 0x%08lX)", hr);
        m_error = buf;
        return false;
    }

    // ImGui draws plain 2D textures: anything else is shown one slice at a time.
    D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
    m_srv->GetDesc(&viewDesc);
    if (viewDesc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D) return LoadSlices();

    Microsoft::WRL::ComPtr<ID3D11Resource> res;
    m_srv->GetResource(res.GetAddressOf());
    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    if (res && SUCCEEDED(res.As(&tex)) && tex) {
        D3D11_TEXTURE2D_DESC desc{};
        tex->GetDesc(&desc);
        m_width = static_cast<int>(desc.Width);
        m_height = static_cast<int>(desc.Height);
        m_formatName = "DDS " + DXGIFormatToString(desc.Format);
    }

    return true;
}

bool ImageViewer::LoadSlices() {
    ReleaseTexture();
    DirectX::TexMetadata metadata{};
    auto slices = std::make_unique<DirectX::ScratchImage>();
    const HRESULT hr = DirectX::LoadFromDDSMemory(m_rawData.data(), m_rawData.size(),
                                                  DirectX::DDS_FLAGS_NONE, &metadata, *slices);
    if (FAILED(hr)) {
        m_error = "Failed to read the slices of this DDS texture";
        return false;
    }
    m_slices = std::move(slices);
    m_sliceKind = metadata.IsVolumemap() ? "Slice" : metadata.IsCubemap() ? "Face" : "Layer";
    m_sliceCount = static_cast<int>(metadata.IsVolumemap() ? metadata.depth : metadata.arraySize);
    return ShowSlice(0);
}

// Loads one slice the way a file with only that picture is loaded; m_rawData becomes that file, so
// Export PNG writes what is on screen.
bool ImageViewer::ShowSlice(int index) {
    const bool volume = m_slices->GetMetadata().IsVolumemap();
    const DirectX::Image* image = volume ? m_slices->GetImage(0, 0, static_cast<size_t>(index))
                                         : m_slices->GetImage(0, static_cast<size_t>(index), 0);
    DirectX::Blob file;
    if (!image || FAILED(DirectX::SaveToDDSMemory(*image, DirectX::DDS_FLAGS_NONE, file))) {
        m_error = "Failed to read a slice of this DDS texture";
        return false;
    }
    m_slice = index;
    const auto* bytes = static_cast<const uint8_t*>(file.GetBufferPointer());
    m_rawData.assign(bytes, bytes + file.GetBufferSize());
    return LoadDDS();
}

bool ImageViewer::LoadRaster(const uint8_t* data, size_t size) {
    int w = 0, h = 0, comp = 0;
    unsigned char* pixels = stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &comp, 4);
    if (!pixels) {
        m_error = "Failed to decode image: ";
        m_error += stbi_failure_reason();
        return false;
    }

    bool ok = CreateTextureFromRGBA(pixels, w, h);
    stbi_image_free(pixels);

    if (!ok) {
        m_error = "Failed to create GPU texture from image data";
        return false;
    }

    m_width = w;
    m_height = h;

    const char* compName = "RGBA";
    switch (comp) {
    case 1: compName = "Grayscale"; break;
    case 2: compName = "Gray+Alpha"; break;
    case 3: compName = "RGB"; break;
    case 4: compName = "RGBA"; break;
    }
    m_formatName = compName;

    return true;
}

bool ImageViewer::CreateTextureFromRGBA(const uint8_t* pixels, int w, int h) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(w);
    desc.Height = static_cast<UINT>(h);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    desc.MiscFlags = 0;

    D3D11_SUBRESOURCE_DATA initData{};
    initData.pSysMem = pixels;
    initData.SysMemPitch = static_cast<UINT>(w * 4);
    initData.SysMemSlicePitch = 0;

    ID3D11Texture2D* tex = nullptr;
    HRESULT hr = m_device->CreateTexture2D(&desc, &initData, &tex);
    if (FAILED(hr)) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = desc.Format;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels = 1;
    hr = m_device->CreateShaderResourceView(tex, &srvDesc, m_srv.ReleaseAndGetAddressOf());
    tex->Release();

    return SUCCEEDED(hr);
}

void ImageViewer::LoadData(std::vector<uint8_t> data, const std::string& path) {
    Clear();
    m_rawData = std::move(data);

    if (m_rawData.empty()) {
        m_error = "Empty file data";
        return;
    }

    if (!m_device) {
        m_error = "No D3D device — image display unavailable";
        return;
    }

    bool isDDS = IsDDSData(m_rawData.data(), m_rawData.size());
    if (!isDDS) {
        std::string ext = ToLowerExt(path);
        isDDS = (ext == ".dds");
    }

    bool ok = false;
    if (isDDS) {
        m_isDDS = true;
        ok = LoadDDS();
    } else {
        ok = LoadRaster(m_rawData.data(), m_rawData.size());
    }

    m_loaded = ok;
}

void ImageViewer::Render() {
    if (!m_error.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "Error: %s", m_error.c_str());
        return;
    }

    if (!m_loaded || !m_srv.Get()) {
        ImGui::TextDisabled("No image loaded");
        return;
    }

    ImGui::Text("%dx%d | %s | Zoom: %.0f%%", m_width, m_height, m_formatName.c_str(), m_zoom * 100.0f);

    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();

    if (ImGui::SmallButton("Fit")) m_fitRequested = true;
    ImGui::SameLine();
    bool actualSize = ImGui::SmallButton("1:1");

    if (m_sliceCount > 1) {
        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        ImGui::Text("%s %d/%d", m_sliceKind, m_slice + 1, m_sliceCount);
        ImGui::SameLine();
        const bool previous = ImGui::SmallButton("<##slice");
        ImGui::SameLine();
        const bool next = ImGui::SmallButton(">##slice");
        // The picture is drawn below: the old texture is in no draw list of this frame yet.
        if ((previous || next) && !ShowSlice((m_slice + (next ? 1 : m_sliceCount - 1)) % m_sliceCount)) return;
    }

    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();

    if (ImGui::SmallButton("Export PNG")) {
        FileDialogRequest request = FileDialogRequest::ForType(FileDialogRequest::Mode::Save, L"png", L"PNG Files", this);
        request.title = L"Export as PNG";
        FileDialogs::Shared().Show(std::move(request),
                                   [this](const std::wstring& path) { ExportPNG(PathUtils::WideToUtf8(path)); });
    }

    if (!m_exportStatus.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, m_exportFailed ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                                                            : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", m_exportStatus.c_str());
        ImGui::PopStyleColor();
    }

    // The picture's place is m_pan alone: the area itself never scrolls, so the wheel only zooms.
    ImGui::BeginChild("##ImageArea", ImVec2(0, 0), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    const bool hovered = ImGui::IsWindowHovered();

    // Ctrl+0 / Ctrl+1, while the mouse or the keyboard is on the picture
    if ((hovered || ImGui::IsWindowFocused()) && ImGui::GetIO().KeyCtrl && !ImGui::GetIO().WantTextInput) {
        m_fitRequested |= ImGui::IsKeyPressed(ImGuiKey_0);
        actualSize |= ImGui::IsKeyPressed(ImGuiKey_1);
    }

    // Fit and the wheel share one range: up to 64x, or as far as a tiny picture needs to fill the area.
    const ImVec2 area = ImGui::GetWindowSize();
    const float fit = (std::min)(area.x / static_cast<float>((std::max)(m_width, 1)),
                                 area.y / static_cast<float>((std::max)(m_height, 1)));
    constexpr float kMinZoom = 0.01f;
    const float maxZoom = (std::max)(64.0f, fit);
    if (m_fitRequested) {
        m_zoom = (std::max)(fit, kMinZoom);
        m_pan = {0, 0};
    }
    m_fitRequested = false;
    if (actualSize) {
        m_zoom = 1.0f;
        m_pan = {0, 0};
    }

    if (hovered) {
        float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0.0f) {
            float oldZoom = m_zoom;
            m_zoom *= (1.0f + wheel * 0.1f);
            m_zoom = std::clamp(m_zoom, kMinZoom, maxZoom);

            ImVec2 mousePos = ImGui::GetMousePos();
            ImVec2 windowPos = ImGui::GetWindowPos();
            ImVec2 localMouse{mousePos.x - windowPos.x, mousePos.y - windowPos.y};
            float zoomRatio = m_zoom / oldZoom;
            m_pan.x = localMouse.x - zoomRatio * (localMouse.x - m_pan.x);
            m_pan.y = localMouse.y - zoomRatio * (localMouse.y - m_pan.y);
        }
    }

    if (hovered && !m_dragging) {
        for (const ImGuiMouseButton button : { ImGuiMouseButton_Left, ImGuiMouseButton_Right, ImGuiMouseButton_Middle }) {
            if (!ImGui::IsMouseClicked(button)) continue;
            m_dragging = true;
            m_dragButton = button;
            m_dragStart = ImGui::GetMousePos();
            m_panStart = m_pan;
            break;
        }
    }
    if (m_dragging) {
        if (ImGui::IsMouseDown(m_dragButton)) {
            ImVec2 mousePos = ImGui::GetMousePos();
            m_pan.x = m_panStart.x + (mousePos.x - m_dragStart.x);
            m_pan.y = m_panStart.y + (mousePos.y - m_dragStart.y);
        } else {
            m_dragging = false;
        }
    }

    ImVec2 imgSize{static_cast<float>(m_width) * m_zoom, static_cast<float>(m_height) * m_zoom};
    ImVec2 imgOrigin{ImGui::GetWindowPos().x + m_pan.x, ImGui::GetWindowPos().y + m_pan.y};

    ImDrawList* drawList = ImGui::GetWindowDrawList();

    ImVec2 clipMin = ImGui::GetWindowPos();
    ImVec2 windowSize = ImGui::GetWindowSize();
    ImVec2 clipMax{clipMin.x + windowSize.x, clipMin.y + windowSize.y};
    drawList->PushClipRect(clipMin, clipMax, true);

    // A checkerboard behind the picture shows where it is transparent.
    {
        float checkSize = 16.0f;
        ImU32 colorA = IM_COL32(128, 128, 128, 255);
        ImU32 colorB = IM_COL32(192, 192, 192, 255);

        float startX = (std::max)(imgOrigin.x, clipMin.x);
        float startY = (std::max)(imgOrigin.y, clipMin.y);
        float endX = (std::min)(imgOrigin.x + imgSize.x, clipMax.x);
        float endY = (std::min)(imgOrigin.y + imgSize.y, clipMax.y);

        if (startX < endX && startY < endY) {
            // On the picture's own grid, so it moves and is cut with the picture.
            drawList->AddRectFilled(ImVec2(startX, startY), ImVec2(endX, endY), colorB);
            const int firstCol = static_cast<int>((startX - imgOrigin.x) / checkSize);
            const int firstRow = static_cast<int>((startY - imgOrigin.y) / checkSize);
            for (int gy = firstRow; imgOrigin.y + gy * checkSize < endY; ++gy) {
                const float top = imgOrigin.y + gy * checkSize;
                for (int gx = firstCol + ((firstCol + gy) & 1); imgOrigin.x + gx * checkSize < endX; gx += 2) {
                    const float left = imgOrigin.x + gx * checkSize;
                    drawList->AddRectFilled(ImVec2((std::max)(left, startX), (std::max)(top, startY)),
                                            ImVec2((std::min)(left + checkSize, endX), (std::min)(top + checkSize, endY)), colorA);
                }
            }
        }
    }

    drawList->AddImage(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(m_srv.Get())), imgOrigin,
                       ImVec2(imgOrigin.x + imgSize.x, imgOrigin.y + imgSize.y));
    drawList->PopClipRect();

    ImGui::EndChild();
}

bool ImageViewer::ExportPNG(const std::string& outputPath) {
    const auto path = PathUtils::FromUtf8(outputPath);
    std::string why;
    bool ok = false;
    if (m_isDDS) {
        ok = ImageExport::DdsBytesToPng(m_rawData, path, &why);
    } else {
        int w = 0, h = 0, comp = 0;
        unsigned char* pixels = stbi_load_from_memory(
            m_rawData.data(), static_cast<int>(m_rawData.size()), &w, &h, &comp, 4);
        if (pixels) {
            ok = ImageExport::RgbaToPng(pixels, w, h, w * 4, path, &why);
            stbi_image_free(pixels);
        } else {
            why = "failed to decode the image";
        }
    }
    m_exportFailed = !ok;
    m_exportStatus = ok ? "Exported to " + outputPath : "Could not export to " + outputPath + ": " + why;
    return ok;
}

} // namespace GGPKExp
