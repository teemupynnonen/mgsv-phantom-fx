// XeSS upscaling on Direct3D 12 for the Direct3D 11 game; xess_upscaler.hpp describes the route.
#include "features/upscaling/xess_upscaler.hpp"

#include "d3d11_helpers.hpp"
#include "features/upscaling/d3d12_host.hpp"
#include "log.hpp"

#include <Windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <xess/xess_d3d12.h>
#include <memory>
#include <stdexcept>
#include <vector>

namespace phantom_fx::xess_upscaler
{
namespace
{
using Microsoft::WRL::ComPtr;
using upscaler::XessQuality;

static_assert(static_cast<int>(XessQuality::UltraPerformance) == XESS_QUALITY_SETTING_ULTRA_PERFORMANCE
        && static_cast<int>(XessQuality::Performance) == XESS_QUALITY_SETTING_PERFORMANCE
        && static_cast<int>(XessQuality::Balanced) == XESS_QUALITY_SETTING_BALANCED
        && static_cast<int>(XessQuality::Quality) == XESS_QUALITY_SETTING_QUALITY
        && static_cast<int>(XessQuality::NativeAa) == XESS_QUALITY_SETTING_AA,
    "XessQuality's values are XeSS's.");

struct Api
{
    decltype(&xessD3D12CreateContext) createContext{};
    decltype(&xessD3D12Init) init{};
    decltype(&xessD3D12Execute) execute{};
    decltype(&xessDestroyContext) destroyContext{};
    decltype(&xessGetVersion) getVersion{};
    decltype(&xessSetLoggingCallback) setLoggingCallback{};
};

template<class Function> void resolve(HMODULE module, Function& function, const char* name)
{
    function = reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(module, name)));
    if (!function) throw std::runtime_error(std::string("libxess.dll lacks ") + name + ".");
}

// Loads the library once and keeps it loaded.
const Api& load(const std::filesystem::path& directory)
{
    static Api api;
    if (api.getVersion) return api;

    const auto path = directory / L"libxess.dll";
    if (!std::filesystem::exists(path)) throw std::runtime_error("libxess.dll is missing beside the add-on.");

    const auto module = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!module) throw std::runtime_error("Loading libxess.dll failed. It needs the Microsoft Visual C++ Redistributable.");

    Api loaded;
    resolve(module, loaded.createContext, "xessD3D12CreateContext");
    resolve(module, loaded.init, "xessD3D12Init");
    resolve(module, loaded.execute, "xessD3D12Execute");
    resolve(module, loaded.destroyContext, "xessDestroyContext");
    resolve(module, loaded.setLoggingCallback, "xessSetLoggingCallback");
    resolve(module, loaded.getVersion, "xessGetVersion");
    api = loaded;

    return api;
}

// Positive results are warnings, such as an old driver.
void checkXess(xess_result_t result, const char* what)
{
    if (result >= XESS_RESULT_SUCCESS) return;

    const char* meaning = result == XESS_RESULT_ERROR_UNSUPPORTED_DEVICE   ? "this GPU is not supported"
                          : result == XESS_RESULT_ERROR_UNSUPPORTED_DRIVER ? "the GPU driver is too old"
                          : result == XESS_RESULT_ERROR_DEVICE_OUT_OF_MEMORY ? "out of video memory"
                                                                              : "error";
    throw std::runtime_error(std::string(what) + " failed (" + meaning + ", " + std::to_string(result) + ").");
}

void logMessage(const char* message, xess_logging_level_t level)
{
    log(std::string(level == XESS_LOGGING_LEVEL_ERROR ? "XeSS error: " : "XeSS warning: ") + (message ? message : ""));
}

// What XeSS was initialised for. The render size is given to each evaluation instead.
struct ContextKey
{
    UINT outputWidth{}, outputHeight{};
    XessQuality quality{};
    bool hdr{};

    bool operator==(const ContextKey&) const = default;
};

struct State
{
    State(const Api& api, ID3D11Device* device) : api(&api), device11(device), host(device, "XeSS") {}

    const Api* api;
    ComPtr<ID3D11Device> device11;
    d3d12_host::Host host;

    xess_context_handle_t context{};
    ContextKey key;
    std::string version;
    // All zero, for the frames without a history mask: XeSS takes one always or never.
    ComPtr<ID3D11Texture2D> noMask;
    // The history mask and the empty one have their own slots, so a frame with or without a history mask opens nothing anew.
    OpenedTexture color, depth, motion, historyMask, emptyMask, output;
    UINT inputWidth{}, inputHeight{}; // The last render size, so a change starts a new history
};
std::unique_ptr<State> state;

void destroyContext(State& s)
{
    if (!s.context) return;

    // XeSS's resources may still be in use by the last upscale.
    s.host.waitForLast();
    s.api->destroyContext(s.context);
    s.context = nullptr;
}

