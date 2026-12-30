#pragma once

#include <d3d11.h>

namespace phantom_fx::trace
{
class Trace;
}

// The rain cover, a trace on the ray-traced scene (docs/RAIN.md): what lies over the ground around the camera, so no puddle
// forms under a roof. The game's own cover (the fog pass's inInterruptTexture) stays empty.
namespace phantom_fx::rain::cover
{
trace::Trace& trace() noexcept;

// R32G32B32A32_FLOAT: the height rain falls to, then the world cell it was traced at, a texel a cell (rain_cover.hlsli).
// Null while nothing is ray traced.
ID3D11ShaderResourceView* heights() noexcept;
}
