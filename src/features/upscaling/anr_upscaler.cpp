// ANR upscaling on Direct3D 12 for the Direct3D 11 game; anr_upscaler.hpp describes the route.
#include "features/upscaling/anr_upscaler.hpp"

#include "d3d11_helpers.hpp"
#include "features/upscaling/anr_vulkan.hpp"
#include "features/upscaling/d3d12_host.hpp"
#include "log.hpp"

#include <Windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <wrl/client.h>
#define ANR_NO_PROTOTYPES
#include <anr/anr_d3d12.h>
#include <cstdint>
#include <memory>
#include <stdexcept>

namespace phantom_fx::anr_upscaler
{
namespace
{
using Microsoft::WRL::ComPtr;

// Enough frames for ANR's median GPU time to settle.
constexpr std::uint64_t TimedFrames = 300;

// What the ANR feature was created for.
struct FeatureKey
{
    UINT renderWidth{}, renderHeight{}, outputWidth{}, outputHeight{};

    bool operator==(const FeatureKey&) const = default;
};

struct State
{
    State(const AnrInterface& api, ID3D11Device* device) : api(&api), host(device, "ANR") {}

    const AnrInterface* api;
    d3d12_host::Host host;

    AnrContext context{};
    AnrFeatureHandle feature{};
    FeatureKey key;
    std::string path; // The way ANR runs on this GPU
    std::uint64_t frames{};
    // 1x1, the constant 1: without one ANR measures its own exposure.
    ComPtr<ID3D11Texture2D> exposure;
    OpenedTexture color, depth, motion, history, output, openedExposure;
};
std::unique_ptr<State> state;

// Loads the library once and keeps it loaded.
const AnrInterface& load(const std::filesystem::path& directory)
{
    static AnrInterface api{};
    if (api.init) return api;

    const auto path = directory / L"PhantomFX" / L"ANR" / L"anr.dll";
    if (!std::filesystem::exists(path)) throw std::runtime_error("ANR is missing: PhantomFX\\ANR\\anr.dll is not beside the add-on.");

    const auto module = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!module) throw std::runtime_error("Loading anr.dll failed (error " + std::to_string(GetLastError()) + ").");

    const auto getInterface = reinterpret_cast<PFN_anrGetInterface>(reinterpret_cast<void*>(GetProcAddress(module, "anrGetInterface")));
    if (!getInterface) throw std::runtime_error("anr.dll lacks anrGetInterface.");

    AnrInterface loaded{};
    loaded.struct_size = sizeof(loaded);
    const auto result = getInterface(ANR_API_VERSION, &loaded);
    if (ANR_FAILED(result)) throw std::runtime_error("anr.dll is of another version (" + std::to_string(result) + ").");

    api = loaded;

    return api;
}

void checkAnr(const AnrInterface& api, AnrContext context, AnrResult result, const char* what)
{
    if (ANR_SUCCEEDED(result)) return;

    const char* meaning = api.resultString(result);
    const char* detail = api.getLastError(context);
    throw std::runtime_error(std::string(what) + " failed (" + (meaning ? meaning : std::to_string(result)) + ")"
        + (detail && *detail ? ": " + std::string(detail) : "."));
}

void ANR_CALL logMessage(AnrLogLevel level, const char* message, void*)
{
    log(std::string(level == ANR_LOG_ERROR ? "ANR error: " : level == ANR_LOG_WARN ? "ANR warning: " : "ANR: ") + (message ? message : ""));
}

void destroyFeature(State& s)
{
    if (!s.feature) return;

    // ANR's resources may still be in use by the last upscale.
    s.host.waitForLast();
    s.api->destroyFeature(s.context, s.feature);
    s.feature = nullptr;
}

// ANR keeps its history at the sizes it was created for. Returns true when it made a new feature.
bool ensureFeature(State& s, const FeatureKey& key)
{
    if (s.feature && s.key == key) return false;

    destroyFeature(s);
    const auto sizes = std::to_string(key.renderWidth) + "x" + std::to_string(key.renderHeight) + " -> " + std::to_string(key.outputWidth) + "x"
        + std::to_string(key.outputHeight);
    auto create = anrCreateFeatureDescDefault(ANR_FEATURE_SR);
    create.render_size = {key.renderWidth, key.renderHeight};
    create.output_size = {key.outputWidth, key.outputHeight};
    // The colour is linear light with the 8-bit scene too, which ANR takes only as HDR. Fox Engine's depth is
    // reversed-Z with a finite far plane.
    create.flags = ANR_FLAG_IS_HDR | ANR_FLAG_MV_LOW_RES | ANR_FLAG_DEPTH_INVERTED;
    // ANR compiles its model on the driver here; a crash inside leaves this as the log's last line.
    log("Creating the ANR feature: " + sizes + ".");
    checkAnr(*s.api, s.context, s.api->createFeature(s.context, &create, &s.feature), "Creating the ANR feature");
    s.key = key;
    s.frames = 0;

    AnrFeatureInfo info{};
    info.struct_size = sizeof(info);
    if (ANR_SUCCEEDED(s.api->getFeatureInfo(s.context, s.feature, &info))) s.path = info.path_name;
    log("Created ANR Super Resolution: " + sizes + ", path " + (s.path.empty() ? "unknown" : s.path) + ", " + std::to_string(info.vram_bytes >> 20) + " MB.");

    return true;
}

// Its GPU time once, as the overlay's timers only see Direct3D 11.
void logGpuTime(State& s)
{
    if (++s.frames != TimedFrames) return;

    AnrFeatureInfo info{};
    info.struct_size = sizeof(info);
    if (ANR_SUCCEEDED(s.api->getFeatureInfo(s.context, s.feature, &info)) && info.recent_gpu_ms > 0)
        log("ANR takes " + std::to_string(info.recent_gpu_ms) + " ms of GPU time a frame.");
}

ComPtr<ID3D11Texture2D> makeExposure(ID3D11Device* device)
{
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R32_FLOAT;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = SharedWithD3D12;
    constexpr float one = 1;
    const D3D11_SUBRESOURCE_DATA data{&one, sizeof(one), sizeof(one)};
    ComPtr<ID3D11Texture2D> texture;
    check(device->CreateTexture2D(&desc, &data, texture.GetAddressOf()), "Creating the ANR exposure texture");

    return texture;
}

void shutDown(State& s) noexcept
{
    try
    {
        destroyFeature(s);
    }
    catch (const std::exception& error)
    {
        log(error.what());
    }

    if (s.context) s.api->shutdown(s.context);
    s.context = nullptr;
    anr_vulkan::detach();
}
}

