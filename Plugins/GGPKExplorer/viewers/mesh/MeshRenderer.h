#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <d3d11.h>
#include <wrl/client.h>
#include "../../core/parsers/SmdParser.h"
#include "MeshCamera.h"
#include "MeshMaterial.h"

namespace GGPKExp {

// Bone matrices the shader takes (16 KB): the range of the uint8 blend indices, as rigs reach about
// 250 bones. Bones[] in MeshShaders.hlsl has the same size.
inline constexpr int kMaxSkinBones = 256;

/// The D3D11 objects of the model view and its drawing.
class MeshRenderer {
public:
    /// Creates the shaders and states on `device`; returns at once when they exist. A
    /// changed device drops everything, the mesh buffers included.
    bool Initialize(ID3D11Device* device);

    /// Uploads the mesh. False on failure, with the reason in `error`.
    bool CreateMeshBuffers(const Parsers::SmdMesh& mesh, std::string& error);

    /// Render the scene to an offscreen render target. The context's pipeline state is left
    /// as it was found.
    ///
    /// `skinningMatrices`: BuildSkinningPalette's result, `boneCount` row-major matrices one after
    /// another; null draws the mesh unskinned.
    ///
    /// renderMode: 0 = solid, 1 = wireframe, 2 = both.
    void RenderScene(int w, int h,
                     const MeshCamera& camera,
                     const MeshMaterial& material,
                     const Parsers::SmdMesh& mesh,
                     int renderMode,
                     const float* skinningMatrices = nullptr,
                     std::size_t boneCount = 0);

    /// The picture of the last RenderScene
    ID3D11ShaderResourceView* GetRenderTargetSRV() const { return m_srv.Get(); }

    /// Without buffers RenderScene only clears the picture: a new skeleton must not be shown with
    /// the last file's mesh.
    void ClearMeshBuffers();

    uint32_t GetIndexCount() const { return m_indexCount; }
    uint32_t GetVertexCount() const { return m_vertexCount; }
    bool AreShadersReady() const { return m_shadersReady; }

private:
    // Byte for byte the cbuffer Constants of MeshShaders.hlsl; matrices are transposed.
    struct alignas(16) CBData {
        float MVP[16];
        float World[16];
        float BaseColor[4];
        float LightDir[4];    // xyz = direction the light travels
        float Opaque;         // 1.0 opaque, 0.0 texture alpha
        float SkinEnabled;    // 1.0 = apply skinning, 0.0 = pass-through
        float _pad[2];
    };
    static_assert(sizeof(CBData) == 176, "CBData must match the HLSL cbuffer Constants");

    // Interleaved vertex: position, normal, uv, bone indices, bone weights.
    static constexpr unsigned kVertexStride = 40;

    void ReleaseResources();
    bool CreatePipeline();
    bool CreateRenderTarget(int w, int h);

    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;

    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_rtv;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> m_dsv;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_srv;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_renderTarget;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> m_depthBuffer;
    int m_rtWidth = 0, m_rtHeight = 0;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_psSolid;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> m_psWire;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> m_layout;

    Microsoft::WRL::ComPtr<ID3D11Buffer> m_vb;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_ib;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_cb;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_boneCB;

    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rsSolid;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rsWire;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> m_rsWireOverlay;    // over the solid pass
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_dss;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_dssOverlay;     // over the solid pass
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_blendOpaque;
    Microsoft::WRL::ComPtr<ID3D11BlendState> m_blendAlpha;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> m_sampler;

    uint32_t m_indexCount = 0;
    uint32_t m_vertexCount = 0;
    bool m_use32BitIndices = false;
    bool m_shadersReady = false;

    static constexpr float kBgColor[3] = {0.12f, 0.13f, 0.18f};
};

} // namespace GGPKExp
