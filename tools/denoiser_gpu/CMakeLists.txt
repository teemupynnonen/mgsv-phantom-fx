# Runs the real sun shadow denoisers on the GPU: master's FidelityFX HLSL and NRD 4.18's SIGMA SPIR-V, on Vulkan compute,
# with the CPU ray-traced scene of tools/denoiser_compare. Needs Vulkan, git (for master's FIDELITYFX shaders) and network at
# configure time (NRD fetches MathLib, ShaderMake and DXC). README.md has the commands and options.
cmake_minimum_required(VERSION 3.25)
project(denoiser_gpu LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Vulkan REQUIRED)
find_package(Git REQUIRED)
include(FetchContent)

# The same NRD revision and encodings as the add-on (CMakeLists.txt): its shaders are built here as SPIR-V.
FetchContent_Declare(nrd
    GIT_REPOSITORY https://github.com/NVIDIA-RTX/NRD.git
    GIT_TAG e06852bd545973cb224eb28820b891205cfc1624 # v4.18.0
)
set(NRD_STATIC_LIBRARY OFF)
set(NRD_EMBEDS_DXIL_SHADERS OFF)
set(NRD_EMBEDS_DXBC_SHADERS OFF)
set(NRD_EMBEDS_SPIRV_SHADERS ON)
set(NRD_NORMAL_ENCODING 2) # R10G10B10A2_UNORM
set(NRD_ROUGHNESS_ENCODING 1) # Linear
FetchContent_MakeAvailable(nrd)

# The FidelityFX side is the add-on's shaders before the NRD swap: master's copy, extracted from git.
set(FFX_REF "master" CACHE STRING "The git ref whose FidelityFX shadow shaders are run (the commit before the NRD swap)")
set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${REPO_ROOT}" rev-parse --verify --quiet "${FFX_REF}^{commit}"
    OUTPUT_VARIABLE FFX_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE FFX_REF_RESULT)
if(NOT FFX_REF_RESULT EQUAL 0)
    message(STATUS "FFX_REF '${FFX_REF}' not found, trying HEAD")
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${REPO_ROOT}" rev-parse --verify --quiet "HEAD^{commit}"
        OUTPUT_VARIABLE FFX_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE FFX_REF_RESULT)
    if(NOT FFX_REF_RESULT EQUAL 0)
        message(FATAL_ERROR "Cannot resolve a git ref for the FidelityFX shaders; set -DFFX_REF=<commit>")
    endif()
endif()
message(STATUS "FidelityFX shaders from ${FFX_REF} (${FFX_COMMIT})")
set(FFX_SRC "${CMAKE_BINARY_DIR}/ffx_src")
set(FFX_TAR "${CMAKE_BINARY_DIR}/ffx_src.tar")
execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${REPO_ROOT}" archive --format=tar -o "${FFX_TAR}" "${FFX_COMMIT}"
    src/passes/ray_tracing/shaders src/features/ray_traced_shadows/shaders third_party/ffx_denoiser_shadows
    RESULT_VARIABLE FFX_ARCHIVE_RESULT)
if(NOT FFX_ARCHIVE_RESULT EQUAL 0)
    message(FATAL_ERROR "git archive of ${FFX_COMMIT} failed; is FFX_REF a commit with the FidelityFX shadow shaders?")