void start(ID3D11Device* device, const std::filesystem::path& directory)
{
    if (state) return;

    log("ANR start-up: loading anr.dll.");
    const auto& api = load(directory);
    const bool hooked = anr_vulkan::install();
    auto made = std::make_unique<State>(api, device);
    if (hooked) anr_vulkan::attach(made->host.device());
    AnrFeatureCaps caps{};
    caps.struct_size = sizeof(caps);
    try
    {
        made->exposure = makeExposure(device);

        // ANR finds its models beside anr.dll.
        auto init = anrD3D12InitDesc(made->host.device(), nullptr);
        init.app_name = "Phantom FX";
        init.log_callback = &logMessage;
        log("ANR start-up: initialising.");
        checkAnr(api, nullptr, api.init(&init, &made->context), "Starting ANR");

        const auto result = api.queryCapabilities(made->context, ANR_FEATURE_SR, &caps);
        if (ANR_FAILED(result) || !caps.supported)
        {
            shutDown(*made);
            throw std::runtime_error("ANR cannot run on this GPU" + (caps.reason[0] ? ": " + std::string(caps.reason) : "."));
        }
    }
    catch (...)
    {
        if (made->context) api.shutdown(made->context);
        made->context = nullptr;
        anr_vulkan::detach();
        throw;
    }

    log("ANR started on Direct3D 12: " + std::string(caps.gpu_name) + " (" + caps.gpu_architecture + "), path " + caps.selected_path + "."
        + (caps.reason[0] ? " " + std::string(caps.reason) : ""));
    state = std::move(made);
}

bool evaluate(const Inputs& inputs)
{
    auto& s = *state;
    D3D11_TEXTURE2D_DESC color{}, output{};
    inputs.color->GetDesc(&color);
    inputs.output->GetDesc(&output);
    const bool created = ensureFeature(s, {color.Width, color.Height, output.Width, output.Height});

    s.host.evaluate([&](d3d12_host::Evaluation& evaluation) {
        const auto read = [&](OpenedTexture& opened, ID3D11Texture2D* texture, const char* opening) {
            return anrD3D12Texture(evaluation.read(opened, texture, opening), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        };
        auto upscale = anrSrEvalDescDefault();
        upscale.color = read(s.color, inputs.color, "Opening the ANR colour");
        upscale.depth = read(s.depth, inputs.depth, "Opening the ANR depth");
        upscale.motion_vectors = read(s.motion, inputs.motion, "Opening the ANR motion");
        upscale.exposure = read(s.openedExposure, s.exposure.Get(), "Opening the ANR exposure");
        if (inputs.history) upscale.reactive_mask = read(s.history, inputs.history, "Opening the ANR history mask");
        upscale.output = anrD3D12Texture(evaluation.write(s.output, inputs.output, "Opening the ANR output"), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        upscale.jitter_offset = {inputs.jitter[0], inputs.jitter[1]};
        upscale.motion_scale = {1, 1};
        upscale.camera_near = inputs.cameraNear;
        upscale.camera_far = inputs.cameraFar;
        upscale.reset = inputs.reset || created ? 1 : 0;
        checkAnr(*s.api, s.context, s.api->evaluateSr(s.context, s.feature, evaluation.list(), &upscale), "Upscaling with ANR");
    });
    logGpuTime(s);

    return created;
}

void stop() noexcept
{
    if (!state) return;

    shutDown(*state);
    state.reset();
    log("ANR stopped.");
}

std::string name()
{
    return state && !state->path.empty() ? "ANR (" + state->path + ")" : "ANR";
}
}
