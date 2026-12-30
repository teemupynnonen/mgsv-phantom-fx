// The strands in the hair cards' place; render.hpp describes it.
#include "features/strand_hair/render.hpp"

#include "d3d11_helpers.hpp"
#include "features/strand_hair/strand_hair_shaders.hpp"
#include "game_shaders.hpp"
#include "log.hpp"
#include "passes/relief_target.hpp"
#include "phantom_fx_settings.hpp"
#include "ui_redirect.hpp"

#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <utility>

namespace phantom_fx::strand_hair::render
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr UINT ConstantsSlot = 8; // The game's end at b7
constexpr UINT Views = 3;
// The points' age past which the simulation has stopped (ray tracing off, the character gone).
constexpr std::uint64_t StaleMilliseconds = 500;

// strands_vs.hlsl's.
struct Position
{
    Vec3 now, last;
};

struct Point
{
    std::uint32_t color, shape, normal, uv;
};

struct Constants
{
    std::uint32_t headSlot;
    float widestRadius, tipShare, leastShare;
    Vec3 headCentre;
    float hairsPerStrand;
    Vec3 volumeLeast;
    float volumeCell;
    std::array<std::uint32_t, 3> volumeSize;
    std::uint32_t pointCount, pieces;
    std::array<std::uint32_t, 3> unused;
};
static_assert(sizeof(Position) == 24 && sizeof(Point) == 16 && sizeof(Constants) == 80);

// How dense the hair is about the head (shaders/strands_density.cs.hlsl).
struct Density
{
    ComPtr<ID3D11ComputeShader> add, smooth;
    ComPtr<ID3D11UnorderedAccessView> sumsAccess, fromViewAccess, access;
    ComPtr<ID3D11ShaderResourceView> sums, fromView, view;
};

struct Hair
{
    std::vector<Card> cards;
    std::size_t drawing{}; // The card whose draws draw the strands
    std::array<UINT, 3> vertices{}; // To draw far, midway and near
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> gBuffer, velocity;
    std::array<ComPtr<ID3D11Buffer>, 3> constants; // As the vertices
    ComPtr<ID3D11Buffer> positions;
    std::array<ComPtr<ID3D11ShaderResourceView>, Views> views;
    std::array<std::uint32_t, 3> volumeSize{};
    std::uint32_t pointCount{};
    Density density;
};

std::mutex mutex;
std::shared_ptr<const Hair> current;
std::vector<Position> uploaded; // The render thread's, as isMoving
bool isMoving{};
std::atomic<std::uint64_t> pointsAt{};
std::atomic<bool> showsStrands{true};
std::atomic<std::size_t> nearness{};
std::atomic<ID3D11Buffer*> cardIndices{}; // The model's index buffer, as the cards' draws bind it: only compared
std::atomic<std::uint32_t> gBufferDraws{}, velocityDraws{}, cardsHidden{};

std::mutex recordMutex;
DrawTarget record; // shaders/strand_record.hlsli
std::atomic<std::uint64_t> presents{}, recordedAt{~0ull};

constexpr float WidestRadius = 0.0005f; // Metres, of a strand's eight bits
constexpr std::array<std::uint32_t, 3> PiecesAt{1, 2, 3}; // Of a segment, far, midway and near: its corners show only near
constexpr float VolumeCell = 0.004f, VolumeMargin = 0.08f; // Metres; the margin is for hair that swings

