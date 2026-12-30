#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>

namespace phantom_fx::ui_redirect
{
struct DrawCall;
}
namespace phantom_fx::game_shaders
{
class DrawnShader;
}

// What the relief drawn into the main view's G-buffer knows and the lighting after it does not: the ground's and the walls'
// parallax occlusion mapping (features/terrain_parallax, features/model_parallax) draw it as a fourth target beside the G-buffer.
// x how much of the sun the stones take, y the depth the relief drew the pixel at, so a reader takes a pixel something else drew
// over later as no relief's, z how much of the sky the stones leave open and, on the
// ground, how high the point stands over the mesh (PackRelief in shaders/relief.hlsli), w the depth of the mesh the relief was drawn on. The sun
// pass takes x; the traced light, blind to the relief, takes z (features/global_illumination/light_combine); the ground's depth is
// put back at w after it (executing), so the readers find its pixels at y or there (shaders/relief.hlsli). A wall or road writes its
// mesh's depth negated in w: its depth is not put back, so its bricks keep hiding what is drawn after them, and it is found at y. A ground decal draws no
// depth, so it is not found by one: it writes its mesh's depth negated in y (and w 1 where it shows), and the readers take it where
// nothing nearer was drawn over it. It would match a later frame's ground too, so the target is cleared once a frame, before its
// first command list (executing).
namespace phantom_fx::relief_target
{
// Whether the bound blend writes a fourth target whole: a draw that blends or masks it would blend the depth too, and the readers
// would no longer find the relief's pixels.
bool writesWhole(ID3D11DeviceContext* context);
// For a draw on `context` into the main view's G-buffer of this size: the target to bind fourth, made at that size, and marked
// drawn this frame. The ground's (`isGround`) has its depth put back after it (executing); `isPutBack` says whether it will be, so
// the ground is raised only then. Null when it could not be made (logged).
Microsoft::WRL::ComPtr<ID3D11RenderTargetView> forDraw(ID3D11DeviceContext* context, UINT width, UINT height, bool isGround,
    bool* isPutBack = nullptr) noexcept;
// For a reader at a depth of this size: the target, when a relief drew into it this frame or the last at that size; else null.
// This frame's or the last: the game records the G-buffer and the lighting on threads of their own, so the lighting may be
// recorded before this frame's relief is, though it is drawn after it.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> drawn(UINT width, UINT height) noexcept;

// The ground's depth, raised to the stones' tops so they hide the feet drawn before them, is put back at the ground mesh's where the
// relief drew (shaders/relief_flatten.ps.hlsl) once its command list has run, before the next: the game records the decals and
// plants that lie on the ground in a list after the terrain's, and the raised stones would cut them.
// What `from` recorded now belongs to `into`: FinishCommandList, or a command list executed in a deferred context.
void recorded(std::uint64_t into, std::uint64_t from) noexcept;
void forget(std::uint64_t contextOrList) noexcept;
// Before the immediate `context` runs `list`.
void executing(ID3D11DeviceContext* context, std::uint64_t list) noexcept;

// ---- Feet, not leaves ----
// The game draws everything that stands on the ground before the ground. Raised to its stones' tops everywhere, the ground hides
// the leaves and litter lying on it as it hides the feet among the stones. So the characters' draws mark this bit of the stencil
// where they are drawn, the ground is raised there alone and drawn at its mesh's depth elsewhere, and the bit is cleared when the
// ground's depth is put back (executing). The game's stencil reads never take it: a state that would is drawn unmarked (logged).
constexpr UINT8 CharacterStencil = 0x80;
// A draw owner, while the ground relief draws (as the game's object constants are kept for it): a skinned model's draw into the main
// view's G-buffer, drawn with the bit set where it passes; false for any other, or when its state cannot carry the bit.
bool markCharacter(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept;
// Whether the characters are being marked: the ground is split by the bit, else raised everywhere as before.
bool marksCharacters() noexcept;
// The ground's depth state `state` tested, with the reference CharacterStencil, where a character was drawn (`characters`) or
// where none was; null when `state` uses the stencil itself.
Microsoft::WRL::ComPtr<ID3D11DepthStencilState> onCharacters(ID3D11DepthStencilState* state, bool characters);

void present() noexcept;
// Releases it; only when no Direct3D work can run (device teardown, unload).
void detach() noexcept;
}
