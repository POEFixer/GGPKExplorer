#include "MeshRenderer.h"
#include "MeshShadersBytecode.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace GGPKExp {

namespace {

// The host's pipeline state, put back when the scene is drawn. RenderScene runs on the
// host's immediate context in the middle of its UI frame: whatever draws after it must find
// the context as it was. Everything RenderScene sets is here, nothing else.
class SavedPipelineState {
public:
    explicit SavedPipelineState(ID3D11DeviceContext* ctx) : m_ctx(ctx) {
        ctx->OMGetRenderTargets(kTargets, m_rtv, &m_dsv);
        ctx->OMGetBlendState(&m_blend, m_blendFactor, &m_sampleMask);
        ctx->OMGetDepthStencilState(&m_depth, &m_stencilRef);
        m_viewportCount = kViewports;
        ctx->RSGetViewports(&m_viewportCount, m_viewports);
        ctx->RSGetState(&m_raster);
        ctx->VSGetShader(&m_vs, nullptr, nullptr);
        ctx->GSGetShader(&m_gs, nullptr, nullptr);
        ctx->PSGetShader(&m_ps, nullptr, nullptr);
        ctx->VSGetConstantBuffers(0, 2, m_vsCB);
        ctx->PSGetConstantBuffers(0, 1, &m_psCB);
        ctx->PSGetShaderResources(0, 1, &m_texture);
        ctx->PSGetSamplers(0, 1, &m_sampler);
        ctx->IAGetPrimitiveTopology(&m_topology);
        ctx->IAGetInputLayout(&m_layout);
        ctx->IAGetVertexBuffers(0, 1, &m_vb, &m_vbStride, &m_vbOffset);
        ctx->IAGetIndexBuffer(&m_ib, &m_ibFormat, &m_ibOffset);
    }

    ~SavedPipelineState() {
        // The targets first: until they are back, a texture that is our target would be
        // refused as a shader resource.
        m_ctx->OMSetRenderTargets(kTargets, m_rtv, m_dsv);
        m_ctx->OMSetBlendState(m_blend, m_blendFactor, m_sampleMask);
        m_ctx->OMSetDepthStencilState(m_depth, m_stencilRef);
        m_ctx->RSSetViewports(m_viewportCount, m_viewports);
        m_ctx->RSSetState(m_raster);
        m_ctx->VSSetShader(m_vs, nullptr, 0);
        m_ctx->GSSetShader(m_gs, nullptr, 0);
        m_ctx->PSSetShader(m_ps, nullptr, 0);
        m_ctx->VSSetConstantBuffers(0, 2, m_vsCB);
        m_ctx->PSSetConstantBuffers(0, 1, &m_psCB);
        m_ctx->PSSetShaderResources(0, 1, &m_texture);
        m_ctx->PSSetSamplers(0, 1, &m_sampler);
        m_ctx->IASetPrimitiveTopology(m_topology);
        m_ctx->IASetInputLayout(m_layout);
        m_ctx->IASetVertexBuffers(0, 1, &m_vb, &m_vbStride, &m_vbOffset);
        m_ctx->IASetIndexBuffer(m_ib, m_ibFormat, m_ibOffset);

        // Every Get above added a reference.
        const auto release = [](IUnknown* p) { if (p) p->Release(); };
        for (auto* rtv : m_rtv) release(rtv);
        release(m_dsv);
        release(m_blend);
        release(m_depth);
        release(m_raster);
        release(m_vs);
        release(m_gs);
        release(m_ps);
        for (auto* cb : m_vsCB) release(cb);
        release(m_psCB);
        release(m_texture);
        release(m_sampler);
        release(m_layout);
        release(m_vb);
        release(m_ib);
    }

    SavedPipelineState(const SavedPipelineState&) = delete;
    SavedPipelineState& operator=(const SavedPipelineState&) = delete;

private:
    static constexpr UINT kTargets   = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
    static constexpr UINT kViewports = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;