// Returns true when it made a new context, which starts a new history.
bool ensureContext(State& s, const ContextKey& key)
{
    if (s.context && s.key == key) return false;

    destroyContext(s);
    const auto size = std::to_string(key.outputWidth) + "x" + std::to_string(key.outputHeight);
    // XeSS compiles and allocates on the driver here; a crash inside leaves this as the log's last line.
    log("Creating the XeSS context for " + size + ".");
    checkXess(s.api->createContext(s.host.device(), &s.context), "Creating the XeSS context");
    s.api->setLoggingCallback(s.context, XESS_LOGGING_LEVEL_WARNING, &logMessage);

    xess_d3d12_init_params_t init{};
    init.outputResolution = {key.outputWidth, key.outputHeight};
    init.qualitySetting = static_cast<xess_quality_settings_t>(key.quality);
    // Fox Engine's projection is reversed-Z.
    init.initFlags = XESS_INIT_FLAG_INVERTED_DEPTH | XESS_INIT_FLAG_RESPONSIVE_PIXEL_MASK;
    if (!key.hdr) init.initFlags |= XESS_INIT_FLAG_LDR_INPUT_COLOR;
    const auto result = s.api->init(s.context, &init);
    if (result < XESS_RESULT_SUCCESS)
    {
        s.api->destroyContext(s.context);
        s.context = nullptr;
        checkXess(result, "Initialising XeSS");
    }
    if (result == XESS_RESULT_WARNING_OLD_DRIVER) log("XeSS: the GPU driver is old; a newer one may look or run better.");

    s.key = key;
    log("Created " + s.version + " for " + size + (key.hdr ? ", HDR." : "."));

    return true;
}

ID3D11Texture2D* emptyMask(State& s, UINT width, UINT height)
{
    D3D11_TEXTURE2D_DESC desc{};
    if (s.noMask) s.noMask->GetDesc(&desc);
    if (desc.Width == width && desc.Height == height) return s.noMask.Get();

    desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = SharedWithD3D12;
    const std::vector<unsigned char> zeros(static_cast<std::size_t>(width) * height);
    const D3D11_SUBRESOURCE_DATA data{zeros.data(), width, 0};
    s.host.waitForLast();
    check(s.device11->CreateTexture2D(&desc, &data, s.noMask.ReleaseAndGetAddressOf()), "Creating XeSS's empty mask");

    return s.noMask.Get();
}
}

void start(ID3D11Device* device, const std::filesystem::path& directory)
{
    if (state) return;

    log("XeSS start-up: loading libxess.dll.");
    const auto& api = load(directory);
    auto made = std::make_unique<State>(api, device);
    xess_version_t version{};
    made->version = api.getVersion(&version) == XESS_RESULT_SUCCESS
        ? "XeSS " + std::to_string(version.major) + "." + std::to_string(version.minor) + "." + std::to_string(version.patch)
        : "XeSS";
    state = std::move(made);
    log(state->version + " started on Direct3D 12.");
}

bool evaluate(const Inputs& inputs)
{
    auto& s = *state;
    D3D11_TEXTURE2D_DESC color{}, output{};
    inputs.color->GetDesc(&color);
    inputs.output->GetDesc(&output);
    const bool created = ensureContext(s, {output.Width, output.Height, inputs.quality, inputs.hdr});
    auto* mask = inputs.history ? inputs.history : emptyMask(s, color.Width, color.Height);
    auto& maskSlot = inputs.history ? s.historyMask : s.emptyMask;
    // The previous work may still read a slot's texture when a new render or output size replaces it.
    if (s.color.texture.Get() != inputs.color || s.depth.texture.Get() != inputs.depth || s.motion.texture.Get() != inputs.motion
        || maskSlot.texture.Get() != mask || s.output.texture.Get() != inputs.output)
        s.host.waitForLast();
    const bool resized = s.inputWidth != color.Width || s.inputHeight != color.Height;
    s.inputWidth = color.Width;
    s.inputHeight = color.Height;

    s.host.evaluate([&](d3d12_host::Evaluation& evaluation) {
        xess_d3d12_execute_params_t execute{};
        execute.pColorTexture = evaluation.read(s.color, inputs.color, "Opening the XeSS colour");
        execute.pDepthTexture = evaluation.read(s.depth, inputs.depth, "Opening the XeSS depth");
        execute.pVelocityTexture = evaluation.read(s.motion, inputs.motion, "Opening the XeSS motion");
        execute.pResponsivePixelMaskTexture = evaluation.read(maskSlot, mask, "Opening the XeSS history mask");
        execute.pOutputTexture = evaluation.write(s.output, inputs.output, "Opening the XeSS output");
        // Motion is already in render pixels toward the previous frame, XeSS's default.
        execute.jitterOffsetX = inputs.jitter[0];
        execute.jitterOffsetY = inputs.jitter[1];
        execute.exposureScale = 1;
        execute.resetHistory = inputs.reset || created || resized;
        execute.inputWidth = color.Width;
        execute.inputHeight = color.Height;
        checkXess(s.api->execute(s.context, evaluation.list(), &execute), "Upscaling with XeSS");
    });

    return created || resized;
}

void stop() noexcept
{
    if (!state) return;

    try
    {
        destroyContext(*state);
    }
    catch (const std::exception& error)
    {
        log(error.what());
    }

    state.reset();
    log("XeSS stopped.");
}

std::string name()
{
    return state ? state->version : "XeSS";
}
}
