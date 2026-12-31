#pragma once

struct ID3D12Device;

// Proton's vkd3d-proton creates its Vulkan device without VK_KHR_cooperative_matrix on GPUs that lack 8-bit
// matrices, which Intel does: it exposes them only for AMD's FSR 4. ANR runs on that device on its Vulkan path and
// needs the extension, so under Wine the add-on adds it to vkd3d-proton's device, as OptiScaler does, and reports
// it through vkd3d-proton's interop interface (ID3D12DXVKInteropDevice).
namespace phantom_fx::anr_vulkan
{
// Hooks Vulkan's device creation once, under Wine only: vkd3d-proton's devices made from then on have the extension.
// False where there is nothing to hook or the hook failed; the log says why.
bool install() noexcept;
// Records `device`'s interop interface, whose reports then include the extension.
void attach(ID3D12Device* device) noexcept;
// Forgets the device, for ANR's stop.
void detach() noexcept;
}