    ID3D11DeviceContext*      m_ctx;
    ID3D11RenderTargetView*   m_rtv[kTargets] = {};
    ID3D11DepthStencilView*   m_dsv = nullptr;
    ID3D11BlendState*         m_blend = nullptr;
    FLOAT                     m_blendFactor[4] = {};
    UINT                      m_sampleMask = 0;
    ID3D11DepthStencilState*  m_depth = nullptr;
    UINT                      m_stencilRef = 0;
    UINT                      m_viewportCount = 0;
    D3D11_VIEWPORT            m_viewports[kViewports] = {};
    ID3D11RasterizerState*    m_raster = nullptr;
    ID3D11VertexShader*       m_vs = nullptr;
    ID3D11GeometryShader*     m_gs = nullptr;
    ID3D11PixelShader*        m_ps = nullptr;
    ID3D11Buffer*             m_vsCB[2] = {};
    ID3D11Buffer*             m_psCB = nullptr;
    ID3D11ShaderResourceView* m_texture = nullptr;
    ID3D11SamplerState*       m_sampler = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY  m_topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11InputLayout*        m_layout = nullptr;
    ID3D11Buffer*             m_vb = nullptr;
    UINT                      m_vbStride = 0;
    UINT                      m_vbOffset = 0;
    ID3D11Buffer*             m_ib = nullptr;
    DXGI_FORMAT               m_ibFormat = DXGI_FORMAT_UNKNOWN;
    UINT                      m_ibOffset = 0;
};

} // anonymous namespace

void MeshRenderer::ReleaseResources() {
    m_vb.Reset();
    m_ib.Reset();
    m_cb.Reset();
    m_boneCB.Reset();
    m_vs.Reset();
    m_psSolid.Reset();
    m_psWire.Reset();
    m_layout.Reset();
    m_rsSolid.Reset();
    m_rsWire.Reset();
    m_rsWireOverlay.Reset();
    m_dss.Reset();
    m_dssOverlay.Reset();
    m_blendOpaque.Reset();
    m_blendAlpha.Reset();
    m_sampler.Reset();
    m_rtv.Reset();
    m_dsv.Reset();
    m_srv.Reset();
    m_renderTarget.Reset();
    m_depthBuffer.Reset();
    m_context.Reset();
    m_device.Reset();
    m_rtWidth = 0;
    m_rtHeight = 0;
    m_indexCount = 0;
    m_vertexCount = 0;
    m_shadersReady = false;
}

void MeshRenderer::ClearMeshBuffers() {
    m_vb.Reset();
    m_ib.Reset();
    m_vertexCount = 0;
    m_indexCount = 0;
    m_use32BitIndices = false;
}

bool MeshRenderer::Initialize(ID3D11Device* device) {
    if (!device) return false;
    // Called after every archive load: nothing to do while the device is the same.
    if (m_shadersReady && m_device.Get() == device) return true;
    // Another device cannot use anything made with the last one, the mesh buffers included.
    ReleaseResources();
    m_device = device;
    device->GetImmediateContext(m_context.ReleaseAndGetAddressOf());
    return CreatePipeline();
}