// The G-buffer with the strands' record as its fourth target, until this goes out of scope.
class WithRecord
{
public:
    explicit WithRecord(ID3D11DeviceContext* drawing) : context(drawing)
    {
        ID3D11DepthStencilView* bound{};
        context->OMGetRenderTargets(3, targets.data(), &bound);
        depth.Attach(bound);
        for (std::size_t i = 0; i < held.size(); ++i) held[i].Attach(targets[i]);
        if (!viewportFillsTarget(context) || !isGBuffer(3, targets.data(), bound) || !relief_target::writesWhole(context)) return;

        ComPtr<ID3D11Device> device;
        context->GetDevice(device.GetAddressOf());
        const auto [width, height] = sizeOf(targets[0]);
        std::lock_guard lock(recordMutex);
        const auto* was = record.texture.Get();
        ensureDrawTarget(device.Get(), record, width, height, DXGI_FORMAT_R32G32B32A32_UINT, "Creating the strands' record");
        if (record.texture.Get() != was)
        {
            constexpr float none[4]{};
            context->ClearRenderTargetView(record.target.Get(), none);
        }
        target = record.target;
        targets[3] = target.Get();
        context->OMSetRenderTargets(4, targets.data(), bound);
        recordedAt.store(presents.load(std::memory_order_relaxed), std::memory_order_relaxed);
    }

    ~WithRecord()
    {
        if (target) context->OMSetRenderTargets(3, targets.data(), depth.Get());
    }

    WithRecord(const WithRecord&) = delete;
    WithRecord& operator=(const WithRecord&) = delete;

    explicit operator bool() const { return target != nullptr; }

private:
    ID3D11DeviceContext* context;
    std::array<ID3D11RenderTargetView*, 4> targets{};
    std::array<ComPtr<ID3D11RenderTargetView>, 3> held;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depth;
};

std::uint32_t byteOf(float value)
{
    return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255));
}

template<class Element>
ComPtr<ID3D11ShaderResourceView> structured(ID3D11Device* device, const std::vector<Element>& elements, ComPtr<ID3D11Buffer>* kept = nullptr)
{
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>(elements.size() * sizeof(Element));
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(Element);
    const D3D11_SUBRESOURCE_DATA data{.pSysMem = elements.data()};
    ComPtr<ID3D11Buffer> buffer;
    check(device->CreateBuffer(&desc, &data, buffer.GetAddressOf()), "Creating a hair strand buffer");
    ComPtr<ID3D11ShaderResourceView> view;
    check(device->CreateShaderResourceView(buffer.Get(), nullptr, view.GetAddressOf()), "Viewing a hair strand buffer");
    if (kept) *kept = buffer;
    return view;
}

Density densityOf(ID3D11Device* device, const std::array<std::uint32_t, 3>& size)
{
    Density density;
    density.add = computeShader(device, shaders::Density, "Creating the strands' density shader");
    density.smooth = computeShader(device, shaders::DensitySmooth, "Creating the strands' density smoothing");
    const auto volume = [&](DXGI_FORMAT format, ComPtr<ID3D11UnorderedAccessView>& access, ComPtr<ID3D11ShaderResourceView>& view) {
        const D3D11_TEXTURE3D_DESC desc{.Width = size[0], .Height = size[1], .Depth = size[2], .MipLevels = 1, .Format = format,
            .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS};
        ComPtr<ID3D11Texture3D> texture;
        check(device->CreateTexture3D(&desc, nullptr, texture.GetAddressOf()), "Creating the strands' density");
        check(device->CreateUnorderedAccessView(texture.Get(), nullptr, access.GetAddressOf()), "Writing the strands' density");
        check(device->CreateShaderResourceView(texture.Get(), nullptr, view.GetAddressOf()), "Viewing the strands' density");
    };
    volume(DXGI_FORMAT_R32_UINT, density.sumsAccess, density.sums);
    volume(DXGI_FORMAT_R16_FLOAT, density.access, density.view);

    constexpr UINT Row = 4 * sizeof(float);
    const D3D11_BUFFER_DESC desc{.ByteWidth = 3 * Row, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS,
        .MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, .StructureByteStride = Row};
    ComPtr<ID3D11Buffer> buffer;
    check(device->CreateBuffer(&desc, nullptr, buffer.GetAddressOf()), "Creating the way into the strands' density");
    check(device->CreateUnorderedAccessView(buffer.Get(), nullptr, density.fromViewAccess.GetAddressOf()), "Writing the way into the strands' density");
    check(device->CreateShaderResourceView(buffer.Get(), nullptr, density.fromView.GetAddressOf()), "Viewing the way into the strands' density");
    return density;
}

