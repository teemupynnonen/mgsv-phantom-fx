// NRD's RELAX denoisers for the traced light on Direct3D 12; radiance_denoiser.hpp describes it.
#include "passes/ray_tracing/radiance_denoiser.hpp"

#include "passes/ray_tracing/gi_scene.hpp"
#include "passes/ray_tracing/shaders/gi_shared.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

namespace phantom_fx::radiance_denoiser
{
namespace
{
using gi_d3d12::check;
using gi_d3d12::ComPtr;
using nrd_common::checkNrd;
using nrd_common::createPool;

constexpr nrd::Identifier Reflection = 0, Map = 1, Lamps = 2, Surface = 3;
// The most dispatches a frame records across its denoisers.
constexpr UINT MaxDispatches = 96;
// Each frame has its descriptors and constants in two sets: the kick's and the forward surfaces' later trace.
constexpr UINT PassSlots = 2;
// Half a second of history, a fast history of a tenth of it, as the global illumination's denoiser.
constexpr float AccumulationSeconds = 0.5f, FastAccumulationSeconds = 0.1f;
constexpr std::uint32_t HistoryFixFrames = 3;
constexpr float DenoisingRange = GI_LIGHT_DENOISING_RANGE;
}

Denoiser::Denoiser(ID3D12Device* device, UINT width, UINT height, Signals signals) : device(device), sizeX(width), sizeY(height), denoised(signals)
{
    std::vector<nrd::DenoiserDesc> denoisers;
    if (signals.reflections)
    {
        denoisers.push_back({Reflection, nrd::Denoiser::RELAX_SPECULAR});
        denoisers.push_back({Map, nrd::Denoiser::RELAX_SPECULAR});
    }
    if (signals.lamps) denoisers.push_back({Lamps, nrd::Denoiser::RELAX_DIFFUSE_SH});
    if (signals.surfaces) denoisers.push_back({Surface, nrd::Denoiser::RELAX_SPECULAR});
    if (denoisers.empty()) throw std::runtime_error("The traced light's denoiser was made with nothing to denoise.");

    nrd::InstanceCreationDesc creation{};
    creation.denoisers = denoisers.data();
    creation.denoisersNum = static_cast<std::uint32_t>(denoisers.size());
    checkNrd(nrd::CreateInstance(creation, instance), "Creating the traced light's denoiser");

    const nrd::InstanceDesc& desc = *nrd::GetInstanceDesc(*instance);
    texturesPerSet = std::max(desc.descriptorPoolDesc.perSetTexturesMaxNum, 1u);
    storagePerSet = std::max(desc.descriptorPoolDesc.perSetStorageTexturesMaxNum, 1u);

    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = texturesPerSet;
    ranges[0].BaseShaderRegister = desc.resourcesBaseRegisterIndex;
    ranges[0].RegisterSpace = desc.resourcesSpaceIndex;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = storagePerSet;
    ranges[1].BaseShaderRegister = desc.resourcesBaseRegisterIndex;
    ranges[1].RegisterSpace = desc.resourcesSpaceIndex;
    ranges[1].OffsetInDescriptorsFromTableStart = texturesPerSet;

    D3D12_ROOT_PARAMETER parameters[2]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[0].Descriptor.ShaderRegister = desc.constantBufferRegisterIndex;
    parameters[0].Descriptor.RegisterSpace = desc.constantBufferAndSamplersSpaceIndex;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable.NumDescriptorRanges = static_cast<UINT>(std::size(ranges));
    parameters[1].DescriptorTable.pDescriptorRanges = ranges;

    std::vector<D3D12_STATIC_SAMPLER_DESC> samplers(desc.samplersNum);
    for (std::uint32_t i = 0; i < desc.samplersNum; ++i)
    {
        auto& sampler = samplers[i];
        sampler.Filter = desc.samplers[i] == nrd::Sampler::NEAREST_CLAMP ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ShaderRegister = desc.samplersBaseRegisterIndex + i;
        sampler.RegisterSpace = desc.constantBufferAndSamplersSpaceIndex;
    }

    D3D12_ROOT_SIGNATURE_DESC signature{};
    signature.NumParameters = static_cast<UINT>(std::size(parameters));
    signature.pParameters = parameters;
    signature.NumStaticSamplers = static_cast<UINT>(samplers.size());
    signature.pStaticSamplers = samplers.data();
    ComPtr<ID3DBlob> blob, errors;
    if (FAILED(D3D12SerializeRootSignature(&signature, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), errors.GetAddressOf())))
        throw std::runtime_error("Serializing the traced light's denoiser root signature failed"
            + (errors ? ": " + std::string(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()) : std::string(".")));
    check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&rootSignature)),
        "Creating the traced light's denoiser root signature");

    for (std::uint32_t i = 0; i < desc.pipelinesNum; ++i)
    {
        const auto& shader = desc.pipelines[i].computeShaderDXIL;
        if (!shader.bytecode) throw std::runtime_error("The traced light's denoiser has no DXIL for one of its pipelines.");

        D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
        pipeline.pRootSignature = rootSignature.Get();
        pipeline.CS = {shader.bytecode, static_cast<SIZE_T>(shader.size)};
        check(device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&pipelines.emplace_back())), "Creating the traced light's denoiser pipelines");
    }

    permanentPool = createPool(device, desc.permanentPool, desc.permanentPoolSize, width, height);
    transientPool = createPool(device, desc.transientPool, desc.transientPoolSize, width, height);

    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.NumDescriptors = gi_scene::FramesInFlight * PassSlots * MaxDispatches * (ranges[0].NumDescriptors + ranges[1].NumDescriptors);
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    check(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap)), "Creating the traced light's denoiser descriptor heap");
    descriptorSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    constantStride = static_cast<std::uint32_t>(gi_d3d12::aligned(desc.constantBufferMaxDataSize, 256));
    constants = gi_d3d12::createBuffer(device, std::uint64_t{gi_scene::FramesInFlight} * PassSlots * MaxDispatches * constantStride, D3D12_HEAP_TYPE_UPLOAD,
        D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE, "Creating the traced light's denoiser constants");
    void* data{};
    check(constants->Map(0, nullptr, &data), "Mapping the traced light's denoiser constants");
    constantData = static_cast<std::uint8_t*>(data);

    const auto texture = [&](DXGI_FORMAT format, const char* what) {
        return owned.emplace_back(gi_d3d12::createTexture(device, width, height, format, 1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, what)).Get();
    };
    pointers.motion = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the traced light's denoiser motion");
    pointers.normalRoughness = texture(DXGI_FORMAT_R10G10B10A2_UNORM, "Creating the traced light's denoiser normals");
    pointers.viewZ = texture(DXGI_FORMAT_R32_FLOAT, "Creating the traced light's denoiser view depth");
    if (signals.reflections)
    {
        pointers.reflectionInput = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the reflections' denoiser input");
        pointers.reflectionOutput = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the reflections' denoiser output");
        pointers.reflectionTravel = texture(DXGI_FORMAT_R16_FLOAT, "Creating the reflections' denoiser travel");
        pointers.mapInput = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the reflection map's denoiser input");
        pointers.mapOutput = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the reflection map's denoiser output");
        pointers.mapTravel = texture(DXGI_FORMAT_R16_FLOAT, "Creating the reflection map's denoiser travel");
    }
    if (signals.lamps)
    {
        pointers.lampInput = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the lamps' denoiser input");
        pointers.lampDirection = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the lamps' denoiser directions");
        pointers.lampOutput = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the lamps' denoiser output");
        pointers.lampDirectionOutput = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the lamps' denoiser output directions");
    }
    if (signals.surfaces)
    {
        pointers.surfaceInput = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the forward surfaces' denoiser input");
        pointers.surfaceOutput = texture(DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the forward surfaces' denoiser output");
    }
}

