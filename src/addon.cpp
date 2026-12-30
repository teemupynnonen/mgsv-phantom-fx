// ReShade add-on (PhantomFX.addon64): NVIDIA DLSS or AMD FSR before the game's grading, in place of
// its FXAA, as DLAA or upscaling from a lower render size (render_scale.hpp, ui_redirect.hpp), and
// the rest of Phantom FX's features (features/, one folder each), plugged into the game's passes
// they share (passes/). It lets the game start under ReShade (device_check.hpp), holds the settings
// and hands every change to the modules (core.hpp), draws the settings window (menu.hpp), and has
// the GPU costs of its passes (performance.hpp) and
// weather and time control (weather.hpp) for development.
// NGX receives ReShade's wrapped context, so other add-ons that follow DLSS evaluations see it like
// a game's own DLSS.
#include "character.hpp"
#include "constant_capture.hpp"
#include "core.hpp"
#include "core/order.hpp"
#include "d3d12_helpers.hpp"
#include "dev/dev.hpp"
#include "dev_tools.hpp"
#include "device_check.hpp"
#include "features/clouds/clouds.hpp"
#include "features/frame_generation/fsr_frame_generation.hpp"
#include "features/frame_generation/presenter.hpp"
#include "features/frame_rate/frame_rate.hpp"
#include "features/hdr/hdr.hpp"
#include "features/lamp_contact_shadows/lamp_contact_shadows.hpp"
#include "features/depth_of_field/depth_of_field.hpp"
#include "features/motion_blur/motion_blur.hpp"
#include "features/ray_traced_reflections/forward_surfaces.hpp"
#include "features/ray_traced_reflections/glass.hpp"
#include "features/ray_traced_reflections/view_reflection.hpp"
#include "features/ray_traced_reflections/reflections.hpp"
#include "features/ray_traced_reflections/sky_capture.hpp"
#include "features/photo_mode/photo_mode.hpp"
#include "features/rain/puddle_reflections.hpp"
#include "features/rain/rain.hpp"
#include "features/ray_traced_lights/local_lights.hpp"
#include "features/sea/sea.hpp"
#include "features/sun_contact_shadows/sun_contact_shadows.hpp"
#include "features/terrain_parallax/terrain_parallax.hpp"
#include "features/model_parallax/model_parallax.hpp"
#include "features/upscaling/fxaa.hpp"
#include "features/upscaling/upscaler.hpp"
#include "features/volumetric_fog/atmosphere.hpp"
#include "fxui/fxui.hpp"
#if PHANTOM_FX_DEV_TOOLS
#include "dev/hot_kernels.hpp"
#endif
#include "game_dither.hpp"
#include "game_light_volumes.hpp"
#include "game_loop.hpp"
#include "game_shaders.hpp"
#include "log.hpp"
#include "menu.hpp"
#include "modules.hpp"
#include "passes/forward_water_pass.hpp"
#include "passes/indirect_light_pass.hpp"
#include "passes/local_light_pass.hpp"
#include "passes/ray_tracing/engine_scene.hpp"
#include "passes/ray_tracing/ray_tracing.hpp"
#include "passes/relief_target.hpp"
#include "passes/sun_light_pass.hpp"
#include "performance.hpp"
#include "remaster/remaster.hpp"
#include "render_scale.hpp"
#include "sun_movement.hpp"
#include "weather.hpp"

#include <Windows.h>
#include <Psapi.h>
#include <MinHook.h>
#include <d3d11.h>
// Before reshade.hpp, so register_addon also connects the ImGui calls of the overlay to ReShade's.
#include <imgui.h>
#include <reshade.hpp>
#include <array>
#include <filesystem>
#include <string>

extern "C" __declspec(dllexport) const char* NAME = "Phantom FX";
extern "C" __declspec(dllexport) const char* DESCRIPTION =
    "NVIDIA DLSS, AMD FSR, frame generation, HDR and better shadows and lighting for Metal Gear Solid V: The Phantom Pain (Steam version 1.0.15.4).";

