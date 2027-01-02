#pragma once

#include "game_constants.hpp"
#include "passes/ray_tracing/gi_inputs.hpp"
#include "passes/ray_tracing/scene_description.hpp"

#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

// The game's own scene for the ray tracing (docs/DEVELOPMENT.md, "Scene objects"): every rigid model
// the game has loaded, on screen or not, where it is and its triangles, read from the model
// visibility manager while the game's visibility tests run (nothing changes in it then), once a game
// frame; the object brush's vegetation and props; and from the object registry's model list the
// characters, every skinned model the game shows, in its pose, and the rigid models no visibility
// manager holds; the terrain from its heightmap.
namespace phantom_fx::engine_scene
{
// Hooks the visibility tests on the supported build, with MinHook initialised; returns what was
// done, for the log. Without the hooks the scene has none of the game's models.
std::string hook() noexcept;
// Snapshots are taken only while on. With `around`, path hashes of skinned models, they hold only those and the skinned models
// that stand exactly where one of them does: a head and the body that wears it. Changing it reads all models again.
void setActive(bool active, std::span<const std::uint64_t> around = {}) noexcept;

// On the game's threads: one of its vegetation draws' material constants (gi_inputs.cpp), with the base texture it
// drew with (its pixel shader's t0, as the game binds it) and its index range, which name the model's mesh it drew:
// each brush model sways with its own material's wind, as the game sways it.
void noteVegetationWind(const game_constants::VegetationMaterialConstants& material, std::uintptr_t baseTexture, std::uint32_t firstIndex,
    std::uint32_t indexCount) noexcept;

struct Snapshot
{
    bool instancesUpdated{}; // A newer list came: `instances` and `characters` replace the last, even when empty
    std::vector<scene_description::ModelInstance> instances;
    std::vector<scene_description::CharacterInstance> characters;
    // Models first seen since the last take, read from their files.
    std::vector<std::shared_ptr<const scene_description::Model>> newModels;
};

// On the render thread: the latest snapshot's instances and characters, when one came since the last
// call, and the new models, a few megabytes of model files a call at most.
// The characters take their bones as the frame's draws had them (`drawn`), where a draw found its
// character and mesh; the rest as they are now, at the kick.
void take(Snapshot& snapshot, const std::vector<gi_inputs::DrawnBones>& drawn);

// The renderer let these models go: their files are read again when the game places them again.
void forget(const std::vector<std::uint64_t>& hashes);

// Diagnostics (automation.hpp): what the scene takes that it would leave out. A debug case reveals
// `everything` to name what the game drew and the scene lacks; `hashes` tries the scene with a few models
// more. Set while the scene is off: its models are read again as they are revealed.
struct Reveal
{
    bool everything{};
    std::vector<std::uint64_t> hashes;

    bool isAny() const { return everything || !hashes.empty(); }
    bool has(std::uint64_t hash) const;
};
void setReveal(Reveal reveal);

// Diagnostics: model files read but not yet handed to the scene.
std::size_t waitingFiles();

// Diagnostics: the next snapshot describes every placement of the model `hash` (its owner, its fields and
// raw bytes), to diff what the game changes; watchedOwners has the text once a snapshot ran.
void watchOwners(std::uint64_t hash);
std::optional<std::string> watchedOwners();

// The game's terrain as its terrain shaders draw it (NewTerrain_*; docs/DEVELOPMENT.md, "Scene
// objects"): the virtual heightmap's page table and height atlas (vertex shader t0, t1), the page
// table's converter (b4 c0, c1) and the world's scale and offset (b5 c10, c11).
struct TerrainInputs
{
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> pages, heights;
    std::array<float, 8> converter{};   // c0, c1
    std::array<float, 8> scaleOffset{}; // c10, c11
};

// Before a terrain draw of the main view: notes its inputs, once a game frame, with the object and material
// constants the game wrote for it (the material's buffer holds other draws' by the time the frame is lit).
void noteTerrain(ID3D11DeviceContext* context, const game_constants::ObjectConstants& object, const game_constants::TerrainMaterialConstants& material) noexcept;

// On the render thread: the inputs last noted, once each.
std::optional<TerrainInputs> takeTerrain();

// The game's loaded textures with these path hashes (docs/DEVELOPMENT.md, "Scene objects", the
// texture manager), each held so it outlives the game's own release; those not loaded are left out.
// On the render thread.
struct LoadedTexture
{
    std::uint64_t path{};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
};
std::vector<LoadedTexture> loadedTextures(const std::vector<std::uint64_t>& paths);
// The path hashes of Direct3D textures as the game binds them, in their order; 0 for one the texture manager does not list. One
// walk of the manager's records for them all, so batch them. On the render thread.
std::vector<std::uint64_t> texturePaths(const std::vector<std::uintptr_t>& objects);

// For the log.
std::string status();
// Diagnostics: since the last call, where the characters' bones came from.
std::string poseTiming();
}