endif()
file(REMOVE_RECURSE "${FFX_SRC}")
file(MAKE_DIRECTORY "${FFX_SRC}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar xf "${FFX_TAR}" WORKING_DIRECTORY "${FFX_SRC}" RESULT_VARIABLE FFX_EXTRACT_RESULT)
if(NOT FFX_EXTRACT_RESULT EQUAL 0)
    message(FATAL_ERROR "Extracting ${FFX_TAR} failed")
endif()

# The DXC that NRD's ShaderMake downloaded, or one on PATH.
if(WIN32)
    set(DXC_NAME dxc.exe)
else()
    set(DXC_NAME dxc)
endif()
set(DXC_CANDIDATES
    "${SHADERMAKE_DXC_PATH}"
    "${CMAKE_BINARY_DIR}/_deps/dxc-src/bin/${DXC_NAME}"
)
set(DXC_EXECUTABLE "")
foreach(candidate IN LISTS DXC_CANDIDATES)
    if(candidate AND EXISTS "${candidate}")
        set(DXC_EXECUTABLE "${candidate}")
        break()
    endif()
endforeach()
if(NOT DXC_EXECUTABLE)
    find_program(DXC_EXECUTABLE NAMES dxc HINTS "${CMAKE_BINARY_DIR}/_deps/dxc-src/bin")
endif()
if(NOT DXC_EXECUTABLE)
    message(FATAL_ERROR "DXC not found; pass -DDXC_EXECUTABLE=<path to dxc>")
endif()
message(STATUS "DXC: ${DXC_EXECUTABLE}")

set(FFX_INCLUDE
    -I "${FFX_SRC}/src/passes/ray_tracing/shaders"
    -I "${FFX_SRC}/src/features/ray_traced_shadows/shaders"
    -I "${FFX_SRC}/third_party"
)
set(FFX_SHIFT -fspv-target-env=vulkan1.1 -fvk-use-dx-layout -fvk-b-shift 2 0 -fvk-t-shift 20 0 -fvk-u-shift 3 0 -fvk-s-shift 0 0)
set(FFX_TEMPORAL "${CMAKE_BINARY_DIR}/ffx_temporal.spv")
set(FFX_FILTER "${CMAKE_BINARY_DIR}/ffx_filter.spv")
add_custom_command(OUTPUT "${FFX_TEMPORAL}"
    COMMAND "${DXC_EXECUTABLE}" -nologo -T cs_6_6 -E ClassifyShadowTiles -spirv ${FFX_SHIFT} ${FFX_INCLUDE}
        "${FFX_SRC}/src/features/ray_traced_shadows/shaders/gi_shadow.hlsl" -Fo "${FFX_TEMPORAL}"
    DEPENDS "${FFX_SRC}/src/features/ray_traced_shadows/shaders/gi_shadow.hlsl"
        "${FFX_SRC}/src/passes/ray_tracing/shaders/gi_shadow.hlsli" "${FFX_SRC}/src/passes/ray_tracing/shaders/gi_common.hlsli"
        "${FFX_SRC}/src/passes/ray_tracing/shaders/gi_shared.h" "${FFX_SRC}/third_party/ffx_denoiser_shadows/ffx_denoiser_shadows_tileclassification.h"
        "${FFX_SRC}/third_party/ffx_denoiser_shadows/ffx_denoiser_shadows_util.h"
    COMMENT "Compiling master's FidelityFX temporal shader to SPIR-V")
add_custom_command(OUTPUT "${FFX_FILTER}"
    COMMAND "${DXC_EXECUTABLE}" -nologo -T cs_6_6 -E FilterShadows -spirv ${FFX_SHIFT} ${FFX_INCLUDE}
        "${FFX_SRC}/src/features/ray_traced_shadows/shaders/gi_shadow_filter.hlsl" -Fo "${FFX_FILTER}"
    DEPENDS "${FFX_SRC}/src/features/ray_traced_shadows/shaders/gi_shadow_filter.hlsl"
        "${FFX_SRC}/src/passes/ray_tracing/shaders/gi_shadow.hlsli" "${FFX_SRC}/src/passes/ray_tracing/shaders/gi_common.hlsli"
        "${FFX_SRC}/src/passes/ray_tracing/shaders/gi_shared.h" "${FFX_SRC}/third_party/ffx_denoiser_shadows/ffx_denoiser_shadows_filter.h"
        "${FFX_SRC}/third_party/ffx_denoiser_shadows/ffx_denoiser_shadows_util.h"
    COMMENT "Compiling master's FidelityFX filter shader to SPIR-V")

add_executable(denoiser_gpu gpu_main.cpp ../denoiser_compare/scene.cpp ../denoiser_compare/png.cpp "${FFX_TEMPORAL}" "${FFX_FILTER}")
target_include_directories(denoiser_gpu PRIVATE ../denoiser_compare)
target_compile_features(denoiser_gpu PRIVATE cxx_std_20)
set_target_properties(denoiser_gpu PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(denoiser_gpu PRIVATE FFX_TEMPORAL_SPV="${FFX_TEMPORAL}" FFX_FILTER_SPV="${FFX_FILTER}")
if(MSVC)
    target_compile_options(denoiser_gpu PRIVATE /W4 /permissive- /utf-8 /wd4201)
else()
    target_compile_options(denoiser_gpu PRIVATE -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter)
endif()
target_link_libraries(denoiser_gpu PRIVATE Vulkan::Vulkan NRD)