namespace
{
using namespace phantom_fx;
using namespace reshade::api;

HMODULE self{};
command_list* immediateList{};
bool deviceLost{}; // Logged once: a lost device stays lost
bool overlayOpen{};
// ReShade's runtime, which draws its effects and overlay on the back buffer in the colour space it is told.
effect_runtime* effects{};

// The draw owners in priority order, the first that takes a draw drawing it in the game's place.
using DrawOwners = fxcore::Chain<ID3D11DeviceContext*, const ui_redirect::DrawCall&, game_shaders::DrawnShader&>;
DrawOwners drawOwners;
DrawOwners drawIndexedOwners;

void registerDrawOwners()
{
    // Each takes game passes of its own (the upscaler also the 2D pass), so their order does not matter.
    drawOwners.add(10, "atmosphere", atmosphere::draw);
    drawOwners.add(20, "indirect light pass", indirect_light_pass::draw);
    drawOwners.add(30, "sun light pass", sun_light_pass::draw);
    drawOwners.add(40, "reflections", reflections::draw);
    drawOwners.add(45, "puddle reflections", rain::puddle_reflections::draw);
    drawOwners.add(50, "sea", sea::draw);
    drawOwners.add(60, "hdr", hdr::draw);
    drawOwners.add(70, "depth of field", depth_of_field::draw);
    drawOwners.add(80, "upscaler", upscaler::draw);

    // A point or spot light's draws have two; the ray-traced lights come first, so the local light
    // pass never draws a light the rays shadow.
    drawIndexedOwners.add(10, "local lights", local_lights::draw);
    drawIndexedOwners.add(20, "local light pass", local_light_pass::draw);
    drawIndexedOwners.add(30, "sea", sea::draw);
    drawIndexedOwners.add(40, "forward water pass", forward_water_pass::draw);
    drawIndexedOwners.add(50, "glass", glass::draw);
    drawIndexedOwners.add(55, "clouds", clouds::draw);
    drawIndexedOwners.add(57, "terrain parallax", terrain_parallax::draw);
    drawIndexedOwners.add(58, "model parallax", model_parallax::draw);
    drawIndexedOwners.add(59, "relief character mark", relief_target::markCharacter);
    drawIndexedOwners.add(60, "upscaler", upscaler::draw);
}

ID3D11DeviceContext* native(command_list* list)
{
    return reinterpret_cast<ID3D11DeviceContext*>(list->get_native());
}

// Whether `list` is a device context rather than a command list.
bool isContext(command_list* list)
{
    ID3D11DeviceContext* context{};
    if (FAILED(reinterpret_cast<IUnknown*>(list->get_native())->QueryInterface(IID_PPV_ARGS(&context)))) return false;

    context->Release();
    return true;
}

// The settings, log and frame records live beside the add-on, as ReShade keeps its own.
std::filesystem::path dataDirectory()
{
    std::wstring path(MAX_PATH, L'\0');
    for (;;)
    {
        const auto length = GetModuleFileNameW(self, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) return std::filesystem::current_path();
        if (length < path.size()) return std::filesystem::path(path.substr(0, length)).parent_path();

        path.resize(path.size() * 2);
    }
}

void logGameBuild()
{
    const auto* base = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || nt->Signature != IMAGE_NT_SIGNATURE)
    {
        log("The executable has no PE header.");
        return;
    }

    log("Game executable: TimeDateStamp " + hex(nt->FileHeader.TimeDateStamp) + ", SizeOfImage " + hex(nt->OptionalHeader.SizeOfImage)
        + (isSupportedGameBuild() ? " (supported)." : " (not supported)."));
}

// The command queue ReShade reports is a base inside its D3D11DeviceContext proxy; find the proxy
// itself and prove it by asking for the native context it wraps.
ID3D11DeviceContext* wrapperOf(command_queue* queue, ID3D11DeviceContext* context)
{
    const auto address = reinterpret_cast<std::uintptr_t>(queue);
    HMODULE reshade{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            *reinterpret_cast<LPCWSTR*>(address), &reshade))
        return nullptr;

    MODULEINFO info{};
    if (!GetModuleInformation(GetCurrentProcess(), reshade, &info, sizeof(info))) return nullptr;

    const auto begin = reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll), end = begin + info.SizeOfImage;
    for (std::uintptr_t offset = 8; offset <= 32; offset += 8)
    {
        const auto candidate = address - offset;
        const auto vtable = *reinterpret_cast<const std::uintptr_t*>(candidate);
        if (vtable < begin || vtable >= end) continue;

        IUnknown* unwrapped{};
        if (FAILED(reinterpret_cast<IUnknown*>(candidate)->QueryInterface(UnwrappedObject, reinterpret_cast<void**>(&unwrapped)))) continue;

        const bool match = unwrapped == context;
        unwrapped->Release();
        if (match) return reinterpret_cast<ID3D11DeviceContext*>(candidate);
    }

    return nullptr;
}

void onInitCommandQueue(command_queue* queue)
{
    auto* context = reinterpret_cast<ID3D11DeviceContext*>(queue->get_native());
    if (queue->get_device()->get_api() != device_api::d3d11 || !context || context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE || immediateList)
        return;

    immediateList = queue->get_immediate_command_list();
    deviceLost = false;
    auto* wrapper = wrapperOf(queue, context);
    auto* device = reinterpret_cast<ID3D11Device*>(queue->get_device()->get_native());
#if PHANTOM_DEV_SHADERS
    reloadShadersOn(context);
#endif
    hdr::attach(device);
    upscaler::attach(device, context, wrapper);
    modules::attach(device, context);
    // Last: a first launch's choice of upscaler reconfigures the modules, which then have the device.
    core::attach(device);
    performance::attach(device, context, dataDirectory() / "PhantomFX-performance.txt");
    log("Immediate context " + hex(reinterpret_cast<std::uintptr_t>(context)) + ", ReShade wrapper "
        + hex(reinterpret_cast<std::uintptr_t>(wrapper)) + ".");
}