// Works out the density where the hair hangs now, with the constants of the head's draw bound to `context`.
void measure(ID3D11DeviceContext* context, const Hair& hair)
{
    constexpr UINT ObjectSlot = 5, BonesSlot = 6, Inputs = 2, Outputs = 2;
    constexpr std::array ConstantSlots{ObjectSlot, BonesSlot, ConstantsSlot};
    ComPtr<ID3D11ComputeShader> gameShader;
    std::array<ComPtr<ID3D11Buffer>, ConstantSlots.size()> gameConstants;
    std::array<ID3D11ShaderResourceView*, Inputs> gameInputs{};
    std::array<ID3D11UnorderedAccessView*, Outputs> gameOutputs{};
    context->CSGetShader(gameShader.GetAddressOf(), nullptr, nullptr);
    context->CSGetShaderResources(0, Inputs, gameInputs.data());
    context->CSGetUnorderedAccessViews(0, Outputs, gameOutputs.data());
    for (std::size_t i = 0; i < ConstantSlots.size(); ++i)
    {
        context->CSGetConstantBuffers(ConstantSlots[i], 1, gameConstants[i].GetAddressOf());
        ComPtr<ID3D11Buffer> drawing;
        context->VSGetConstantBuffers(ConstantSlots[i], 1, drawing.GetAddressOf());
        context->CSSetConstantBuffers(ConstantSlots[i], 1, drawing.GetAddressOf());
    }

    const Density& density = hair.density;
    constexpr UINT none[4]{};
    context->ClearUnorderedAccessViewUint(density.sumsAccess.Get(), none);
    std::array<ID3D11ShaderResourceView*, Inputs> inputs{hair.views[0].Get(), hair.views[1].Get()};
    std::array<ID3D11UnorderedAccessView*, Outputs> outputs{density.sumsAccess.Get(), density.fromViewAccess.Get()};
    context->CSSetShader(density.add.Get(), nullptr, 0);
    context->CSSetShaderResources(0, Inputs, inputs.data());
    context->CSSetUnorderedAccessViews(0, Outputs, outputs.data(), nullptr);
    context->Dispatch((hair.pointCount + 63) / 64, 1, 1);

    outputs = {density.access.Get(), nullptr};
    inputs = {density.sums.Get(), nullptr};
    context->CSSetUnorderedAccessViews(0, Outputs, outputs.data(), nullptr);
    context->CSSetShaderResources(0, Inputs, inputs.data());
    context->CSSetShader(density.smooth.Get(), nullptr, 0);
    context->Dispatch((hair.volumeSize[0] + 3) / 4, (hair.volumeSize[1] + 3) / 4, (hair.volumeSize[2] + 3) / 4);

    context->CSSetUnorderedAccessViews(0, Outputs, gameOutputs.data(), nullptr);
    context->CSSetShaderResources(0, Inputs, gameInputs.data());
    context->CSSetShader(gameShader.Get(), nullptr, 0);
    for (std::size_t i = 0; i < ConstantSlots.size(); ++i) context->CSSetConstantBuffers(ConstantSlots[i], 1, gameConstants[i].GetAddressOf());
    for (auto* view : gameInputs)
        if (view) view->Release();
    for (auto* view : gameOutputs)
        if (view) view->Release();
}
}

