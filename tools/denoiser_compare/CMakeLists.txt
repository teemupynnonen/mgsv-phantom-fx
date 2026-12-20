# The sun shadow denoisers compared as CPU models; builds on its own, on Linux or Windows, apart from the add-on:
#
#     cmake -S tools/denoiser_compare -B build/denoiser_compare -DCMAKE_BUILD_TYPE=Release
#     cmake --build build/denoiser_compare
#     ctest --test-dir build/denoiser_compare --output-on-failure
#     build/denoiser_compare/denoiser_compare --out build/denoiser_compare/out
cmake_minimum_required(VERSION 3.25)
project(denoiser_compare LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(denoiser_compare main.cpp scene.cpp ffx_model.cpp sigma_model.cpp png.cpp)
target_compile_features(denoiser_compare PRIVATE cxx_std_20)
set_target_properties(denoiser_compare PROPERTIES CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(denoiser_compare PRIVATE /W4 /WX /permissive- /utf-8)
else()
    target_compile_options(denoiser_compare PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

# A test a scenario: both stay in range, beat the raw rays in penumbrae, and keep open ground lit. The report is the comparison.
enable_testing()
foreach(scenario static pan moving_occluder moving_sun camera_cut open_ground)
    add_test(NAME ${scenario} COMMAND denoiser_compare --scenario ${scenario} --check --frames 24 --out "${CMAKE_CURRENT_BINARY_DIR}/test_${scenario}")
endforeach()