void Denoiser::describe(gi_d3d12::Descriptors& d) const
{
    const auto output = [&](binding::OutputTextureSlot slot, ID3D12Resource* texture, DXGI_FORMAT format) {
        if (texture) d.outputTexture(slot, texture, format);
    };
    constexpr auto Half4 = DXGI_FORMAT_R16G16B16A16_FLOAT, Half = DXGI_FORMAT_R16_FLOAT;
    output(binding::DenoiseMotion, pointers.motion, Half4);
    output(binding::DenoiseNormalRoughness, pointers.normalRoughness, DXGI_FORMAT_R10G10B10A2_UNORM);
    output(binding::DenoiseViewZ, pointers.viewZ, DXGI_FORMAT_R32_FLOAT);
    output(binding::ReflectionDenoiseInput, pointers.reflectionInput, Half4);
    output(binding::ReflectionDenoiseOutput, pointers.reflectionOutput, Half4);
    output(binding::ReflectionTravel, pointers.reflectionTravel, Half);
    output(binding::ReflectionMapDenoiseInput, pointers.mapInput, Half4);
    output(binding::ReflectionMapDenoiseOutput, pointers.mapOutput, Half4);
    output(binding::ReflectionMapTravel, pointers.mapTravel, Half);
    output(binding::LampDenoiseInput, pointers.lampInput, Half4);
    output(binding::LampDenoiseDirection, pointers.lampDirection, Half4);
    output(binding::LampDenoiseOutput, pointers.lampOutput, Half4);
    output(binding::LampDenoiseDirectionOutput, pointers.lampDirectionOutput, Half4);
    output(binding::SurfaceDenoiseInput, pointers.surfaceInput, Half4);
    output(binding::SurfaceDenoiseOutput, pointers.surfaceOutput, Half4);
}

