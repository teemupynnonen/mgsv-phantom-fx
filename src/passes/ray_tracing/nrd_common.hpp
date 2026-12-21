#pragma once

#include "passes/ray_tracing/gi_d3d12.hpp"

#include <NRD.h>

#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

// What the NRD denoisers share (docs/DEVELOPMENT.md, "Global illumination", "Denoiser"; "Ray-traced
// shadows", "Denoiser").
namespace phantom_fx::nrd_common
{
// The camera as NRD takes it: matrices for column vectors, stored by columns, the projections without
// the upscaler's jitter (as NRD requires). The engine's view mirrors x (P00 < 0); the mirror moves from
// the projection into the view, so the projection is the usual left-handed one and P x V is unchanged
// (as camera::streamlineCamera does).
struct Camera
{
    std::array<float, 16> viewToClip{}, previousViewToClip{}, worldToView{}, previousWorldToView{};
    std::array<float, 2> jitter{}, previousJitter{}; // Where a pixel's sample lies from its centre, in the denoiser's pixels
    bool restart{}; // A camera cut or a fresh start: the history goes
};

inline void checkNrd(nrd::Result result, const char* what)
{
    if (result != nrd::Result::SUCCESS)
        throw std::runtime_error(what + std::string(" failed (NRD ") + std::to_string(static_cast<std::uint32_t>(result)) + ").");
}

inline DXGI_FORMAT dxgiOf(nrd::Format format)
{
    switch (format)
    {
    case nrd::Format::R8_UNORM: return DXGI_FORMAT_R8_UNORM;
    case nrd::Format::R8_SNORM: return DXGI_FORMAT_R8_SNORM;
    case nrd::Format::R8_UINT: return DXGI_FORMAT_R8_UINT;
    case nrd::Format::R8_SINT: return DXGI_FORMAT_R8_SINT;
    case nrd::Format::RG8_UNORM: return DXGI_FORMAT_R8G8_UNORM;
    case nrd::Format::RG8_SNORM: return DXGI_FORMAT_R8G8_SNORM;
    case nrd::Format::RG8_UINT: return DXGI_FORMAT_R8G8_UINT;
    case nrd::Format::RG8_SINT: return DXGI_FORMAT_R8G8_SINT;
    case nrd::Format::RGBA8_UNORM: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case nrd::Format::RGBA8_SNORM: return DXGI_FORMAT_R8G8B8A8_SNORM;
    case nrd::Format::RGBA8_UINT: return DXGI_FORMAT_R8G8B8A8_UINT;
    case nrd::Format::RGBA8_SINT: return DXGI_FORMAT_R8G8B8A8_SINT;
    case nrd::Format::RGBA8_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    case nrd::Format::R16_UNORM: return DXGI_FORMAT_R16_UNORM;
    case nrd::Format::R16_SNORM: return DXGI_FORMAT_R16_SNORM;
    case nrd::Format::R16_UINT: return DXGI_FORMAT_R16_UINT;
    case nrd::Format::R16_SINT: return DXGI_FORMAT_R16_SINT;
    case nrd::Format::R16_SFLOAT: return DXGI_FORMAT_R16_FLOAT;
    case nrd::Format::RG16_UNORM: return DXGI_FORMAT_R16G16_UNORM;
    case nrd::Format::RG16_SNORM: return DXGI_FORMAT_R16G16_SNORM;
    case nrd::Format::RG16_UINT: return DXGI_FORMAT_R16G16_UINT;
    case nrd::Format::RG16_SINT: return DXGI_FORMAT_R16G16_SINT;
    case nrd::Format::RG16_SFLOAT: return DXGI_FORMAT_R16G16_FLOAT;
    case nrd::Format::RGBA16_UNORM: return DXGI_FORMAT_R16G16B16A16_UNORM;
    case nrd::Format::RGBA16_SNORM: return DXGI_FORMAT_R16G16B16A16_SNORM;
    case nrd::Format::RGBA16_UINT: return DXGI_FORMAT_R16G16B16A16_UINT;
    case nrd::Format::RGBA16_SINT: return DXGI_FORMAT_R16G16B16A16_SINT;
    case nrd::Format::RGBA16_SFLOAT: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case nrd::Format::R32_UINT: return DXGI_FORMAT_R32_UINT;
    case nrd::Format::R32_SINT: return DXGI_FORMAT_R32_SINT;
    case nrd::Format::R32_SFLOAT: return DXGI_FORMAT_R32_FLOAT;
    case nrd::Format::RG32_UINT: return DXGI_FORMAT_R32G32_UINT;
    case nrd::Format::RG32_SINT: return DXGI_FORMAT_R32G32_SINT;
    case nrd::Format::RG32_SFLOAT: return DXGI_FORMAT_R32G32_FLOAT;
    case nrd::Format::RGB32_UINT: return DXGI_FORMAT_R32G32B32_UINT;
    case nrd::Format::RGB32_SINT: return DXGI_FORMAT_R32G32B32_SINT;
    case nrd::Format::RGB32_SFLOAT: return DXGI_FORMAT_R32G32B32_FLOAT;
    case nrd::Format::RGBA32_UINT: return DXGI_FORMAT_R32G32B32A32_UINT;
    case nrd::Format::RGBA32_SINT: return DXGI_FORMAT_R32G32B32A32_SINT;
    case nrd::Format::RGBA32_SFLOAT: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case nrd::Format::R10_G10_B10_A2_UNORM: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case nrd::Format::R10_G10_B10_A2_UINT: return DXGI_FORMAT_R10G10B10A2_UINT;
    case nrd::Format::R11_G11_B10_UFLOAT: return DXGI_FORMAT_R11G11B10_FLOAT;
    case nrd::Format::R9_G9_B9_E5_UFLOAT: return DXGI_FORMAT_R9G9B9E5_SHAREDEXP;
    default: throw std::runtime_error("NRD asked for a texture format the denoiser does not know.");
    }
}

inline std::vector<gi_d3d12::ComPtr<ID3D12Resource>> createPool(ID3D12Device* device, const nrd::TextureDesc* descs, std::uint32_t count, UINT width, UINT height)
{
    std::vector<gi_d3d12::ComPtr<ID3D12Resource>> pool;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const UINT factor = descs[i].downsampleFactor;
        pool.push_back(gi_d3d12::createTexture(device, (width + factor - 1) / factor, (height + factor - 1) / factor, dxgiOf(descs[i].format), 1,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, "Creating the denoiser's textures"));
    }

    return pool;
}
}
