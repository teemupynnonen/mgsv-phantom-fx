// The strands in the hair cards' place; render.hpp describes it.
#include "features/strand_hair/render.hpp"

#include "d3d11_helpers.hpp"
#include "features/strand_hair/stations.hpp"
#include "features/strand_hair/strand_hair_shaders.hpp"
#include "game_shaders.hpp"
#include "log.hpp"
#include "passes/relief_target.hpp"
#include "performance.hpp"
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
#include <ranges>
#include <utility>

namespace phantom_fx::strand_hair::render
{
namespace
{
using Microsoft::WRL::ComPtr;

constexpr UINT ConstantsSlot = 8; // The game's end at b7
constexpr UINT Views = 4; // The points, now and last, and their density
// The points' age past which the simulation has stopped (ray tracing off, the character gone).
constexpr std::uint64_t StaleMilliseconds = 500;

// strands_vs.hlsl's.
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
    std::uint32_t pointCount;
    float soft, leastWidth, wet, padding;
};
static_assert(sizeof(Point) == 16 && sizeof(Constants) == 80);

struct SoftenConstants
{
    std::uint32_t size[2];
    float blend;
    std::uint32_t hasFine;
};

// How dense the hair is about the head (shaders/strands_density.cs.hlsl).
struct Density
{
    ComPtr<ID3D11ComputeShader> add, smooth;
    ComPtr<ID3D11UnorderedAccessView> sumsAccess, fromViewAccess, access;
    ComPtr<ID3D11ShaderResourceView> sums, fromView, view;
};

struct IndexRange
{
    UINT first{}, count{};
};

struct Hair
{
    std::vector<Card> cards;
    std::size_t drawing{}; // The card whose draws draw the strands
    std::array<IndexRange, 4> ribbons; // To draw far, midway, near and close up
    ComPtr<ID3D11Buffer> corners;
    ComPtr<ID3D11VertexShader> vertex, motionVertex;
    ComPtr<ID3D11PixelShader> gBuffer, fine, velocity;
    ComPtr<ID3D11SamplerState> linearClamp;
    std::array<std::array<ComPtr<ID3D11Buffer>, 2>, 2> constants; // By soft light, then by the fine draw
    std::array<std::array<Constants, 2>, 2> constantValues;
    ComPtr<ID3D11Buffer> positions, lastPositions;
    ComPtr<ID3D11ShaderResourceView> softPoints; // The points with the colours soft light takes
    std::array<ComPtr<ID3D11ShaderResourceView>, Views> views;
    std::array<std::uint32_t, 3> volumeSize{};
    std::uint32_t pointCount{};
    Density density;
};

std::mutex mutex;
std::shared_ptr<const Hair> current;
bool isMoving{}; // The render thread's
float drawnWetness{}; // With mutex
std::atomic<std::uint64_t> pointsAt{};
std::atomic<bool> showsStrands{true};
std::atomic<std::size_t> nearness{};
constexpr float RainsWetness = -1;
std::atomic<float> triedWetness{RainsWetness};
std::atomic<ID3D11Buffer*> cardIndices{}; // The model's index buffer, as the cards' draws bind it: only compared
std::atomic<std::uint32_t> gBufferDraws{}, velocityDraws{}, cardsHidden{};

std::mutex recordMutex;
DrawTarget record; // shaders/strand_record.hlsli
std::atomic<std::uint64_t> presents{}, recordedAt{~0ull};

// The strands at several samples a pixel (shaders/strands_fine_ps.hlsl), with recordMutex.
struct FineTarget
{
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depthTarget;
    ComPtr<ID3D11ShaderResourceView> color, depth;
    UINT width{}, height{};
};
FineTarget fineTarget;
std::atomic<std::uint64_t> fineAt{~0ull}, softenedAt{~0ull};
std::atomic<bool> hasSoftLight{}, hasSoftStrands{}, isSeeThrough{};

// The render thread's.
struct Softening
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11Buffer> constants;
    ComputeTexture image, share;
};
Softening softening;
// Far, midway, near and close up: far off a pixel already holds many hairs, and blending smears them.
constexpr std::array SoftBlendAt{0.15f, 0.3f, 0.5f, 0.6f};
constexpr float FineBlendShare = 0.5f; // Of it, where the fine strands soften the hair already
constexpr float SoftLight = 0.35f; // Of shading the locks alone, which looked painted
constexpr float FineWidth = 0.45f; // Of the G-buffer's least width: two of the four samples