void setHair(ID3D11Device* device, const Groom& groom, const Shading& shading, std::vector<Card> cards)
{
    const auto drawing = std::ranges::find_if(cards, [](const Card& card) { return card.headSlot >= 0; });
    if (drawing == cards.end()) throw std::runtime_error("no hair card is skinned to the head");

    auto hair = std::make_shared<Hair>();
    hair->drawing = static_cast<std::size_t>(drawing - cards.begin());

    if (groom.points.size() >= 1u << 24) throw std::runtime_error("the groom has too many points");

    std::vector<Point> points(groom.points.size());
    std::vector<std::uint32_t> segments;
    std::vector<Position> positions;
    positions.reserve(groom.points.size());
    for (const Vec3& p : groom.points) positions.push_back({p, p});
    Constants constants{.headSlot = static_cast<std::uint32_t>(drawing->headSlot), .widestRadius = WidestRadius, .tipShare = 0.35f, .leastShare = 0.55f};
    // The middle of the hair's extent, however much denser the beard is.
    for (int axis = 0; axis < 3; ++axis)
    {
        const auto [least, most] = std::ranges::minmax(groom.points | std::views::transform([axis](const Vec3& p) { return p[axis]; }));
        constants.headCentre[axis] = (least + most) / 2;
        constants.volumeLeast[axis] = least - VolumeMargin;
        constants.volumeSize[axis] = static_cast<std::uint32_t>((most - least + 2 * VolumeMargin) / VolumeCell) + 1;
    }
    constants.hairsPerStrand = static_cast<float>(std::ranges::max(groom.strands, {}, &Strand::drawnHairs).drawnHairs);
    constants.volumeCell = VolumeCell;
    constants.pointCount = static_cast<std::uint32_t>(groom.points.size());
    const auto looks = looksOf(groom);
    for (std::size_t s = 0; s < groom.strands.size(); ++s)
    {
        const Strand& strand = groom.strands[s];
        if (strand.pointCount < 2 || std::size_t{strand.firstPoint} + strand.pointCount > points.size()) continue;

        // A hash of the strand's number: its place in the thinning, and how light it is among the others.
        const std::uint32_t mixed = (static_cast<std::uint32_t>(s) + 1) * 2654435761u;
        // Head hair's strands differ, or in even light they run together into one mass.
        const float chance = static_cast<float>((mixed >> 8) & 0xFF) / 255;
        const float shade = strand.drawnHairs > 1 ? 0.8f + 0.6f * chance : 0.97f + 0.06f * chance;
        const std::uint32_t radius = byteOf(strand.radius / WidestRadius) << 18;
        for (std::uint32_t i = 0; i < strand.pointCount; ++i)
        {
            const std::uint32_t index = strand.firstPoint + i;
            const bool isLast = i + 1 == strand.pointCount;
            std::uint32_t color = mixed & 0xFF000000u;
            for (int c = 0; c < 3; ++c) color |= byteOf(looks[index].color[c] * shade) << (8 * c);
            Vec3 normal{};
            float open = 1;
            if (index < shading.normals.size())
            {
                normal = shading.normals[index];
                open = shading.openness[index];
            }
            else if (looks[index].normal != Vec3{}) normal = looks[index].normal;
            else
            {
                for (int axis = 0; axis < 3; ++axis) normal[axis] = groom.points[index][axis] - constants.headCentre[axis];
                const float length = std::hypot(normal[0], normal[1], normal[2]);
                for (float& part : normal) part /= std::max(length, 1e-6f);
            }
            std::uint32_t facing = byteOf(open) << 24;
            for (int axis = 0; axis < 3; ++axis) facing |= byteOf(normal[axis] * 0.5f + 0.5f) << (8 * axis);
            const Vec2& uv = looks[index].uv;
            const auto placeOf = [](float value) { return std::min(65534u, static_cast<std::uint32_t>((value - std::floor(value)) * 65535)); };
            const std::uint32_t place = uv[0] < 0 && uv[1] < 0 ? ~0u : placeOf(uv[0]) | placeOf(uv[1]) << 16;
            points[index] = {color, i * 65535 / (strand.pointCount - 1) | (i == 0 ? 0x10000u : 0u) | (isLast ? 0x20000u : 0u) | radius | (strand.drawnHairs > 1 ? 1u << 26 : 0u) | mixed >> 3 << 27, facing, place};
        }
    }
    // Every strand's first hair, then every second one: a shorter draw has fewer hairs, not fewer strands.
    constexpr std::array<std::uint32_t, 3> HairsAt{1, 3, 6};
    for (std::uint32_t hairNumber = 0, step = 0; step < HairsAt.size(); ++step)
    {
        for (; hairNumber < HairsAt[step]; ++hairNumber)
            for (const Strand& strand : groom.strands)
                for (std::uint32_t i = 0; hairNumber < strand.drawnHairs && i + 1 < strand.pointCount; ++i)
                    segments.push_back((strand.firstPoint + i) | hairNumber << 24);
        hair->vertices[step] = static_cast<UINT>(segments.size() * 6 * PiecesAt[step]);
    }
    if (segments.empty()) throw std::runtime_error("the groom has no strands");

    hair->cards = std::move(cards);
    hair->vertex = vertexShader(device, shaders::Vertex, "Creating the strands' vertex shader");
    hair->gBuffer = pixelShader(device, shaders::GBuffer, "Creating the strands' G-buffer shader");
    hair->velocity = pixelShader(device, shaders::Velocity, "Creating the strands' velocity shader");
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(constants);
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const D3D11_SUBRESOURCE_DATA data{.pSysMem = &constants};
    for (std::size_t i = 0; i < PiecesAt.size(); ++i)
    {
        constants.pieces = PiecesAt[i];
        check(device->CreateBuffer(&desc, &data, hair->constants[i].GetAddressOf()), "Creating the strands' constants");
    }
    hair->views = {structured(device, positions, &hair->positions), structured(device, points), structured(device, segments)};
    hair->volumeSize = constants.volumeSize;
    hair->pointCount = constants.pointCount;
    hair->density = densityOf(device, constants.volumeSize);

    uploaded = std::move(positions);
    std::lock_guard lock(mutex);
    current = std::move(hair);
}

