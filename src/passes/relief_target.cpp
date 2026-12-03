#include "passes/relief_target.hpp"

#include "command_list_notes.hpp"
#include "constant_capture.hpp"
#include "d3d11_helpers.hpp"
#include "game_shaders.hpp"
#include "log.hpp"
#include "phantom_shaders/relief_flatten.hpp"
#include "ui_redirect.hpp"
#include "ui_redirect_shaders.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <exception>
#include <format>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace phantom_fx::relief_target
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr Shader Flatten{g_relief_flatten, sizeof(g_relief_flatten), "passes/shaders/relief_flatten.ps.hlsl", "ps_5_0"};

std::mutex targetMutex;
DrawTarget target;
std::atomic<std::uint64_t> presents{}, drawnAt{~0ull}, groundDrawnAt{~0ull};

// ---- Marking the characters (markCharacter, onCharacters) ----
// The game's states, each with its copy: one that also sets CharacterStencil (null when the game's would read or keep it), and the
// ground's two tested by it. Keyed by the game's state, held so its address is not reused for another.
std::mutex statesMutex;
std::unordered_map<ID3D11DepthStencilState*, std::pair<ComPtr<ID3D11DepthStencilState>, ComPtr<ID3D11DepthStencilState>>> markingStates;
std::unordered_map<ID3D11DepthStencilState*, std::pair<ComPtr<ID3D11DepthStencilState>, std::array<ComPtr<ID3D11DepthStencilState>, 2>>>
    groundStates;
// Set once a character's state could carry the bit. A character whose state cannot is drawn unmarked: the ground stays at its mesh's
// depth around its feet, as the game drew it.
std::atomic<bool> canMark{}, hasMarkFailed{};