constexpr float WidestRadius = 0.0005f; // Metres, of a strand's eight bits
// Far, midway, near and close up: how many hairs are drawn to a strand, and how far off its curve a ribbon may run, in metres.
constexpr std::array<std::uint32_t, 4> HairsAt{1, 3, 4, 6};
constexpr std::uint32_t FirstCloseHair = 6; // As in strands_vs.hlsl: these numbers keep close to their strand
constexpr std::array ToleranceAt{0.0008f, 0.0003f, 0.00015f, 0.00008f};
constexpr std::array WidestPixelAt{0.0032f, 0.0012f, 0.0005f}; // Each is drawn down to that, in metres at the head
constexpr std::uint32_t CutStrip = ~0u;
// Of the strands, however far the hair is; shaders/strands_vs.hlsl thins them so near by.
constexpr float LeastShare = 0.55f, LeastBeardShare = 0.4f;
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
        ensureDrawTarget(device.Get(), record, width, height, DXGI_FORMAT_R32G32B32A32_UINT, "Creating the strands' record");
        // Each frame's first draw: what an earlier one left would lend its motion to what is there now.
        const std::uint64_t now = presents.load(std::memory_order_relaxed);
        isFirst = recordedAt.exchange(now, std::memory_order_relaxed) != now;
        if (isFirst)
        {
            constexpr float none[4]{};
            context->ClearRenderTargetView(record.target.Get(), none);
        }
        target = record.target;
        targets[3] = target.Get();
        context->OMSetRenderTargets(4, targets.data(), bound);
    }

    ~WithRecord()
    {
        if (target) context->OMSetRenderTargets(3, targets.data(), depth.Get());
    }

    WithRecord(const WithRecord&) = delete;
    WithRecord& operator=(const WithRecord&) = delete;

    explicit operator bool() const { return target != nullptr; }
    bool isFirstOfFrame() const { return isFirst; }

private:
    ID3D11DeviceContext* context;
    std::array<ID3D11RenderTargetView*, 4> targets{};
    std::array<ComPtr<ID3D11RenderTargetView>, 3> held;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11DepthStencilView> depth;
    bool isFirst{};
};

bool isRecent(const std::atomic<std::uint64_t>& at)
{
    return presents.load(std::memory_order_relaxed) - at.load(std::memory_order_relaxed) <= 2;
}

// Binds the fine target at the G-buffer's size, emptied by a frame's first draw.
void bindFine(ID3D11DeviceContext* context, bool isFirst)
{
    std::lock_guard lock(recordMutex);
    if (fineTarget.width != record.width || fineTarget.height != record.height)
    {
        ComPtr<ID3D11Device> device;
        context->GetDevice(device.GetAddressOf());
        constexpr const char* What = "Creating the fine strands' target";
        FineTarget made{.width = record.width, .height = record.height};
        D3D11_TEXTURE2D_DESC desc{.Width = made.width, .Height = made.height, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
            .SampleDesc = {.Count = 4}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET};
        ComPtr<ID3D11Texture2D> texture;
        check(device->CreateTexture2D(&desc, nullptr, texture.GetAddressOf()), What);
        check(device->CreateRenderTargetView(texture.Get(), nullptr, made.target.GetAddressOf()), What);
        check(device->CreateShaderResourceView(texture.Get(), nullptr, made.color.GetAddressOf()), What);
        desc.Format = DXGI_FORMAT_R32_TYPELESS;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DEPTH_STENCIL;
        check(device->CreateTexture2D(&desc, nullptr, texture.ReleaseAndGetAddressOf()), What);
        const D3D11_DEPTH_STENCIL_VIEW_DESC target{.Format = DXGI_FORMAT_D32_FLOAT, .ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS};
        check(device->CreateDepthStencilView(texture.Get(), &target, made.depthTarget.GetAddressOf()), What);
        const D3D11_SHADER_RESOURCE_VIEW_DESC view{.Format = DXGI_FORMAT_R32_FLOAT, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS};
        check(device->CreateShaderResourceView(texture.Get(), &view, made.depth.GetAddressOf()), What);
        fineTarget = std::move(made);
        isFirst = true;
    }
    if (isFirst)
    {
        constexpr float none[4]{};
        context->ClearRenderTargetView(fineTarget.target.Get(), none);
        context->ClearDepthStencilView(fineTarget.depthTarget.Get(), D3D11_CLEAR_DEPTH, 0, 0); // The game's depth is 1 near
    }
    fineAt.store(presents.load(std::memory_order_relaxed), std::memory_order_relaxed);
    context->OMSetRenderTargets(1, fineTarget.target.GetAddressOf(), fineTarget.depthTarget.Get());
}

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