// The performance measurement first: one running gives the effects back.
void detachEffects()
{
    performance::detach();
    core::detach();
    upscaler::detach();
    modules::detach();
    hdr::detach();
    game_shaders::forget();
}

void onDestroyCommandQueue(command_queue* queue)
{
    if (queue->get_immediate_command_list() != immediateList) return;

    detachEffects();
    immediateList = nullptr;
}

void onInitPipeline(device* device, pipeline_layout, uint32_t count, const pipeline_subobject* subobjects, pipeline pipeline)
{
    if (device->get_api() != device_api::d3d11) return;

    for (uint32_t i = 0; i < count; ++i)
    {
        // A layout's POSITION format, where it starts each vertex of the first buffer, for draws that decode the vertices they
        // bind (ReShade's formats are DXGI's).
        if (subobjects[i].type == pipeline_subobject_type::input_layout)
        {
            const auto* elements = static_cast<const input_element*>(subobjects[i].data);
            for (uint32_t e = 0; elements && e < subobjects[i].count; ++e)
                if (elements[e].semantic && std::string_view(elements[e].semantic) == "POSITION" && elements[e].semantic_index == 0 && elements[e].offset == 0
                    && elements[e].buffer_binding == 0)
                    game_shaders::inputLayoutCreated(reinterpret_cast<IUnknown*>(pipeline.handle), static_cast<DXGI_FORMAT>(elements[e].format));

            continue;
        }

        const auto* shader = static_cast<const shader_desc*>(subobjects[i].data);
        if (!shader) continue;

        if (subobjects[i].type == pipeline_subobject_type::pixel_shader)
        {
            // Shaders made from patched code are known by the game's own.
            const auto [hdrOriginal, hdrSize] = hdr::originalOf(shader->code, shader->code_size);
            const auto [code, size] = game_dither::originalOf(hdrOriginal, hdrSize);
            game_shaders::pixelShaderCreated(code, size, reinterpret_cast<IUnknown*>(pipeline.handle));
            terrain_parallax::pixelShaderCreated(code, size, reinterpret_cast<IUnknown*>(pipeline.handle));
            model_parallax::pixelShaderCreated(code, size, reinterpret_cast<IUnknown*>(pipeline.handle));
            view_reflection::pixelShaderCreated(code, size, reinterpret_cast<IUnknown*>(pipeline.handle));
            hdr::pixelShaderCreated(shader->code, reinterpret_cast<ID3D11PixelShader*>(pipeline.handle));
        }
        else if (subobjects[i].type == pipeline_subobject_type::vertex_shader)
            game_shaders::vertexShaderCreated(shader->code, shader->code_size, reinterpret_cast<IUnknown*>(pipeline.handle));
    }
}

// With the UI hidden, the 2D pass's draws into the scene are skipped.
bool hiddenUi(command_list* list)
{
    return photo_mode::uiHidden() && ui_redirect::drawing2D(native(list)) && ui_redirect::drawingIntoScene(native(list));
}

// A draw meets the modules in three steps: the notes take what they need from it and never draw it;
// while upscaling, the grading is redirected to the output size; then the owners, the first of which
// that draws it in the game's place, or skips it, takes it from the game.
bool onDraw(command_list* list, uint32_t vertices, uint32_t instances, uint32_t first, uint32_t firstInstance)
{
    const ui_redirect::DrawCall call{vertices, instances, first, firstInstance, 0, false};
    if (hiddenUi(list)) return true;

    auto* context = native(list);
    game_shaders::DrawnShader shader(context);

    // 1. The notes. HDR's: the resolve's curve, the depth of field's float copy. A draw through an sRGB
    // view of the scene (the resolve) writes linear colour, which is encoded once drawn, by whoever
    // draws it.
    const bool encode = hdr::beforeDraw(context, call, shader);
    ray_tracing::note(context, call, shader);
    atmosphere::note(context, call, shader);
    rain::note(context, call, shader);
    indirect_light_pass::note(context, call, shader);
    reflections::note(context, call, shader);
    forward_surfaces::note(context, shader);
    sea::note(context, call, shader);

    // 2. While upscaling, the game's grading draws at the output size, whoever draws it.
    if (upscaler::beforePostDraw(context, call, shader))
    {
        if (!hdr::draw(context, call, shader)) context->DrawInstanced(vertices, instances, first, firstInstance);
        upscaler::afterPostDraw(context);
        rain::afterDraw(context, shader);

        return true;
    }

    // 3. The owners, in priority order: the first that takes the draw draws it in the game's place.
    const bool drawn = drawOwners.run(context, call, shader) != nullptr;

    // The game's sky, then again for the rays; the physical sky's own draw does the same (atmosphere.cpp).
    if (!drawn && sky_capture::isWanted())
        if (const auto* row = shader.row(); row && row->pass == game_shaders::GamePass::Sky)
        {
            context->DrawInstanced(vertices, instances, first, firstInstance);
            sky_capture::capture(context, call);

            return true;
        }

    if (!encode)
    {
        if (drawn)
        {
            rain::afterDraw(context, shader);

            return true;
        }
        if (rain::afterDrawWanted(shader))
        {
            context->DrawInstanced(vertices, instances, first, firstInstance);
            rain::afterDraw(context, shader);

            return true;
        }

        return false;
    }

    if (!drawn) context->DrawInstanced(vertices, instances, first, firstInstance);
    hdr::encode(context);
    rain::afterDraw(context, shader);

    return true;
}