// The game's state with CharacterStencil set where the draw passes: on its own when the game's leaves the stencil alone, added to
// what it writes when it replaces; null when it reads the bit, or keeps or changes the stencil some other way the bit cannot join.
ComPtr<ID3D11DepthStencilState> marking(ID3D11DepthStencilState* game)
{
    {
        std::lock_guard lock(statesMutex);
        if (const auto found = markingStates.find(game); found != markingStates.end()) return found->second.second;
    }

    D3D11_DEPTH_STENCIL_DESC desc{};
    game->GetDesc(&desc);
    const auto describe = [&] {
        return std::format("depth {} func {}, stencil {} read {:#x} write {:#x}, front {}/{}/{} func {}, back {}/{}/{} func {}",
            desc.DepthEnable, static_cast<int>(desc.DepthFunc), desc.StencilEnable, desc.StencilReadMask, desc.StencilWriteMask,
            static_cast<int>(desc.FrontFace.StencilFailOp), static_cast<int>(desc.FrontFace.StencilDepthFailOp),
            static_cast<int>(desc.FrontFace.StencilPassOp), static_cast<int>(desc.FrontFace.StencilFunc), static_cast<int>(desc.BackFace.StencilFailOp),
            static_cast<int>(desc.BackFace.StencilDepthFailOp), static_cast<int>(desc.BackFace.StencilPassOp), static_cast<int>(desc.BackFace.StencilFunc));
    };
    const auto replacesOnPass = [](const D3D11_DEPTH_STENCILOP_DESC& face) {
        // Kept where it fails: a fail op that writes would take the bit with it, and a hidden fragment could clear a visible one's mark.
        return face.StencilPassOp == D3D11_STENCIL_OP_REPLACE && face.StencilFailOp == D3D11_STENCIL_OP_KEEP
            && face.StencilDepthFailOp == D3D11_STENCIL_OP_KEEP;
    };

    ComPtr<ID3D11DepthStencilState> ours;
    const std::string gameDesc = describe();
    if (!desc.StencilEnable)
    {
        const D3D11_DEPTH_STENCILOP_DESC face{D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
        desc.StencilEnable = TRUE;
        desc.StencilReadMask = 0;
        desc.StencilWriteMask = CharacterStencil;
        desc.FrontFace = desc.BackFace = face;
    }
    else if (!(desc.StencilReadMask & CharacterStencil) && !(desc.StencilWriteMask & CharacterStencil) && replacesOnPass(desc.FrontFace)
        && replacesOnPass(desc.BackFace))
        desc.StencilWriteMask |= CharacterStencil;
    else desc = {};

    if (desc.StencilEnable)
    {
        ComPtr<ID3D11Device> on;
        game->GetDevice(on.GetAddressOf());
        check(on->CreateDepthStencilState(&desc, ours.GetAddressOf()), "Creating a character's stencil mark");
        canMark = true;
        logOnce("Relief: the characters mark the stencil, the ground raised to its stones' tops under them alone. The game's state: " + gameDesc);
    }
    else log("Relief: a character's depth state cannot carry the stencil mark; the ground is flat around it. " + gameDesc);

    std::lock_guard lock(statesMutex);
    markingStates.try_emplace(game, game, ours);

    return ours;
}

// ---- Putting the ground back (executing) ----
// The depth the ground's relief drew into, by the command list that drew it: the game records the terrain in a list of its own and
// what lies on it in the next.
struct Notes
{
    ComPtr<ID3D11Resource> groundDepth;

    void merge(Notes&& later)
    {
        if (later.groundDepth) groundDepth = std::move(later.groundDepth);
    }
};
CommandListNotes<Notes> notes;

// Guarded by targetMutex, never held through a Direct3D call on the immediate context.
// The depth a list the immediate context ran raised, to put back before it runs the next.
ComPtr<ID3D11Resource> raised;
// The present the target was last cleared after: once a frame, before its first list, so a ground decal's record (y below zero),
// which a later frame's ground behind it would match as well, lasts its frame alone.
std::uint64_t clearedAt = ~0ull;
// The depth it was put back in, a copy of it to read from, and the views.
struct PutBack
{
    ComPtr<ID3D11Resource> game;
    ComPtr<ID3D11DepthStencilView> writing;
    ComPtr<ID3D11Texture2D> copy;
    ComPtr<ID3D11ShaderResourceView> copyView;
    UINT width{}, height{};
};
PutBack putBack;
ComPtr<ID3D11VertexShader> wholeTarget;
ComPtr<ID3D11PixelShader> flatten;
ComPtr<ID3D11DepthStencilState> writeDepth;
// Clears CharacterStencil everywhere and nothing else, so the game's own stencil reads after the ground never meet it.
ComPtr<ID3D11DepthStencilState> unmark;
std::atomic<bool> hasPutBackFailed{};

// The view format that reads a depth-stencil texture's depth; UNKNOWN when it has none.
DXGI_FORMAT depthReadFormat(DXGI_FORMAT format)
{
    switch (format)
    {
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

DXGI_FORMAT depthWriteFormat(DXGI_FORMAT format)
{
    switch (format)
    {
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_D24_UNORM_S8_UINT;
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_D32_FLOAT;
    default: return DXGI_FORMAT_UNKNOWN;
    }
}

// The views to put `game` back through, made for it if it is another; call with targetMutex held.
void ensurePutBack(ID3D11Device* device, ID3D11Resource* game)
{
    if (!wholeTarget)
    {
        wholeTarget = vertexShader(device, ui_redirect::shaders::WholeTarget, "relief-whole-target");
        flatten = pixelShader(device, Flatten, "relief-flatten");
        D3D11_DEPTH_STENCIL_DESC write{TRUE, D3D11_DEPTH_WRITE_MASK_ALL, D3D11_COMPARISON_ALWAYS};
        check(device->CreateDepthStencilState(&write, writeDepth.GetAddressOf()), "Creating the relief's depth state");
        const D3D11_DEPTH_STENCILOP_DESC face{D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_REPLACE, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
        const D3D11_DEPTH_STENCIL_DESC clear{FALSE, D3D11_DEPTH_WRITE_MASK_ZERO, D3D11_COMPARISON_ALWAYS, TRUE, 0, CharacterStencil, face, face};
        check(device->CreateDepthStencilState(&clear, unmark.GetAddressOf()), "Creating the characters' stencil clear");
    }
    if (putBack.game.Get() == game) return;

    auto desc = textureDesc(game);
    const D3D11_SHADER_RESOURCE_VIEW_DESC readDesc{depthReadFormat(desc.Format), D3D11_SRV_DIMENSION_TEXTURE2D, {.Texture2D = {0, 1}}};
    const D3D11_DEPTH_STENCIL_VIEW_DESC writeDesc{depthWriteFormat(desc.Format), D3D11_DSV_DIMENSION_TEXTURE2D, 0, {.Texture2D = {0}}};
    if (readDesc.Format == DXGI_FORMAT_UNKNOWN || desc.SampleDesc.Count != 1 || desc.ArraySize != 1)
        throw std::runtime_error(std::format("the scene's depth (format {}) cannot be read", static_cast<int>(desc.Format)));

    PutBack made{.game = game, .width = desc.Width, .height = desc.Height};
    check(device->CreateDepthStencilView(game, &writeDesc, made.writing.GetAddressOf()), "Writing the scene's depth");
    desc.MipLevels = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = 0;
    desc.CPUAccessFlags = 0;
    desc.Usage = D3D11_USAGE_DEFAULT;
    check(device->CreateTexture2D(&desc, nullptr, made.copy.GetAddressOf()), "Copying the scene's depth");
    check(device->CreateShaderResourceView(made.copy.Get(), &readDesc, made.copyView.GetAddressOf()), "Reading the scene's depth");
    putBack = std::move(made);
    log(std::format("Relief: the ground's depth put back at its mesh's after it, {}x{}, so what lies on it is not hidden.", desc.Width, desc.Height));
}

// The scene's depth with the relief's pixels back at their mesh's depth (shaders/relief_flatten.ps.hlsl), from a copy of it.
void flattenDepth(ID3D11DeviceContext* context, const PutBack& into, ID3D11ShaderResourceView* relief, ID3D11VertexShader* vertex,
    ID3D11PixelShader* pixel, ID3D11DepthStencilState* state, ID3D11DepthStencilState* clearMark)
{
    context->CopySubresourceRegion(into.copy.Get(), 0, 0, 0, 0, into.game.Get(), 0, nullptr);

    ComPtr<ID3D11InputLayout> layout;
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    ComPtr<ID3D11VertexShader> gameVertex;
    ComPtr<ID3D11PixelShader> gamePixel;
    std::array<ID3D11ShaderResourceView*, 2> gameViews{};
    ComPtr<ID3D11RasterizerState> rasterizer;
    ComPtr<ID3D11BlendState> blend;
    float blendFactor[4]{};
    UINT sampleMask{}, stencilReference{};
    ComPtr<ID3D11DepthStencilState> gameState;
    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets{};
    ComPtr<ID3D11DepthStencilView> gameDepth;
    context->IAGetInputLayout(layout.GetAddressOf());
    context->IAGetPrimitiveTopology(&topology);
    context->VSGetShader(gameVertex.GetAddressOf(), nullptr, nullptr);
    context->PSGetShader(gamePixel.GetAddressOf(), nullptr, nullptr);
    context->PSGetShaderResources(0, 2, gameViews.data());
    context->RSGetState(rasterizer.GetAddressOf());
    context->OMGetBlendState(blend.GetAddressOf(), blendFactor, &sampleMask);
    context->OMGetDepthStencilState(gameState.GetAddressOf(), &stencilReference);
    context->OMGetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), gameDepth.GetAddressOf());

    {
        const WholeTargetViewport viewport(context, into.width, into.height);
        ID3D11ShaderResourceView* const views[]{into.copyView.Get(), relief};
        context->OMSetRenderTargets(0, nullptr, into.writing.Get());
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertex, nullptr, 0);
        context->PSSetShader(pixel, nullptr, 0);
        context->PSSetShaderResources(0, 2, views);
        context->RSSetState(nullptr);
        context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        context->OMSetDepthStencilState(state, 0);
        context->Draw(3, 0);
        // Then the characters' mark, cleared: no pixel shader, so every pixel, none discarded.
        context->PSSetShader(nullptr, nullptr, 0);
        context->OMSetDepthStencilState(clearMark, 0);
        context->Draw(3, 0);
    }

    context->IASetInputLayout(layout.Get());
    context->IASetPrimitiveTopology(topology);
    context->VSSetShader(gameVertex.Get(), nullptr, 0);
    context->PSSetShader(gamePixel.Get(), nullptr, 0);
    context->PSSetShaderResources(0, 2, gameViews.data());
    context->RSSetState(rasterizer.Get());
    context->OMSetBlendState(blend.Get(), blendFactor, sampleMask);
    context->OMSetDepthStencilState(gameState.Get(), stencilReference);
    context->OMSetRenderTargets(static_cast<UINT>(targets.size()), targets.data(), gameDepth.Get());
    for (auto* view : gameViews)
        if (view) view->Release();
    for (auto* bound : targets)
        if (bound) bound->Release();
}
}

