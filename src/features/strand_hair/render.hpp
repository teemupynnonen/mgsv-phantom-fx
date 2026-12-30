#pragma once

#include "features/strand_hair/groom.hpp"
#include "features/strand_hair/shading.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace phantom_fx
{
struct Configuration;
}
namespace phantom_fx::ui_redirect
{
struct DrawCall;
}
namespace phantom_fx::game_shaders
{
class DrawnShader;
}

// The strands in the hair cards' place: the game's draws of the cards into the G-buffer and into the motion vectors are
// taken over, one drawing the strands and the others nothing, so the game lights, shadows and upscales them as its own.
namespace phantom_fx::strand_hair::render
{
// A card mesh's draws, by their index range, and the head's bone among its bones (-1 when it has none).
struct Card
{
    std::uint32_t firstIndex{}, indexCount{};
    int headSlot{-1};
    bool isSolid{}; // Not hair, but hidden by it: not drawn while the strands are
    std::uint32_t keptIndices{}; // Of a solid one, its first indices that are drawn all the same
};

// The render thread: the strands to draw, and the cards they stand in for.
void setHair(ID3D11Device* device, const Groom& groom, const Shading& shading, std::vector<Card> cards);
// The render thread, once a frame: the strands' points in the head's space. The cards are drawn again when these stop.
void setPoints(ID3D11DeviceContext* immediate, std::span<const Vec3> points);
// Instead of it, a frame that has no newer points: they stand still in the motion vectors.
void keepPoints(ID3D11DeviceContext* immediate);
// From the camera to the head, in metres: near, more hairs are drawn along each strand.
void setDistance(float metres) noexcept;
// A draw owner, on the game's recording threads.
bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept;

void configure(const Configuration& configuration) noexcept;
// Development: the game's cards instead, to compare; and what was drawn since the last call.
void show(bool strands) noexcept;
std::string takeReport();
void detach() noexcept;
}
