#include "features/rain/rain_cover.hpp"

#include "features/rain/puddles.hpp"
#include "features/rain/shaders/rain_cover.hlsli"
#include "passes/ray_tracing/trace.hpp"
#include "performance.hpp"

namespace phantom_fx::rain::cover
{
namespace
{
using gi_d3d12::groups;
using shared_textures::SharedRow;
using trace::TraceFrame;

constexpr UINT Cells = RAIN_COVER_CELLS;
constexpr SharedRow HeightsRow{DXGI_FORMAT_R32G32B32A32_FLOAT, binding::RainCover, "Opening the rain cover"};

class RainCover final : public trace::Trace
{
public:
    // As the kick gathered it: the puddles may stop meanwhile.
    bool runsIn(const kick_traces::KickTraces&) const override { return gathered != nullptr; }

    bool listsInstances(const gi_renderer::Frame&) const override { return false; }

    void gather(const trace::Kick& kick) override
    {
        gathered = puddles::isShowing() ? output.ensure(kick.device, Cells, Cells) : nullptr;
        // Out of date by the next rain; traced whole before any of it is read.
        if (!gathered)
        {
            output.clearWritten();
            whole = true;
        }
    }

    void prepare(const TraceFrame&) override {}

    void bind(const TraceFrame&, trace::TraceBindings& bindings) override { bindings.shared.share(HeightsRow, gathered, opened, &output); }

    void record(const TraceFrame&, gi_d3d12::Recorder& recorder) override
    {
        recorder.mark("rain cover", performance::Pass::RayTracedScene);
        if (whole) recorder.dispatch(gi_d3d12::Kernel::TraceRainCover, groups(Cells, 8), groups(Cells, 8), {1u});
        else recorder.dispatch(gi_d3d12::Kernel::TraceRainCover, groups(Cells, 8), groups(Cells / 4, 8));
        whole = false;
        recorder.barrier();
    }

    void release() noexcept override
    {
        opened = {};
        // Nothing keeps it up to date now.
        output.clearWritten();
        whole = true;
    }

    void detach() noexcept override
    {
        gathered = nullptr;
        whole = true;
        output.reset();
    }

    ID3D11ShaderResourceView* written() const noexcept { return output.writtenView(Cells, Cells); }

private:
    shared_textures::SharedOutput output{DXGI_FORMAT_R32G32B32A32_FLOAT, "Creating the rain cover"};
    ID3D11Texture2D* gathered{};
    bool whole{true}; // Traced at every cell, without history, before its quarters are kept up
    OpenedTexture opened;
};

RainCover rainCover;
}

trace::Trace& trace() noexcept
{
    return rainCover;
}

ID3D11ShaderResourceView* heights() noexcept
{
    return rainCover.written();
}
}