// Whether strands_vs.hlsl keeps a hair at its least share: its Hashed's fourth number, or a beard hair's place.
bool isKeptFar(const Point& root, std::uint32_t hairNumber)
{
    if (!(root.shape & 1u << 26)) return static_cast<float>(root.color >> 24) / 255 <= LeastBeardShare;

    std::uint32_t hash = (((root.color >> 24) | (root.shape >> 27 << 8)) * 8 + hairNumber) * 214013u + 2531011u;
    hash ^= hash >> 16;
    hash *= 2246822519u;
    hash ^= hash >> 13;
    return static_cast<float>(hash & 0xFFFF) / 65535 <= LeastShare;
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

    std::vector<Point> points(groom.points.size()), softPoints;
    Constants constants{.headSlot = static_cast<std::uint32_t>(drawing->headSlot), .widestRadius = WidestRadius, .tipShare = 0.35f, .leastShare = LeastShare};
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
        const auto places = placesAlong(std::span(groom.points).subspan(strand.firstPoint, strand.pointCount));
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
            points[index] = {color, static_cast<std::uint32_t>(std::lround(std::clamp(places[i], 0.0f, 1.0f) * 65535)) | (i == 0 ? 0x10000u : 0u) | (isLast ? 0x20000u : 0u) | radius | (strand.drawnHairs > 1 ? 1u << 26 : 0u) | mixed >> 3 << 27, facing, place};
        }
    }
    // In soft light the hairs of a lock are nearly alike: the beard's, past the head hair's tones, keep their own.
    softPoints = points;
    for (std::size_t s = 0; s < groom.strands.size(); ++s)
    {
        const Strand& strand = groom.strands[s];
        for (std::size_t index = strand.firstPoint; strand.drawnHairs > 1 && index < std::min<std::size_t>(strand.firstPoint + strand.pointCount, shading.tones.size()); ++index)
        {
            std::uint32_t color = points[index].color & 0xFF000000u;
            for (int c = 0; c < 3; ++c)
            {
                const float own = static_cast<float>(points[index].color >> (8 * c) & 0xFF) / 255;
                const float shared = std::lerp(looks[index].color[c], shading.tones[index][c], 0.75f) * 1.1f;
                color |= byteOf(std::lerp(own, shared, SoftLight)) << (8 * c);
            }
            softPoints[index].color = color;
        }
    }
    std::vector<std::uint32_t> corners;
    for (std::size_t level = 0; level < HairsAt.size(); ++level)
    {
        const auto first = static_cast<UINT>(corners.size());
        for (const Strand& strand : groom.strands)
        {
            if (strand.pointCount < 2 || std::size_t{strand.firstPoint} + strand.pointCount > points.size()) continue;
            const auto stations = stationsOf(std::span(groom.points).subspan(strand.firstPoint, strand.pointCount), ToleranceAt[level]);
            const std::uint32_t firstHair = strand.isClose ? FirstCloseHair : 0;
            for (std::uint32_t hairNumber = firstHair; hairNumber < firstHair + std::min(strand.drawnHairs, HairsAt[level]); ++hairNumber)
            {
                // Near by it goes by how wide a pixel is, so the shader leaves them out.
                if (level < 2 && !isKeptFar(points[strand.firstPoint], hairNumber)) continue;

                for (const std::uint32_t station : stations)
                {
                    const std::uint32_t corner = (strand.firstPoint + station / StationsPerSegment) << 6 | station % StationsPerSegment << 4 | hairNumber << 1;
                    corners.push_back(corner | 1);
                    corners.push_back(corner);
                }
                corners.push_back(CutStrip);
            }
        }
        hair->ribbons[level] = {first, static_cast<UINT>(corners.size()) - first};
    }
    if (corners.empty()) throw std::runtime_error("the groom has no strands");
    log(std::format("Strand hair: {}, {}, {} and {} thousand ribbon corners far, midway, near and close up.", hair->ribbons[0].count / 1000, hair->ribbons[1].count / 1000,
        hair->ribbons[2].count / 1000, hair->ribbons[3].count / 1000));

    hair->cards = std::move(cards);
    hair->vertex = vertexShader(device, shaders::Vertex, "Creating the strands' vertex shader");
    hair->motionVertex = vertexShader(device, shaders::MotionVertex, "Creating the strands' motion vertex shader");
    hair->gBuffer = pixelShader(device, shaders::GBuffer, "Creating the strands' G-buffer shader");
    hair->fine = pixelShader(device, shaders::Fine, "Creating the fine strands' shader");
    hair->velocity = pixelShader(device, shaders::Velocity, "Creating the strands' velocity shader");
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(constants);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    const D3D11_SUBRESOURCE_DATA data{.pSysMem = &constants};
    for (const std::size_t soft : {0, 1})
        for (const std::size_t fine : {0, 1})
        {
            constants.soft = soft ? SoftLight : 0;
            constants.leastWidth = fine ? FineWidth : 1;
            hair->constantValues[soft][fine] = constants;
            check(device->CreateBuffer(&desc, &data, hair->constants[soft][fine].GetAddressOf()), "Creating the strands' constants");
        }
    const D3D11_SAMPLER_DESC sampling{.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP, .ComparisonFunc = D3D11_COMPARISON_NEVER, .MaxLOD = D3D11_FLOAT32_MAX};
    check(device->CreateSamplerState(&sampling, hair->linearClamp.GetAddressOf()), "Creating the strands' sampler");
    desc.ByteWidth = static_cast<UINT>(corners.size() * sizeof(corners[0]));
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
    const D3D11_SUBRESOURCE_DATA cornerData{.pSysMem = corners.data()};
    check(device->CreateBuffer(&desc, &cornerData, hair->corners.GetAddressOf()), "Creating the strands' ribbons");
    hair->views = {structured(device, groom.points, &hair->positions), structured(device, points), structured(device, groom.points, &hair->lastPositions), nullptr};
    hair->volumeSize = constants.volumeSize;
    hair->pointCount = constants.pointCount;
    hair->density = densityOf(device, constants.volumeSize);
    hair->views[3] = hair->density.view;
    hair->softPoints = structured(device, softPoints);

    std::lock_guard lock(mutex);
    current = std::move(hair);
    drawnWetness = 0;
}

