#pragma once

#include "passes/ray_tracing/gi_d3d12.hpp"
#include "passes/ray_tracing/nrd_common.hpp"

#include <d3d12.h>
#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

// NVIDIA's Real-Time Denoisers (NRD, docs/DEVELOPMENT.md, "Ray-traced shadows", "Denoiser") on the
// global illumination's Direct3D 12 device: SIGMA's shadow denoiser for the sun's ray-traced shadows,
// integrated natively, without NVIDIA's NRI. It keeps its own root signature, pipelines, descriptor
// heap and textures; the caller binds its own again afterwards.
namespace phantom_fx::shadow_denoiser
{
using Camera = nrd_common::Camera;

// The textures a frame denoises, at the render size, all in the unordered access state, which they are
// left in: the guides (motion, normal and roughness, view depth), the penumbra the shadow rays found
// (NRD's IN_PENUMBRA, which also carries whether a pixel is lit) and the packed denoised shadow.
struct Textures
{
    ID3D12Resource* penumbra{};        // R16_FLOAT, SIGMA_FrontEnd_PackPenumbra: >= NRD_FP16_MAX lit, 0 backfaced, else radius
    ID3D12Resource* normalRoughness{}; // R10G10B10A2_UNORM, NRD_FrontEnd_PackNormalAndRoughness
    ID3D12Resource* viewZ{};           // R32_FLOAT
    ID3D12Resource* motion{};          // RGBA16_FLOAT: the last frame's uv minus this one's, and view z's change
    ID3D12Resource* denoised{};        // R16_FLOAT, OUT_SHADOW_TRANSLUCENCY: packed shadow, squared by SIGMA_BackEnd_UnpackShadow
};

class Denoiser
{
public:
    // Throws on Direct3D 12 or NRD errors.
    Denoiser(ID3D12Device* device, UINT width, UINT height);
    ~Denoiser();
    Denoiser(const Denoiser&) = delete;
    Denoiser& operator=(const Denoiser&) = delete;

    // Records the frame's dispatches on `list`, with `frameSlot`'s room for descriptors and constants
    // (gi_scene::FramesInFlight slots). `sunDirection` is towards the sun, world space.
    void record(ID3D12GraphicsCommandList4& list, const Camera& camera, const Textures& textures, std::uint32_t frameSlot,
        const std::array<float, 3>& sunDirection);

private:
    D3D12_CPU_DESCRIPTOR_HANDLE cpuAt(UINT index) const;
    D3D12_GPU_DESCRIPTOR_HANDLE gpuAt(UINT index) const;

    ID3D12Device* device;
    UINT width, height;
    nrd::Instance* instance{};
    std::uint32_t frameIndex{};

    gi_d3d12::ComPtr<ID3D12RootSignature> rootSignature;
    std::vector<gi_d3d12::ComPtr<ID3D12PipelineState>> pipelines;
    std::vector<gi_d3d12::ComPtr<ID3D12Resource>> permanentPool, transientPool;
    gi_d3d12::ComPtr<ID3D12DescriptorHeap> heap;
    UINT descriptorSize{}, texturesPerSet{}, storagePerSet{};
    gi_d3d12::ComPtr<ID3D12Resource> constants;
    std::uint8_t* constantData{};
    std::uint32_t constantStride{};
    // Every texture's state between dispatches; each starts and ends a frame in the unordered access state.
    std::unordered_map<ID3D12Resource*, D3D12_RESOURCE_STATES> states;
};
}
