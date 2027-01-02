#pragma once

#include "effects.hpp"
#include "features/strand_hair/groom.hpp"
#include "features/strand_hair/shading.hpp"

#include <wrl/client.h>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;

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
// taken over, one drawing the strands and the others nothing, so the game shadows and upscales them as its own; the sun
// and the ray-traced lamps light them as hair (drawn).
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
// The render thread, once a frame: how wet the rain has made the hair, 0 to 1.
void setWetness(ID3D11DeviceContext* immediate, float wetness) noexcept;
// How wide a pixel is at the head, in metres: near, more hairs are drawn along each strand, and rounder.
void setPixelWidth(float metres) noexcept;
// A draw owner, on the game's recording threads.
bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept;

// What a light pass needs to light the strands as hair.
struct Drawn
{
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> record;  // shaders/strand_record.hlsli
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> density; // shaders/strand_density.hlsli, as the next
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> fromView;

    explicit operator bool() const noexcept { return record != nullptr; }
};

// At a depth of this size, when the strands were drawn into the main view this frame or the last, as the game may record its light
// first; else nothing.
Drawn drawn(std::uint32_t width, std::uint32_t height) noexcept;

// What makes the strands look less like wire.
struct Softness
{
    bool hasSoftLight{};   // Whole locks are shaded, and the hairs in one are more alike: ray-traced light does that by itself
    bool hasSoftStrands{}; // Each hair is blended with those beside it, and not sharpened
    bool isSeeThrough{};   // Drawn again thinner than a pixel, over what lies behind
};

// The lit image softened, and how much of each of its pixels is hair.
struct Softened
{
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> image, share;
};

// The render thread, before the upscaler: of `scene` with its `depth`. Nothing when no look asks for it or no strand is in view.
// Changes the compute stage's state.
Softened soften(ID3D11DeviceContext* immediate, ID3D11ShaderResourceView* scene, ID3D11ShaderResourceView* depth, std::uint32_t width, std::uint32_t height) noexcept;

void configure(const Configuration& configuration) noexcept;
Health health();
void present() noexcept;
// Development: the game's cards instead, to compare; and what was drawn since the last call.
void show(bool strands) noexcept;
void trySoftness(const Softness& softness) noexcept; // Until the settings change
void tryWetness(std::optional<float> wetness) noexcept; // In place of the rain's, until it is given nothing
std::string takeReport();
void detach() noexcept;
}
