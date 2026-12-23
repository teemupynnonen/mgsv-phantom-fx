#pragma once

#include "passes/ray_tracing/gi_d3d12.hpp"
#include "passes/ray_tracing/nrd_common.hpp"

#include <d3d12.h>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nrd
{
struct Instance;
}

// NVIDIA's Real-Time Denoisers (NRD) on the ray-traced scene's Direct3D 12 device for the traced light DLSS Ray
// Reconstruction does not denoise (docs/DEVELOPMENT.md, "Ray-traced reflections and direct lighting"): RELAX's
// specular denoiser on the reflections (glass, mirrors and water's too) and the game's reflection map, and its diffuse SH denoiser on direct
// lighting's lamps, with the guides they share.
namespace phantom_fx::radiance_denoiser
{
// What a denoiser takes. Each has an NRD instance, and so a history, of its own: one that pauses restarts alone.
enum class Signal { Reflections, Lamps, Surfaces };

// The guides the denoisers share, in the unordered access state between their dispatches.
class Guides
{
public:
    Guides(ID3D12Device* device, UINT width, UINT height);

    UINT width() const { return sizeX; }
    UINT height() const { return sizeY; }
    // Their views in the frame's tables.
    void describe(gi_d3d12::Descriptors& descriptors) const;
    // From the G-buffer and the frame's motion: before the signals are denoised.
    static void record(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);

    gi_d3d12::ComPtr<ID3D12Resource> motion;          // RGBA16_FLOAT: the last frame's uv minus this one's, and view z's change
    gi_d3d12::ComPtr<ID3D12Resource> normalRoughness; // R10G10B10A2_UNORM, NRD_FrontEnd_PackNormalAndRoughness
    gi_d3d12::ComPtr<ID3D12Resource> viewZ;           // R32_FLOAT

private:
    UINT sizeX, sizeY;
};

// A signal's textures, in the unordered access state; the kernels around the denoiser write and read them. Null for
// the other signals. All RGBA16_FLOAT.
struct Textures
{
    ID3D12Resource* reflectionInput{};  // RELAX_FrontEnd_PackRadianceAndHitDist, without the surface's specular albedo
    ID3D12Resource* reflectionOutput{}; // RELAX_BackEnd_UnpackRadiance
    ID3D12Resource* mapInput{};         // The reflection map's light times how much it blends
    ID3D12Resource* mapBlend{};         // How much it blends, and that times its travel: filtered as the light is
    ID3D12Resource* mapOutput{};        // RELAX_BackEnd_UnpackSh
    ID3D12Resource* mapBlendOutput{};
    ID3D12Resource* lampInput{};        // RELAX_FrontEnd_PackSh: the lamps' diffuse light and its distance
    ID3D12Resource* lampDirection{};    // Its second output: where that light comes from
    ID3D12Resource* lampOutput{};       // RELAX_BackEnd_UnpackSh
    ID3D12Resource* lampDirectionOutput{};
    ID3D12Resource* surfaceInput{};     // RELAX_FrontEnd_PackRadianceAndHitDist: what glass, mirrors and water reflect
    ID3D12Resource* surfaceOutput{};    // RELAX_BackEnd_UnpackRadiance
};

class Denoiser
{
public:
    // Throws on Direct3D 12 or NRD errors. `guides` outlives it.
    Denoiser(ID3D12Device* device, const Guides& guides, Signal signal);
    ~Denoiser();
    Denoiser(const Denoiser&) = delete;
    Denoiser& operator=(const Denoiser&) = delete;

    // Its textures' views in the frame's tables, for the kernels around it.
    void describe(gi_d3d12::Descriptors& descriptors) const;
    // Records the frame's dispatches on `list`, with `frameSlot`'s room for descriptors and constants
    // (gi_scene::FramesInFlight slots). A gap since the last `frame` it took restarts its history.
    void record(ID3D12GraphicsCommandList4& list, const nrd_common::Camera& camera, std::uint32_t frameSlot, std::uint32_t frame);

private:
    using Externals = std::vector<std::pair<nrd::ResourceType, ID3D12Resource*>>;

    D3D12_CPU_DESCRIPTOR_HANDLE cpuAt(UINT index) const;
    D3D12_GPU_DESCRIPTOR_HANDLE gpuAt(UINT index) const;
    void recordSignal(ID3D12GraphicsCommandList4& list, std::uint32_t identifier, const Externals& externals, std::uint32_t frameSlot,
        std::uint32_t& dispatchIndex, std::uint64_t& constantOffset);

    ID3D12Device* device;
    const Guides& guides;
    UINT sizeX, sizeY;
    Signal signal;
    struct DestroyInstance
    {
        void operator()(nrd::Instance* instance) const;
    };
    std::unique_ptr<nrd::Instance, DestroyInstance> instance;
    std::uint32_t frameIndex{}, lastFrame{};
    double smoothedFrameMilliseconds{1000.0 / 60.0};
    std::optional<std::chrono::steady_clock::time_point> lastRecord;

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

    std::vector<gi_d3d12::ComPtr<ID3D12Resource>> owned;
    Textures pointers;
};
}
