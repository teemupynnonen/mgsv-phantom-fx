# The development tools (README.md here), in a dev build alone. Their files hook the system's file calls, patch Steam's
# interfaces and run what they are told, as security software rightly dislikes, so none of this is in a release build.
set(PHANTOM_FX_DEV_SOURCES src/hot_shader.cpp src/dev/dev.cpp src/dev/devkit_link.cpp
    src/dev/inspect_trace.cpp src/dev/game_shadow.cpp src/dev/held_camera.cpp src/dev/perf_record.cpp src/dev/sprite_record.cpp src/dev/remaster/tool.cpp src/dev/remaster/panel.cpp src/dev/remaster/marks.cpp
    src/dev/hot_kernels.cpp)

# The cross-build's source tree is its container's: hot reload reads the checkout as the game sees it.
set(hot_source "${CMAKE_SOURCE_DIR}")
if(PHANTOM_HOT_SOURCE_DIR)
    set(hot_source "${PHANTOM_HOT_SOURCE_DIR}")
endif()

# The clouds' shader is watched in this checkout and swapped in when saved.
set_source_files_properties(src/features/clouds/clouds.cpp PROPERTIES COMPILE_DEFINITIONS "PHANTOM_FX_CLOUDS_HLSL=\"${hot_source}/src/features/clouds/clouds.hlsl\";PHANTOM_FX_CLOUD_SHADOW_HLSL=\"${hot_source}/src/features/clouds/cloud_shadow.hlsl\"")

# The puddles' shader likewise.
set_source_files_properties(src/features/rain/puddles.cpp PROPERTIES COMPILE_DEFINITIONS "PHANTOM_FX_PUDDLES_HLSL=\"${hot_source}/src/features/rain/shaders/puddles.ps.hlsl\"")
set_source_files_properties(src/features/rain/puddle_reflections.cpp PROPERTIES COMPILE_DEFINITIONS "PHANTOM_FX_PUDDLE_REFLECTIONS_HLSL=\"${hot_source}/src/features/rain/shaders/puddle_reflections.ps.hlsl\"")

# The ground relief's shaders likewise.
set_source_files_properties(src/features/terrain_parallax/terrain_parallax.cpp PROPERTIES COMPILE_DEFINITIONS "PHANTOM_FX_TERRAIN_HLSL=\"${hot_source}/src/features/terrain_parallax/shaders/terrain.ps.hlsl\";PHANTOM_FX_TERRAIN_NEAR_HLSL=\"${hot_source}/src/features/terrain_parallax/shaders/terrain_near.ps.hlsl\"")

# The building relief's shader likewise.
set_source_files_properties(src/features/model_parallax/model_parallax.cpp PROPERTIES COMPILE_DEFINITIONS "PHANTOM_FX_MODEL_BLIN_HLSL=\"${hot_source}/src/features/model_parallax/shaders/blin.ps.hlsl\";PHANTOM_FX_MODEL_DECAL_HLSL=\"${hot_source}/src/features/model_parallax/shaders/decal.ps.hlsl\";PHANTOM_FX_MODEL_LAYER_HLSL=\"${hot_source}/src/features/model_parallax/shaders/layer.ps.hlsl\";PHANTOM_FX_MODEL_MODEL_DECAL_HLSL=\"${hot_source}/src/features/model_parallax/shaders/model_decal.ps.hlsl\";PHANTOM_FX_MODEL_DECAL_ORTHOGONAL_HLSL=\"${hot_source}/src/features/model_parallax/shaders/decal_orthogonal.ps.hlsl\"")

# The remastering tool saves into this checkout.
set_source_files_properties(src/dev/remaster/tool.cpp PROPERTIES COMPILE_DEFINITIONS "PHANTOM_FX_MATERIALS_FILE=\"${hot_source}/src/remaster/materials.json\"")

# The record's kernel takes the shadow rays' file whole, so a change there makes it again.
list(APPEND GI_SHADER_INCLUDES "${CMAKE_SOURCE_DIR}/src/features/ray_traced_shadows/shaders/gi_shadow.hlsl" "${CMAKE_SOURCE_DIR}/src/dev/inspect_shared.h")
add_gi_kernels(dev/inspect.hlsl InspectPixels)