void setPoints(ID3D11DeviceContext* immediate, std::span<const Vec3> points)
{
    std::shared_ptr<const Hair> hair;
    {
        std::lock_guard lock(mutex);
        hair = current;
    }
    if (!hair || points.size() != uploaded.size()) return;

    for (std::size_t i = 0; i < points.size(); ++i) uploaded[i] = {points[i], uploaded[i].now};
    immediate->UpdateSubresource(hair->positions.Get(), 0, nullptr, uploaded.data(), 0, 0);
    pointsAt.store(GetTickCount64(), std::memory_order_relaxed);
    isMoving = true;
}

void keepPoints(ID3D11DeviceContext* immediate)
{
    if (!std::exchange(isMoving, false)) return;

    std::vector<Vec3> points(uploaded.size());
    std::ranges::transform(uploaded, points.begin(), &Position::now);
    setPoints(immediate, points);
    isMoving = false;
}

bool draw(ID3D11DeviceContext* context, const ui_redirect::DrawCall& call, game_shaders::DrawnShader& shader) noexcept
{
    if (!call.indexed || call.instances != 1 || !showsStrands.load(std::memory_order_relaxed)
        || GetTickCount64() - pointsAt.load(std::memory_order_relaxed) > StaleMilliseconds)
        return false;

    try
    {
        std::shared_ptr<const Hair> hair;
        {
            std::lock_guard lock(mutex);
            hair = current;
        }
        if (!hair) return false;

        const auto card = std::ranges::find_if(hair->cards, [&](const Card& c) { return c.firstIndex == call.first && c.indexCount == call.count; });
        if (card == hair->cards.end()) return false;

        ComPtr<ID3D11Buffer> indices;
        DXGI_FORMAT indexFormat{};
        UINT indexOffset{};
        context->IAGetIndexBuffer(indices.GetAddressOf(), &indexFormat, &indexOffset);
        // Any shader may draw it, so its index range alone could be another model's.
        if (card->isSolid)
        {
            if (!indices || indices.Get() != cardIndices.load(std::memory_order_relaxed)) return false;

            if (card->keptIndices) context->DrawIndexed(card->keptIndices, call.first, call.vertexOffset);
            return true;
        }

        const auto name = game_shaders::pixelShaderNameOf(shader.object());
        const bool isLitDraw = name.starts_with("fox3ddf_hair"), isVelocity = name.starts_with("GBufferMaskedVelocity");
        if (!isLitDraw && !isVelocity) return false;
        cardIndices.store(indices.Get(), std::memory_order_relaxed);

        if (static_cast<std::size_t>(card - hair->cards.begin()) != hair->drawing)
        {
            ++cardsHidden;
            return true;
        }

        ComPtr<ID3D11VertexShader> gameVertex;
        ComPtr<ID3D11PixelShader> gamePixel;
        ComPtr<ID3D11InputLayout> gameLayout;
        ComPtr<ID3D11Buffer> gameConstants;
        D3D11_PRIMITIVE_TOPOLOGY gameTopology{};
        std::array<ID3D11ShaderResourceView*, Views> gameViews{}, views{};
        context->VSGetShader(gameVertex.GetAddressOf(), nullptr, nullptr);
        context->PSGetShader(gamePixel.GetAddressOf(), nullptr, nullptr);
        context->IAGetInputLayout(gameLayout.GetAddressOf());
        context->IAGetPrimitiveTopology(&gameTopology);
        context->VSGetConstantBuffers(ConstantsSlot, 1, gameConstants.GetAddressOf());
        context->VSGetShaderResources(0, Views, gameViews.data());
        std::ranges::transform(hair->views, views.begin(), [](const auto& view) { return view.Get(); });

        context->VSSetShader(hair->vertex.Get(), nullptr, 0);
        context->PSSetShader(isVelocity ? hair->velocity.Get() : hair->gBuffer.Get(), nullptr, 0);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const std::size_t detail = nearness.load(std::memory_order_relaxed);
        context->VSSetConstantBuffers(ConstantsSlot, 1, hair->constants[detail].GetAddressOf());
        context->VSSetShaderResources(0, Views, views.data());
        {
            std::optional<WithRecord> recording;
            if (isLitDraw && recording.emplace(context)) measure(context, *hair);
            context->Draw(hair->vertices[detail], 0);
        }

        context->VSSetShaderResources(0, Views, gameViews.data());
        context->VSSetConstantBuffers(ConstantsSlot, 1, gameConstants.GetAddressOf());
        context->IASetPrimitiveTopology(gameTopology);
        context->IASetInputLayout(gameLayout.Get());
        context->PSSetShader(gamePixel.Get(), nullptr, 0);
        context->VSSetShader(gameVertex.Get(), nullptr, 0);
        for (auto* view : gameViews)
            if (view) view->Release();
        ++(isVelocity ? velocityDraws : gBufferDraws);
        return true;
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Strand hair: the game draws its cards: ") + error.what());
        return false;
    }
}

