#pragma once

#include <d3d11.h>
#include <wrl/client.h>

namespace phantom_fx::rain
{
// The rain's own slots: constant buffers from b8, the second the game's rain cover's in the pixel shader alone; from t8 the scene's
// depth, the sea's, the normals, the materials, the moving meshes' velocity and the rain cover.
constexpr UINT ConstantsSlot = 8, ConstantsCount = 2, DepthSlot = 8, ViewCount = 6;

// The bindings the rain's draws change, the game's put back when this goes out of scope.
class SavedState
{
public:
    explicit SavedState(ID3D11DeviceContext* context) : context(context)
    {
        context->IAGetInputLayout(layout.GetAddressOf());
        context->IAGetPrimitiveTopology(&topology);
        context->VSGetShader(vertex.GetAddressOf(), nullptr, nullptr);
        context->VSGetConstantBuffers(ConstantsSlot, 1, vertexConstants.GetAddressOf());
        context->PSGetShader(pixel.GetAddressOf(), nullptr, nullptr);
        context->PSGetShaderResources(DepthSlot, ViewCount, views);
        context->PSGetConstantBuffers(ConstantsSlot, ConstantsCount, constants);
        context->OMGetBlendState(blend.GetAddressOf(), blendFactor, &sampleMask);
        context->OMGetDepthStencilState(depthState.GetAddressOf(), &stencilReference);
        context->OMGetRenderTargets(TargetCount, targets, depthView.GetAddressOf());
        context->RSGetState(rasterizer.GetAddressOf());
    }

    ~SavedState()
    {
        context->IASetInputLayout(layout.Get());
        context->IASetPrimitiveTopology(topology);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->VSSetConstantBuffers(ConstantsSlot, 1, vertexConstants.GetAddressOf());
        context->PSSetShader(pixel.Get(), nullptr, 0);
        context->PSSetShaderResources(DepthSlot, ViewCount, views);
        context->PSSetConstantBuffers(ConstantsSlot, ConstantsCount, constants);
        context->OMSetBlendState(blend.Get(), blendFactor, sampleMask);
        context->OMSetDepthStencilState(depthState.Get(), stencilReference);
        context->OMSetRenderTargets(TargetCount, targets, depthView.Get());
        context->RSSetState(rasterizer.Get());

        for (auto* target : targets)
            if (target) target->Release();
        for (auto* view : views)
            if (view) view->Release();
        for (auto* buffer : constants)
            if (buffer) buffer->Release();
    }

    SavedState(const SavedState&) = delete;
    SavedState& operator=(const SavedState&) = delete;

private:
    static constexpr UINT TargetCount = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;

    ID3D11DeviceContext* context;

    Microsoft::WRL::ComPtr<ID3D11InputLayout> layout;
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex;
    Microsoft::WRL::ComPtr<ID3D11Buffer> vertexConstants;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel;
    ID3D11ShaderResourceView* views[ViewCount]{};
    ID3D11Buffer* constants[ConstantsCount]{};
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend;
    float blendFactor[4]{};
    UINT sampleMask{};
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depthState;
    UINT stencilReference{};
    ID3D11RenderTargetView* targets[TargetCount]{};
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depthView;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterizer;
};
}
