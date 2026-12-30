#include "dev/sprite_record.hpp"

#include "passes/ray_tracing/engine_scene.hpp"

#include <reshade.hpp>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <mutex>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace phantom_fx::sprite_record
{
namespace
{
using Microsoft::WRL::ComPtr;

// Position float3, colour RGBA8 or float4, texture coordinate float2.
constexpr UINT ByteColourStride = 24, FloatColourStride = 36;
// cb5: rows 4 to 6 place the vertices in the world, row 12's x scales their colour.
constexpr UINT ObjectConstantBytes = 13 * 16;
constexpr std::size_t MostDraws = 2000;
constexpr UINT MostIndices = 6 * 2048;

struct Draw
{
    ComPtr<ID3D11Buffer> vertices, indices, constants;
    UINT vertexCount{}, indexCount{}, stride{}, indexBytes{};
};

std::mutex mutex;
std::unordered_set<std::uint64_t> shaders;
std::vector<Draw> draws;
std::atomic<bool> recording{};

// One quad's constants, indices and vertices share a region of a ring of staging buffers, read once the GPU is done.
constexpr UINT QuadIndices = 6, IndexAt = ObjectConstantBytes, VertexAt = IndexAt + 32, Region = VertexAt + 224;
constexpr UINT MostQuads = 512, Slots = 4;

struct Quad
{
    UINT stride{}, indexBytes{};
    std::array<std::uintptr_t, 4> textures{}; // The pixel shader's first, as the game binds them
};

struct Slot
{
    ComPtr<ID3D11Buffer> buffer;
    std::vector<Quad> quads;
};

Slot slots[Slots];
UINT writing{};
GlowLight glow;
std::atomic<float> glowIntensity{GlowLight{}.intensity};
std::atomic<std::size_t> glowCount{};

// Each glow's alpha, frame by frame, 0 where it was not drawn: how it flickers.
constexpr std::size_t MostHistory = 600;
struct Track
{
    float position[3]{};
    float halfWidth{};
    std::uint64_t model{}, texture{};
    std::vector<float> alphas;
};
std::vector<Track> tracks;

// The scene's models small enough to be what a glow sits on, by the game's path hash.
struct Placed
{
    std::uint64_t model{};
    scene_description::Transform transform{};
    std::array<float, 3> low{}, high{};
    float size{}; // Its box's diagonal, metres
};
constexpr float LargestLamp = 8, BoxMargin = 0.15f, CharacterReach = 0.6f;
std::vector<Placed> placed;
std::uint64_t placedVersion{};

// What a glow was found to sit on, so each is looked for once.
struct Seat
{
    std::array<float, 3> position{};
    std::uint64_t model{}, version{};
};
std::vector<Seat> seats;
std::unordered_map<std::uintptr_t, std::uint64_t> textureNames;
std::uint32_t takes{};
constexpr std::uint32_t NamesKept = 1024, UnnamedKept = 32;

// How far `point` is out of the model's box, metres; 0 in it.
float distanceTo(const Placed& each, const std::array<float, 3>& point)
{
    const auto& m = each.transform;
    const float offset[3]{point[0] - m[3], point[1] - m[7], point[2] - m[11]};
    float squared{};
    for (int axis = 0; axis < 3; ++axis)
    {
        // The transform's columns are the box's axes, scaled.
        const float x = m[axis], y = m[4 + axis], z = m[8 + axis];
        const float scale = std::sqrt(x * x + y * y + z * z);
        if (scale < 1e-6f) return std::numeric_limits<float>::max();
        const float along = (offset[0] * x + offset[1] * y + offset[2] * z) / scale;
        const float out = std::max({each.low[axis] * scale - along, along - each.high[axis] * scale, 0.0f});
        squared += out * out;
    }
    return std::sqrt(squared);
}

// The smallest model whose box the glow is in, 0 for none. Under `mutex`.
std::uint64_t modelUnder(const std::array<float, 3>& point)
{
    auto seat = std::ranges::find_if(seats, [&](const Seat& each)
        { return std::hypot(each.position[0] - point[0], each.position[1] - point[1], each.position[2] - point[2]) < 0.05f; });
    if (seat != seats.end() && (seat->model || seat->version == placedVersion)) return seat->model;

    const Placed* best{};
    for (const auto& each : placed)
        if ((!best || each.size < best->size) && distanceTo(each, point) <= BoxMargin) best = &each;
    if (seat == seats.end())
    {
        if (seats.size() >= 256) seats.clear();
        seats.push_back({point, 0, 0});
        seat = std::prev(seats.end());
    }
    seat->model = best ? best->model : 0;
    seat->version = placedVersion;
    return seat->model;
}
std::uint64_t unreadFrames{};

void copyInto(ID3D11DeviceContext* context, ID3D11Buffer* to, UINT at, ID3D11Buffer* source, UINT offset, UINT bytes)
{
    D3D11_BUFFER_DESC desc{};
    source->GetDesc(&desc);
    if (offset >= desc.ByteWidth) return;

    const D3D11_BOX box{offset, 0, 0, offset + std::min(bytes, desc.ByteWidth - offset), 1, 1};
    context->CopySubresourceRegion(to, 0, at, 0, 0, source, 0, &box);
}

// Under `mutex`.
void noteGlow(ID3D11DeviceContext* context, ID3D11Buffer* vertices, ID3D11Buffer* indices, ID3D11Buffer* constants, UINT vertexOffset,
    UINT indexOffset, UINT stride, UINT indexBytes)
{
    auto& slot = slots[writing];
    if (slot.quads.size() >= MostQuads) return;

    if (!slot.buffer)
    {
        ComPtr<ID3D11Device> device;
        context->GetDevice(device.GetAddressOf());
        const D3D11_BUFFER_DESC desc{.ByteWidth = MostQuads * Region, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
        if (FAILED(device->CreateBuffer(&desc, nullptr, slot.buffer.GetAddressOf()))) return;
    }

    const auto at = static_cast<UINT>(slot.quads.size()) * Region;
    copyInto(context, slot.buffer.Get(), at, constants, 0, ObjectConstantBytes);
    copyInto(context, slot.buffer.Get(), at + IndexAt, indices, indexOffset, QuadIndices * indexBytes);
    copyInto(context, slot.buffer.Get(), at + VertexAt, vertices, vertexOffset, QuadIndices * stride);
    Quad quad{stride, indexBytes};
    ID3D11ShaderResourceView* views[4]{};
    context->PSGetShaderResources(0, 4, views);
    for (std::size_t i = 0; i < std::size(views); ++i)
    {
        if (!views[i]) continue;
        ComPtr<ID3D11ShaderResourceView> view;
        view.Attach(views[i]);
        ComPtr<ID3D11Resource> resource;
        view->GetResource(resource.GetAddressOf());
        quad.textures[i] = reinterpret_cast<std::uintptr_t>(resource.Get()); // Only compared, never used
    }
    slot.quads.push_back(quad);
}

void onInitPipeline(reshade::api::device*, reshade::api::pipeline_layout, std::uint32_t count, const reshade::api::pipeline_subobject* objects,
    reshade::api::pipeline pipeline)
{
    for (std::uint32_t i = 0; i < count; ++i)
    {
        if (objects[i].type != reshade::api::pipeline_subobject_type::vertex_shader) continue;

        const auto& code = *static_cast<const reshade::api::shader_desc*>(objects[i].data);
        if (std::string_view(static_cast<const char*>(code.code), code.code_size).find("Prim_Poly_") == std::string_view::npos) continue;

        const std::lock_guard lock(mutex);
        shaders.insert(pipeline.handle);
    }
}

ComPtr<ID3D11Buffer> copyOf(ID3D11DeviceContext* context, ID3D11Buffer* source, UINT offset, UINT bytes)
{
    D3D11_BUFFER_DESC desc{};
    source->GetDesc(&desc);
    if (offset >= desc.ByteWidth || !bytes) return {};
    bytes = std::min(bytes, desc.ByteWidth - offset);

    ComPtr<ID3D11Device> device;
    context->GetDevice(device.GetAddressOf());
    const D3D11_BUFFER_DESC staging{.ByteWidth = bytes, .Usage = D3D11_USAGE_STAGING, .CPUAccessFlags = D3D11_CPU_ACCESS_READ};
    ComPtr<ID3D11Buffer> copy;
    if (FAILED(device->CreateBuffer(&staging, nullptr, copy.GetAddressOf()))) return {};

    const D3D11_BOX box{offset, 0, 0, offset + bytes, 1, 1};
    context->CopySubresourceRegion(copy.Get(), 0, 0, 0, 0, source, 0, &box);
    return copy;
}

bool onDrawIndexed(reshade::api::command_list* list, std::uint32_t count, std::uint32_t, std::uint32_t first, std::int32_t base, std::uint32_t)
{
    const bool isGlow = count == QuadIndices && glowIntensity.load(std::memory_order_relaxed) > 0;
    const bool isRecorded = recording.load(std::memory_order_relaxed) && count <= MostIndices;
    if (!isGlow && !isRecorded) return false;

    auto* const context = reinterpret_cast<ID3D11DeviceContext*>(list->get_native());
    ComPtr<ID3D11VertexShader> shader;
    context->VSGetShader(shader.GetAddressOf(), nullptr, nullptr);

    const std::lock_guard lock(mutex);
    if (!shaders.contains(reinterpret_cast<std::uint64_t>(shader.Get()))) return false;

    ComPtr<ID3D11Buffer> vertices, indices, constants;
    UINT stride{}, offset{}, indexOffset{};
    DXGI_FORMAT format{};
    context->IAGetVertexBuffers(0, 1, vertices.GetAddressOf(), &stride, &offset);
    context->IAGetIndexBuffer(indices.GetAddressOf(), &format, &indexOffset);
    context->VSGetConstantBuffers(5, 1, constants.GetAddressOf());
    if (!vertices || !indices || !constants || (stride != ByteColourStride && stride != FloatColourStride)) return false;

    const UINT indexBytes = format == DXGI_FORMAT_R32_UINT ? 4 : 2;
    if (isGlow)
        noteGlow(context, vertices.Get(), indices.Get(), constants.Get(), offset + static_cast<UINT>(std::max(base, 0)) * stride,
            indexOffset + first * indexBytes, stride, indexBytes);
    if (!isRecorded || draws.size() >= MostDraws) return false;

    // Quads use fewer vertices than indices, so as many vertices as indices covers them.
    Draw draw{.vertices = copyOf(context, vertices.Get(), offset + static_cast<UINT>(std::max(base, 0)) * stride, count * stride),
        .indices = copyOf(context, indices.Get(), indexOffset + first * indexBytes, count * indexBytes),
        .constants = copyOf(context, constants.Get(), 0, ObjectConstantBytes),
        .vertexCount = count, .indexCount = count, .stride = stride, .indexBytes = indexBytes};
    if (draw.vertices && draw.indices && draw.constants) draws.push_back(std::move(draw));
    return false;
}

std::vector<std::byte> read(ID3D11DeviceContext* immediate, ID3D11Buffer* buffer)
{
    D3D11_BUFFER_DESC desc{};
    buffer->GetDesc(&desc);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(immediate->Map(buffer, 0, D3D11_MAP_READ, 0, &mapped))) return {};

    std::vector<std::byte> bytes(desc.ByteWidth);
    std::memcpy(bytes.data(), mapped.pData, bytes.size());
    immediate->Unmap(buffer, 0);
    return bytes;
}
}

void install() noexcept
{
    reshade::register_event<reshade::addon_event::init_pipeline>(onInitPipeline);
    reshade::register_event<reshade::addon_event::draw_indexed>(onDrawIndexed);
}

void start() noexcept
{
    const std::lock_guard lock(mutex);
    draws.clear();
    recording = true;
}

std::string finish(ID3D11DeviceContext* immediate, const float (&point)[3], float radius)
{
    recording = false;
    std::vector<Draw> taken;
    std::size_t known{};
    {
        const std::lock_guard lock(mutex);
        taken = std::move(draws);
        draws.clear();
        known = shaders.size();
    }

    // One line for each place and colour, with how many draws had it.
    std::map<std::tuple<long, long, long, long, long, long>, std::pair<std::string, int>> seen;
    for (const auto& draw : taken)
    {
        const auto vertices = read(immediate, draw.vertices.Get()), indices = read(immediate, draw.indices.Get()),
                   constants = read(immediate, draw.constants.Get());
        if (constants.size() < ObjectConstantBytes) continue;

        float object[13][4];
        std::memcpy(object, constants.data(), sizeof(object));

        // Quad by quad, six indices each.
        for (UINT quad = 0; quad + 6 <= indices.size() / draw.indexBytes; quad += 6)
        {
            float low[3]{1e30f, 1e30f, 1e30f}, high[3]{-1e30f, -1e30f, -1e30f}, colour[4]{};
            int used{};
            for (UINT i = quad; i < quad + 6; ++i)
            {
                std::uint32_t index{};
                std::memcpy(&index, indices.data() + i * draw.indexBytes, draw.indexBytes);
                if ((index + 1ull) * draw.stride > vertices.size()) continue;

                const auto* vertex = vertices.data() + index * draw.stride;
                float position[4]{0, 0, 0, 1};
                std::memcpy(position, vertex, 12);
                for (int axis = 0; axis < 3; ++axis)
                {
                    float world{};
                    for (int k = 0; k < 4; ++k) world += object[4 + axis][k] * position[k];
                    low[axis] = std::min(low[axis], world);
                    high[axis] = std::max(high[axis], world);
                }

                for (int channel = 0; channel < 4; ++channel)
                {
                    float value{};
                    if (draw.stride == FloatColourStride) std::memcpy(&value, vertex + 12 + channel * 4, 4);
                    else value = std::to_integer<int>(vertex[12 + channel]) / 255.0f;
                    colour[channel] += value;
                }
                ++used;
            }
            if (!used) continue;

            float centre[3], extent{};
            for (int axis = 0; axis < 3; ++axis)
            {
                centre[axis] = (low[axis] + high[axis]) / 2;
                extent += (high[axis] - low[axis]) * (high[axis] - low[axis]);
            }
            for (auto& channel : colour) channel /= used;
            float distance{};
            for (int axis = 0; axis < 3; ++axis) distance += (centre[axis] - point[axis]) * (centre[axis] - point[axis]);
            if (distance > radius * radius) continue;

            auto& row = seen[{std::lround(centre[0] * 10), std::lround(centre[1] * 10), std::lround(centre[2] * 10),
                std::lround(colour[0] * 20), std::lround(colour[1] * 20), std::lround(colour[2] * 20)}];
            row.first = std::format("({:.2f} {:.2f} {:.2f}) radius {:.2f} colour ({:.2f} {:.2f} {:.2f}) alpha {:.2f} row12 ({:.4g} {:.4g} {:.4g} {:.4g})",
                centre[0], centre[1], centre[2], std::sqrt(extent) / 2, colour[0], colour[1], colour[2], colour[3], object[12][0], object[12][1],
                object[12][2], object[12][3]);
            ++row.second;
        }
    }

    auto text = std::format("{} particle vertex shaders, {} draws, {} glows\n", known, taken.size(), seen.size());
    std::vector<std::pair<float, std::string>> rows;
    for (const auto& [key, row] : seen)
    {
        float distance{};
        const long place[3]{std::get<0>(key), std::get<1>(key), std::get<2>(key)};
        for (int axis = 0; axis < 3; ++axis) distance += (place[axis] / 10.0f - point[axis]) * (place[axis] / 10.0f - point[axis]);
        rows.emplace_back(distance, std::format("{} x{}\n", row.first, row.second));
    }
    std::ranges::sort(rows);
    for (const auto& row : rows) text += row.second;
    return text;
}

void setModels(const std::vector<scene_description::ModelInstance>& models, const std::vector<scene_description::CharacterInstance>& characters) noexcept
{
    try
    {
        std::vector<Placed> taken;
        for (const auto& each : models)
        {
            if (!each.hasBox) continue;
            Placed one{each.hash, each.transform, each.boxLow, each.boxHigh};
            float squared{};
            for (int axis = 0; axis < 3; ++axis)
            {
                const auto& m = each.transform;
                const float side = each.boxHigh[axis] - each.boxLow[axis];
                squared += side * side * (m[axis] * m[axis] + m[4 + axis] * m[4 + axis] + m[8 + axis] * m[8 + axis]);
            }
            one.size = std::sqrt(squared);
            if (one.size <= LargestLamp) taken.push_back(one);
        }
        // A skinned model comes without a box: one around its origin.
        for (const auto& each : characters)
            taken.push_back({each.hash, each.transform, {-CharacterReach, -CharacterReach, -CharacterReach}, {CharacterReach, CharacterReach, CharacterReach},
                CharacterReach * 3.4641f});

        const std::lock_guard lock(mutex);
        placed = std::move(taken);
        ++placedVersion;
    }
    catch (...)
    {
    }
}

void setGlowLights(const GlowLight& light) noexcept
{
    const std::lock_guard lock(mutex);
    glow = light;
    glowIntensity = light.intensity;
}

std::string glowLights()
{
    const std::lock_guard lock(mutex);
    auto text = std::format("{} glow lights, {} frames not read in time\n", glowCount.load(), unreadFrames);
    for (const auto& track : tracks)
    {
        text += std::format("({:.2f} {:.2f} {:.2f}) half width {:.2f}, model {:016x}, texture {:016x}, {} frames:", track.position[0], track.position[1],
            track.position[2], track.halfWidth, track.model, track.texture, track.alphas.size());
        // Runs of one value, so a blink reads as its lengths.
        for (std::size_t i = 0; i < track.alphas.size();)
        {
            auto end = i + 1;
            while (end < track.alphas.size() && std::abs(track.alphas[end] - track.alphas[i]) < 0.02f) ++end;
            text += std::format(" {:.2f}x{}", track.alphas[i], end - i);
            i = end;
        }

        // The nearest models, for a glow that sits on none or on the wrong one.
        std::vector<std::pair<float, const Placed*>> nearest;
        for (const auto& each : placed)
            if (const float away = distanceTo(each, {track.position[0], track.position[1], track.position[2]}); away < 1) nearest.emplace_back(away, &each);
        std::ranges::sort(nearest, [](const auto& a, const auto& b) { return std::pair(a.first, a.second->size) < std::pair(b.first, b.second->size); });
        text += " | near:";
        for (std::size_t i = 0; i < std::min<std::size_t>(nearest.size(), 4); ++i)
            text += std::format(" {:016x} at {:.2f} m, {:.2f} m across;", nearest[i].second->model, nearest[i].first, nearest[i].second->size);
        text += "\n";
    }
    return text;
}

std::vector<gi_renderer::LocalLight> takeGlowLights(ID3D11DeviceContext* immediate) noexcept
{
    std::vector<gi_renderer::LocalLight> lights;
    std::vector<float> alphas;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> sources; // Each light's model and texture
    try
    {
        const std::lock_guard lock(mutex);
        const auto [intensity, range] = glow;
        // The next to be written is the oldest.
        const UINT oldest = (writing + 1) % Slots;
        auto& slot = slots[oldest];
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (intensity > 0 && slot.buffer && !slot.quads.empty()
            && SUCCEEDED(immediate->Map(slot.buffer.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)))
        {
            // The game swaps a texture for a fuller one as its mips stream in, so names are asked for again now and then.
            if (++takes % NamesKept == 0) textureNames.clear();
            // One the game had not named yet is asked for again sooner.
            else if (takes % UnnamedKept == 0) std::erase_if(textureNames, [](const auto& each) { return !each.second; });
            std::vector<std::uintptr_t> unnamed;
            for (const auto& quad : slot.quads)
                for (const auto texture : quad.textures)
                    if (texture && !textureNames.contains(texture)) unnamed.push_back(texture);
            const auto names = engine_scene::texturePaths(unnamed);
            for (std::size_t i = 0; i < unnamed.size(); ++i) textureNames[unnamed[i]] = names[i];

            for (std::size_t q = 0; q < slot.quads.size(); ++q)
            {
                const auto* region = static_cast<const std::byte*>(mapped.pData) + q * Region;
                const auto& [stride, indexBytes, bound] = slot.quads[q];
                float object[13][4];
                std::memcpy(object, region, sizeof(object));

                float centre[3]{}, colour[4]{}, low[3]{1e30f, 1e30f, 1e30f}, high[3]{-1e30f, -1e30f, -1e30f};
                int used{};
                for (UINT i = 0; i < QuadIndices; ++i)
                {
                    std::uint32_t index{};
                    std::memcpy(&index, region + IndexAt + i * indexBytes, indexBytes);
                    if (index >= QuadIndices) continue;

                    const auto* vertex = region + VertexAt + index * stride;
                    float position[4]{0, 0, 0, 1};
                    std::memcpy(position, vertex, 12);
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        float world{};
                        for (int k = 0; k < 4; ++k) world += object[4 + axis][k] * position[k];
                        centre[axis] += world;
                        low[axis] = std::min(low[axis], world);
                        high[axis] = std::max(high[axis], world);
                    }
                    for (int channel = 0; channel < 4; ++channel)
                    {
                        float value{};
                        if (stride == FloatColourStride) std::memcpy(&value, vertex + 12 + channel * 4, 4);
                        else value = std::to_integer<int>(vertex[12 + channel]) / 255.0f;
                        colour[channel] += value;
                    }
                    ++used;
                }
                if (used != QuadIndices) continue;
                for (auto& value : centre) value /= used;
                for (auto& value : colour) value /= used;

                // The warning lights' halo alone: pure red.
                if (!(colour[0] > 0.5f && colour[1] < 0.1f && colour[2] < 0.1f && colour[3] > 0.01f)) continue;

                const float halfWidth = std::hypot(high[0] - low[0], high[1] - low[1], high[2] - low[2]) / 2;
                const float strength = intensity * colour[0] * colour[3];
                const auto isHere = [&](const gi_renderer::LocalLight& other)
                {
                    return std::abs(other.position[0] - centre[0]) + std::abs(other.position[1] - centre[1])
                        + std::abs(other.position[2] - centre[2]) < 0.3f;
                };
                // Of a lamp's glows in one place the widest stays, whatever order they are drawn in.
                if (const auto here = std::ranges::find_if(lights, isHere); here != lights.end())
                {
                    if (here->glow.halfWidth >= halfWidth) continue;
                    const auto at = here - lights.begin();
                    lights.erase(here);
                    alphas.erase(alphas.begin() + at);
                    sources.erase(sources.begin() + at);
                }

                std::uint64_t texture{};
                for (const auto each : bound)
                    if (const auto name = textureNames.find(each); each && !texture && name != textureNames.end()) texture = name->second;
                const auto model = modelUnder({centre[0], centre[1], centre[2]});

                gi_renderer::LocalLight light{};
                light.position = {centre[0], centre[1], centre[2]};
                light.range = range;
                light.cosOuter = -2;
                light.color = {strength, strength * 0.02f, strength * 0.01f};
                light.leastDistance = 0.05f;
                light.maxFalloff = std::numeric_limits<float>::max(); // The shader caps every falloff at this
                // Its strength, reach and size are the shader's (GlowLook in gi_common.hlsli).
                light.glow = {halfWidth, colour[3], static_cast<std::uint32_t>(model), static_cast<std::uint32_t>(texture)};
                light.hasOwnRay = true;
                lights.push_back(light);
                alphas.push_back(colour[3]);
                sources.emplace_back(model, texture);
            }
            immediate->Unmap(slot.buffer.Get(), 0);

            for (auto& track : tracks) track.alphas.push_back(0);
            for (std::size_t i = 0; i < lights.size(); ++i)
            {
                const auto& at = lights[i].position;
                auto track = std::ranges::find_if(tracks, [&](const Track& each)
                    { return std::hypot(each.position[0] - at[0], each.position[1] - at[1], each.position[2] - at[2]) < 0.3f; });
                if (track == tracks.end())
                {
                    if (tracks.size() >= 64) continue;
                    tracks.push_back({{at[0], at[1], at[2]}, 0, 0, 0, {0}});
                    track = std::prev(tracks.end());
                }
                track->alphas.back() = alphas[i];
                track->halfWidth = lights[i].glow.halfWidth;
                std::tie(track->model, track->texture) = sources[i];
            }
            for (auto& track : tracks)
                if (track.alphas.size() > MostHistory) track.alphas.erase(track.alphas.begin());
        }
        else if (!slot.quads.empty()) ++unreadFrames;

        slot.quads.clear();
        writing = oldest;
    }
    catch (...)
    {
    }

    glowCount = lights.size();
    return lights;
}
}