bool writesWhole(ID3D11DeviceContext* context)
{
    ComPtr<ID3D11BlendState> blend;
    context->OMGetBlendState(blend.GetAddressOf(), nullptr, nullptr);
    if (!blend) return true;

    D3D11_BLEND_DESC desc{};
    blend->GetDesc(&desc);
    const auto& fourth = desc.RenderTarget[desc.IndependentBlendEnable ? 3 : 0];

    return !fourth.BlendEnable && fourth.RenderTargetWriteMask == D3D11_COLOR_WRITE_ENABLE_ALL;
}

ComPtr<ID3D11RenderTargetView> forDraw(ID3D11DeviceContext* context, UINT width, UINT height, bool isGround, bool* isPutBack) noexcept
{
    if (isPutBack) *isPutBack = false;
    try
    {
        ComPtr<ID3D11Device> device;
        context->GetDevice(device.GetAddressOf());
        ComPtr<ID3D11DepthStencilView> depth;
        if (isGround) context->OMGetRenderTargets(0, nullptr, depth.GetAddressOf());

        if (depth && !hasPutBackFailed)
        {
            auto resource = resourceOf(depth.Get());
            // On the immediate context it runs now: put back before the next list. Else when its list has run (executing).
            if (context->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE)
            {
                std::lock_guard lock(targetMutex);
                raised = std::move(resource);
            }
            else notes.note(reinterpret_cast<std::uint64_t>(context), [&](Notes& noted) { noted.groundDepth = std::move(resource); });
            if (isPutBack) *isPutBack = true;
        }

        std::lock_guard lock(targetMutex);
        // Full floats: y must hold the depth exactly enough to tell the relief's own pixels from what was drawn over them.
        const auto* was = target.target.Get();
        ensureDrawTarget(device.Get(), target, width, height, DXGI_FORMAT_R32G32B32A32_FLOAT, "Creating the relief's target");
        // A target made now missed this frame's clear (executing), and a new texture's contents are undefined: cleared before this
        // draw, so the readers find no relief where none drew.
        if (target.target.Get() != was)
        {
            constexpr float none[4]{};
            context->ClearRenderTargetView(target.target.Get(), none);
        }
        drawnAt.store(presents.load(std::memory_order_relaxed), std::memory_order_relaxed);
        if (isGround) groundDrawnAt.store(presents.load(std::memory_order_relaxed), std::memory_order_relaxed);
        logOnce(std::format("Relief: its shadow and occlusion drawn at {}x{}.", width, height));

        return target.target;
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Relief: no target for its shadow and occlusion: ") + error.what());
        return {};
    }
}

