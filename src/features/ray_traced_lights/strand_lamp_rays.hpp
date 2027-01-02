#pragma once

#include <d3d11.h>

namespace phantom_fx::trace
{
class Trace;
}

// The lamps' shadow rays from the strand hair (features/strand_hair), a trace on the ray-traced scene: which lights reach each of
// its pixels (shaders/strand_lamps.hlsl), whether the lamps light the rest by their shadow rays or by direct lighting. The light
// pass reads the result (local_lights.hpp).
namespace phantom_fx::strand_lamp_rays
{
trace::Trace& trace() noexcept;

// On the strands' pixels, a bit for each light chosen at this frame's kick that reaches them, in the order chosen:
// R32G32B32A32_UINT, at the render size. Null when none were traced.
ID3D11ShaderResourceView* reaching(UINT width, UINT height) noexcept;
}
