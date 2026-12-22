#include "features/model_parallax/height_map.hpp"

#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
// The precompiled shaders are BYTE arrays, which the headers above declare.
#include "phantom_shaders/model_parallax_blin.hpp"
#include "phantom_shaders/model_parallax_decal.hpp"
#include <cstring>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// The height file and its name are read on the processor; the shader is checked against the game's own inputs.
namespace
{
using namespace phantom_fx::model_parallax;

void expect(bool condition, const std::string& message)
{
    if (!condition) throw std::runtime_error(message);
}

void put(std::vector<std::uint8_t>& file, std::size_t offset, std::uint32_t value)
{
    std::memcpy(file.data() + offset, &value, sizeof(value));
}

// A DDS as tools/model_height writes it: R8_UNORM through a DX10 header, every mip, then the relief's trailer.
std::vector<std::uint8_t> heightFile(std::uint32_t width, std::uint32_t height, std::uint32_t mips, std::uint32_t format, float relief = 0.01f)
{
    std::size_t texels = 0;
    for (std::uint32_t mip = 0; mip < mips; ++mip) texels += std::size_t{width >> mip} * (height >> mip);

    std::vector<std::uint8_t> file(4 + 124 + 20 + texels + 4 + sizeof(float));
    const std::size_t trailer = 4 + 124 + 20 + texels;
    put(file, trailer, 0x4D584650);
    std::memcpy(file.data() + trailer + 4, &relief, sizeof(relief));
    put(file, 0, 0x20534444);
    put(file, 4, 124);
    put(file, 12, height);
    put(file, 16, width);
    put(file, 28, mips);
    put(file, 84, 0x30315844);
    put(file, 128, format);
    put(file, 132, 3);
    return file;
}

void readsTheHeightFile()
{
    const auto file = heightFile(1024, 1024, 11, 61, 0.007f);
    const auto layout = layoutOf(file);
    expect(layout.has_value(), "A whole height file is read.");
    expect(layout->size == 1024 && layout->mips == 11 && layout->offsets[0] == 148, "Its top mip starts after the headers.");
    expect(layout->offsets[1] == 148 + 1024 * 1024, "Each mip follows the one above it.");
    expect(layout->offsets[10] + 1 + 4 + sizeof(float) == file.size(), "The last mip is a texel, before the trailer.");
    expect(layout->reliefRepeats == 0.007f, "The relief is read from the trailer.");
    expect(layoutOf(heightFile(1, 1, 1, 61)).has_value(), "A single texel is a whole chain.");

    expect(!layoutOf(heightFile(1024, 1024, 10, 61)), "A file without its whole mip chain is refused.");
    expect(!layoutOf(heightFile(1024, 1024, 11, 28)), "A file in another format is refused.");
    expect(!layoutOf(heightFile(1024, 512, 11, 61)), "A file that is not square is refused.");
    expect(!layoutOf(heightFile(768, 768, 10, 61)), "A file whose size is not a power of two is refused.");
    expect(!layoutOf(heightFile(512, 512, 10, 61, 0.5f)), "A relief deeper than a tenth of a repeat is refused.");
    expect(!layoutOf(heightFile(512, 512, 10, 61, -0.01f)), "A negative relief is refused.");
    auto cut = heightFile(512, 512, 10, 61);
    cut.pop_back();
    expect(!layoutOf(cut), "A file cut short is refused.");
    auto unmarked = heightFile(512, 512, 10, 61);
    unmarked[unmarked.size() - 4 - sizeof(float)] = 0;
    expect(!layoutOf(unmarked), "A file without the relief's trailer is refused.");
}

// The trailer's second float: how much of the relief stands out of the surface, half when a file does not say.
std::vector<std::uint8_t> withProud(std::vector<std::uint8_t> file, float proud)
{
    const auto end = file.size();
    file.resize(end + sizeof(float));
    std::memcpy(file.data() + end, &proud, sizeof(proud));
    return file;
}

void readsWhatStandsOut()
{
    expect(layoutOf(heightFile(512, 512, 10, 61))->proud == 0.5f, "A file that does not say stands half its relief out.");
    const auto sunk = layoutOf(withProud(heightFile(512, 512, 10, 61, 0.007f), 0.0f));
    expect(sunk.has_value() && sunk->proud == 0.0f, "A sunk floor's file is read, none of its relief out.");
    expect(sunk->reliefRepeats == 0.007f, "Its relief is still read before it.");
    expect(layoutOf(withProud(heightFile(512, 512, 10, 61), 1.0f))->proud == 1.0f, "All of it may stand out.");
    expect(!layoutOf(withProud(heightFile(512, 512, 10, 61), 1.5f)), "More than all of it is refused.");
    expect(!layoutOf(withProud(heightFile(512, 512, 10, 61), -0.1f)), "Less than none is refused.");
    auto longer = withProud(heightFile(512, 512, 10, 61), 0.0f);
    longer.push_back(0);
    expect(!layoutOf(longer), "A trailer longer than both floats is refused.");
}

void namesEachFile()
{
    expect(pathOfFile("156922116c53cc3f.dds") == 0x156922116c53cc3full, "A file is named by its normal map's path hash.");
    expect(pathOfFile("156922116C53CC3F.dds") == 0x156922116c53cc3full, "In either case.");
    expect(!pathOfFile("156922116c53cc3.dds"), "A name a digit short is left out.");
    expect(!pathOfFile("156922116c53cc3f.png"), "Another kind of file is left out.");
    expect(!pathOfFile("156922116c53cc3g.dds"), "A name that is not hexadecimal is left out.");
    expect(!pathOfFile("0000000000000000.dds"), "No texture has path 0.");
}

// The game shaders' inputs (their disassembly): each register the replacements' inputs must read from.
struct Element
{
    std::string_view semantic;
    UINT index, registerIndex;
};
constexpr Element BlinInput[]{
    {"SV_Position", 0, 0}, {"COLOR", 0, 1}, {"TEXCOORD", 0, 2}, {"TEXCOORD", 5, 3}, {"TEXCOORD", 6, 4}, {"TEXCOORD", 7, 5}};
// NewTerrain_Decal_ps: TEXCOORD0 and 1 share v2.
constexpr Element DecalInput[]{{"SV_Position", 0, 0}, {"COLOR", 0, 1}, {"TEXCOORD", 0, 2}, {"TEXCOORD", 1, 2}, {"TEXCOORD", 2, 3},
    {"TEXCOORD", 5, 4}, {"TEXCOORD", 6, 5}, {"TEXCOORD", 7, 6}, {"TEXCOORD", 3, 7}};

void readsTheGameInputs(const void* code, std::size_t size, std::span<const Element> gameInput, UINT targets, const std::string& name)
{
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    expect(SUCCEEDED(D3DReflect(code, size, IID_PPV_ARGS(reflection.GetAddressOf()))), name + " reflects.");

    D3D11_SHADER_DESC desc{};
    reflection->GetDesc(&desc);
    expect(desc.InputParameters == gameInput.size(), name + " takes every input of the game's shader.");
    for (UINT i = 0; i < desc.InputParameters; ++i)
    {
        D3D11_SIGNATURE_PARAMETER_DESC input{};
        reflection->GetInputParameterDesc(i, &input);
        const auto& expected = gameInput[i];
        expect(input.SemanticName == expected.semantic && input.SemanticIndex == expected.index && input.Register == expected.registerIndex,
            name + ": input " + std::to_string(i) + " is in the game's register.");
    }

    // The game's three G-buffer targets (and the walls' the relief's target), and the depth where the eye meets the relief,
    // written nearer or equal so the depth test still runs before the shader.
    expect(desc.OutputParameters == targets + 1, name + " writes its targets and the relief's depth.");
    D3D11_SIGNATURE_PARAMETER_DESC depth{};
    reflection->GetOutputParameterDesc(targets, &depth);
    expect(depth.SystemValueType == D3D_NAME_DEPTH_GREATER_EQUAL, name + " writes its depth nearer or equal.");
}
}

int main()
{
    try
    {
        readsTheHeightFile();
        readsWhatStandsOut();
        namesEachFile();
        readsTheGameInputs(g_model_parallax_blin, sizeof(g_model_parallax_blin), BlinInput, 4, "blin.ps.hlsl");
        readsTheGameInputs(g_model_parallax_decal, sizeof(g_model_parallax_decal), DecalInput, 4, "decal.ps.hlsl");
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }

    std::cout << "Model parallax tests passed.\n";
    return 0;
}