ComPtr<ID3D11ShaderResourceView> drawn(UINT width, UINT height) noexcept
{
    if (presents.load(std::memory_order_relaxed) - drawnAt.load(std::memory_order_relaxed) > 1) return {};

    std::lock_guard lock(targetMutex);
    if (!target.view) return {};
    if (target.width != width || target.height != height)
    {
        logOnce(std::format("Relief: drawn at {}x{}, the lighting's depth {}x{}; it takes none of it.", target.width, target.height, width, height));
        return {};
    }

    return target.view;
}

void recorded(std::uint64_t into, std::uint64_t from) noexcept
{
    notes.recorded(into, from);
}

void forget(std::uint64_t contextOrList) noexcept
{
    notes.forget(contextOrList);
}

void executing(ID3D11DeviceContext* context, std::uint64_t list) noexcept
{
    try
    {
        // The list that ran before this one raised the ground: put it back first.
        PutBack into;
        ComPtr<ID3D11ShaderResourceView> relief;
        ComPtr<ID3D11VertexShader> vertex;
        ComPtr<ID3D11PixelShader> pixel;
        ComPtr<ID3D11DepthStencilState> state, clearMark;
        ComPtr<ID3D11RenderTargetView> clear;
        {
            ComPtr<ID3D11Device> device;
            context->GetDevice(device.GetAddressOf());
            std::lock_guard lock(targetMutex);
            if (const auto now = presents.load(std::memory_order_relaxed); clearedAt != now)
            {
                clearedAt = now;
                clear = target.target;
            }
            if (raised)
            {
                const auto depth = std::move(raised);
                ensurePutBack(device.Get(), depth.Get());
                if (putBack.width == target.width && putBack.height == target.height)
                {
                    into = putBack;
                    relief = target.view;
                    vertex = wholeTarget;
                    pixel = flatten;
                    state = writeDepth;
                    clearMark = unmark;
                }
            }
        }
        if (clear)
        {
            constexpr float none[4]{};
            context->ClearRenderTargetView(clear.Get(), none);
        }
        if (relief) flattenDepth(context, into, relief.Get(), vertex.Get(), pixel.Get(), state.Get(), clearMark.Get());

        // This one raises it: put back before the next.
        if (auto noted = notes.take(list); noted && noted->groundDepth && !hasPutBackFailed)
        {
            std::lock_guard lock(targetMutex);
            raised = std::move(noted->groundDepth);
        }
    }
    catch (const std::exception& error)
    {
        hasPutBackFailed = true;
        {
            std::lock_guard lock(targetMutex);
            raised.Reset();
        }
        log(std::string("Relief: what lies on the ground is tested against its stones' tops, and hidden under them: ") + error.what());
    }
}