Drawn drawn(std::uint32_t width, std::uint32_t height) noexcept
{
    if (presents.load(std::memory_order_relaxed) - recordedAt.load(std::memory_order_relaxed) > 1) return {};

    std::shared_ptr<const Hair> hair;
    {
        std::lock_guard lock(mutex);
        hair = current;
    }
    std::lock_guard lock(recordMutex);
    if (!hair || record.width != width || record.height != height) return {};
    return {record.view, hair->density.view, hair->density.fromView};
}

void present() noexcept
{
    presents.fetch_add(1, std::memory_order_relaxed);
}

void setDistance(float metres) noexcept
{
    nearness = metres < 1.5f ? 2 : metres < 4 ? 1 : 0;
}

void configure(const Configuration& configuration) noexcept
{
    show(configuration.settings.strandHair.on && configuration.areEnhancementsOn);
}

void show(bool strands) noexcept
{
    showsStrands = strands;
}

std::string takeReport()
{
    return std::format("strands {}, drawn {} times into the G-buffer and {} into the motion vectors, {} card draws hidden",
        showsStrands ? "on" : "off", gBufferDraws.exchange(0), velocityDraws.exchange(0), cardsHidden.exchange(0));
}

void detach() noexcept
{
    {
        std::lock_guard lock(recordMutex);
        record = {};
        recordedAt = ~0ull;
    }
    std::lock_guard lock(mutex);
    current.reset();
}
}