bool onDrawIndexed(command_list* list, uint32_t indices, uint32_t instances, uint32_t first, int32_t offset, uint32_t firstInstance)
{
    const ui_redirect::DrawCall call{indices, instances, first, firstInstance, offset, true};
    auto* context = native(list);
    game_shaders::DrawnShader shader(context);
    ray_tracing::note(context, call, shader);
    sea::note(context, call, shader);
    // Whoever draws it.
    const view_reflection::WithoutCubeMap withoutCubeMap(context, shader);
    // The one order among the owners that matters is a light's two draws (registerDrawOwners).
    if (hiddenUi(list) || drawIndexedOwners.run(context, call, shader) != nullptr || withoutCubeMap.draw(call))
        return true;

    // The sky's dome and clouds, then again for the rays.
    if (!sky_capture::isWanted()) return false;

    const auto* row = shader.row();
    if (!row || row->pass != game_shaders::GamePass::SkyDome) return false;

    context->DrawIndexedInstanced(indices, instances, first, offset, firstInstance);
    sky_capture::capture(context, call);

    return true;
}

bool onClearRenderTarget(command_list* list, resource_view view, const float color[4], uint32_t rects, const rect*)
{
    auto* target = reinterpret_cast<ID3D11RenderTargetView*>(view.handle);
    return !rects && (hdr::clearTarget(native(list), target, color) || upscaler::clearTarget(native(list), target, color));
}

bool onClearDepthStencil(command_list* list, resource_view view, const float* depth, const uint8_t* stencil, uint32_t rects, const rect*)
{
    const UINT flags = (depth ? D3D11_CLEAR_DEPTH : 0) | (stencil ? D3D11_CLEAR_STENCIL : 0);
    if (!rects)
        upscaler::depthStencilCleared(native(list), reinterpret_cast<ID3D11DepthStencilView*>(view.handle), flags, depth ? *depth : 0,
            stencil ? *stencil : 0);

    return false;
}

void onBindRenderTargets(command_list* list, uint32_t count, const resource_view* targets, resource_view depth)
{
    auto* const views = reinterpret_cast<ID3D11RenderTargetView* const*>(targets);
    auto* const depthView = reinterpret_cast<ID3D11DepthStencilView*>(depth.handle);
    sea::targetsBound(native(list), count, views, depthView);
    rain::targetsBound(count, views, depthView);
    indirect_light_pass::targetsBound(count, views, depthView);
}

void onBindPipeline(command_list* list, pipeline_stage stages, pipeline pipeline)
{
    if ((stages & pipeline_stage::pixel_shader) == pipeline_stage::pixel_shader)
    {
        // A sky shader's clamp follows HDR output as it is now: its other variant binds in its place.
        auto* shader = reinterpret_cast<ID3D11PixelShader*>(pipeline.handle);
        if (auto* other = hdr::shaderFor(shader))
        {
            native(list)->PSSetShader(other, nullptr, 0);
            shader = other;
        }

        game_shaders::pixelShaderBound(native(list), reinterpret_cast<IUnknown*>(shader));
    }

    if ((stages & pipeline_stage::vertex_shader) != pipeline_stage::vertex_shader) return;

    const auto kind = game_shaders::vertexShaderOf(reinterpret_cast<IUnknown*>(pipeline.handle));
    ui_redirect::vertexShaderBound(native(list), kind == game_shaders::VertexShader::Draw2D);
    ray_tracing::vertexShaderBound(native(list), kind);
}

// ReShade reports bound samplers and views after binding them; rebind biased samplers, and HDR's
// decoded views, on the native context.
void onPushDescriptors(command_list* list, shader_stage stages, pipeline_layout, uint32_t, const descriptor_table_update& update)
{
    if ((stages & shader_stage::pixel) != shader_stage::pixel) return;

    if (update.type == descriptor_type::shader_resource_view && update.count <= D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT)
    {
        std::array<ID3D11ShaderResourceView*, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT> replaced;
        const auto* views = static_cast<ID3D11ShaderResourceView* const*>(update.descriptors);
        if (hdr::replaceViews(update.count, views, replaced.data())) native(list)->PSSetShaderResources(update.binding, update.count, replaced.data());

        return;
    }

    if (update.type != descriptor_type::sampler || update.count > D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT) return;

    std::array<ID3D11SamplerState*, D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT> biased{};
    const auto* samplers = static_cast<ID3D11SamplerState* const*>(update.descriptors);
    if (upscaler::biasSamplers(native(list), update.count, samplers, biased.data()))
        native(list)->PSSetSamplers(update.binding, update.count, biased.data());
}

