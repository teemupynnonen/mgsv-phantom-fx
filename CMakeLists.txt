cmake_minimum_required(VERSION 3.25)
project(PhantomFX VERSION 2.2.0 LANGUAGES C CXX)

# The commit the build was configured from, for the Developer page. Not in a checkout, it stays "unknown". The source
# tree must hold its own .git (a directory, or a file in a worktree): rev-parse alone would take a parent repository's.
set(PHANTOM_FX_COMMIT "unknown")
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=10 HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE git_commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE git_result)
    if(git_result EQUAL 0 AND git_commit)
        set(PHANTOM_FX_COMMIT "${git_commit}")
    endif()
endif()

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "Phantom FX requires Windows and MSVC.")
endif()

# Every target that includes a shader header reads the bytecode from the build directory.
include_directories("${CMAKE_BINARY_DIR}")
# A shipped shader is bytecode; a development build compiles the .hlsl from the checkout instead.

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Phantom FX must be built for 64-bit Windows.")
endif()

include(CTest)

# The statistics logged every few seconds, and the measurements behind them, are for development
# (the dev preset); a release logs only what happens once: startup, sizes, failures.
option(PHANTOM_FX_DIAGNOSTIC_LOG "Log the periodic statistics used in development" OFF)
# The overlay's Developer page, tools for testing in the game that players never get (the dev preset).
option(PHANTOM_FX_DEV_TOOLS "Add the Developer page to the overlay" OFF)
# The tools build: the hooks and debug tools, with none of PhantomFX's changes to the game's frame, so another mod's
# rendering can be debugged on its own (docs/DEVELOPMENT.md, "The tools build"). It has the dev tools by definition.
option(PHANTOM_FX_TOOLS_ONLY "Leave the game's frame as it is: the hooks and tools alone" OFF)
if(PHANTOM_FX_TOOLS_ONLY)
    set(PHANTOM_FX_DEV_TOOLS ON)
endif()
# Compile HLSL at run time, from the checkout, so a shader edit needs no rebuild. Off, the add-on ships
# only the bytecode fxc made at build time and cannot compile a shader at run time.
option(PHANTOM_DEV_SHADERS "Compile HLSL at run time (development only)" OFF)

include(FetchContent)
FetchContent_Declare(minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG c3fcafdc10146beb5919319d0683e44e3c30d537 # v1.3.4
)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
FetchContent_MakeAvailable(minhook)

# NVIDIA Real-Time Denoisers v4.18.0 for the global illumination and the sun's shadows (gi_denoiser.cpp, shadow_denoiser.cpp): a static library
# with its compute shaders embedded as DXIL, which its build compiles with the Windows SDK's DXC
# through NVIDIA's ShaderMake (both it and MathLib are fetched by NRD's own build).
FetchContent_Declare(nrd
    GIT_REPOSITORY https://github.com/NVIDIA-RTX/NRD.git
    GIT_TAG e06852bd545973cb224eb28820b891205cfc1624 # v4.18.0
)
set(NRD_STATIC_LIBRARY ON)
set(NRD_EMBEDS_DXIL_SHADERS ON)
set(NRD_EMBEDS_DXBC_SHADERS OFF)
set(NRD_EMBEDS_SPIRV_SHADERS OFF)
set(NRD_NORMAL_ENCODING 2) # R10G10B10A2_UNORM, as gi_light.hlsl packs it
set(NRD_ROUGHNESS_ENCODING 1) # Linear
if(CMAKE_CROSSCOMPILING)
    # The Linux cross-build (tools/cross) prebuilds ShaderMake for the host; NRD would otherwise build it with the
    # cross toolchain (a Windows .exe it cannot run at build time).
    set(PHANTOM_SHADERMAKE "/sdk/bin/ShaderMake" CACHE FILEPATH "Host ShaderMake for the cross-build")
    if(NOT EXISTS "${PHANTOM_SHADERMAKE}")
        message(FATAL_ERROR "Host ShaderMake not found at ${PHANTOM_SHADERMAKE}; run tools/cross/run.sh setup.")
    endif()
    # ShaderBlob.h/.cpp come from the same ShaderMake sources; NRD's reflection (ShaderBlob.cpp) is a target object.
    set(PHANTOM_SHADERMAKE_DIR "/sdk/shadermake" CACHE PATH "ShaderMake sources for the cross-build")
    add_library(ShaderMakeBlob STATIC "${PHANTOM_SHADERMAKE_DIR}/ShaderMake/ShaderBlob.cpp")
    target_include_directories(ShaderMakeBlob PUBLIC "${PHANTOM_SHADERMAKE_DIR}")
    add_custom_target(ShaderMake)
    set(SHADERMAKE_PATH "${PHANTOM_SHADERMAKE}" CACHE FILEPATH "" FORCE)
endif()
FetchContent_MakeAvailable(nrd)
if(CMAKE_CROSSCOMPILING AND EXISTS "${nrd_SOURCE_DIR}/Resources/Version.h")
    # NRD.rc includes "version.h": case-insensitive on Windows, not for llvm-rc on Linux.
    file(CREATE_LINK "Version.h" "${nrd_SOURCE_DIR}/Resources/version.h" SYMBOLIC)
endif()

# NVIDIA's Spatially Hashed Radiance Cache v1.8.3, the light cache of the global illumination (light_cache.hlsli): shader headers only.
FetchContent_Declare(sharc
    GIT_REPOSITORY https://github.com/NVIDIA-RTX/SHARC.git
    GIT_TAG 4e21b585c33c83d723ca9a1e11bbb1090d145793 # v1.8.3
)
FetchContent_MakeAvailable(sharc)

# Downloads `source|path|sha256` entries from raw.githubusercontent.com into `directory`.
function(download_pinned directory)
    foreach(entry IN LISTS ARGN)
        string(REPLACE "|" ";" entry "${entry}")
        list(GET entry 0 source)
        list(GET entry 1 path)
        list(GET entry 2 hash)
        set(target "${directory}/${path}")
        if(EXISTS "${target}")
            file(SHA256 "${target}" existing)
            if(existing STREQUAL hash)
                continue()
            endif()
        endif()
        message(STATUS "Downloading ${source}")
        file(DOWNLOAD "https://raw.githubusercontent.com/${source}" "${target}" EXPECTED_HASH SHA256=${hash} TLS_VERIFY ON STATUS status)
        list(GET status 0 code)
        if(NOT code EQUAL 0)
            message(FATAL_ERROR "Could not download ${source}: ${status}")
        endif()
    endforeach()
endfunction()

# NVIDIA DLSS SDK v310.9.1. The repository carries every platform's binaries (over 1 GB),
# so only the D3D11 headers, the static NGX loader and the x64 model DLLs (DLSS and Ray
# Reconstruction) are downloaded.
set(DLSS_SDK_COMMIT 374959484e79a640feaba44c93ac8cfb0a03f5b5)
set(DLSS_SDK_DIR "${CMAKE_BINARY_DIR}/_deps/dlss-sdk")
set(sdk "NVIDIA/DLSS/${DLSS_SDK_COMMIT}")
download_pinned("${DLSS_SDK_DIR}"
    "${sdk}/LICENSE.txt|LICENSE.txt|d4216e39ebef5f9b50a6712ebb37beeb5379862a67733a9999c651f21592aaf0"
    "${sdk}/include/nvsdk_ngx.h|include/nvsdk_ngx.h|dc38e7467cf415379c9d12ae1b6e4a494c453ed92720fb53e92aecb523e7b848"
    "${sdk}/include/nvsdk_ngx_defs.h|include/nvsdk_ngx_defs.h|ea23f33497cd274860d1c25a97644fce807dcb0037c594547203343103fad03e"
    "${sdk}/include/nvsdk_ngx_params.h|include/nvsdk_ngx_params.h|943bc8cc5cdae03b6303016fbad3183636f2335ae27a2d18776798c3b4efabbc"
    "${sdk}/include/nvsdk_ngx_helpers.h|include/nvsdk_ngx_helpers.h|5bcbadfe7478b802cf6d3aca4dc5ddd7d0889b99726e69c63f9e9bd555f44471"
    "${sdk}/include/nvsdk_ngx_helpers_d3d.h|include/nvsdk_ngx_helpers_d3d.h|ec75224f36ed6580baaf250fa83620405ad81a1d98c2c436654a0c9cf6a6b8ba"
    "${sdk}/include/nvsdk_ngx_helpers_cuda.h|include/nvsdk_ngx_helpers_cuda.h|f2851a76107bdf4fbcb7b261f3c35573c312d8ecb4bc18fb02d9e2cec7705042"
    "${sdk}/include/nvsdk_ngx_defs_dlssd.h|include/nvsdk_ngx_defs_dlssd.h|2e97fe1595b1334f71b51724f2cb67496e8c296a7a2eec5606da53055882e716"
    "${sdk}/include/nvsdk_ngx_params_dlssd.h|include/nvsdk_ngx_params_dlssd.h|d41e3ba8f1d72583b55273092c99bf426dc4a0d46de827229e25d5b1325a370e"
    "${sdk}/include/nvsdk_ngx_helpers_dlssd_d3d.h|include/nvsdk_ngx_helpers_dlssd_d3d.h|6df9d02c6f47feee3afc8d12340a9f554a7ddce4ddacb1b6a13a42b26c2c6293"
    "${sdk}/lib/Windows_x86_64/x64/nvsdk_ngx_s.lib|lib/Windows_x86_64/x64/nvsdk_ngx_s.lib|4e5d355086d2bc11e1a0842457d2519ea528ee1f3e112c45679a84960c07dff3"
    "${sdk}/lib/Windows_x86_64/x64/nvsdk_ngx_s_dbg.lib|lib/Windows_x86_64/x64/nvsdk_ngx_s_dbg.lib|f62f94f7a444ddffa118e71bc412298d803784bf042464be178a989915198cab"
    "${sdk}/lib/Windows_x86_64/rel/nvngx_dlss.dll|lib/Windows_x86_64/rel/nvngx_dlss.dll|3975567b8943c53acce397f2b72380092f84f162d00b0d2c7d08a1025c563983"
    "${sdk}/lib/Windows_x86_64/rel/nvngx_dlssd.dll|lib/Windows_x86_64/rel/nvngx_dlssd.dll|4bc7ea5fcb2f32cf86bc2cb072e8d2860914a0be511cbdcb2fc206c1d9d83b80"
)
set(DLSS_FILES "${DLSS_SDK_DIR}/lib/Windows_x86_64/rel/nvngx_dlss.dll" "${DLSS_SDK_DIR}/lib/Windows_x86_64/rel/nvngx_dlssd.dll")