void Denoiser::recordGuides(gi_d3d12::Recorder& r, std::uint32_t width, std::uint32_t height)
{
    r.dispatch(gi_d3d12::Kernel::PrepareDenoiseGuides, gi_d3d12::groups(width, 8), gi_d3d12::groups(height, 8));
    r.barrier();
}

Denoiser::~Denoiser()
{
    if (instance) nrd::DestroyInstance(*instance);
}

D3D12_CPU_DESCRIPTOR_HANDLE Denoiser::cpuAt(UINT index) const
{
    auto handle = heap->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += std::size_t{index} * descriptorSize;
    return handle;
}

D3D12_GPU_DESCRIPTOR_HANDLE Denoiser::gpuAt(UINT index) const
{
    auto handle = heap->GetGPUDescriptorHandleForHeapStart();
    handle.ptr += std::uint64_t{index} * descriptorSize;
    return handle;
}

void Denoiser::recordSignal(ID3D12GraphicsCommandList4& list, std::uint32_t identifier, const Externals& externals, std::uint32_t slotBase,
    std::uint32_t& dispatchIndex, std::uint64_t& constantOffset)
{
    const nrd::DispatchDesc* dispatches{};
    std::uint32_t dispatchCount{};
    checkNrd(nrd::GetComputeDispatches(*instance, &identifier, 1, dispatches, dispatchCount), "Recording the traced light's denoiser");
    if (dispatchIndex + dispatchCount > MaxDispatches) throw std::runtime_error("The traced light's denoiser recorded more dispatches than it has room for.");

    const nrd::InstanceDesc& desc = *nrd::GetInstanceDesc(*instance);
    const auto external = [&](nrd::ResourceType type) -> ID3D12Resource* {
        switch (type)
        {
        case nrd::ResourceType::IN_MV: return pointers.motion;
        case nrd::ResourceType::IN_NORMAL_ROUGHNESS: return pointers.normalRoughness;
        case nrd::ResourceType::IN_VIEWZ: return pointers.viewZ;
        case nrd::ResourceType::OUT_VALIDATION: return nullptr;
        default:
            for (const auto& [each, resource] : externals)
                if (each == type) return resource;

            throw std::runtime_error(std::string("The traced light's denoiser asked for ") + nrd::GetResourceTypeString(type) + ", which it is not given.");
        }
    };

    const UINT setSize = texturesPerSet + storagePerSet;
    std::vector<D3D12_RESOURCE_BARRIER> barriers;
    for (std::uint32_t d = 0; d < dispatchCount; ++d, ++dispatchIndex)
    {
        const auto& dispatch = dispatches[d];
        const auto& pipeline = desc.pipelines[dispatch.pipelineIndex];
        const UINT set = (slotBase * MaxDispatches + dispatchIndex) * setSize;

        D3D12_SHADER_RESOURCE_VIEW_DESC nullSrv{};
        nullSrv.Format = DXGI_FORMAT_R8_UNORM;
        nullSrv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        nullSrv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        nullSrv.Texture2D.MipLevels = 1;
        D3D12_UNORDERED_ACCESS_VIEW_DESC nullUav{};
        nullUav.Format = DXGI_FORMAT_R8_UNORM;
        nullUav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        for (UINT i = 0; i < texturesPerSet; ++i) device->CreateShaderResourceView(nullptr, &nullSrv, cpuAt(set + i));
        for (UINT i = 0; i < storagePerSet; ++i)
            device->CreateUnorderedAccessView(nullptr, nullptr, &nullUav, cpuAt(set + texturesPerSet + i));

        barriers.clear();
        barriers.push_back(gi_d3d12::uavBarrier());
        std::uint32_t n = 0;
        for (std::uint32_t r = 0; r < pipeline.resourceRangesNum; ++r)
        {
            const auto& range = pipeline.resourceRanges[r];
            const bool storage = range.descriptorType == nrd::DescriptorType::STORAGE_TEXTURE;
            for (std::uint32_t j = 0; j < range.descriptorsNum; ++j, ++n)
            {
                const auto& resource = dispatch.resources[n];
                ID3D12Resource* texture = resource.type == nrd::ResourceType::PERMANENT_POOL ? permanentPool[resource.indexInPool].Get()
                    : resource.type == nrd::ResourceType::TRANSIENT_POOL                     ? transientPool[resource.indexInPool].Get()
                                                                                             : external(resource.type);
                const auto wanted = storage ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                const auto state = states.try_emplace(texture, D3D12_RESOURCE_STATE_UNORDERED_ACCESS).first;
                if (state->second != wanted)
                {
                    barriers.push_back(gi_d3d12::transition(texture, state->second, wanted));
                    state->second = wanted;
                }

                const auto format = texture->GetDesc().Format;
                if (storage)
                {
                    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
                    uav.Format = format;
                    uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                    device->CreateUnorderedAccessView(texture, nullptr, &uav, cpuAt(set + texturesPerSet + j));
                }
                else
                {
                    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
                    srv.Format = format;
                    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                    srv.Texture2D.MipLevels = 1;
                    device->CreateShaderResourceView(texture, &srv, cpuAt(set + j));
                }
            }
        }

        list.ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
        if (dispatch.constantBufferDataSize && !dispatch.constantBufferDataMatchesPreviousDispatch)
        {
            constantOffset = std::uint64_t{slotBase * MaxDispatches + dispatchIndex} * constantStride;
            std::memcpy(constantData + constantOffset, dispatch.constantBufferData, dispatch.constantBufferDataSize);
        }
        list.SetPipelineState(pipelines[dispatch.pipelineIndex].Get());
        list.SetComputeRootConstantBufferView(0, constants->GetGPUVirtualAddress() + constantOffset);
        list.SetComputeRootDescriptorTable(1, gpuAt(set));
        list.Dispatch(dispatch.gridWidth, dispatch.gridHeight, 1);
    }
}