void showColorSpace()
{
    // Told in SDR too: ReShade takes an R10G10B10A2 back buffer of unknown colour space for HDR10.
    if (effects && hdr::tenBitBackBuffer())
        effects->set_color_space(hdr::active() && hdr::output() == hdr::Output::Hdr10 ? color_space::hdr10_st2084 : color_space::srgb);
}

void onInitSwapchain(swapchain* chain, bool)
{
    const auto desc = chain->get_device()->get_resource_desc(chain->get_current_back_buffer());
    upscaler::setOutputSize(desc.texture.width, desc.texture.height);
    // ReShade does not pass on a colour space change once an add-on changed the back buffer format,
    // so HDR sets it on the native swap chain.
    hdr::swapChainReady(reinterpret_cast<IDXGISwapChain*>(chain->get_native()));
    showColorSpace();
}

void onInitEffectRuntime(effect_runtime* created)
{
    effects = created;
    showColorSpace();
}

void onDestroyEffectRuntime(effect_runtime* destroyed)
{
    if (effects == destroyed) effects = nullptr;
}

// ---- The float scene's targets and HDR's swap chain, registered only while the scene is float ----

bool onCreateSwapchain(device_api api, swapchain_desc& desc, void*)
{
    auto bufferFormat = static_cast<DXGI_FORMAT>(desc.back_buffer.texture.format);
    auto swapEffect = static_cast<DXGI_SWAP_EFFECT>(desc.present_mode);
    UINT buffers = desc.back_buffer_count;
    if (api != device_api::d3d11 || !hdr::upgradeSwapChain(bufferFormat, swapEffect, buffers)) return false;

    desc.back_buffer.texture.format = static_cast<format>(bufferFormat);
    desc.present_mode = swapEffect;
    desc.back_buffer_count = buffers;

    return true;
}

bool onCreateResource(device* device, resource_desc& desc, subresource_data*, resource_usage)
{
    if (device->get_api() != device_api::d3d11 || desc.type != resource_type::texture_2d) return false;

    auto textureFormat = static_cast<DXGI_FORMAT>(desc.texture.format);
    const bool renderTarget = (desc.usage & resource_usage::render_target) == resource_usage::render_target;
    if (atmosphere::upgradeTexture(desc.texture.width, desc.texture.height, textureFormat, renderTarget))
    {
        desc.usage |= resource_usage::unordered_access;
        return true;
    }

    bool unorderedAccess{};
    if (!hdr::isSceneFloat() || !hdr::upgradeTexture(textureFormat, unorderedAccess)) return false;

    desc.texture.format = static_cast<format>(textureFormat);
    if (unorderedAccess) desc.usage |= resource_usage::unordered_access;

    return true;
}

void onInitResource(device*, const resource_desc&, const subresource_data*, resource_usage, resource created)
{
    atmosphere::textureCreated(reinterpret_cast<ID3D11Resource*>(created.handle));
    if (hdr::isSceneFloat()) hdr::textureCreated(reinterpret_cast<ID3D11Resource*>(created.handle));
}

void onDestroyResource(device*, resource destroyed)
{
    atmosphere::resourceDestroyed(reinterpret_cast<ID3D11Resource*>(destroyed.handle));
    if (hdr::isSceneFloat()) hdr::resourceDestroyed(reinterpret_cast<ID3D11Resource*>(destroyed.handle));
}

bool onCreateResourceView(device* device, resource viewed, resource_usage, resource_view_desc& desc)
{
    if (device->get_api() != device_api::d3d11) return false;

    auto viewFormat = static_cast<DXGI_FORMAT>(desc.format);
    if (!hdr::upgradeView(reinterpret_cast<ID3D11Resource*>(viewed.handle), viewFormat)) return false;

    desc.format = static_cast<format>(viewFormat);

    return true;
}

void onInitResourceView(device*, resource, resource_usage, const resource_view_desc&, resource_view created)
{
    hdr::viewCreated(reinterpret_cast<ID3D11View*>(created.handle));
}

void onDestroyResourceView(device*, resource_view destroyed)
{
    hdr::viewDestroyed(reinterpret_cast<ID3D11View*>(destroyed.handle));
}

