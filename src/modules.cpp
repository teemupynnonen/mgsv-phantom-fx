#include "modules.hpp"

#include "features/ambient_occlusion/gtvbao.hpp"
#include "features/clouds/clouds.hpp"
#include "features/frame_rate/frame_rate.hpp"
#include "features/global_illumination/light_combine.hpp"
#include "features/global_illumination/river_light.hpp"
#include "features/indirect_light/ssgi.hpp"
#include "features/lamp_contact_shadows/lamp_contact_shadows.hpp"
#include "features/lamp_soft_shadows/lamp_soft_shadows.hpp"
#include "features/depth_of_field/depth_of_field.hpp"
#include "features/motion_blur/motion_blur.hpp"
#include "features/direct_lighting/direct_lighting.hpp"
#include "features/ray_traced_reflections/forward_surfaces.hpp"
#include "features/ray_traced_reflections/reflections.hpp"
#include "features/ray_traced_reflections/sky_capture.hpp"
#include "features/ray_traced_reflections/view_reflection.hpp"
#include "features/ray_traced_reflections/water.hpp"
#include "features/photo_mode/focus.hpp"
#include "features/photo_mode/photo_mode.hpp"
#include "features/ray_traced_lights/local_lights.hpp"
#include "features/sea/sea.hpp"
#if PHANTOM_FX_DEV_TOOLS
#include "features/strand_hair/capture.hpp"
#endif
#include "features/strand_hair/render.hpp"
#include "features/sun_contact_shadows/sun_contact_shadows.hpp"
#include "features/volumetric_fog/atmosphere.hpp"
#include "features/terrain_parallax/terrain_parallax.hpp"
#include "features/model_parallax/model_parallax.hpp"
#include "passes/relief_target.hpp"
#include "features/water_caustics/water_caustics.hpp"
#include "passes/contact_shadow_trace.hpp"
#include "passes/indirect_light_pass.hpp"
#include "passes/local_light_pass.hpp"
#include "passes/ray_tracing/ray_tracing.hpp"
#include "passes/sun_light_pass.hpp"
#include "passes/visibility_bitmask.hpp"
#include "remaster/remaster.hpp"

namespace phantom_fx::modules
{
namespace
{
struct Module
{
    void (*attach)(ID3D11Device* device, ID3D11DeviceContext* immediate) noexcept{};
    void (*configure)(const Configuration& configuration) noexcept{};
    void (*present)() noexcept{};
    void (*detach)() noexcept{};
};

// For a module that needs only the device.
template<void (*Attach)(ID3D11Device*) noexcept> void withDevice(ID3D11Device* device, ID3D11DeviceContext*) noexcept
{
    Attach(device);
}

// In the order they attach, configure, present and detach; a module leaves out what it does not do.
constexpr Module Modules[]{
    {.attach = withDevice<sun_light_pass::attach>, .configure = sun_light_pass::configure, .present = sun_light_pass::present, .detach = sun_light_pass::detach},
    {.present = sun_contact_shadows::present, .detach = sun_contact_shadows::detach},
    {.configure = local_light_pass::configure, .present = local_light_pass::present},
    {.attach = withDevice<lamp_contact_shadows::attach>, .configure = lamp_contact_shadows::configure, .present = lamp_contact_shadows::present,
        .detach = lamp_contact_shadows::detach},
    {.attach = withDevice<lamp_soft_shadows::attach>, .configure = lamp_soft_shadows::configure, .detach = lamp_soft_shadows::detach},
    {.attach = withDevice<contact_shadow_trace::attach>, .configure = contact_shadow_trace::configure, .present = contact_shadow_trace::present,
        .detach = contact_shadow_trace::detach},

    {.attach = withDevice<indirect_light_pass::attach>, .configure = indirect_light_pass::configure, .present = indirect_light_pass::present,
        .detach = indirect_light_pass::detach},
    {.attach = withDevice<gtvbao::attach>, .configure = gtvbao::configure, .present = gtvbao::present, .detach = gtvbao::detach},
    {.attach = withDevice<ssgi::attach>, .configure = ssgi::configure, .present = ssgi::present, .detach = ssgi::detach},
    {.attach = withDevice<light_combine::attach>, .configure = light_combine::configure, .present = light_combine::present, .detach = light_combine::detach},
    {.attach = withDevice<reflections::attach>, .configure = reflections::configure, .present = reflections::present, .detach = reflections::detach},
    {.attach = withDevice<direct_lighting::attach>, .configure = direct_lighting::configure, .detach = direct_lighting::detach},
    {.attach = withDevice<forward_surfaces::attach>, .present = forward_surfaces::present, .detach = forward_surfaces::detach},
    {.attach = withDevice<water::attach>, .detach = water::detach},
    {.detach = view_reflection::detach},
    {.attach = withDevice<river_light::attach>, .detach = river_light::detach},
    {.attach = withDevice<sky_capture::attach>, .present = sky_capture::present, .detach = sky_capture::detach},
    {.attach = withDevice<visibility_bitmask::attach>, .configure = visibility_bitmask::configure, .detach = visibility_bitmask::detach},

    {.attach = ray_tracing::attach, .configure = ray_tracing::configure, .present = ray_tracing::present, .detach = ray_tracing::detach},
    {.attach = local_lights::attach, .configure = local_lights::configure, .present = local_lights::present, .detach = local_lights::detach},
    {.attach = atmosphere::attach, .configure = atmosphere::configure, .present = atmosphere::present, .detach = atmosphere::detach},
    {.attach = withDevice<clouds::attach>, .configure = clouds::configure, .detach = clouds::detach},
    {.attach = sea::attach, .configure = sea::configure, .present = sea::present, .detach = sea::detach},
    {.attach = withDevice<water_caustics::attach>, .configure = water_caustics::configure, .present = water_caustics::present, .detach = water_caustics::detach},
    {.attach = withDevice<terrain_parallax::attach>, .configure = terrain_parallax::configure, .present = terrain_parallax::present, .detach = terrain_parallax::detach},
#if PHANTOM_FX_DEV_TOOLS
    {.detach = strand_hair::capture::detach},
#endif
    {.configure = strand_hair::render::configure, .present = strand_hair::render::present, .detach = strand_hair::render::detach},
    {.attach = withDevice<model_parallax::attach>, .configure = model_parallax::configure, .present = model_parallax::present, .detach = model_parallax::detach},
    {.present = relief_target::present, .detach = relief_target::detach},

    {.attach = withDevice<depth_of_field::attach>, .configure = depth_of_field::configure, .present = depth_of_field::present, .detach = depth_of_field::detach},
    {.configure = motion_blur::configure},
    {.configure = frame_rate::configure},
    {.configure = photo_mode::configure},
    {.detach = focus::detach},
    {.configure = remaster::configure},
};
}

void attach(ID3D11Device* device, ID3D11DeviceContext* immediate) noexcept
{
    for (const auto& module : Modules)
        if (module.attach) module.attach(device, immediate);
}

void detach() noexcept
{
    for (const auto& module : Modules)
        if (module.detach) module.detach();
}

void configure(const Configuration& configuration) noexcept
{
    for (const auto& module : Modules)
        if (module.configure) module.configure(configuration);
}

void present() noexcept
{
    for (const auto& module : Modules)
        if (module.present) module.present();
}
}