void Denoiser::record(ID3D12GraphicsCommandList4& list, const nrd_common::Camera& camera, std::uint32_t frameSlot)
{
    const auto now = std::chrono::steady_clock::now();
    if (lastRecord)
    {
        const double frame = std::chrono::duration<double, std::milli>(now - *lastRecord).count();
        const double samples = 0.2 * 1000.0 / smoothedFrameMilliseconds;
        if (frame < 250.0) smoothedFrameMilliseconds += (frame - smoothedFrameMilliseconds) / (1.0 + samples);
    }
    lastRecord = now;

    nrd::CommonSettings common{};
    std::memcpy(common.viewToClipMatrix, camera.viewToClip.data(), sizeof(common.viewToClipMatrix));
    std::memcpy(common.viewToClipMatrixPrev, camera.previousViewToClip.data(), sizeof(common.viewToClipMatrixPrev));
    std::memcpy(common.worldToViewMatrix, camera.worldToView.data(), sizeof(common.worldToViewMatrix));
    std::memcpy(common.worldToViewMatrixPrev, camera.previousWorldToView.data(), sizeof(common.worldToViewMatrixPrev));
    for (int i = 0; i < 2; ++i)
    {
        common.cameraJitter[i] = std::clamp(camera.jitter[i], -0.5f, 0.5f);
        common.cameraJitterPrev[i] = std::clamp(camera.previousJitter[i], -0.5f, 0.5f);
    }
    common.motionVectorScale[0] = common.motionVectorScale[1] = common.motionVectorScale[2] = 1.0f;
    common.resourceSize[0] = common.resourceSizePrev[0] = common.rectSize[0] = common.rectSizePrev[0] = static_cast<std::uint16_t>(sizeX);
    common.resourceSize[1] = common.resourceSizePrev[1] = common.rectSize[1] = common.rectSizePrev[1] = static_cast<std::uint16_t>(sizeY);
    common.denoisingRange = DenoisingRange;
    common.frameIndex = frameIndex;
    common.enableValidation = false;
    common.accumulationMode = frameIndex == 0 ? nrd::AccumulationMode::CLEAR_AND_RESTART
        : camera.restart                      ? nrd::AccumulationMode::RESTART
                                              : nrd::AccumulationMode::CONTINUE;
    checkNrd(nrd::SetCommonSettings(*instance, common), "Setting the traced light's denoiser up");
    ++frameIndex;

    const float fps = std::clamp(static_cast<float>(1000.0 / smoothedFrameMilliseconds), 10.0f, 240.0f);
    nrd::RelaxSettings relax{};
    relax.specularMaxFastAccumulatedFrameNum = std::max(nrd::GetMaxAccumulatedFrameNum(FastAccumulationSeconds, fps), HistoryFixFrames + 1);
    relax.specularMaxAccumulatedFrameNum = std::min(std::max(nrd::GetMaxAccumulatedFrameNum(AccumulationSeconds, fps), relax.specularMaxFastAccumulatedFrameNum + 1),
        nrd::RELAX_MAX_HISTORY_FRAME_NUM);
    relax.diffuseMaxFastAccumulatedFrameNum = relax.specularMaxFastAccumulatedFrameNum;
    relax.diffuseMaxAccumulatedFrameNum = relax.specularMaxAccumulatedFrameNum;
    relax.historyFixFrameNum = HistoryFixFrames;
    // A lamp a pixel picks and a reflection's sunlit hit make rare bright samples.
    relax.enableAntiFirefly = true;
    if (denoised.reflections)
    {
        checkNrd(nrd::SetDenoiserSettings(*instance, Reflection, &relax), "Setting the reflections' denoiser settings");
        checkNrd(nrd::SetDenoiserSettings(*instance, Map, &relax), "Setting the reflection map's denoiser settings");
    }
    if (denoised.lamps) checkNrd(nrd::SetDenoiserSettings(*instance, Lamps, &relax), "Setting the lamps' denoiser settings");
    if (denoised.surfaces) checkNrd(nrd::SetDenoiserSettings(*instance, Surface, &relax), "Setting the forward surfaces' denoiser settings");

    ID3D12DescriptorHeap* heaps[]{heap.Get()};
    list.SetDescriptorHeaps(1, heaps);
    list.SetComputeRootSignature(rootSignature.Get());

    const std::uint32_t slotBase = frameSlot * PassSlots;
    std::uint32_t dispatchIndex{};
    std::uint64_t constantOffset = std::uint64_t{slotBase} * MaxDispatches * constantStride;
    using enum nrd::ResourceType;
    if (denoised.reflections)
    {
        recordSignal(list, Reflection, {{IN_SPEC_RADIANCE_HITDIST, pointers.reflectionInput}, {OUT_SPEC_RADIANCE_HITDIST, pointers.reflectionOutput}},
            slotBase, dispatchIndex, constantOffset);
        recordSignal(list, Map, {{IN_SPEC_RADIANCE_HITDIST, pointers.mapInput}, {OUT_SPEC_RADIANCE_HITDIST, pointers.mapOutput}}, slotBase,
            dispatchIndex, constantOffset);
    }
    if (denoised.lamps)
        recordSignal(list, Lamps,
            {{IN_DIFF_SH0, pointers.lampInput}, {IN_DIFF_SH1, pointers.lampDirection}, {OUT_DIFF_SH0, pointers.lampOutput},
                {OUT_DIFF_SH1, pointers.lampDirectionOutput}},
            slotBase, dispatchIndex, constantOffset);

    finish(list);
}