bool onCreatePipeline(device* device, pipeline_layout, uint32_t count, const pipeline_subobject* subobjects)
{
    if (device->get_api() != device_api::d3d11) return false;
    // The tools build leaves the game's shaders as they are: no dither out, no HDR in.
    if constexpr (ToolsOnly) return false;

    bool changed{};
    for (uint32_t i = 0; i < count; ++i)
    {
        if (subobjects[i].type == pipeline_subobject_type::vertex_shader && subobjects[i].data)
        {
            auto* shader = static_cast<shader_desc*>(subobjects[i].data);
            if (const auto* jittered = game_light_volumes::jittered(reinterpret_cast<ID3D11Device*>(device->get_native()), shader->code, shader->code_size))
            {
                shader->code = jittered->data();
                shader->code_size = jittered->size();
                changed = true;
            }

            continue;
        }

        if (subobjects[i].type != pipeline_subobject_type::pixel_shader || !subobjects[i].data) continue;

        auto* shader = static_cast<shader_desc*>(subobjects[i].data);
        // Both patches belong to the float scene; without it SDR keeps the game's own 8-bit scene and dither.
        if (hdr::isSceneFloat())
        {
            // The dither first: HDR's copy of the code it patches keeps the undithered code's checksum,
            // by which game_dither knows it.
            if (const auto* undithered = game_dither::undithered(reinterpret_cast<ID3D11Device*>(device->get_native()), shader->code, shader->code_size))
            {
                shader->code = undithered->data();
                shader->code_size = undithered->size();
                changed = true;
            }

            if (const auto* patched = hdr::patchedShader(shader->code, shader->code_size))
            {
                shader->code = patched->data();
                shader->code_size = patched->size();
                changed = true;
            }
        }
    }

    return changed;
}

bool onCopyResource(command_list* list, resource source, resource destination)
{
    return hdr::copy(native(list), reinterpret_cast<ID3D11Resource*>(source.handle), reinterpret_cast<ID3D11Resource*>(destination.handle));
}

void onMapBuffer(device*, resource buffer, uint64_t, uint64_t, map_access access, void** data)
{
    if (access == map_access::read_only || !data) return;

    rain::bufferMapped(reinterpret_cast<ID3D11Resource*>(buffer.handle), *data);
    upscaler::bufferMapped(reinterpret_cast<ID3D11Resource*>(buffer.handle), *data);
    constant_capture::bufferMapped(reinterpret_cast<ID3D11Resource*>(buffer.handle), *data);
}

// The upscaler adds the jitter to the scene constants first; the constant capture copies them after it,
// so the contact shadows and the ray tracing read them as jittered.
void onUnmapBuffer(device*, resource buffer)
{
    rain::bufferUnmapped(reinterpret_cast<ID3D11Resource*>(buffer.handle)); // First: the upscaler adds its jitter
    upscaler::bufferUnmapped(reinterpret_cast<ID3D11Resource*>(buffer.handle));
    constant_capture::bufferUnmapped(reinterpret_cast<ID3D11Resource*>(buffer.handle));
}

// Called before the immediate context executes a command list, after FinishCommandList with the new
// command list and the deferred context it came from, and before a deferred context executes a command
// list inside it.
void onExecuteSecondary(command_list* list, command_list* secondary)
{
    if (list == immediateList)
    {
        // The frame's timing starts before DLSS, which runs here.
        performance::executing(secondary->get_native());
        // First: the ground's depth put back after the list that raised it, before this one draws on it.
        relief_target::executing(native(list), secondary->get_native());
        upscaler::executing(native(list), secondary->get_native());
        // Before the kick: the ray-traced scene's plane and the guides take the sea when its list ran.
        sea::executing(native(list), secondary->get_native());
        // After the sea, which has no puddles, and before the kick, whose rays read the G-buffer.
        rain::executing(native(list), secondary->get_native());
        ray_tracing::executing(native(list), secondary->get_native());
        // After the global illumination's wait: the point and spot lights read their shadows.
        local_lights::executing(native(list), secondary->get_native());
        forward_surfaces::executing(native(list), secondary->get_native());
        return;
    }

    // The game is not known to do it: the list's notes join the context's (command_list_notes.hpp).
    if (isContext(list)) logOnce("A deferred context runs a command list inside it; the list's notes join the context's.");

    performance::recorded(list->get_native(), secondary->get_native());
    upscaler::recorded(list->get_native(), secondary->get_native());
    ray_tracing::recorded(list->get_native(), secondary->get_native());
    local_lights::recorded(list->get_native(), secondary->get_native());
    sea::recorded(list->get_native(), secondary->get_native());
    rain::recorded(list->get_native(), secondary->get_native());
    forward_surfaces::recorded(list->get_native(), secondary->get_native());
    relief_target::recorded(list->get_native(), secondary->get_native());
    ui_redirect::contextFinished(native(secondary));
    game_shaders::pixelShaderContextFinished(native(secondary));
    sun_contact_shadows::contextFinished(native(secondary));
    lamp_contact_shadows::contextFinished(native(secondary));
}

