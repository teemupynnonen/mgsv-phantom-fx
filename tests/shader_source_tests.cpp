// A development build compiles the shaders from the checkout; the release build ships only fxc's bytecode.
#include "d3d11_helpers.hpp"
#include "features/ray_traced_reflections/surface_shaders.hpp"
#include "features/volumetric_fog/atmosphere_shaders.hpp"
#include "passes/sun_light_pass_shaders.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
void expect(bool ok, const char* what)
{
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what);
    std::exit(1);
}

const phantom_fx::Shader* Shaders[]{
    &phantom_fx::surface_shaders::Glass,
    &phantom_fx::surface_shaders::UpscalerGuides,
    &phantom_fx::surface_shaders::Water[1][1][1],
    &phantom_fx::atmosphere::shaders::SkyDraw(true, true, true),
    &phantom_fx::sun_light_pass::shaders::SunLight[1][1],
    &phantom_fx::sun_light_pass::shaders::PathTraced[0][0],
};

bool isDxbc(const Microsoft::WRL::ComPtr<ID3DBlob>& code)
{
    return code && code->GetBufferSize() > 32 && std::memcmp(code->GetBufferPointer(), "DXBC", 4) == 0;
}
}

int main()
{
    for (const auto* shader : Shaders)
    {
        const auto code = phantom_fx::compileShaderFile(*shader);
        expect(isDxbc(code), shader->source);
    }

    // Hot reload watches a shader's own file and what it includes: the sky's pixel shader reaches the atmosphere's.
    std::vector<std::filesystem::path> files;
    phantom_fx::compileShaderFile(phantom_fx::atmosphere::shaders::SkyDraw(true, true, true), &files);
    expect(!files.empty() && files.front().filename().string().starts_with("sky_draw"), "the source comes first");
    expect(std::ranges::any_of(files, [](const auto& file) { return file.filename() == "atmosphere.hlsli"; }), "the includes are listed");

    // The sun pass indexes PathTraced by whether the draw is inside the shadow range: only [1] has the clouds' shadow.
    const auto& directLighting = phantom_fx::sun_light_pass::shaders::PathTraced;
    expect(std::strstr(directLighting[1][0].source, "_cloud") != nullptr, "PathTraced[1] is the cloud-shadow variant");
    expect(std::strstr(directLighting[0][0].source, "_cloud") == nullptr, "PathTraced[0] is the plain variant");
    for (const auto& variants : directLighting)
        expect(std::strstr(variants[1].source, "_sky") && !std::strstr(variants[0].source, "_sky"), "only PathTraced[][1] reflects the sky");

    std::puts("shader_source: ok");
    return 0;
}