# ReShade 6.8.0 add-on API headers and the Dear ImGui 1.92.5 header its overlay requires.
set(RESHADE_COMMIT 18deaa52de0c425a78b329e9cb3c497281cd00ec) # v6.8.0
set(IMGUI_COMMIT 3912b3d9a9c1b3f17431aebafd86d2f40ee6e59c) # ReShade's deps/imgui
set(RESHADE_DIR "${CMAKE_BINARY_DIR}/_deps/reshade-api")
set(reshade "crosire/reshade/${RESHADE_COMMIT}")
set(imgui "ocornut/imgui/${IMGUI_COMMIT}")
download_pinned("${RESHADE_DIR}"
    "${reshade}/LICENSE.md|LICENSE.md|237ded5b8344f820113efab1e65e91e1f159d9202c5b4856606a0590d3ffdab0"
    "${reshade}/include/reshade.hpp|include/reshade.hpp|cf3cd150920ea310b4b1e2e4f11ab8d7221a9fc18755f4891a026563311b524c"
    "${reshade}/include/reshade_api.hpp|include/reshade_api.hpp|8d83ec8a620c48da7a20d975bd27b3345b24d3f0d5b78ae4c4fe633d61b804eb"
    "${reshade}/include/reshade_api_device.hpp|include/reshade_api_device.hpp|a716c44b6fbb064dbbb0826687728f21aa71ed45e13564e4dc1cdf36da5bdfa0"
    "${reshade}/include/reshade_api_format.hpp|include/reshade_api_format.hpp|68caa17fef712043e810ab88770c15af009aa3c7693e5c115ddc324f2d0809a7"
    "${reshade}/include/reshade_api_pipeline.hpp|include/reshade_api_pipeline.hpp|5bda8e07260c2c60f0fd18a78b11782aed8f69e5d24b5757874614caafdf416f"
    "${reshade}/include/reshade_api_resource.hpp|include/reshade_api_resource.hpp|32cdafe6d783813f3ac72ad43e426638d8d0fef56bcb558fad218a14cfb75ee3"
    "${reshade}/include/reshade_events.hpp|include/reshade_events.hpp|2717f56e2bd89af6d708c9c316353d6581c5a41d4526629fadba51d13be57a89"
    "${reshade}/include/reshade_overlay.hpp|include/reshade_overlay.hpp|ed914b12fbc41ed038287b0163c0bc934772afcff2c22392044c6008adc5ae79"
    "${imgui}/imgui.h|imgui/imgui.h|07562842049eaca4e47c3fcdcc9d8eafd442695b9856d6f6639e92e1bb6c737e"
    "${imgui}/imconfig.h|imgui/imconfig.h|6e5687893594ebfaf8569280cfea83d025904a8a4e23bec073086f6c5bc8f7fb"
    "${imgui}/LICENSE.txt|imgui/LICENSE.txt|c80c5789748d955c4a650562baa0d750494e2c7128c2ca66aaebe2e3c4e198bf"
)