void setWetness(ID3D11DeviceContext* immediate, float wetness) noexcept
{
    const float tried = triedWetness.load(std::memory_order_relaxed);
    const float wanted = std::round((tried >= 0 ? std::min(tried, 1.0f) : wetness) * 255) / 255;
    std::lock_guard lock(mutex);
    if (!current || wanted == drawnWetness) return;

    drawnWetness = wanted;
    for (const std::size_t soft : {0, 1})
        for (const std::size_t fine : {0, 1})
        {
            Constants constants = current->constantValues[soft][fine];
            constants.wet = wanted;
            immediate->UpdateSubresource(current->constants[soft][fine].Get(), 0, nullptr, &constants, 0, 0);
        }
}

void setPoints(ID3D11DeviceContext* immediate, std::span<const Vec3> points)
{
    std::shared_ptr<const Hair> hair;
    {
        std::lock_guard lock(mutex);
        hair = current;
    }
    if (!hair || points.size() != hair->pointCount) return;

    immediate->CopyResource(hair->lastPositions.Get(), hair->positions.Get());
    immediate->UpdateSubresource(hair->positions.Get(), 0, nullptr, points.data(), 0, 0);
    pointsAt.store(GetTickCount64(), std::memory_order_relaxed);
    isMoving = true;
}