void onDestroyCommandList(command_list* list)
{
    game_shaders::pixelShaderContextFinished(native(list));
    upscaler::forget(list->get_native());
    performance::forget(list->get_native());
    ray_tracing::forget(list->get_native());
    local_lights::forget(list->get_native());
    sea::forget(list->get_native());
    rain::forget(list->get_native());
    forward_surfaces::forget(list->get_native());
    relief_target::forget(list->get_native());
}

// A lost device freezes the game's window, often white, with nothing failing in the add-on: the log's lines
// before this one say what ran last.
void checkDeviceLost(command_queue* queue)
{
    if (deviceLost) return;

    const auto reason = reinterpret_cast<ID3D11Device*>(queue->get_device()->get_native())->GetDeviceRemovedReason();
    if (SUCCEEDED(reason)) return;

    deviceLost = true;
    log("The GPU device was lost: " + std::string(deviceRemovalReason(reason)) + ", " + hex(static_cast<std::uint32_t>(reason)) + ".");
}

// With frame generation the game's swap chain is the presenter's stand-in, whose Present follows.
void onPresent(command_queue* queue, swapchain* chain, const rect*, const rect*, uint32_t, const rect*)
{
    if (queue->get_immediate_command_list() != immediateList) return;

    checkDeviceLost(queue);

    // HDR output turned on or off since the last frame.
    if (hdr::present(reinterpret_cast<IDXGISwapChain*>(chain->get_native()))) showColorSpace();

    const bool generating = presenter::active();
    upscaler::setFrameGeneration(generating);
    motion_blur::setFrameGeneration(presenter::presentedPerFrame() > 1);

    if (generating)
    {
        const auto mode = core::currentSettings().frameGeneration.mode;
        frame_generation::select(upscaler::multiplier(mode), mode == upscaler::FrameGenerationMode::Dynamic);
        fsr_frame_generation::select(mode == upscaler::FrameGenerationMode::Fsr);
        presenter::submit(upscaler::frameGenerationInputs());
    }

    core::present();
    upscaler::present();
    modules::present();
    performance::present();
}

void onOverlay(effect_runtime*)
{
    menu::draw();
}

// Every frame, with ReShade's overlay open or closed.
void onReshadeOverlay(effect_runtime*)
{
    performance::drawOverlay();
    fxui::drawToast();
}

// ReShade's overlay takes the keyboard while it is open.
bool onOpenOverlay(effect_runtime*, bool open, input_source)
{
    overlayOpen = open;

    return false;
}

/** Every frame, with ReShade's overlay open or closed: the hotkeys, and the photo mode's keys held. */
void onReshadePresent(effect_runtime* runtime)
{
    if (runtime->is_key_pressed(VK_F1)) core::toggleEnhancements();
    if (runtime->is_key_pressed(VK_F2)) photo_mode::toggle();
    if (runtime->is_key_pressed(VK_F3)) photo_mode::toggleUi();
    if (runtime->is_key_pressed(VK_F4)) photo_mode::toggleBlur();
    if constexpr (DevTools)
    {
        // Enter teleports the player to the free camera (photo_mode.cpp); the overlay's own Enter is left alone.
        if (!overlayOpen && runtime->is_key_pressed(VK_RETURN)) photo_mode::teleport();
    }

    const auto down = [runtime](uint32_t key) { return !overlayOpen && runtime->is_key_down(key); };
    photo_mode::setControls({down('W'), down('S'), down('A'), down('D'), down(VK_SPACE), down(VK_CONTROL), down(VK_SHIFT), down('C')});
}
}

