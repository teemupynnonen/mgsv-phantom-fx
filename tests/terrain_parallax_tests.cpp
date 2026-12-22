#include "features/terrain_parallax/height_atlas.hpp"

#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
// The precompiled shaders are BYTE arrays, which the headers above declare.
#include "phantom_shaders/terrain_parallax.hpp"
#include "phantom_shaders/terrain_parallax_near.hpp"
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// The height atlas's file and the maps are read on the processor; the shaders are checked against the game's vertex shader.
namespace
{
using namespace phantom_fx;
using namespace phantom_fx::terrain_parallax;

void expect(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

void put(std::vector<std::uint8_t>& file, std::size_t offset, std::uint32_t value)
{
    std::memcpy(file.data() + offset, &value, sizeof(value));
}

// A DDS as tools/terrain_height writes it: R8_UNORM through a DX10 header, every mip, then the reliefs' trailer, material i
// i centimetres deep.
std::vector<std::uint8_t> atlasFile(std::uint32_t size, std::uint32_t mips, std::uint32_t format)
{
    std::size_t texels = 0;
    for (std::uint32_t mip = 0; mip < mips; ++mip) texels += std::size_t{size >> mip} * (size >> mip);

    std::vector<std::uint8_t> file(4 + 124 + 20 + texels + 4 + MaterialCount * sizeof(float));
    const std::size_t trailer = 4 + 124 + 20 + texels;
    put(file, trailer, 0x52584650);
    for (std::size_t i = 0; i < MaterialCount; ++i)
    {
        const float relief = 0.01f * static_cast<float>(i);
        std::memcpy(file.data() + trailer + 4 + i * sizeof(float), &relief, sizeof(relief));
    }
    put(file, 0, 0x20534444);
    put(file, 4, 124);
    put(file, 12, size);
    put(file, 16, size);
    put(file, 28, mips);
    put(file, 84, 0x30315844);
    put(file, 128, format);
    put(file, 132, 3);
    return file;
}

void readsTheAtlasFile()
{
    const auto file = atlasFile(AtlasSize, 13, 61);
    const auto layout = layoutOf(file);
    expect(layout.has_value(), "A whole atlas is read.");
    expect(layout->mips == 13 && layout->offsets[0] == 148, "Its top mip starts after the headers.");
    expect(layout->offsets[1] == 148 + std::size_t{AtlasSize} * AtlasSize, "Each mip follows the one above it.");
    expect(layout->offsets[12] + 1 + 4 + MaterialCount * sizeof(float) == file.size(), "The last mip is a texel, before the trailer.");
    expect(layout->reliefMetres[0] == 0.0f && layout->reliefMetres[15] == 0.01f * 15.0f, "Each material's relief is read from the trailer.");

    expect(!layoutOf(atlasFile(AtlasSize, 12, 61)), "An atlas without its whole mip chain is refused.");
    expect(!layoutOf(atlasFile(AtlasSize, 13, 28)), "An atlas in another format is refused.");
    expect(!layoutOf(atlasFile(2048, 12, 61)), "An atlas of another size is refused.");
    auto cut = atlasFile(AtlasSize, 13, 61);
    cut.pop_back();
    expect(!layoutOf(cut), "A file cut short is refused.");
    auto unmarked = atlasFile(AtlasSize, 13, 61);
    unmarked[unmarked.size() - 4 - MaterialCount * sizeof(float)] = 0;
    expect(!layoutOf(unmarked), "A file without the reliefs' trailer is refused.");
    auto deep = atlasFile(AtlasSize, 13, 61);
    const float tooDeep = 2.0f;
    std::memcpy(deep.data() + deep.size() - sizeof(float), &tooDeep, sizeof(tooDeep));
    expect(!layoutOf(deep), "A relief deeper than a metre is refused.");
}

void knowsEachMap()
{
    for (const auto& map : knownMaps())
    {
        expect(mapOf(map.worldScale.data(), map.worldOffset.data()) == &map, std::string(map.file) + " is found by its terrain.");
    }

    const float elsewhere[3]{1.0f, 2.0f, 3.0f};
    expect(mapOf(elsewhere, elsewhere) == nullptr, "A terrain without heights is left to the game.");
}

// NewTerrain_PackedMaterial_vs's output (its disassembly): each register the replacement's inputs must read from.
struct Element
{
    std::string_view semantic;
    UINT index, registerIndex;
};
constexpr Element GameOutput[]{
    {"TEXCOORD", 0, 0}, {"TEXCOORD", 1, 1}, {"TEXCOORD", 2, 1}, {"TEXCOORD", 5, 2}, {"TEXCOORD", 6, 3}, {"TEXCOORD", 7, 4}, {"SV_Position", 0, 5}};

void readsTheGameVertexShader(const void* code, std::size_t size, const std::string& name)
{
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    expect(SUCCEEDED(D3DReflect(code, size, IID_PPV_ARGS(reflection.GetAddressOf()))), name + " reflects.");

    D3D11_SHADER_DESC desc{};
    reflection->GetDesc(&desc);
    expect(desc.InputParameters == std::size(GameOutput), name + " takes every output of the game's vertex shader.");
    for (UINT i = 0; i < desc.InputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC input{};
        reflection->GetInputParameterDesc(i, &input);
        const auto& expected = GameOutput[i];
        expect(input.SemanticName == expected.semantic && input.SemanticIndex == expected.index && input.Register == expected.registerIndex,
            name + ": input " + std::to_string(i) + " is in the game's register.");
    }
}
}

int main()
{
    try
    {
        readsTheAtlasFile();
        knowsEachMap();
        readsTheGameVertexShader(g_terrain_parallax, sizeof(g_terrain_parallax), "terrain.ps.hlsl");
        readsTheGameVertexShader(g_terrain_parallax_near, sizeof(g_terrain_parallax_near), "terrain_near.ps.hlsl");
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }

    std::cout << "Terrain parallax tests passed.\n";
    return 0;
}