void keepPoints(ID3D11DeviceContext* immediate)
{
    // Before any points came the cards are drawn still.
    if (pointsAt.load(std::memory_order_relaxed)) pointsAt.store(GetTickCount64(), std::memory_order_relaxed);
    if (!std::exchange(isMoving, false)) return;

    std::lock_guard lock(mutex);
    if (current) immediate->CopyResource(current->lastPositions.Get(), current->positions.Get());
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

        // The G-buffer's draw left the motion of what it drew.
        ComPtr<ID3D11ShaderResourceView> motion;
        if (isVelocity)
        {
            ComPtr<ID3D11RenderTargetView> target;
            context->OMGetRenderTargets(1, target.GetAddressOf(), nullptr);
            const auto [width, height] = sizeOf(target.Get());
            motion = drawn(width, height).record;
            if (!motion) return true;
        }

        ComPtr<ID3D11VertexShader> gameVertex;
        ComPtr<ID3D11PixelShader> gamePixel;
        ComPtr<ID3D11InputLayout> gameLayout;
        ComPtr<ID3D11Buffer> gameConstants;
        ComPtr<ID3D11ShaderResourceView> gameTexture;
        D3D11_PRIMITIVE_TOPOLOGY gameTopology{};
        std::array<ID3D11ShaderResourceView*, Views> gameViews{}, views{};
        context->VSGetShader(gameVertex.GetAddressOf(), nullptr, nullptr);
        context->PSGetShader(gamePixel.GetAddressOf(), nullptr, nullptr);
        context->IAGetInputLayout(gameLayout.GetAddressOf());
        context->IAGetPrimitiveTopology(&gameTopology);
        context->VSGetConstantBuffers(ConstantsSlot, 1, gameConstants.GetAddressOf());
        context->VSGetShaderResources(0, Views, gameViews.data());
        context->PSGetShaderResources(0, 1, gameTexture.GetAddressOf());
        std::ranges::transform(hair->views, views.begin(), [](const auto& view) { return view.Get(); });
        const bool isSoft = hasSoftLight.load(std::memory_order_relaxed);
        if (isSoft) views[1] = hair->softPoints.Get();

        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->VSSetConstantBuffers(ConstantsSlot, 1, hair->constants[isSoft][0].GetAddressOf());
        if (isVelocity)
        {
            const performance::Timed timed(context, performance::Pass::StrandVelocity);
            context->VSSetShader(hair->motionVertex.Get(), nullptr, 0);
            context->PSSetShader(hair->velocity.Get(), nullptr, 0);
            context->PSSetShaderResources(0, 1, motion.GetAddressOf());
            context->Draw(4, 0);
        }
        else
        {
            const WithRecord recording(context);
            if (recording)
            {
                const performance::Timed timed(context, performance::Pass::StrandDensity);
                measure(context, *hair);
            }
            performance::Timed timed(context, performance::Pass::StrandHair);
            ComPtr<ID3D11SamplerState> gameSampler;
            context->VSGetSamplers(0, 1, gameSampler.GetAddressOf());
            context->VSSetSamplers(0, 1, hair->linearClamp.GetAddressOf());
            context->VSSetShader(hair->vertex.Get(), nullptr, 0);
            context->PSSetShader(hair->gBuffer.Get(), nullptr, 0);
            context->VSSetShaderResources(0, Views, views.data());
            context->IASetIndexBuffer(hair->corners.Get(), DXGI_FORMAT_R32_UINT, 0);
            const auto& ribbons = hair->ribbons[nearness.load(std::memory_order_relaxed)];
            context->DrawIndexed(ribbons.count, ribbons.first, 0);
            // Only for an upscaler that takes them in (soften).
            if (recording && isSeeThrough.load(std::memory_order_relaxed) && isRecent(softenedAt))
            {
                // Without them the strands are drawn all the same, and the game's state is put back below.
                try
                {
                    timed.next(performance::Pass::StrandFine);
                    bindFine(context, recording.isFirstOfFrame());
                    context->VSSetConstantBuffers(ConstantsSlot, 1, hair->constants[isSoft][1].GetAddressOf());
                    context->PSSetShader(hair->fine.Get(), nullptr, 0);
                    context->DrawIndexed(ribbons.count, ribbons.first, 0);
                }
                catch (const std::exception& error)
                {
                    logOnce(std::string("Strand hair: drawn without the fine hairs: ") + error.what());
                }
            }
            context->VSSetSamplers(0, 1, gameSampler.GetAddressOf());
        }

        context->IASetIndexBuffer(indices.Get(), indexFormat, indexOffset);
        context->PSSetShaderResources(0, 1, gameTexture.GetAddressOf());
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

void setPixelWidth(float metres) noexcept
{
    nearness = static_cast<std::size_t>(std::ranges::count_if(WidestPixelAt, [metres](float widest) { return metres < widest; }));
}

void configure(const Configuration& configuration) noexcept
{
    const StrandHair& hair = configuration.settings.strandHair;
    show(hair.on && configuration.areEnhancementsOn);
    trySoftness({.hasSoftLight = hair.hasSoftLight && !configuration.effects.tracesScene(), .hasSoftStrands = hair.hasSoftStrands, .isSeeThrough = hair.isSeeThrough});
}

void trySoftness(const Softness& softness) noexcept
{
    hasSoftLight = softness.hasSoftLight;
    hasSoftStrands = softness.hasSoftStrands;
    isSeeThrough = softness.isSeeThrough;
}

void tryWetness(std::optional<float> wetness) noexcept
{
    triedWetness = wetness.value_or(RainsWetness);
}

Softened soften(ID3D11DeviceContext* immediate, ID3D11ShaderResourceView* scene, ID3D11ShaderResourceView* depth, std::uint32_t width, std::uint32_t height) noexcept
{
    const bool blends = hasSoftStrands.load(std::memory_order_relaxed), wantsFine = isSeeThrough.load(std::memory_order_relaxed);
    if (!showsStrands.load(std::memory_order_relaxed) || (!blends && !wantsFine)) return {};

    softenedAt.store(presents.load(std::memory_order_relaxed), std::memory_order_relaxed);
    const auto strands = drawn(width, height);
    if (!strands) return {};

    FineTarget fine;
    {
        std::lock_guard lock(recordMutex);
        if (wantsFine && fineTarget.width == width && fineTarget.height == height
            && fineAt.load(std::memory_order_relaxed) == recordedAt.load(std::memory_order_relaxed))
            fine = fineTarget;
    }
    if (!blends && !fine.color) return {};

    try
    {
        ComPtr<ID3D11Device> device;
        immediate->GetDevice(device.GetAddressOf());
        if (softening.device != device)
            softening = {.device = device, .shader = computeShader(device.Get(), shaders::Soften, "Creating the strands' softening shader"),
                .constants = makeConstantBuffer(device.Get(), sizeof(SoftenConstants), "Creating the strands' softening constants")};
        if (softening.image.width != width || softening.image.height != height)
        {
            // Both or neither: the image's size stands for the share's.
            auto image = makeComputeTexture(device.Get(), width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, "Creating the softened strands' image");
            softening.share = makeComputeTexture(device.Get(), width, height, DXGI_FORMAT_R8_UNORM, "Creating the softened strands' share");
            softening.image = std::move(image);
        }
        const float blend = blends ? SoftBlendAt[nearness.load(std::memory_order_relaxed)] * (fine.color ? FineBlendShare : 1) : 0;
        check(write(immediate, softening.constants.Get(), SoftenConstants{{width, height}, blend, fine.color != nullptr}), "Writing the strands' softening constants");

        const performance::Timed timed(immediate, performance::Pass::StrandSoften);
        const std::array<ID3D11ShaderResourceView*, 5> inputs{scene, depth, strands.record.Get(), fine.color.Get(), fine.depth.Get()}, noInputs{};
        const std::array<ID3D11UnorderedAccessView*, 2> outputs{softening.image.access.Get(), softening.share.access.Get()}, noOutputs{};
        immediate->CSSetShader(softening.shader.Get(), nullptr, 0);
        immediate->CSSetConstantBuffers(0, 1, softening.constants.GetAddressOf());
        immediate->CSSetShaderResources(0, static_cast<UINT>(inputs.size()), inputs.data());
        immediate->CSSetUnorderedAccessViews(0, static_cast<UINT>(outputs.size()), outputs.data(), nullptr);
        immediate->Dispatch(groups(width), groups(height), 1);
        immediate->CSSetUnorderedAccessViews(0, static_cast<UINT>(noOutputs.size()), noOutputs.data(), nullptr);
        immediate->CSSetShaderResources(0, static_cast<UINT>(noInputs.size()), noInputs.data());
        logOnce("Strand hair: softened before the upscaler.");
        return {softening.image.view, blends ? softening.share.view : nullptr};
    }
    catch (const std::exception& error)
    {
        logOnce(std::string("Strand hair: it stays as sharp as it is drawn: ") + error.what());
        return {};
    }
}

Health health()
{
    {
        std::lock_guard lock(mutex);
        if (!current) return Health::waiting("Waiting for the game to load Snake's hair.");
    }
    if (presents.load(std::memory_order_relaxed) - recordedAt.load(std::memory_order_relaxed) > 2) return Health::waiting("Snake's hair is not in view.");
    return {};
}

void show(bool strands) noexcept
{
    showsStrands = strands;
}

std::string takeReport()
{
    const float wetness = [] { std::lock_guard lock(mutex); return drawnWetness; }();
    return std::format("strands {}, {:.0f}% wet, drawn {} times into the G-buffer and {} into the motion vectors, {} card draws hidden",
        showsStrands ? "on" : "off", wetness * 100, gBufferDraws.exchange(0), velocityDraws.exchange(0), cardsHidden.exchange(0));
}

void detach() noexcept
{
    {
        std::lock_guard lock(recordMutex);
        record = {};
        fineTarget = {};
        recordedAt = fineAt = softenedAt = ~0ull;
    }
    softening = {};
    std::lock_guard lock(mutex);
    current.reset();
}
}