# NVIDIA Streamline SDK 2.14.1 for DLSS Frame Generation. Only its release archive carries the
# frame generation plugin, so the archive is downloaded once and the headers, the license and the
# x64 runtime files are extracted. The add-on loads Streamline at run time; nothing is linked.
set(STREAMLINE_VERSION 2.14.1)
set(STREAMLINE_DIR "${CMAKE_BINARY_DIR}/_deps/streamline-sdk-${STREAMLINE_VERSION}")
set(STREAMLINE_RUNTIME sl.interposer.dll sl.common.dll sl.dlss_g.dll sl.reflex.dll sl.pcl.dll nvngx_dlssg.dll)
if(NOT EXISTS "${STREAMLINE_DIR}/license.txt")
    set(archive "${CMAKE_BINARY_DIR}/_deps/streamline-sdk-v${STREAMLINE_VERSION}.zip")
    message(STATUS "Downloading the Streamline SDK ${STREAMLINE_VERSION}")
    file(DOWNLOAD "https://github.com/NVIDIA-RTX/Streamline/releases/download/v${STREAMLINE_VERSION}/streamline-sdk-v${STREAMLINE_VERSION}.zip"
        "${archive}" EXPECTED_HASH SHA256=92c4d954631a1710da86ca3fa8d5034f2b9503838c95fc4ae977ae149319781b TLS_VERIFY ON STATUS status)
    list(GET status 0 code)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "Could not download the Streamline SDK: ${status}")
    endif()
    list(TRANSFORM STREAMLINE_RUNTIME PREPEND "bin/x64/" OUTPUT_VARIABLE runtime)
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${STREAMLINE_DIR}" PATTERNS "include/*" license.txt ${runtime})
    file(REMOVE "${archive}")
endif()
list(TRANSFORM STREAMLINE_RUNTIME PREPEND "${STREAMLINE_DIR}/bin/x64/" OUTPUT_VARIABLE STREAMLINE_FILES)

# Opacity micromaps: the Direct3D 12 Agility SDK 1.620.1 runtime. The ray-traced scene's
# device loads it from PhantomFX\D3D12 beside the add-on through a device factory (the game's exe
# exports no SDK version), for Shader Model 6.9's opt-in of older RayQuery shaders to micromaps.
set(AGILITY_SDK_VERSION 1.620.1)
set(AGILITY_SDK_DIR "${CMAKE_BINARY_DIR}/_deps/agility-sdk-${AGILITY_SDK_VERSION}")
if(NOT EXISTS "${AGILITY_SDK_DIR}/build/native/bin/x64/D3D12Core.dll")
    set(archive "${CMAKE_BINARY_DIR}/_deps/agility-sdk-${AGILITY_SDK_VERSION}.zip")
    message(STATUS "Downloading the Agility SDK ${AGILITY_SDK_VERSION}")
    file(DOWNLOAD "https://api.nuget.org/v3-flatcontainer/microsoft.direct3d.d3d12/${AGILITY_SDK_VERSION}/microsoft.direct3d.d3d12.${AGILITY_SDK_VERSION}.nupkg"
        "${archive}" EXPECTED_HASH SHA256=a8a494c3e5f687d9be0a465ec8248da70781ab689d888db8806b600422722be6 TLS_VERIFY ON STATUS status)
    list(GET status 0 code)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "Could not download the Agility SDK: ${status}")
    endif()
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${AGILITY_SDK_DIR}" PATTERNS build/native/bin/x64/D3D12Core.dll LICENSE.txt)
    file(REMOVE "${archive}")
endif()

# AMD FSR SDK 2.3.0 for FSR upscaling and frame generation: the API headers and AMD's signed
# Direct3D 12 runtime. The upscaler DLL holds FSR 4 and FSR 3.1 and picks by GPU. The add-on loads
# the runtime at run time; nothing is linked.
set(FIDELITYFX_COMMIT 60f4ea81909200d8542eca14dccb2628b763a9a3) # v2.3.0
set(FIDELITYFX_DIR "${CMAKE_BINARY_DIR}/_deps/fidelityfx-sdk")
set(ffx "GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/${FIDELITYFX_COMMIT}/Kits/FidelityFX")
download_pinned("${FIDELITYFX_DIR}"
    "${ffx}/docs/license.md|license.md|6757f2fec461238da6f84f83536ec195e8c036b1773a06f6f34301b9ed8c0963"
    "${ffx}/api/include/ffx_api.h|api/include/ffx_api.h|e1a9d1b559eaf75f4cb401f1c43a66e2f3dc9621abfeb58b9c6fac56443177fd"
    "${ffx}/api/include/ffx_api_types.h|api/include/ffx_api_types.h|cc0adc0ffc804dd7cd03c39c15581b575e416383177ffe95060201d52cc0fc49"
    "${ffx}/api/include/dx12/ffx_api_dx12.h|api/include/dx12/ffx_api_dx12.h|c9afbc3c4c673723e9e5369a666f0ff54560543b5a93537f8ff453bf1c3bf530"
    "${ffx}/upscalers/include/ffx_upscale.h|upscalers/include/ffx_upscale.h|65be36d5653eb71c10379e0204f7bb7cd6a8aeec96e6f8cffc5f59ffeb1f89bf"
    "${ffx}/framegeneration/include/ffx_framegeneration.h|framegeneration/include/ffx_framegeneration.h|e6c42f8a38aab2c7c4fc6931545a8e5463fdf87349902ec9687d9fe4949a0566"
    "${ffx}/framegeneration/include/ffx_framegeneration_api_types.h|framegeneration/include/ffx_framegeneration_api_types.h|396596af3df63310674e8036abd2ad0fcd061e61334e7a2c76653a2be3c686b4"
    "${ffx}/framegeneration/include/dx12/ffx_api_framegeneration_dx12.h|framegeneration/include/dx12/ffx_api_framegeneration_dx12.h|d533810bbd6fd4f87dfa2c1657c1457c7b1597b66345827d375b081d67127f66"
    "${ffx}/signedbin/amd_fidelityfx_loader_dx12.dll|bin/amd_fidelityfx_loader_dx12.dll|e2d85aa05a9bd9ed8b38935fdf5199372cca6f74c12015143bb6f945ee1608aa"
    "${ffx}/signedbin/amd_fidelityfx_upscaler_dx12.dll|bin/amd_fidelityfx_upscaler_dx12.dll|d0dcccc74a43c44ba435b7a369b456e0970d8a4464e4bd683119b374f2c9fb46"
    "${ffx}/signedbin/amd_fidelityfx_framegeneration_dx12.dll|bin/amd_fidelityfx_framegeneration_dx12.dll|02297beedd285e822d3a64f314cf00faf378dcec0edc47ff0c4dd71b3a8c2f18"
)
set(FIDELITYFX_FILES "${FIDELITYFX_DIR}/bin/amd_fidelityfx_loader_dx12.dll" "${FIDELITYFX_DIR}/bin/amd_fidelityfx_upscaler_dx12.dll"
    "${FIDELITYFX_DIR}/bin/amd_fidelityfx_framegeneration_dx12.dll")

# Intel XeSS SDK 3.0.2 for XeSS upscaling: the API headers and Intel's signed Direct3D 12 runtime, loaded at
# run time; nothing is linked.
set(XESS_COMMIT 8fe81bdbbaf00b3c1b733fd0d830c333dc84e6f0) # v3.0.2
set(XESS_DIR "${CMAKE_BINARY_DIR}/_deps/xess-sdk")
set(xess "intel/xess/${XESS_COMMIT}")
download_pinned("${XESS_DIR}"
    "${xess}/LICENSE.txt|LICENSE.txt|784be42c39a4a4d03cf85d88e15e59d75828fca773ce45b8dbfffbd7eaf208df"
    "${xess}/inc/xess/xess.h|include/xess/xess.h|98dc435f5aed252d83a161fc1f86223f20c67eb863214fe3b5cb215a3f6e3319"
    "${xess}/inc/xess/xess_d3d12.h|include/xess/xess_d3d12.h|a582a60c3e39ee6fd6aa4871e23082cfb5ec510f98a19fc04acf7a7edb2f6b6c"
    "${xess}/bin/libxess.dll|bin/libxess.dll|251659dd84a3e84de67c886a4186e01f3eca49b00641906fe38bb6b807e5d5b7")
set(XESS_FILES "${XESS_DIR}/bin/libxess.dll")

add_library(ngx STATIC IMPORTED)
set_target_properties(ngx PROPERTIES
    IMPORTED_LOCATION "${DLSS_SDK_DIR}/lib/Windows_x86_64/x64/nvsdk_ngx_s.lib"
    IMPORTED_LOCATION_DEBUG "${DLSS_SDK_DIR}/lib/Windows_x86_64/x64/nvsdk_ngx_s_dbg.lib"
    INTERFACE_INCLUDE_DIRECTORIES "${DLSS_SDK_DIR}/include"
)

# ReShade reads the add-on's name, author and version from its version resource.
configure_file(src/version.rc.in "${CMAKE_BINARY_DIR}/version.rc" @ONLY)

# The global illumination's Direct3D 12 kernels (the shaders/ directories of src/features and
# src/passes/ray_tracing) are compiled at build time by the Windows SDK's DXC into headers of DXIL,
# one per entry point; Direct3D 11's shaders are precompiled by fxc (PHANTOM_FX_SHADERS, below).
file(GLOB DXC_SDK_DIRS LIST_DIRECTORIES true "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64")
list(SORT DXC_SDK_DIRS COMPARE NATURAL ORDER DESCENDING)
find_program(DXC_EXECUTABLE dxc HINTS "$ENV{WindowsSdkVerBinPath}x64" ${DXC_SDK_DIRS} REQUIRED)

# Jolt Physics, pinned, with its Direct3D 12 compute backend for the hair simulation. CPU compute lets the tests run
# without a GPU; the hair shaders compile through DXC alongside the ray tracing kernels.
FetchContent_Declare(jolt
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG 89f6709ac5f0b6fdcde58a0adab966ca74ed3fda
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR Build
    PATCH_COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_SOURCE_DIR}/third_party/jolt_hair_rotations.cmake"
)
set(JPH_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(JPH_USE_DX12 ON CACHE BOOL "" FORCE)
set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
set(JPH_USE_WGPU OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE ON CACHE BOOL "" FORCE)
set(DXC_COMPILER "${DXC_EXECUTABLE}" CACHE FILEPATH "" FORCE)
FetchContent_MakeAvailable(jolt)

set(GI_SHADER_DIR "${CMAKE_BINARY_DIR}/gi_shaders")
set(GI_SHADER_SHARED "${CMAKE_SOURCE_DIR}/src/passes/ray_tracing/shaders")
set(GI_SHADER_INCLUDES "${GI_SHADER_SHARED}/gi_shared.h" "${GI_SHADER_SHARED}/gi_common.hlsli" "${GI_SHADER_SHARED}/gi_shadow.hlsli"
    "${GI_SHADER_SHARED}/gi_shadow_sigma.hlsli" "${GI_SHADER_SHARED}/gi_micromap.hlsli" "${GI_SHADER_SHARED}/gi_hit_light.hlsli" "${GI_SHADER_SHARED}/light_cache.hlsli"
    "${GI_SHADER_SHARED}/ggx_specular.hlsli" "${GI_SHADER_SHARED}/painted_reflections.hlsli" "${nrd_SOURCE_DIR}/Shaders/NRD.hlsli" "${sharc_SOURCE_DIR}/include/SharcCommon.h")
set(GI_SHADER_HEADERS)
set(GI_KERNELS)
# Each kernel's one home: the Kernel enum and the table of their DXIL come from this list, in this order, and C++ takes their
# slots from what they were compiled with (tools/kernel_bindings).
function(add_gi_kernels source)
    foreach(entry IN LISTS ARGN)
        set(output "${GI_SHADER_DIR}/${entry}.h")
        add_custom_command(OUTPUT "${output}" "${GI_SHADER_DIR}/${entry}.dxil"
            COMMAND "${DXC_EXECUTABLE}" -nologo -T cs_6_5 -E ${entry} -HV 2021 -enable-16bit-types -O3 -WX -I "${GI_SHADER_SHARED}" -I "${CMAKE_SOURCE_DIR}/third_party" -I "${nrd_SOURCE_DIR}/Shaders" -I "${sharc_SOURCE_DIR}/include"
                -Fh "${output}" -Vn GI_${entry} -Fo "${GI_SHADER_DIR}/${entry}.dxil"
                "${CMAKE_SOURCE_DIR}/src/${source}"
            DEPENDS "${CMAKE_SOURCE_DIR}/src/${source}" ${GI_SHADER_INCLUDES}
            COMMENT "DXC ${source}: ${entry}")
        list(APPEND GI_SHADER_HEADERS "${output}")
        list(APPEND GI_KERNELS ${entry})
        list(APPEND GI_KERNEL_SOURCES "${CMAKE_SOURCE_DIR}/src/${source}")
    endforeach()
    set(GI_SHADER_HEADERS ${GI_SHADER_HEADERS} PARENT_SCOPE)
    set(GI_KERNELS ${GI_KERNELS} PARENT_SCOPE)
    set(GI_KERNEL_SOURCES ${GI_KERNEL_SOURCES} PARENT_SCOPE)
endfunction()
file(MAKE_DIRECTORY "${GI_SHADER_DIR}")
add_gi_kernels(passes/ray_tracing/shaders/gi_scene.hlsl ClearNewGeometries DebugScene TerrainGrid TerrainPatches Skin BakeMicromaps)
add_gi_kernels(features/global_illumination/shaders/gi_light.hlsl ClearCounters GenerateDispatch PrepareGuides UpdateLightCache ResolveLightCache TraceLight ShadeLightHits LearnAlbedo
    ResolveLight UpdateFoliageMemory CompositeLight)
add_gi_kernels(features/ray_traced_shadows/shaders/gi_shadow.hlsl TraceSunShadows TraceSunShadowsMulti UnpackShadow DebugShadows ProbeShadows)
add_gi_kernels(features/ray_traced_lights/shaders/light_shadows.hlsl TraceLocalLightShadows FilterLocalLightShadows ProbeLocalLights)
add_gi_kernels(features/ray_traced_lights/shaders/strand_lamps.hlsl TraceStrandLamps)
add_gi_kernels(features/ray_traced_reflections/shaders/reflections.hlsl TraceReflections TraceSurfaceReflections)
add_gi_kernels(passes/ray_tracing/shaders/denoise_guides.hlsl PrepareDenoiseGuides)
add_gi_kernels(features/ray_traced_reflections/shaders/reflection_denoise.hlsl PrepareReflectionDenoise ApplyReflectionDenoise PrepareSurfaceReflectionDenoise ApplySurfaceReflectionDenoise)
add_gi_kernels(features/direct_lighting/shaders/direct_light.hlsl TraceLampLight ApplyLampDenoise)
if(PHANTOM_FX_DEV_TOOLS)
    include(src/dev/dev.cmake)
    include(src/devkit/devkit.cmake)
    include(src/devaddon/devaddon.cmake)
    # The kernels' sources and DXC's command, for their hot reload (src/dev/hot_kernels.hpp), in the Kernel enum's order.
    set(hot_kernels "// Generated by CMakeLists.txt for src/dev/hot_kernels.cpp. Do not edit.\n#pragma once\n")
    string(APPEND hot_kernels "inline constexpr const wchar_t* HotDxc = LR\"(${DXC_EXECUTABLE})\";\n")
    string(APPEND hot_kernels "inline constexpr const wchar_t* HotIncludes[]{LR\"(${GI_SHADER_SHARED})\", LR\"(${CMAKE_SOURCE_DIR}/third_party)\", LR\"(${nrd_SOURCE_DIR}/Shaders)\", LR\"(${sharc_SOURCE_DIR}/include)\"};\n")
    string(APPEND hot_kernels "struct HotKernel { const wchar_t* entry; const wchar_t* source; };\ninline constexpr HotKernel HotKernelList[]{\n")
    foreach(entry source IN ZIP_LISTS GI_KERNELS GI_KERNEL_SOURCES)
        string(APPEND hot_kernels "    {L\"${entry}\", LR\"(${source})\"},\n")
    endforeach()
    string(APPEND hot_kernels "};\ninline constexpr const wchar_t* HotWatched[]{\n")
    foreach(file IN LISTS GI_SHADER_INCLUDES)
        string(APPEND hot_kernels "    LR\"(${file})\",\n")
    endforeach()
    string(APPEND hot_kernels "};\n")
    # A cross-build's paths are its container's: these are the same folders, and a Windows DXC, as the game sees them.
    set(PHANTOM_HOT_SOURCE_DIR "" CACHE STRING "The checkout as the running game sees it, for the kernels' hot reload")
    set(PHANTOM_HOT_BINARY_DIR "" CACHE STRING "The build tree as the running game sees it")
    set(PHANTOM_HOT_DXC "" CACHE STRING "The dxc.exe the running game starts")
    if(PHANTOM_HOT_SOURCE_DIR AND PHANTOM_HOT_BINARY_DIR AND PHANTOM_HOT_DXC)
        string(REPLACE "(${DXC_EXECUTABLE})" "(${PHANTOM_HOT_DXC})" hot_kernels "${hot_kernels}")
        string(REPLACE "(${CMAKE_BINARY_DIR}/" "(${PHANTOM_HOT_BINARY_DIR}/" hot_kernels "${hot_kernels}")
        string(REPLACE "(${CMAKE_SOURCE_DIR}/" "(${PHANTOM_HOT_SOURCE_DIR}/" hot_kernels "${hot_kernels}")
    endif()
    file(CONFIGURE OUTPUT "${GI_SHADER_DIR}/gi_hot_kernels.h" CONTENT "${hot_kernels}" @ONLY)
endif()

set(GI_GENERATED_HEADERS "${GI_SHADER_DIR}/gi_bindings.h" "${GI_SHADER_DIR}/gi_kernel_list.h" "${GI_SHADER_DIR}/gi_kernel_bytecode.h")
if(CMAKE_CROSSCOMPILING)
    # A Linux cross-build (tools/cross): kernel_bindings runs on the host against the Linux DXC's libdxcompiler,
    # with tools/cross/kernel_bindings_linux.cpp standing in for its Windows reflection loader.
    set(KERNEL_BINDINGS_HOST "${CMAKE_BINARY_DIR}/kernel_bindings_host")
    add_custom_command(OUTPUT "${KERNEL_BINDINGS_HOST}"
        COMMAND "${PHANTOM_HOST_CXX}" -std=c++20 -O2 -I "${CMAKE_SOURCE_DIR}/tools/kernel_bindings" -I "${CMAKE_SOURCE_DIR}/tools/cross/shim"
                -I "${PHANTOM_DXC_INCLUDE}" "${CMAKE_SOURCE_DIR}/tools/kernel_bindings/kernel_table.cpp"
                "${CMAKE_SOURCE_DIR}/tools/cross/kernel_bindings_linux.cpp"
                -L "${PHANTOM_DXC_LIB}" -ldxcompiler "-Wl,-rpath,${PHANTOM_DXC_LIB}" -ldl -o "${KERNEL_BINDINGS_HOST}"
        DEPENDS "${CMAKE_SOURCE_DIR}/tools/kernel_bindings/kernel_table.cpp" "${CMAKE_SOURCE_DIR}/tools/kernel_bindings/kernel_table.hpp"
                "${CMAKE_SOURCE_DIR}/tools/cross/kernel_bindings_linux.cpp" "${CMAKE_SOURCE_DIR}/tools/cross/shim/d3dcommon.h"
        COMMENT "Building the host kernel_bindings")
    add_custom_command(OUTPUT ${GI_GENERATED_HEADERS}
        COMMAND "${KERNEL_BINDINGS_HOST}" "${GI_SHADER_DIR}" ${GI_KERNELS}
        DEPENDS "${KERNEL_BINDINGS_HOST}" ${GI_SHADER_HEADERS}
        COMMENT "The kernels' slots and list")
else()
    add_executable(kernel_bindings tools/kernel_bindings/main.cpp tools/kernel_bindings/kernel_table.cpp)
    target_compile_features(kernel_bindings PRIVATE cxx_std_20)
    target_compile_definitions(kernel_bindings PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(kernel_bindings PRIVATE /W4 /WX /permissive- /utf-8)
    get_filename_component(DXC_FOLDER "${DXC_EXECUTABLE}" DIRECTORY)
    add_custom_command(OUTPUT ${GI_GENERATED_HEADERS}
        COMMAND kernel_bindings "${DXC_FOLDER}/dxcompiler.dll" "${GI_SHADER_DIR}" ${GI_KERNELS}
        DEPENDS kernel_bindings ${GI_SHADER_HEADERS}
        COMMENT "The kernels' slots and list")
endif()
add_custom_target(gi_kernels DEPENDS ${GI_SHADER_HEADERS} ${GI_GENERATED_HEADERS})

# Each feature's settings and their description (src/features/).
set(PHANTOM_FX_FEATURES src/features/upscaling/settings.cpp src/features/frame_generation/settings.cpp src/features/sun/settings.cpp src/features/ray_traced_shadows/settings.cpp src/features/soft_shadows/settings.cpp
    src/features/ray_traced_lights/settings.cpp
    src/features/contact_shadows/settings.cpp src/features/global_illumination/settings.cpp src/features/ambient_occlusion/settings.cpp
    src/features/indirect_light/settings.cpp src/features/ray_traced_reflections/settings.cpp src/features/direct_lighting/settings.cpp src/features/volumetric_fog/settings.cpp src/features/clouds/settings.cpp src/features/sea/settings.cpp src/features/water_caustics/settings.cpp src/features/model_parallax/settings.cpp src/features/relief/settings.cpp src/features/strand_hair/settings.cpp src/features/photo_mode/settings.cpp src/features/hdr/settings.cpp src/features/frame_rate/settings.cpp
    src/features/motion_blur/settings.cpp src/features/depth_of_field/settings.cpp)

# The parts every add-on links: its own CMake project, so a second add-on builds it too.
set(PHANTOM_FX_CORE_TESTS ON)
add_subdirectory(src/core)
include("${PHANTOM_FX_CORE_CMAKE_DIR}/phantom_shaders.cmake")

# The add-on uses ReShade's ImGui through the overlay function table, so none is linked.
add_library(phantom_fx SHARED src/addon.cpp src/core.cpp src/modules.cpp src/features/upscaling/upscaler.cpp src/features/upscaling/render_size_plan.cpp src/features/upscaling/frames.cpp src/features/upscaling/ui_fill_watch.cpp src/menu.cpp src/menu_budget.cpp src/fxui/fxui.cpp src/phantom_fx_settings.cpp ${PHANTOM_FX_FEATURES}
    src/features/motion_blur/motion_blur.cpp src/features/upscaling/fxaa.cpp src/features/upscaling/bloom_area.cpp src/features/frame_rate/frame_rate.cpp src/render_scale.cpp src/ui_redirect.cpp src/resource_dump.cpp
    src/features/strand_hair/groom.cpp src/features/strand_hair/body.cpp src/features/strand_hair/comb.cpp src/features/strand_hair/guides.cpp src/features/strand_hair/stations.cpp src/features/strand_hair/shading.cpp src/features/strand_hair/painted.cpp src/features/strand_hair/debug_mesh.cpp src/features/strand_hair/simulation.cpp src/features/strand_hair/render.cpp
    src/game_dither.cpp src/game_light_volumes.cpp src/features/frame_generation/presenter.cpp src/features/frame_generation/frame_generation.cpp src/game_loop.cpp src/passes/contact_shadow_trace.cpp src/passes/sun_light_pass.cpp src/features/sun_contact_shadows/sun_contact_shadows.cpp
    src/passes/local_light_pass.cpp src/features/lamp_contact_shadows/lamp_contact_shadows.cpp src/features/lamp_soft_shadows/lamp_soft_shadows.cpp
    src/features/depth_of_field/depth_of_field.cpp src/passes/indirect_light_pass.cpp src/passes/visibility_bitmask.cpp src/features/ambient_occlusion/gtvbao.cpp
    src/features/indirect_light/ssgi.cpp src/features/global_illumination/light_combine.cpp src/features/global_illumination/river_light.cpp src/features/photo_mode/photo_mode.cpp src/features/photo_mode/focus.cpp src/features/hdr/hdr.cpp src/weather.cpp src/character.cpp src/mission.cpp src/features/volumetric_fog/atmosphere.cpp src/features/clouds/clouds.cpp src/features/sea/sea.cpp src/features/water_caustics/water_caustics.cpp src/features/water_caustics/caustics_map.cpp src/features/terrain_parallax/terrain_parallax.cpp src/features/terrain_parallax/height_atlas.cpp src/features/model_parallax/model_parallax.cpp src/features/model_parallax/height_map.cpp src/passes/relief_target.cpp src/passes/forward_water_pass.cpp src/sun_movement.cpp
    src/fidelityfx.cpp src/features/upscaling/d3d12_host.cpp src/features/upscaling/fsr_upscaler.cpp src/features/upscaling/xess_upscaler.cpp src/features/upscaling/ray_reconstruction.cpp src/features/ray_traced_reflections/reflections.cpp src/features/ray_traced_reflections/reflection_rays.cpp src/features/ray_traced_reflections/forward_surfaces.cpp src/features/ray_traced_reflections/glass.cpp src/features/ray_traced_reflections/water.cpp src/features/ray_traced_reflections/view_reflection.cpp src/features/ray_traced_reflections/sky_capture.cpp src/features/direct_lighting/direct_lighting.cpp src/features/direct_lighting/lamp_rays.cpp src/features/frame_generation/fsr_frame_generation.cpp src/performance.cpp src/performance_menu.cpp
    src/passes/ray_tracing/ray_tracing.cpp src/passes/ray_tracing/kick_traces.cpp src/passes/ray_tracing/trace.cpp src/passes/ray_tracing/shared_textures.cpp src/passes/ray_tracing/engine_scene.cpp src/passes/ray_tracing/scene_description.cpp src/passes/ray_tracing/engine_brush.cpp src/passes/ray_tracing/gi_inputs.cpp src/features/ray_traced_lights/local_lights.cpp src/features/ray_traced_lights/light_choice.cpp src/features/ray_traced_lights/lamp_shadow_rays.cpp src/features/ray_traced_lights/strand_lamp_rays.cpp src/passes/ray_tracing/gi_renderer.cpp src/passes/ray_tracing/radiance_denoiser.cpp src/passes/ray_tracing/light_bins.cpp src/passes/ray_tracing/gi_scene.cpp src/passes/ray_tracing/scene_contents.cpp src/passes/ray_tracing/gi_textures.cpp src/features/global_illumination/gi_light.cpp src/features/global_illumination/gi_denoiser.cpp src/features/global_illumination/gi_lighting.cpp src/features/ray_traced_shadows/gi_shadow.cpp src/features/ray_traced_shadows/shadow_denoiser.cpp
    ${PHANTOM_FX_DEV_SOURCES} "${CMAKE_BINARY_DIR}/version.rc")
add_dependencies(phantom_fx gi_kernels)

# Shaders in their own .hlsl files are compiled by fxc at build time into a header; a dev build also watches the file
# (src/hot_shader.hpp) and swaps in the recompiled shader when it is saved.
phantom_precompile_shader(phantom_fx SOURCE src/features/clouds/clouds.hlsl PROFILE ps_5_0 VARIABLE g_cloudsPixelShader INCLUDES src/features/clouds/cloud_density.hlsli)
phantom_precompile_shader(phantom_fx SOURCE src/features/clouds/cloud_shadow.hlsl PROFILE ps_5_0 VARIABLE g_cloudShadowPixelShader INCLUDES src/features/clouds/cloud_density.hlsli)
phantom_precompile_shader(phantom_fx SOURCE src/features/clouds/clouds_vs.hlsl PROFILE vs_5_0 VARIABLE g_cloudsVertexShader)
phantom_precompile_shader(phantom_fx SOURCE src/features/clouds/clouds_composite.hlsl PROFILE ps_5_0 VARIABLE g_cloudsCompositePixelShader)
phantom_precompile_shader(phantom_fx SOURCE src/features/clouds/clouds_resolve.hlsl PROFILE ps_5_0 VARIABLE g_cloudsResolvePixelShader)
if(PHANTOM_FX_DEV_TOOLS)
    target_link_libraries(phantom_fx PRIVATE devkit)
endif()
target_include_directories(phantom_fx PRIVATE src "${GI_SHADER_DIR}")
target_include_directories(phantom_fx SYSTEM PRIVATE "${RESHADE_DIR}/include" "${RESHADE_DIR}/imgui" "${STREAMLINE_DIR}/include" third_party
    "${FIDELITYFX_DIR}" "${XESS_DIR}/include")
target_link_libraries(phantom_fx PRIVATE phantom_fx_core minhook ngx NRD Jolt d3d11 d3d12 dxgi d3dcompiler)
target_compile_features(phantom_fx PRIVATE cxx_std_20)
target_compile_definitions(phantom_fx PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX ImTextureID=ImU64 PHANTOM_FX_VERSION="${PROJECT_VERSION}"
    PHANTOM_FX_COMMIT="${PHANTOM_FX_COMMIT}"
    PHANTOM_FX_DIAGNOSTIC_LOG=$<BOOL:${PHANTOM_FX_DIAGNOSTIC_LOG}> PHANTOM_FX_DEV_TOOLS=$<BOOL:${PHANTOM_FX_DEV_TOOLS}>
    PHANTOM_FX_TOOLS_ONLY=$<BOOL:${PHANTOM_FX_TOOLS_ONLY}>)
target_compile_options(phantom_fx PRIVATE /W4 /WX /permissive- /utf-8)
# Record only the PDB's file name, not the build machine's path.
target_link_options(phantom_fx PRIVATE /PDBALTPATH:%_PDB%)
set_target_properties(phantom_fx PROPERTIES
    OUTPUT_NAME PhantomFX
    SUFFIX .addon64
    CXX_EXTENSIONS OFF
)

# fxc cannot include gi_shared.h (it is DXC's), so mask_copy.cs.hlsl repeats the mask atlas's size: fail the
# configure if the two drift apart.
file(READ "${CMAKE_SOURCE_DIR}/src/passes/ray_tracing/shaders/gi_shared.h" _gi_shared)
file(READ "${CMAKE_SOURCE_DIR}/src/features/direct_lighting/shaders/mask_copy.cs.hlsl" _mask_copy)
foreach(_mask_constant GI_LAMP_MASK_TILES GI_LAMP_MASK_SIZE)
    string(REGEX MATCH "#define ${_mask_constant} +([0-9]+)" _ "${_gi_shared}")
    set(_shared_value "${CMAKE_MATCH_1}")
    string(REGEX MATCH "#define ${_mask_constant} +([0-9]+)" _ "${_mask_copy}")
    if(NOT _shared_value OR NOT _shared_value STREQUAL "${CMAKE_MATCH_1}")
        message(FATAL_ERROR "mask_copy.cs.hlsl's ${_mask_constant} (${CMAKE_MATCH_1}) differs from gi_shared.h's (${_shared_value}).")
    endif()
endforeach()
# Every shader the add-on ships, precompiled at build time. name|source|profile[|flags]
set(PHANTOM_FX_SHADERS
    hdr_capture|src/features/hdr/shaders/capture.cs.hlsl|cs_5_0
    hdr_encode|src/features/hdr/shaders/encode.cs.hlsl|cs_5_0
    hdr_decode|src/features/hdr/shaders/decode.cs.hlsl|cs_5_0
    hdr_reduce|src/features/hdr/shaders/reduce.ps.hlsl|ps_5_0
    hdr_grade|src/features/hdr/shaders/grade.ps.hlsl|ps_5_0
    hdr_grade_upgrade|src/features/hdr/shaders/grade_upgrade.ps.hlsl|ps_5_0
    hdr_output|src/features/hdr/shaders/output.ps.hlsl|ps_5_0
    dof_coverage|src/features/depth_of_field/shaders/coverage.ps.hlsl|ps_5_0
    dof_far_prefilter|src/features/depth_of_field/shaders/far_prefilter.ps.hlsl|ps_5_0
    dof_far_gather|src/features/depth_of_field/shaders/far_gather.ps.hlsl|ps_5_0
    dof_far_fill_wide|src/features/depth_of_field/shaders/far_fill_wide.ps.hlsl|ps_5_0
    dof_far_fill_fine|src/features/depth_of_field/shaders/far_fill_fine.ps.hlsl|ps_5_0
    dof_composite|src/features/depth_of_field/shaders/composite.ps.hlsl|ps_5_0
    dof_lens_composite|src/features/depth_of_field/shaders/lens_composite.ps.hlsl|ps_5_0
    gi_light_combine|src/features/global_illumination/shaders/light_combine.cs.hlsl|cs_5_0
    gi_river_light|src/features/global_illumination/shaders/river_light.ps.hlsl|ps_5_0
    ssgi_gather|src/features/indirect_light/shaders/ssgi_gather.cs.hlsl|cs_5_0
    ssgi_accumulate|src/features/indirect_light/shaders/ssgi_accumulate.cs.hlsl|cs_5_0
    ssgi_filter|src/features/indirect_light/shaders/ssgi_filter.cs.hlsl|cs_5_0
    ssgi_resolve|src/features/indirect_light/shaders/ssgi_resolve.cs.hlsl|cs_5_0
    water_caustics|src/features/water_caustics/shaders/caustics.ps.hlsl|ps_5_0
    terrain_parallax|src/features/terrain_parallax/shaders/terrain.ps.hlsl|ps_5_0
    terrain_parallax_near|src/features/terrain_parallax/shaders/terrain_near.ps.hlsl|ps_5_0
    model_parallax_blin|src/features/model_parallax/shaders/blin.ps.hlsl|ps_5_0
    model_parallax_decal|src/features/model_parallax/shaders/decal.ps.hlsl|ps_5_0
    model_parallax_decal_orthogonal|src/features/model_parallax/shaders/decal_orthogonal.ps.hlsl|ps_5_0
    model_parallax_layer|src/features/model_parallax/shaders/layer.ps.hlsl|ps_5_0
    model_parallax_model_decal|src/features/model_parallax/shaders/model_decal.ps.hlsl|ps_5_0
    lamp_contact_shadow|src/features/lamp_contact_shadows/shaders/light_shadow.ps.hlsl|ps_5_0
    lamp_point_light|src/features/lamp_soft_shadows/shaders/point_light.ps.hlsl|ps_5_0
    lamp_spot_light|src/features/lamp_soft_shadows/shaders/spot_light.ps.hlsl|ps_5_0
    pt_add_reflections|src/features/ray_traced_reflections/shaders/add_reflections.cs.hlsl|cs_5_0
    pt_full_screen|src/passes/shaders/full_screen.vs.hlsl|vs_5_0
    pt_add_lamp_light|src/features/direct_lighting/shaders/add_lamp_light.ps.hlsl|ps_5_0
    pt_mask_copy|src/features/direct_lighting/shaders/mask_copy.cs.hlsl|cs_5_0
    pt_reflection_blend|src/features/ray_traced_reflections/shaders/reflection_blend.ps.hlsl|ps_5_0
    surfaces_guides|src/features/ray_traced_reflections/shaders/reconstruction_guides.cs.hlsl|cs_5_0
    surfaces_upscaler|src/features/ray_traced_reflections/shaders/surface_guides.cs.hlsl|cs_5_0
    surfaces_glass|src/features/ray_traced_reflections/shaders/glass_surface.ps.hlsl|ps_5_0
    surfaces_glass_color|src/features/ray_traced_reflections/shaders/glass_surface_color.ps.hlsl|ps_5_0
    surfaces_mirror|src/features/ray_traced_reflections/shaders/mirror_surface.ps.hlsl|ps_5_0
    surfaces_composite|src/features/ray_traced_reflections/shaders/surfaces_composite.ps.hlsl|ps_5_0
    sea_spectrum|src/features/sea/shaders/spectrum.cs.hlsl|cs_5_0
    sea_fft|src/features/sea/shaders/fft.cs.hlsl|cs_5_0
    sea_fft_columns|src/features/sea/shaders/fft_columns.cs.hlsl|cs_5_0
    sea_maps|src/features/sea/shaders/maps.cs.hlsl|cs_5_0
    sea_surface_vs|src/features/sea/shaders/surface_vs.hlsl|vs_5_0
    sea_surface_ps|src/features/sea/shaders/surface_ps.hlsl|ps_5_0
    upscaler_inputs|src/features/upscaling/shaders/inputs.cs.hlsl|cs_5_0
    upscaler_composite|src/features/upscaling/shaders/composite.ps.hlsl|ps_5_0
    upscaler_stretch_vs|src/features/upscaling/shaders/stretch.vs.hlsl|vs_5_0
    upscaler_stretch|src/features/upscaling/shaders/stretch.ps.hlsl|ps_5_0
    upscaler_blur_source|src/features/upscaling/shaders/blur_source.ps.hlsl|ps_5_0
    fog_transmittance|src/features/volumetric_fog/shaders/transmittance.cs.hlsl|cs_5_0
    fog_multiple_scattering|src/features/volumetric_fog/shaders/multiple_scattering.cs.hlsl|cs_5_0
    fog_sky_parameters|src/features/volumetric_fog/shaders/sky_parameters.cs.hlsl|cs_5_0
    fog_sky_view|src/features/volumetric_fog/shaders/sky_view.cs.hlsl|cs_5_0
    fog_sky_ambient|src/features/volumetric_fog/shaders/sky_ambient.cs.hlsl|cs_5_0
    fog_visibility|src/features/volumetric_fog/shaders/fog_visibility.cs.hlsl|cs_5_0
    fog_media|src/features/volumetric_fog/shaders/fog_media.cs.hlsl|cs_5_0
    fog_integrate|src/features/volumetric_fog/shaders/fog_integrate.cs.hlsl|cs_5_0
    contact_shadow_trace|src/passes/shaders/contact_shadow_trace.cs.hlsl|cs_5_0
    indirect_show|src/passes/shaders/indirect_light_show.ps.hlsl|ps_5_0
    indirect_show_light|src/passes/shaders/indirect_light_show_light.ps.hlsl|ps_5_0
    indirect_show_scene|src/passes/shaders/indirect_light_show_scene.ps.hlsl|ps_5_0
    sun_light_shadow_sky|src/passes/shaders/sun_light_shadow_sky.ps.hlsl|ps_5_0
    sun_light_shadow|src/passes/shaders/sun_light_shadow.ps.hlsl|ps_5_0
    sun_light_no_shadow_sky|src/passes/shaders/sun_light_no_shadow_sky.ps.hlsl|ps_5_0
    sun_light_no_shadow|src/passes/shaders/sun_light_no_shadow.ps.hlsl|ps_5_0
    sun_light_path_traced_cloud|src/passes/shaders/sun_light_path_traced_cloud.ps.hlsl|ps_5_0
    sun_light_path_traced_cloud_sky|src/passes/shaders/sun_light_path_traced_cloud_sky.ps.hlsl|ps_5_0
    sun_light_path_traced_sky|src/passes/shaders/sun_light_path_traced_sky.ps.hlsl|ps_5_0
    sun_light_path_traced|src/passes/shaders/sun_light_path_traced.ps.hlsl|ps_5_0
    visibility_prefilter|src/passes/shaders/visibility_prefilter.cs.hlsl|cs_5_0
    visibility_march|src/passes/shaders/visibility_march.cs.hlsl|cs_5_0
    visibility_denoise_occlusion|src/passes/shaders/visibility_denoise_occlusion.cs.hlsl|cs_5_0
    visibility_denoise_occlusion_final|src/passes/shaders/visibility_denoise_occlusion_final.cs.hlsl|cs_5_0
    ui_redirect_whole_target|src/passes/shaders/ui_redirect_whole_target.vs.hlsl|vs_5_0
    ui_redirect_stretch_depth|src/passes/shaders/ui_redirect_stretch_depth.ps.hlsl|ps_5_0
    ui_redirect_composite_behind|src/passes/shaders/ui_redirect_composite_behind.ps.hlsl|ps_5_0
    relief_flatten|src/passes/shaders/relief_flatten.ps.hlsl|ps_5_0
    light_volume_jittered|src/passes/shaders/light_volume_jittered.vs.hlsl|vs_5_0
    light_full_screen|src/features/ray_traced_lights/shaders/light_full_screen.vs.hlsl|vs_5_0
    light_volume|src/features/ray_traced_lights/shaders/light_volume.vs.hlsl|vs_5_0
    light_shadow|src/features/ray_traced_lights/shaders/light_shadow.ps.hlsl|ps_5_0
    light_before_volume|src/features/ray_traced_lights/shaders/light_before_volume.ps.hlsl|ps_5_0
    light_strands|src/features/ray_traced_lights/shaders/light_strands.ps.hlsl|ps_5_0
    light_bounds|src/features/ray_traced_lights/shaders/light_bounds.cs.hlsl|cs_5_0
    sky_to_ray_units|src/features/ray_traced_reflections/shaders/sky_to_ray_units.cs.hlsl|cs_5_0
    rt_pack|src/passes/ray_tracing/shaders/pack.cs.hlsl|cs_5_0
    rt_guides|src/passes/ray_tracing/shaders/guides.cs.hlsl|cs_5_0
    gtvbao_apply|src/features/ambient_occlusion/shaders/gtvbao_apply.ps.hlsl|ps_5_0
    water_surface_0_0_0|src/features/ray_traced_reflections/shaders/water_surface_0_0_0.ps.hlsl|ps_5_0
    water_surface_0_0_1|src/features/ray_traced_reflections/shaders/water_surface_0_0_1.ps.hlsl|ps_5_0
    water_surface_0_1_0|src/features/ray_traced_reflections/shaders/water_surface_0_1_0.ps.hlsl|ps_5_0
    water_surface_0_1_1|src/features/ray_traced_reflections/shaders/water_surface_0_1_1.ps.hlsl|ps_5_0
    water_surface_1_0_0|src/features/ray_traced_reflections/shaders/water_surface_1_0_0.ps.hlsl|ps_5_0
    water_surface_1_0_1|src/features/ray_traced_reflections/shaders/water_surface_1_0_1.ps.hlsl|ps_5_0
    water_surface_1_1_0|src/features/ray_traced_reflections/shaders/water_surface_1_1_0.ps.hlsl|ps_5_0
    water_surface_1_1_1|src/features/ray_traced_reflections/shaders/water_surface_1_1_1.ps.hlsl|ps_5_0
    sky_draw_0_0_0|src/features/volumetric_fog/shaders/sky_draw_0_0_0.ps.hlsl|ps_5_0
    sky_draw_0_0_1|src/features/volumetric_fog/shaders/sky_draw_0_0_1.ps.hlsl|ps_5_0
    sky_draw_0_1_0|src/features/volumetric_fog/shaders/sky_draw_0_1_0.ps.hlsl|ps_5_0
    sky_draw_0_1_1|src/features/volumetric_fog/shaders/sky_draw_0_1_1.ps.hlsl|ps_5_0
    sky_draw_1_0_0|src/features/volumetric_fog/shaders/sky_draw_1_0_0.ps.hlsl|ps_5_0
    sky_draw_1_0_1|src/features/volumetric_fog/shaders/sky_draw_1_0_1.ps.hlsl|ps_5_0
    sky_draw_1_1_0|src/features/volumetric_fog/shaders/sky_draw_1_1_0.ps.hlsl|ps_5_0
    sky_draw_1_1_1|src/features/volumetric_fog/shaders/sky_draw_1_1_1.ps.hlsl|ps_5_0
    cloud_wind|src/features/clouds/shaders/cloud_wind.cs.hlsl|cs_5_0
    cloud_view_copy|src/features/clouds/shaders/cloud_view_copy.cs.hlsl|cs_5_0
    strands_vs|src/features/strand_hair/shaders/strands_vs.hlsl|vs_5_0
    strands_motion_vs|src/features/strand_hair/shaders/strands_motion_vs.hlsl|vs_5_0
    strands_ps|src/features/strand_hair/shaders/strands_ps.hlsl|ps_5_0
    strands_fine_ps|src/features/strand_hair/shaders/strands_fine_ps.hlsl|ps_5_0
    strands_soften|src/features/strand_hair/shaders/strands_soften.cs.hlsl|cs_5_0
    strands_velocity_ps|src/features/strand_hair/shaders/strands_velocity_ps.hlsl|ps_5_0
    strands_density|src/features/strand_hair/shaders/strands_density.cs.hlsl|cs_5_0
    strands_density_smooth|src/features/strand_hair/shaders/strands_density_smooth.cs.hlsl|cs_5_0
)
foreach(shader IN LISTS PHANTOM_FX_SHADERS)
    string(REPLACE "|" ";" fields "${shader}")
    list(GET fields 0 name)
    list(GET fields 1 source)
    list(GET fields 2 profile)
    phantom_precompile_shader(phantom_fx SOURCE "${source}" PROFILE "${profile}" VARIABLE "g_${name}" NAME "${name}")
endforeach()
if(PHANTOM_FX_DEV_TOOLS)
    phantom_precompile_shader(phantom_fx
        SOURCE src/dev/shaders/sun_light_game_shadow.ps.hlsl PROFILE ps_5_0
        VARIABLE g_sun_light_game_shadow NAME sun_light_game_shadow)
endif()
get_property(PHANTOM_SHADER_HEADERS GLOBAL PROPERTY PHANTOM_SHADER_HEADERS)
add_custom_target(phantom_shaders DEPENDS ${PHANTOM_SHADER_HEADERS})
add_dependencies(phantom_fx phantom_shaders)
if(NOT CMAKE_CROSSCOMPILING)
    # The Linux cross-build (tools/cross) has no PowerShell for this check.
    phantom_forbid_runtime_compile(phantom_fx)
endif()
# NGX loads the model DLLs, and the add-on Streamline and the FSR runtime, from the add-on's directory.
add_custom_command(TARGET phantom_fx POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        ${DLSS_FILES} ${STREAMLINE_FILES} ${FIDELITYFX_FILES} ${XESS_FILES} "$<TARGET_FILE_DIR:phantom_fx>"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${AGILITY_SDK_DIR}/build/native/bin/x64/D3D12Core.dll" "$<TARGET_FILE_DIR:phantom_fx>/PhantomFX/D3D12/D3D12Core.dll"
)

# The add-on and its DLLs go beside mgsvtpp.exe; documentation and licenses into PhantomFX/.
install(TARGETS phantom_fx RUNTIME DESTINATION . COMPONENT addon)
install(FILES ${DLSS_FILES} ${STREAMLINE_FILES} ${FIDELITYFX_FILES} ${XESS_FILES} DESTINATION . COMPONENT addon)
install(FILES "${AGILITY_SDK_DIR}/build/native/bin/x64/D3D12Core.dll" DESTINATION PhantomFX/D3D12 COMPONENT addon)
install(FILES "${AGILITY_SDK_DIR}/LICENSE.txt" DESTINATION PhantomFX RENAME Microsoft-Agility-SDK-LICENSE.txt COMPONENT addon)
install(FILES README.md CHANGELOG.md LICENSE DESTINATION PhantomFX COMPONENT addon)
# The building relief's height maps (tools/model_height); a surface without one is drawn flat.
install(DIRECTORY assets/height-maps/ DESTINATION PhantomFX/assets/height-maps COMPONENT addon FILES_MATCHING PATTERN "*.dds")
install(FILES "${DLSS_SDK_DIR}/LICENSE.txt" DESTINATION PhantomFX RENAME NVIDIA-DLSS-LICENSE.txt COMPONENT addon)
install(FILES "${STREAMLINE_DIR}/license.txt" DESTINATION PhantomFX RENAME NVIDIA-Streamline-LICENSE.txt COMPONENT addon)
install(FILES "${FIDELITYFX_DIR}/license.md" DESTINATION PhantomFX RENAME AMD-FSR-SDK-LICENSE.txt COMPONENT addon)
install(FILES "${XESS_DIR}/LICENSE.txt" DESTINATION PhantomFX RENAME Intel-XeSS-LICENSE.txt COMPONENT addon)
install(FILES "${minhook_SOURCE_DIR}/LICENSE.txt" DESTINATION PhantomFX RENAME MinHook-LICENSE.txt COMPONENT addon)
install(FILES "${nrd_SOURCE_DIR}/LICENSE.txt" DESTINATION PhantomFX RENAME NVIDIA-NRD-LICENSE.txt COMPONENT addon)
install(FILES "${sharc_SOURCE_DIR}/License.md" DESTINATION PhantomFX RENAME NVIDIA-SHARC-LICENSE.txt COMPONENT addon)
install(FILES "${RESHADE_DIR}/LICENSE.md" DESTINATION PhantomFX RENAME ReShade-LICENSE.txt COMPONENT addon)
install(FILES "${RESHADE_DIR}/imgui/LICENSE.txt" DESTINATION PhantomFX RENAME ImGui-LICENSE.txt COMPONENT addon)
# The sharpening shader is ported from FidelityFX FSR 1 RCAS; the screen-space shadows are Bend Studio's;
# GTVBAO is ported from three-gtvbao, with XeGTAO's noise and denoiser; VB-SSGI is ported from the RenoDX MGSV add-on's indirect lighting.
install(FILES licenses/AMD-FidelityFX-LICENSE.txt licenses/Bend-Studio-SSS-LICENSE.txt licenses/three-gtvbao-LICENSE.txt
    licenses/XeGTAO-LICENSE.txt licenses/SSRT3-LICENSE.txt licenses/RenoDX-LICENSE.txt licenses/JoltPhysics-LICENSE.txt
    licenses/UnrealEngineSkyAtmosphere-LICENSE.txt licenses/Capsaicin-LICENSE.txt licenses/skygl-LICENSE.txt DESTINATION PhantomFX COMPONENT addon)

if(BUILD_TESTING)
    add_executable(settings_tests tests/settings_tests.cpp src/phantom_fx_settings.cpp ${PHANTOM_FX_FEATURES})
    target_include_directories(settings_tests PRIVATE src)
    target_link_libraries(settings_tests PRIVATE phantom_fx_core)
    target_compile_features(settings_tests PRIVATE cxx_std_20)
    target_compile_definitions(settings_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(settings_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME settings COMMAND settings_tests)

    add_executable(upscaler_tests tests/upscaler_tests.cpp src/features/upscaling/render_size_plan.cpp src/features/upscaling/frames.cpp src/features/upscaling/ui_fill_watch.cpp src/phantom_fx_settings.cpp ${PHANTOM_FX_FEATURES}
        src/features/global_illumination/gi_lighting.cpp)
    target_include_directories(upscaler_tests PRIVATE src)
    target_link_libraries(upscaler_tests PRIVATE phantom_fx_core d3d11 d3dcompiler)
    target_compile_features(upscaler_tests PRIVATE cxx_std_20)
    target_compile_definitions(upscaler_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(upscaler_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME upscaler COMMAND upscaler_tests)

    add_executable(scene_description_tests tests/scene_description_tests.cpp src/passes/ray_tracing/scene_description.cpp)
    target_include_directories(scene_description_tests PRIVATE src)
    target_compile_features(scene_description_tests PRIVATE cxx_std_20)
    target_compile_options(scene_description_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME scene_description COMMAND scene_description_tests)

    add_executable(strand_hair_tests tests/strand_hair_tests.cpp src/features/strand_hair/groom.cpp src/features/strand_hair/body.cpp src/features/strand_hair/comb.cpp src/features/strand_hair/guides.cpp src/features/strand_hair/stations.cpp src/features/strand_hair/shading.cpp src/features/strand_hair/painted.cpp src/features/strand_hair/debug_mesh.cpp)
    target_include_directories(strand_hair_tests PRIVATE src)
    target_compile_features(strand_hair_tests PRIVATE cxx_std_20)
    target_compile_options(strand_hair_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME strand_hair COMMAND strand_hair_tests)

    add_executable(strand_hair_simulation_tests tests/strand_hair_simulation_tests.cpp src/features/strand_hair/simulation.cpp)
    target_include_directories(strand_hair_simulation_tests PRIVATE src)
    target_link_libraries(strand_hair_simulation_tests PRIVATE Jolt d3d12 dxgi d3dcompiler dxguid)
    target_compile_features(strand_hair_simulation_tests PRIVATE cxx_std_20)
    target_compile_definitions(strand_hair_simulation_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(strand_hair_simulation_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME strand_hair_simulation COMMAND strand_hair_simulation_tests)

    add_executable(scene_contents_tests tests/scene_contents_tests.cpp src/passes/ray_tracing/scene_contents.cpp src/passes/ray_tracing/scene_description.cpp)
    target_include_directories(scene_contents_tests PRIVATE src)
    target_compile_features(scene_contents_tests PRIVATE cxx_std_20)
    target_compile_definitions(scene_contents_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(scene_contents_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME scene_contents COMMAND scene_contents_tests)

    add_executable(kick_traces_tests tests/kick_traces_tests.cpp src/passes/ray_tracing/kick_traces.cpp src/phantom_fx_settings.cpp ${PHANTOM_FX_FEATURES})
    target_include_directories(kick_traces_tests PRIVATE src)
    target_link_libraries(kick_traces_tests PRIVATE phantom_fx_core)
    target_compile_features(kick_traces_tests PRIVATE cxx_std_20)
    target_compile_definitions(kick_traces_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(kick_traces_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME kick_traces COMMAND kick_traces_tests)

    add_executable(shared_textures_tests tests/shared_textures_tests.cpp src/passes/ray_tracing/shared_textures.cpp)
    add_dependencies(shared_textures_tests gi_kernels)
    target_include_directories(shared_textures_tests PRIVATE src "${GI_SHADER_DIR}")
    target_link_libraries(shared_textures_tests PRIVATE phantom_fx_core d3d11)
    target_compile_features(shared_textures_tests PRIVATE cxx_std_20)
    target_compile_definitions(shared_textures_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(shared_textures_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME shared_textures COMMAND shared_textures_tests)

    add_executable(kernel_table_tests tests/kernel_table_tests.cpp tools/kernel_bindings/kernel_table.cpp)
    target_include_directories(kernel_table_tests PRIVATE tools/kernel_bindings)
    target_compile_features(kernel_table_tests PRIVATE cxx_std_20)
    target_compile_definitions(kernel_table_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(kernel_table_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME kernel_table COMMAND kernel_table_tests)

    add_executable(light_choice_tests tests/light_choice_tests.cpp src/features/ray_traced_lights/light_choice.cpp)
    target_include_directories(light_choice_tests PRIVATE src)
    target_link_libraries(light_choice_tests PRIVATE phantom_fx_core)
    target_compile_features(light_choice_tests PRIVATE cxx_std_20)
    target_compile_definitions(light_choice_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(light_choice_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME light_choice COMMAND light_choice_tests)

    add_executable(light_bins_tests tests/light_bins_tests.cpp src/passes/ray_tracing/light_bins.cpp)
    target_include_directories(light_bins_tests PRIVATE src)
    target_compile_features(light_bins_tests PRIVATE cxx_std_20)
    target_compile_definitions(light_bins_tests PRIVATE NOMINMAX)
    target_compile_options(light_bins_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME light_bins COMMAND light_bins_tests)

    add_executable(game_shaders_tests tests/game_shaders_tests.cpp)
    target_include_directories(game_shaders_tests PRIVATE src)
    target_link_libraries(game_shaders_tests PRIVATE phantom_fx_core d3d11 d3dcompiler)
    target_compile_features(game_shaders_tests PRIVATE cxx_std_20)
    target_compile_definitions(game_shaders_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(game_shaders_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME game_shaders COMMAND game_shaders_tests)

    add_executable(water_tests tests/water_tests.cpp src/features/water_caustics/caustics_map.cpp)
    target_include_directories(water_tests PRIVATE src)
    target_link_libraries(water_tests PRIVATE d3dcompiler)
    target_compile_features(water_tests PRIVATE cxx_std_20)
    target_compile_definitions(water_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(water_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME water COMMAND water_tests)

    add_executable(terrain_parallax_tests tests/terrain_parallax_tests.cpp src/features/terrain_parallax/height_atlas.cpp)
    target_include_directories(terrain_parallax_tests PRIVATE src "${CMAKE_BINARY_DIR}")
    target_link_libraries(terrain_parallax_tests PRIVATE d3dcompiler dxguid)
    target_compile_features(terrain_parallax_tests PRIVATE cxx_std_20)
    target_compile_definitions(terrain_parallax_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(terrain_parallax_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME terrain_parallax COMMAND terrain_parallax_tests)

    add_executable(model_parallax_tests tests/model_parallax_tests.cpp src/features/model_parallax/height_map.cpp)
    target_include_directories(model_parallax_tests PRIVATE src "${CMAKE_BINARY_DIR}")
    target_link_libraries(model_parallax_tests PRIVATE d3dcompiler dxguid)
    target_compile_features(model_parallax_tests PRIVATE cxx_std_20)
    target_compile_definitions(model_parallax_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(model_parallax_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME model_parallax COMMAND model_parallax_tests)

    add_executable(shader_bytecode_tests tests/shader_bytecode_tests.cpp)
    target_include_directories(shader_bytecode_tests PRIVATE src)
    target_link_libraries(shader_bytecode_tests PRIVATE phantom_fx_core d3d11 d3dcompiler)
    target_compile_features(shader_bytecode_tests PRIVATE cxx_std_20)
    target_compile_definitions(shader_bytecode_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(shader_bytecode_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME shader_bytecode COMMAND shader_bytecode_tests)

    add_executable(d3d12_host_tests tests/d3d12_host_tests.cpp src/features/upscaling/d3d12_host.cpp)
    target_include_directories(d3d12_host_tests PRIVATE src)
    target_link_libraries(d3d12_host_tests PRIVATE phantom_fx_core d3d11 d3d12 dxgi d3dcompiler)
    target_compile_features(d3d12_host_tests PRIVATE cxx_std_20)
    target_compile_definitions(d3d12_host_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(d3d12_host_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME d3d12_host COMMAND d3d12_host_tests)

    add_executable(command_list_notes_tests tests/command_list_notes_tests.cpp)
    target_include_directories(command_list_notes_tests PRIVATE src)
    target_compile_features(command_list_notes_tests PRIVATE cxx_std_20)
    target_compile_options(command_list_notes_tests PRIVATE /W4 /WX /permissive- /utf-8)
    add_test(NAME command_list_notes COMMAND command_list_notes_tests)

    if(PHANTOM_DEV_SHADERS)
        add_executable(shader_source_tests tests/shader_source_tests.cpp)
        target_include_directories(shader_source_tests PRIVATE src)
        target_link_libraries(shader_source_tests PRIVATE phantom_fx_core d3d11 d3dcompiler)
        target_compile_features(shader_source_tests PRIVATE cxx_std_20)
        target_compile_definitions(shader_source_tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
        target_compile_options(shader_source_tests PRIVATE /W4 /WX /permissive- /utf-8)
        add_dependencies(shader_source_tests phantom_shaders)
        add_test(NAME shader_source COMMAND shader_source_tests)
    endif()
endif()

# A test that includes a shader header needs the bytecode headers made first.
if(BUILD_TESTING)
    foreach(test IN ITEMS upscaler_tests scene_description_tests scene_contents_tests kick_traces_tests shared_textures_tests
            kernel_table_tests light_choice_tests light_bins_tests game_shaders_tests water_tests terrain_parallax_tests model_parallax_tests shader_bytecode_tests
            d3d12_host_tests command_list_notes_tests)
        if(TARGET ${test})
            add_dependencies(${test} phantom_shaders)
        endif()
    endforeach()
endif()

include(src/remaster/remaster.cmake)
if(PHANTOM_FX_DEV_TOOLS AND BUILD_TESTING)
    include(src/dev/tests.cmake)
endif()

# Package only runtime files and documentation, not dependency development files.
set(CPACK_GENERATOR ZIP)
set(CPACK_COMPONENTS_ALL addon)
set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
set(CPACK_ARCHIVE_ADDON_FILE_NAME "PhantomFX-${PROJECT_VERSION}")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
set(CPACK_PACKAGE_CHECKSUM SHA256)
include(CPack)

