#pragma once

#include "passes/ray_tracing/gi_d3d12.hpp"
#include "passes/ray_tracing/nrd_common.hpp"

#include <d3d12.h>
#include <chrono>
#include <cstdint>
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
// specular denoiser on the reflections and the game's reflection map, and its diffuse SH denoiser on direct
// lighting's lamps, with the guides they share.
namespace phantom_fx::radiance_denoiser
{
// What it denoises; each signal's textures are null without it.
struct Signals
{
    bool reflections{};
    bool lamps{};
    bool surfaces{}; // Glass, mirrors and rivers' one-ray reflections, traced later in the frame

    bool operator==(const Signals&) const = default;
};

// The external textures, in the unordered access state; the kernels around the denoiser write and read them.
struct Textures
{
    ID3D12Resource* motion{};           // RGBA16_FLOAT: the last frame's uv minus this one's, and view z's change
    ID3D12Resource* normalRoughness{};  // R10G10B10A2_UNORM, NRD_FrontEnd_PackNormalAndRoughness
    ID3D12Resource* viewZ{};            // R32_FLOAT
    ID3D12Resource* reflectionInput{};  // RGBA16_FLOAT, RELAX_FrontEnd_PackRadianceAndHitDist
    ID3D12Resource* reflectionOutput{}; // RGBA16_FLOAT, RELAX_BackEnd_UnpackRadiance
    ID3D12Resource* reflectionTravel{}; // R16_FLOAT, the rays' screen travel
    ID3D12Resource* mapInput{};         // RGBA16_FLOAT
    ID3D12Resource* mapOutput{};        // RGBA16_FLOAT
    ID3D12Resource* mapTravel{};        // R16_FLOAT, the game blend's fade
    ID3D12Resource* lampInput{};        // RGBA16_FLOAT, RELAX_FrontEnd_PackSh: the lamps' diffuse light and its distance
    ID3D12Resource* lampDirection{};    // RGBA16_FLOAT, its second output: where that light comes from
    ID3D12Resource* lampOutput{};       // RGBA16_FLOAT, RELAX_BackEnd_UnpackSh
    ID3D12Resource* lampDirectionOutput{};
    ID3D12Resource* surfaceInput{};     // RGBA16_FLOAT, RELAX_FrontEnd_PackRadianceAndHitDist
    ID3D12Resource* surfaceOutput{};    // RGBA16_FLOAT, RELAX_BackEnd_UnpackRadiance
};

class Denoiser
{
public:
    // Throws on Direct3D 12 or NRD errors.
    Denoiser(ID3D12Device* device, UINT width, UINT height, Signals signals);
    ~Denoiser();
    Denoiser(const Denoiser&) = delete;
    Denoiser& operator=(const Denoiser&) = delete;

    UINT width() const { return sizeX; }
    UINT height() const { return sizeY; }
    Signals signals() const { return denoised; }
    const Textures& textures() const { return pointers; }

    // Its textures' views in the frame's tables, for the kernels around it.
    void describe(gi_d3d12::Descriptors& descriptors) const;
    // The guides, from the G-buffer and the frame's motion: before the signals are packed.
    static void recordGuides(gi_d3d12::Recorder& recorder, std::uint32_t width, std::uint32_t height);
    // Records the frame's dispatches on `list`, with `frameSlot`'s room for descriptors and constants
    // (gi_scene::FramesInFlight slots). The forward surfaces' signal (surfaces) is recorded later in the
    // frame by recordSurfaces, after the game's glass and mirrors drew.
    void record(ID3D12GraphicsCommandList4& list, const nrd_common::Camera& camera, std::uint32_t frameSlot);
    void recordSurfaces(ID3D12GraphicsCommandList4& list, std::uint32_t frameSlot);

private:
    using Externals = std::vector<std::pair<nrd::ResourceType, ID3D12Resource*>>;

    D3D12_CPU_DESCRIPTOR_HANDLE cpuAt(UINT index) const;
    D3D12_GPU_DESCRIPTOR_HANDLE gpuAt(UINT index) const;
    void recordSignal(ID3D12GraphicsCommandList4& list, std::uint32_t identifier, const Externals& externals, std::uint32_t slotBase,
        std::uint32_t& dispatchIndex, std::uint64_t& constantOffset);
    void finish(ID3D12GraphicsCommandList4& list);

    ID3D12Device* device;
    UINT sizeX, sizeY;
    Signals denoised;
    nrd::Instance* instance{};
    std::uint32_t frameIndex{};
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