void Denoiser::recordSurfaces(ID3D12GraphicsCommandList4& list, std::uint32_t frameSlot)
{
    if (!denoised.surfaces) return;
    ID3D12DescriptorHeap* heaps[]{heap.Get()};
    list.SetDescriptorHeaps(1, heaps);
    list.SetComputeRootSignature(rootSignature.Get());

    const std::uint32_t slotBase = frameSlot * PassSlots + 1;
    std::uint32_t dispatchIndex{};
    std::uint64_t constantOffset = std::uint64_t{slotBase} * MaxDispatches * constantStride;
    using enum nrd::ResourceType;
    recordSignal(list, Surface, {{IN_SPEC_RADIANCE_HITDIST, pointers.surfaceInput}, {OUT_SPEC_RADIANCE_HITDIST, pointers.surfaceOutput}}, slotBase,
        dispatchIndex, constantOffset);

    finish(list);
}

void Denoiser::finish(ID3D12GraphicsCommandList4& list)
{
    // Everything back to the unordered access state for the next frame and the caller.
    std::vector<D3D12_RESOURCE_BARRIER> barriers;
    barriers.push_back(gi_d3d12::uavBarrier());
    for (auto& [texture, state] : states)
        if (state != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
        {
            barriers.push_back(gi_d3d12::transition(texture, state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS));
            state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }

    list.ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
}
}