bool markCharacter(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader&) noexcept
{
    // Only while the ground's relief drew this frame or the last, and its put-back clears the mark.
    if (hasMarkFailed || hasPutBackFailed || presents.load(std::memory_order_relaxed) - groundDrawnAt.load(std::memory_order_relaxed) > 1)
        return false;

    try
    {
        ComPtr<ID3D11VertexShader> vertex;
        context->VSGetShader(vertex.GetAddressOf(), nullptr, nullptr);
        if (game_shaders::vertexShaderOf(vertex.Get()) != game_shaders::VertexShader::Model) return false;

        // A skinned model (useWeightCount): the characters, and what they hold and wear.
        ComPtr<ID3D11Buffer> objectBuffer;
        context->VSGetConstantBuffers(game_constants::ObjectConstants::Slot, 1, objectBuffer.GetAddressOf());
        const auto* object = constant_capture::writtenTo<game_constants::ObjectConstants>(objectBuffer.Get());
        if (!object || object->useWeightCount[0] == 0.0f) return false;

        std::array<ID3D11RenderTargetView*, 3> targets{};
        ID3D11DepthStencilView* depth{};
        context->OMGetRenderTargets(3, targets.data(), &depth);
        std::array<ComPtr<ID3D11RenderTargetView>, 3> heldTargets;
        for (std::size_t i = 0; i < heldTargets.size(); ++i) heldTargets[i].Attach(targets[i]);
        ComPtr<ID3D11DepthStencilView> heldDepth;
        heldDepth.Attach(depth);
        if (!viewportFillsTarget(context) || !isGBuffer(3, targets.data(), depth)) return false;

        ComPtr<ID3D11DepthStencilState> game;
        UINT reference{};
        context->OMGetDepthStencilState(game.GetAddressOf(), &reference);
        if (!game) return false;
        const auto ours = marking(game.Get());
        if (!ours) return false;

        context->OMSetDepthStencilState(ours.Get(), reference | CharacterStencil);
        if (call.indexed) context->DrawIndexedInstanced(call.count, call.instances, call.first, call.vertexOffset, call.firstInstance);
        else context->DrawInstanced(call.count, call.instances, call.first, call.firstInstance);
        context->OMSetDepthStencilState(game.Get(), reference);

        return true;
    }
    catch (const std::exception& error)
    {
        hasMarkFailed = true;
        log(std::string("Relief: the characters are not marked; the ground is raised under everything on it: ") + error.what());
        return false;
    }
}

