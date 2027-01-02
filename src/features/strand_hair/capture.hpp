#pragma once

#include <memory>
#include "features/strand_hair/simulation.hpp"

#include <span>
#include <string>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace phantom_fx::scene_description
{
struct CharacterInstance;
struct Model;
}
namespace phantom_fx::game_constants
{
struct SceneConstants;
}

// Dev-build capture of Snake's card hair as a strand groom; the first time the model and its texture are loaded, the
// groom is written as an OBJ under PhantomFX/strand-hair beside the add-on. The live simulation steps the captured
// groom each frame and feeds its posed positions to the renderer.
namespace phantom_fx::strand_hair::capture
{
// The models whose hair is drawn as strands, by their path hashes.
std::span<const std::uint64_t> hairModels() noexcept;
// Puts a model of its own among `newModels` for the ray-traced scene: Snake's, with strands for its hair cards.
void observe(std::vector<std::shared_ptr<const scene_description::Model>>& newModels, ID3D11Device* device, ID3D11DeviceContext* context) noexcept;
// The characters of the model observe() replaced get the bone it has more than the game's.
void tick(ID3D11DeviceContext* immediate, const game_constants::SceneConstants& camera, std::span<scene_description::CharacterInstance> characters) noexcept;
// Development: what the simulation did since the last call: its cost and how far the strands swayed.
std::string takeReport();
// Development: the hair's material from the next step on.
// Until the next call the hair is moved as if the head turned `degrees` and went `metres` either way, sideways, `hertz` times a
// second, whatever it does: a movement to measure by. Zeros end it.
void shake(float degrees, float metres, float hertz);
void tune(const SimulationSettings& settings);
// Waits for the step that runs; only when no Direct3D work can run.
void detach() noexcept;
}