bool MeshRenderer::CreatePipeline() {
    HRESULT hr = m_device->CreateVertexShader(MeshShaders::kMeshVS, sizeof(MeshShaders::kMeshVS),
                                              nullptr, m_vs.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    D3D11_INPUT_ELEMENT_DESC layoutDesc[5] = {};
    layoutDesc[0].SemanticName = "POSITION";
    layoutDesc[0].Format = DXGI_FORMAT_R32G32B32_FLOAT;
    layoutDesc[0].AlignedByteOffset = 0;
    layoutDesc[0].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;

    layoutDesc[1].SemanticName = "NORMAL";
    layoutDesc[1].Format = DXGI_FORMAT_R32G32B32_FLOAT;
    layoutDesc[1].AlignedByteOffset = 12;
    layoutDesc[1].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;

    layoutDesc[2].SemanticName = "TEXCOORD";
    layoutDesc[2].Format = DXGI_FORMAT_R32G32_FLOAT;
    layoutDesc[2].AlignedByteOffset = 24;
    layoutDesc[2].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;

    layoutDesc[3].SemanticName = "BLENDINDICES";
    layoutDesc[3].Format = DXGI_FORMAT_R8G8B8A8_UINT;
    layoutDesc[3].AlignedByteOffset = 32;
    layoutDesc[3].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;

    layoutDesc[4].SemanticName = "BLENDWEIGHT";
    layoutDesc[4].Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    layoutDesc[4].AlignedByteOffset = 36;
    layoutDesc[4].InputSlotClass = D3D11_INPUT_PER_VERTEX_DATA;

    hr = m_device->CreateInputLayout(layoutDesc, 5,
                                     MeshShaders::kMeshVS, sizeof(MeshShaders::kMeshVS),
                                     m_layout.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    hr = m_device->CreatePixelShader(MeshShaders::kMeshPS, sizeof(MeshShaders::kMeshPS),
                                     nullptr, m_psSolid.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    hr = m_device->CreatePixelShader(MeshShaders::kWirePS, sizeof(MeshShaders::kWirePS),
                                     nullptr, m_psWire.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    D3D11_BUFFER_DESC cbDesc = {};
    cbDesc.ByteWidth = sizeof(CBData);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = m_device->CreateBuffer(&cbDesc, nullptr, m_cb.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    {
        D3D11_BUFFER_DESC boneDesc = {};
        boneDesc.ByteWidth = kMaxSkinBones * 64;
        boneDesc.Usage = D3D11_USAGE_DYNAMIC;
        boneDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        boneDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        hr = m_device->CreateBuffer(&boneDesc, nullptr, m_boneCB.ReleaseAndGetAddressOf());
        if (FAILED(hr)) return false;
    }

    D3D11_RASTERIZER_DESC rsDesc = {};
    rsDesc.FillMode = D3D11_FILL_SOLID;
    rsDesc.CullMode = D3D11_CULL_NONE;
    rsDesc.FrontCounterClockwise = FALSE;
    rsDesc.DepthClipEnable = TRUE;
    hr = m_device->CreateRasterizerState(&rsDesc, m_rsSolid.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    rsDesc.FillMode = D3D11_FILL_WIREFRAME;
    rsDesc.CullMode = D3D11_CULL_NONE;
    hr = m_device->CreateRasterizerState(&rsDesc, m_rsWire.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    // The wires over the solid pass (Solid+Wire) lie in the surface just drawn: pulled a
    // little towards the camera, and drawn at equal depth too, or half of them lose to it.
    // Measured on a wavy sheet: these values keep 94% of the wires, a steeper slope lets
    // the ones of a surface behind shine through.
    rsDesc.DepthBias = -16;
    rsDesc.SlopeScaledDepthBias = -1.0f;
    hr = m_device->CreateRasterizerState(&rsDesc, m_rsWireOverlay.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    D3D11_DEPTH_STENCIL_DESC dsDesc = {};
    dsDesc.DepthEnable = TRUE;
    dsDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dsDesc.DepthFunc = D3D11_COMPARISON_LESS;
    hr = m_device->CreateDepthStencilState(&dsDesc, m_dss.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    dsDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    hr = m_device->CreateDepthStencilState(&dsDesc, m_dssOverlay.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    D3D11_BLEND_DESC blendDesc = {};
    blendDesc.RenderTarget[0].BlendEnable = TRUE;
    blendDesc.RenderTarget[0].SrcBlend  = D3D11_BLEND_SRC_ALPHA;
    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOp   = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].SrcBlendAlpha  = D3D11_BLEND_ONE;
    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blendDesc.RenderTarget[0].BlendOpAlpha   = D3D11_BLEND_OP_ADD;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    hr = m_device->CreateBlendState(&blendDesc, m_blendAlpha.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    D3D11_BLEND_DESC opaqueDesc = {};
    opaqueDesc.RenderTarget[0].BlendEnable    = FALSE;
    opaqueDesc.RenderTarget[0].SrcBlend       = D3D11_BLEND_ONE;
    opaqueDesc.RenderTarget[0].DestBlend      = D3D11_BLEND_ZERO;
    opaqueDesc.RenderTarget[0].BlendOp        = D3D11_BLEND_OP_ADD;
    opaqueDesc.RenderTarget[0].SrcBlendAlpha  = D3D11_BLEND_ONE;
    opaqueDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    opaqueDesc.RenderTarget[0].BlendOpAlpha   = D3D11_BLEND_OP_ADD;
    opaqueDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    hr = m_device->CreateBlendState(&opaqueDesc, m_blendOpaque.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    D3D11_SAMPLER_DESC sampDesc = {};
    sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
    hr = m_device->CreateSamplerState(&sampDesc, m_sampler.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    m_shadersReady = true;
    return true;
}

bool MeshRenderer::CreateRenderTarget(int w, int h) {
    if (w <= 0 || h <= 0 || !m_device) return false;

    m_rtv.Reset();
    m_dsv.Reset();
    m_srv.Reset();
    m_renderTarget.Reset();
    m_depthBuffer.Reset();

    HRESULT hr;

    D3D11_TEXTURE2D_DESC texDesc = {};
    texDesc.Width = static_cast<UINT>(w);
    texDesc.Height = static_cast<UINT>(h);
    texDesc.MipLevels = 1;
    texDesc.ArraySize = 1;
    texDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texDesc.SampleDesc.Count = 1;
    texDesc.Usage = D3D11_USAGE_DEFAULT;
    texDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    hr = m_device->CreateTexture2D(&texDesc, nullptr, m_renderTarget.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    hr = m_device->CreateRenderTargetView(m_renderTarget.Get(), nullptr, m_rtv.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    hr = m_device->CreateShaderResourceView(m_renderTarget.Get(), nullptr, m_srv.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    D3D11_TEXTURE2D_DESC depthDesc = {};
    depthDesc.Width = static_cast<UINT>(w);
    depthDesc.Height = static_cast<UINT>(h);
    depthDesc.MipLevels = 1;
    depthDesc.ArraySize = 1;
    depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.Usage = D3D11_USAGE_DEFAULT;
    depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    hr = m_device->CreateTexture2D(&depthDesc, nullptr, m_depthBuffer.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    hr = m_device->CreateDepthStencilView(m_depthBuffer.Get(), nullptr, m_dsv.ReleaseAndGetAddressOf());
    if (FAILED(hr)) return false;

    m_rtWidth = w;
    m_rtHeight = h;
    return true;
}

static float HalfToFloat(uint16_t h) {
    uint32_t sign = (h >> 15) & 1;
    uint32_t exp  = (h >> 10) & 0x1F;
    uint32_t mant = h & 0x3FF;

    if (exp == 0) {
        if (mant == 0) return sign ? -0.0f : 0.0f;
        float f = static_cast<float>(mant) / 1024.0f;
        f *= (1.0f / 16384.0f);
        return sign ? -f : f;
    }
    if (exp == 31) {
        if (mant == 0) return sign ? -INFINITY : INFINITY;
        return NAN;
    }

    uint32_t f32 = (sign << 31) | ((exp - 15 + 127) << 23) | (mant << 13);
    float result;
    std::memcpy(&result, &f32, 4);
    return result;
}

bool MeshRenderer::CreateMeshBuffers(const Parsers::SmdMesh& mesh, std::string& error) {
    if (!m_device || mesh.vertices.empty()) return false;

    m_vb.Reset();
    m_ib.Reset();

    // kVertexStride bytes per vertex, in the order of the input layout.
    std::vector<float> vertexData;
    vertexData.reserve(mesh.vertices.size() * (kVertexStride / sizeof(float)));
    constexpr float kMaxCoord = 1e6f;
    for (const auto& v : mesh.vertices) {
        float px = v.x, py = v.y, pz = v.z;
        if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz) ||
            std::fabs(px) > kMaxCoord || std::fabs(py) > kMaxCoord || std::fabs(pz) > kMaxCoord) {
            px = py = pz = std::numeric_limits<float>::quiet_NaN();
        }
        vertexData.push_back(px);
        vertexData.push_back(py);
        vertexData.push_back(pz);

        float nx = (v.nx / 127.5f) - 1.0f;
        float ny = (v.ny / 127.5f) - 1.0f;
        float nz = (v.nz / 127.5f) - 1.0f;
        float nLen = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (nLen > 0.0001f) { nx /= nLen; ny /= nLen; nz /= nLen; }
        else { nx = 0.0f; ny = 1.0f; nz = 0.0f; }
        vertexData.push_back(nx);
        vertexData.push_back(ny);
        vertexData.push_back(nz);

        vertexData.push_back(HalfToFloat(v.uvRaw[0]));
        vertexData.push_back(HalfToFloat(v.uvRaw[1]));

        uint32_t boneIdx = v.boneData[0] | (v.boneData[1] << 8) | (v.boneData[2] << 16) | (v.boneData[3] << 24);
        float biFloat; std::memcpy(&biFloat, &boneIdx, 4);
        vertexData.push_back(biFloat);

        uint32_t boneWt = v.boneData[4] | (v.boneData[5] << 8) | (v.boneData[6] << 16) | (v.boneData[7] << 24);
        float bwFloat; std::memcpy(&bwFloat, &boneWt, 4);
        vertexData.push_back(bwFloat);
    }

    m_vertexCount = static_cast<uint32_t>(mesh.vertices.size());

    D3D11_BUFFER_DESC vbDesc = {};
    vbDesc.ByteWidth = static_cast<UINT>(vertexData.size() * sizeof(float));
    vbDesc.Usage = D3D11_USAGE_DEFAULT;
    vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;

    D3D11_SUBRESOURCE_DATA vbData = {};
    vbData.pSysMem = vertexData.data();

    HRESULT hr = m_device->CreateBuffer(&vbDesc, &vbData, m_vb.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        error = "Failed to create vertex buffer";
        return false;
    }

    if (!mesh.indices.empty()) {
        m_indexCount = static_cast<uint32_t>(mesh.indices.size());
        m_use32BitIndices = (mesh.vertexCount > 0xFFFF);

        D3D11_BUFFER_DESC ibDesc = {};
        ibDesc.Usage = D3D11_USAGE_DEFAULT;
        ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;

        D3D11_SUBRESOURCE_DATA ibData = {};

        if (m_use32BitIndices) {
            ibDesc.ByteWidth = static_cast<UINT>(mesh.indices.size() * sizeof(uint32_t));
            ibData.pSysMem = mesh.indices.data();
        } else {
            std::vector<uint16_t> idx16(mesh.indices.size());
            for (size_t i = 0; i < mesh.indices.size(); i++)
                idx16[i] = static_cast<uint16_t>(mesh.indices[i]);
            ibDesc.ByteWidth = static_cast<UINT>(idx16.size() * sizeof(uint16_t));
            ibData.pSysMem = idx16.data();
            hr = m_device->CreateBuffer(&ibDesc, &ibData, m_ib.ReleaseAndGetAddressOf());
            if (FAILED(hr)) {
                error = "Failed to create index buffer";
                return false;
            }
            return true;
        }

        hr = m_device->CreateBuffer(&ibDesc, &ibData, m_ib.ReleaseAndGetAddressOf());
        if (FAILED(hr)) {
            error = "Failed to create index buffer";
            return false;
        }
    } else {
        m_indexCount = 0;
    }

    return true;
}

void MeshRenderer::RenderScene(int w, int h,
                                const MeshCamera& camera,
                                const MeshMaterial& material,
                                const Parsers::SmdMesh& mesh,
                                int renderMode,
                                const float* skinningMatrices,
                                std::size_t boneCount) {
    if (!m_context || !m_shadersReady) return;

    if (w != m_rtWidth || h != m_rtHeight) {
        if (!CreateRenderTarget(w, h)) return;
    }
    if (!m_rtv || !m_dsv) return;

    const SavedPipelineState saved(m_context.Get());

    // Our target may still be bound as the texture of the UI's last draw.
    ID3D11ShaderResourceView* noTexture = nullptr;
    m_context->PSSetShaderResources(0, 1, &noTexture);
    ID3D11RenderTargetView* rtv = m_rtv.Get();
    m_context->OMSetRenderTargets(1, &rtv, m_dsv.Get());

    // A scene without a mesh (a skeleton alone) still needs the target cleared, so the
    // overlay drawlist (bones, grid) doesn't render on top of stale pixels.
    float clearColor[4] = {kBgColor[0], kBgColor[1], kBgColor[2], 1.0f};
    m_context->ClearRenderTargetView(m_rtv.Get(), clearColor);
    m_context->ClearDepthStencilView(m_dsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
    if (m_indexCount == 0 || !m_vb || !m_ib) return;

    D3D11_VIEWPORT vp = {};
    vp.Width = static_cast<float>(w);
    vp.Height = static_cast<float>(h);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    m_context->RSSetViewports(1, &vp);

    float view[16], proj[16], model[16], mv[16], mvp[16];
    MeshCamera::MatIdentity(model);
    camera.BuildViewMatrix(view);
    float aspect = static_cast<float>(w) / static_cast<float>(h);
    camera.BuildProjectionMatrix(proj, aspect);

    MeshCamera::MatMul(mv, model, view);
    MeshCamera::MatMul(mvp, mv, proj);

    float mvpT[16], worldT[16];
    MeshCamera::MatTranspose(mvpT, mvp);
    MeshCamera::MatTranspose(worldT, model);

    // The one directional light (its travel direction, normalized).
    float lx = 0.4f, ly = -0.6f, lz = 0.5f;
    float ll = std::sqrt(lx * lx + ly * ly + lz * lz);
    lx /= ll; ly /= ll; lz /= ll;

    CBData cbData = {};
    std::memcpy(cbData.MVP, mvpT, sizeof(float) * 16);
    std::memcpy(cbData.World, worldT, sizeof(float) * 16);
    cbData.BaseColor[0] = 0.78f;
    cbData.BaseColor[1] = 0.80f;
    cbData.BaseColor[2] = 0.84f;
    cbData.BaseColor[3] = 1.0f;
    cbData.LightDir[0] = lx;
    cbData.LightDir[1] = ly;
    cbData.LightDir[2] = lz;
    cbData.LightDir[3] = 0.0f;
    cbData.Opaque = 1.0f;  // per submesh, in drawSubmesh
    cbData.SkinEnabled = (skinningMatrices != nullptr && boneCount > 0) ? 1.0f : 0.0f;

    m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_context->IASetInputLayout(m_layout.Get());

    UINT stride = kVertexStride;
    UINT offset = 0;
    ID3D11Buffer* vbPtr = m_vb.Get();
    m_context->IASetVertexBuffers(0, 1, &vbPtr, &stride, &offset);
    m_context->IASetIndexBuffer(m_ib.Get(), m_use32BitIndices ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, 0);

    m_context->VSSetShader(m_vs.Get(), nullptr, 0);
    m_context->GSSetShader(nullptr, nullptr, 0);
    ID3D11Buffer* cbPtr = m_cb.Get();
    m_context->VSSetConstantBuffers(0, 1, &cbPtr);
    m_context->PSSetConstantBuffers(0, 1, &cbPtr);

    // HLSL reads the matrices column-major, so every bone's is transposed, like MVP and World above.
    if (m_boneCB) {
        D3D11_MAPPED_SUBRESOURCE boneMap = {};
        if (SUCCEEDED(m_context->Map(m_boneCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &boneMap))) {
            float* boneData = static_cast<float*>(boneMap.pData);

            if (skinningMatrices != nullptr && boneCount > 0) {
                const std::size_t n = (boneCount < static_cast<std::size_t>(kMaxSkinBones))
                                        ? boneCount
                                        : static_cast<std::size_t>(kMaxSkinBones);
                for (std::size_t i = 0; i < n; ++i) {
                    const float* src = skinningMatrices + i * 16;
                    float* dst = boneData + i * 16;
                    for (int r = 0; r < 4; ++r) {
                        for (int c = 0; c < 4; ++c) {
                            dst[c * 4 + r] = src[r * 4 + c];
                        }
                    }
                }

                // A damaged mesh can name a bone the skeleton does not have.
                for (std::size_t i = n; i < static_cast<std::size_t>(kMaxSkinBones); ++i) {
                    std::memset(boneData + i * 16, 0, 64);
                    boneData[i * 16 + 0]  = 1.0f;
                    boneData[i * 16 + 5]  = 1.0f;
                    boneData[i * 16 + 10] = 1.0f;
                    boneData[i * 16 + 15] = 1.0f;
                }
            } else {
                std::memset(boneData, 0, kMaxSkinBones * 64);
                for (int i = 0; i < kMaxSkinBones; ++i) {
                    boneData[i * 16 + 0]  = 1.0f;
                    boneData[i * 16 + 5]  = 1.0f;
                    boneData[i * 16 + 10] = 1.0f;
                    boneData[i * 16 + 15] = 1.0f;
                }
            }

            m_context->Unmap(m_boneCB.Get(), 0);
        }
        ID3D11Buffer* bonePtr = m_boneCB.Get();
        m_context->VSSetConstantBuffers(1, 1, &bonePtr);
    }

    ID3D11SamplerState* samp = m_sampler.Get();
    m_context->PSSetSamplers(0, 1, &samp);

    auto drawSubmesh = [&](uint32_t idxStart, uint32_t idxCount,
                           ID3D11ShaderResourceView* diffuse,
                           BlendMode blend) {
        {
            D3D11_MAPPED_SUBRESOURCE mapped = {};
            HRESULT hrMap = m_context->Map(m_cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
            if (SUCCEEDED(hrMap)) {
                CBData* cb = static_cast<CBData*>(mapped.pData);
                *cb = cbData;
                cb->Opaque = (blend == BlendMode::Opaque) ? 1.0f : 0.0f;
                m_context->Unmap(m_cb.Get(), 0);
            }
        }

        ID3D11BlendState* bs = (blend == BlendMode::Opaque)
            ? m_blendOpaque.Get() : m_blendAlpha.Get();
        float blendFactor[4] = {0, 0, 0, 0};
        m_context->OMSetBlendState(bs, blendFactor, 0xFFFFFFFF);

        ID3D11ShaderResourceView* bindDiffuse = diffuse ? diffuse : material.GetFallbackSRV();
        if (bindDiffuse) m_context->PSSetShaderResources(0, 1, &bindDiffuse);

        if (renderMode == 0 || renderMode == 2) {
            m_context->RSSetState(m_rsSolid.Get());
            m_context->OMSetDepthStencilState(m_dss.Get(), 0);
            m_context->PSSetShader(m_psSolid.Get(), nullptr, 0);
            m_context->DrawIndexed(idxCount, idxStart, 0);
        }
        if (renderMode == 1 || renderMode == 2) {
            const bool overlay = (renderMode == 2);
            m_context->RSSetState(overlay ? m_rsWireOverlay.Get() : m_rsWire.Get());
            m_context->OMSetDepthStencilState(overlay ? m_dssOverlay.Get() : m_dss.Get(), 0);
            m_context->PSSetShader(m_psWire.Get(), nullptr, 0);
            m_context->DrawIndexed(idxCount, idxStart, 0);
        }
    };

    if (!mesh.submeshRanges.empty() && !material.GetMaterials().empty()) {
        // Transparent parts last: they show what is already drawn behind them.
        for (const BlendMode pass : { BlendMode::Opaque, BlendMode::AlphaBlend }) {
            for (size_t s = 0; s < mesh.submeshRanges.size();) {
                auto range = mesh.submeshRanges[s];
                const MaterialTex* mat = material.ForSubmesh(s);
                // Neighbours of one material are one draw call: a model can have over 40 submeshes.
                for (++s; s < mesh.submeshRanges.size(); ++s) {
                    const auto& next = mesh.submeshRanges[s];
                    if (material.ForSubmesh(s) != mat || next.indexOffset != range.indexOffset + range.indexCount) break;
                    range.indexCount += next.indexCount;
                }
                if ((mat ? mat->blendMode : BlendMode::Opaque) == pass)
                    drawSubmesh(range.indexOffset, range.indexCount, mat ? mat->srv.Get() : nullptr, pass);
            }
        }
    } else {
        drawSubmesh(0, m_indexCount, nullptr, BlendMode::Opaque);
    }
}

} // namespace GGPKExp