bool marksCharacters() noexcept
{
    return canMark && !hasMarkFailed && !hasPutBackFailed;
}

ComPtr<ID3D11DepthStencilState> onCharacters(ID3D11DepthStencilState* state, bool characters)
{
    if (!state) return {};
    {
        std::lock_guard lock(statesMutex);
        if (const auto found = groundStates.find(state); found != groundStates.end()) return found->second.second[characters ? 1 : 0];
    }

    D3D11_DEPTH_STENCIL_DESC desc{};
    state->GetDesc(&desc);
    std::array<ComPtr<ID3D11DepthStencilState>, 2> made;
    if (!desc.StencilEnable)
    {
        ComPtr<ID3D11Device> on;
        state->GetDevice(on.GetAddressOf());
        desc.StencilEnable = TRUE;
        desc.StencilReadMask = CharacterStencil;
        desc.StencilWriteMask = 0;
        for (const bool isCharacter : {false, true})
        {
            const D3D11_DEPTH_STENCILOP_DESC face{D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP,
                isCharacter ? D3D11_COMPARISON_EQUAL : D3D11_COMPARISON_NOT_EQUAL};
            desc.FrontFace = desc.BackFace = face;
            check(on->CreateDepthStencilState(&desc, made[isCharacter ? 1 : 0].GetAddressOf()), "Creating the ground's test by the characters' mark");
        }
    }
    else logOnce("Relief: the ground's depth state tests the stencil itself; it is raised under everything on it.");

    std::lock_guard lock(statesMutex);
    groundStates.try_emplace(state, state, made);

    return made[characters ? 1 : 0];
}

void present() noexcept
{
    presents.fetch_add(1, std::memory_order_relaxed);
    notes.present();
}

void detach() noexcept
{
    notes.clear();
    std::lock_guard lock(targetMutex);
    target = {};
    drawnAt.store(~0ull, std::memory_order_relaxed);
    raised.Reset();
    clearedAt = ~0ull;
    putBack = {};
    wholeTarget.Reset();
    flatten.Reset();
    writeDepth.Reset();
    unmark.Reset();
    hasPutBackFailed = false;
    groundDrawnAt.store(~0ull, std::memory_order_relaxed);
    {
        std::lock_guard statesLock(statesMutex);
        markingStates.clear();
        groundStates.clear();
    }
    canMark = false;
    hasMarkFailed = false;
}
}
