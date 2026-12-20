// The host twin of tools/kernel_bindings/main.cpp, for the Linux cross-build: it reflects the DXIL through the Linux
// dxcompiler library instead of Wine, and writes the same three headers with tools/kernel_bindings/kernel_table.cpp.
// D3D12's reflection interfaces are declared here with the same vtables and layouts as d3d12shader.h.
#include "kernel_table.hpp"

#include <dxc/dxcapi.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

struct D3D12_SHADER_DESC
{
    std::uint32_t Version;
    const char* Creator;
    std::uint32_t Flags, ConstantBuffers, BoundResources, InputParameters, OutputParameters, InstructionCount,
        TempRegisterCount, TempArrayCount, DefCount, DclCount, TextureNormalInstructions, TextureLoadInstructions,
        TextureCompInstructions, TextureBiasInstructions, TextureGradientInstructions, FloatInstructionCount,
        IntInstructionCount, UintInstructionCount, StaticFlowControlCount, DynamicFlowControlCount, MacroInstructionCount,
        ArrayInstructionCount, CutInstructionCount, EmitInstructionCount, GSOutputTopology, GSMaxOutputVertexCount,
        InputPrimitive, PatchConstantParameters, cGSInstanceCount, cControlPoints, HSOutputPrimitive, HSPartitioning,
        TessellatorDomain, cBarrierInstructions, cInterlockedInstructions, cTextureStoreInstructions;
};

struct D3D12_SHADER_INPUT_BIND_DESC
{
    const char* Name;
    std::uint32_t Type, BindPoint, BindCount, uFlags, ReturnType, Dimension, NumSamples, Space, uID;
};

struct ID3D12ShaderReflection
{
    virtual HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) = 0;
    virtual ULONG STDMETHODCALLTYPE AddRef() = 0;
    virtual ULONG STDMETHODCALLTYPE Release() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDesc(D3D12_SHADER_DESC*) = 0;
    virtual void* STDMETHODCALLTYPE GetConstantBufferByIndex(std::uint32_t) = 0;
    virtual void* STDMETHODCALLTYPE GetConstantBufferByName(const char*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResourceBindingDesc(std::uint32_t, D3D12_SHADER_INPUT_BIND_DESC*) = 0;
};

namespace
{
using namespace phantom_fx::kernel_table;

void check(HRESULT result, const std::string& what)
{
    if (FAILED(result)) throw std::runtime_error(what + " failed.");
}

std::vector<BoundResource> resourcesOf(IDxcUtils& utils, const std::filesystem::path& kernel)
{
    std::ifstream file(kernel, std::ios::binary);
    if (!file) throw std::runtime_error("Could not read " + kernel.string() + ".");
    const std::vector<char> bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const DxcBuffer buffer{bytes.data(), bytes.size(), DXC_CP_ACP};
    ID3D12ShaderReflection* reflection = nullptr;
    check(utils.CreateReflection(&buffer, IID_PPV_ARGS(&reflection)), "Reflecting " + kernel.string());
    D3D12_SHADER_DESC shader{};
    check(reflection->GetDesc(&shader), "Reading " + kernel.string());
    std::vector<BoundResource> resources;
    for (std::uint32_t i = 0; i < shader.BoundResources; ++i)
    {
        D3D12_SHADER_INPUT_BIND_DESC bound{};
        check(reflection->GetResourceBindingDesc(i, &bound), "Reading " + kernel.string());
        resources.push_back({bound.Name, static_cast<D3D_SHADER_INPUT_TYPE>(bound.Type), static_cast<D3D_SRV_DIMENSION>(bound.Dimension),
            bound.BindPoint, bound.BindCount, bound.Space});
    }
    reflection->Release();
    return resources;
}

void write(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream file(path, std::ios::binary);
    file << text;
    file.close();
    if (!file) throw std::runtime_error("Could not write " + path.string() + ".");
}
}

int main(int count, char** arguments)
{
    try
    {
        if (count < 3) throw std::runtime_error("Usage: kernel_bindings_linux <folder> <kernel>...");
        const std::filesystem::path folder = arguments[1];
        const std::vector<std::string> names(arguments + 2, arguments + count);
        IDxcUtils* utils = nullptr;
        check(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils)), "Creating DXC's utilities");
        std::vector<CompiledKernel> kernels;
        for (const auto& name : names) kernels.push_back({name, resourcesOf(*utils, folder / (name + ".dxil"))});
        utils->Release();
        write(folder / "gi_bindings.h", bindingsHeader(kernels));
        write(folder / "gi_kernel_list.h", kernelListHeader(names));
        write(folder / "gi_kernel_bytecode.h", kernelBytecodeHeader(names));
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "kernel_bindings_linux: " << error.what() << '\n';
        return 1;
    }
}