extern "C" __declspec(dllexport) bool AddonInit(HMODULE addon, HMODULE reshadeModule)
{
    if (!reshade::register_addon(addon, reshadeModule)) return false;

    self = addon;
    const auto directory = dataDirectory();
    openLog(directory / "PhantomFX.log");
    log(DiagnosticLog ? "Phantom FX " PHANTOM_FX_VERSION ", with the diagnostic log." : "Phantom FX " PHANTOM_FX_VERSION ".");
    logGameBuild();
    log(passDeviceCheck());

    // The engine hooks share one MinHook instance; a hook that cannot be made logs MinHook's reason.
    MH_Initialize();
    log(motion_blur::hook());
    log(fxaa::hook());
    log(frame_rate::hook());
    log(render_scale::hook());
    log(photo_mode::hook());
    log(game_loop::hook());
    log(engine_scene::hook());
    log(remaster::hook());
    log(character::allowFobCharacters());
    log(sun_movement::makeSmooth());
    if (isSupportedGameBuild() && !weather::supported()) log("The weather manager has unexpected code; the weather menu is unavailable.");

    if constexpr (DevTools) dev::install(directory);
    upscaler::initialize(directory);
    terrain_parallax::initialize(directory);
    model_parallax::initialize(directory);
    core::initialize(directory, isSupportedGameBuild());
    // The game makes its swap chain and targets next, so the float scene is decided now: HDR output,
    // 16-bit color precision, or HDR switching while the game runs needs it. Without it SDR is the
    // game's own 8-bit scene.
    if (isSupportedGameBuild())
    {
        const auto settings = core::currentSettings();
        hdr::enable(settings.hdr.on || settings.hdr.hot || settings.colorPrecision.on, settings.hdr.hot, settings.hdr.on);
    }

    // Frame generation takes over the swap chain the game creates next, so it starts with the game.
    if (const auto mode = core::currentSettings().frameGeneration.mode; isSupportedGameBuild() && mode != upscaler::FrameGenerationMode::Off)
    {
        // The stand-in swap chain and the hooks point into this module; keep it loaded until exit.
        HMODULE pinned{};
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&AddonInit), &pinned);
        presenter::install(directory, mode == upscaler::FrameGenerationMode::Fsr ? presenter::Route::Fsr : presenter::Route::Streamline);
    }

    registerDrawOwners();

    reshade::register_event<reshade::addon_event::init_command_queue>(onInitCommandQueue);
    reshade::register_event<reshade::addon_event::destroy_command_queue>(onDestroyCommandQueue);
    // The dither and HDR patches know this build's shaders only.
    if (isSupportedGameBuild()) reshade::register_event<reshade::addon_event::create_pipeline>(onCreatePipeline);

    reshade::register_event<reshade::addon_event::init_pipeline>(onInitPipeline);
    reshade::register_event<reshade::addon_event::draw>(onDraw);
    reshade::register_event<reshade::addon_event::draw_indexed>(onDrawIndexed);
    reshade::register_event<reshade::addon_event::clear_render_target_view>(onClearRenderTarget);
    reshade::register_event<reshade::addon_event::clear_depth_stencil_view>(onClearDepthStencil);
    reshade::register_event<reshade::addon_event::push_descriptors>(onPushDescriptors);
    reshade::register_event<reshade::addon_event::bind_pipeline>(onBindPipeline);
    reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(onBindRenderTargets);
    reshade::register_event<reshade::addon_event::init_swapchain>(onInitSwapchain);
    reshade::register_event<reshade::addon_event::map_buffer_region>(onMapBuffer);
    reshade::register_event<reshade::addon_event::unmap_buffer_region>(onUnmapBuffer);
    reshade::register_event<reshade::addon_event::execute_secondary_command_list>(onExecuteSecondary);
    reshade::register_event<reshade::addon_event::destroy_command_list>(onDestroyCommandList);
    reshade::register_event<reshade::addon_event::present>(onPresent);
    reshade::register_event<reshade::addon_event::reshade_open_overlay>(onOpenOverlay);
    reshade::register_event<reshade::addon_event::reshade_present>(onReshadePresent);
    reshade::register_event<reshade::addon_event::reshade_overlay>(onReshadeOverlay);
    reshade::register_event<reshade::addon_event::init_effect_runtime>(onInitEffectRuntime);
    reshade::register_event<reshade::addon_event::destroy_effect_runtime>(onDestroyEffectRuntime);
    reshade::register_overlay("Phantom FX", onOverlay);

    // The game's fog texture is made larger as it is created (features/volumetric_fog/atmosphere.hpp),
    // and HDR's targets change format (hdr.hpp).
    if (isSupportedGameBuild())
    {
        reshade::register_event<reshade::addon_event::create_resource>(onCreateResource);
        reshade::register_event<reshade::addon_event::init_resource>(onInitResource);
        reshade::register_event<reshade::addon_event::destroy_resource>(onDestroyResource);
    }

    // Every view and copy passes these, so they are only there while the scene is float.
    if (hdr::isSceneFloat())
    {
        reshade::register_event<reshade::addon_event::create_swapchain>(onCreateSwapchain);
        reshade::register_event<reshade::addon_event::create_resource_view>(onCreateResourceView);
        reshade::register_event<reshade::addon_event::init_resource_view>(onInitResourceView);
        reshade::register_event<reshade::addon_event::destroy_resource_view>(onDestroyResourceView);
        reshade::register_event<reshade::addon_event::copy_resource>(onCopyResource);
    }

    return true;
}

extern "C" __declspec(dllexport) void AddonUninit(HMODULE addon, HMODULE reshadeModule)
{
    // ReShade unloads add-ons when its last device goes; the next load reports the game's device again.
    detachEffects();
#if PHANTOM_FX_DEV_TOOLS
    // Joined here, where the loader lock is not held: at process detach it would join under it (hot_kernels.hpp).
    hot_kernels::stop();
#endif
#if PHANTOM_DEV_SHADERS
    stopShaderReload();
#endif
    photo_mode::leave();
    // Removes every engine hook, so the game keeps running without the add-on.
    MH_Uninitialize();
    immediateList = nullptr;
    effects = nullptr;
    reshade::unregister_overlay("Phantom FX", onOverlay);
    reshade::unregister_addon(addon, reshadeModule);
}
