#include "features/ray_traced_lights/strand_lamp_rays.hpp"

#include "passes/ray_tracing/trace.hpp"

namespace phantom_fx::strand_lamp_rays
{
namespace
{
using namespace phantom_fx::gi;
using gi_d3d12::groups;
using gi_d3d12::Kernel;
using kick_traces::KickTraces;
using shared_textures::SharedOutput;
using shared_textures::SharedRow;
using trace::TraceFrame;

constexpr SharedRow LampsRow{DXGI_FORMAT_R32G32B32A32_UINT, binding::StrandLamps, "Opening the strands' lights"};

class StrandLampRays final : public trace::Trace
{
public:
    bool runsIn(const KickTraces& traces) const override { return traces.tracesLampShadows || traces.tracesLampLight; }

    bool listsInstances(const gi_renderer::Frame&) const override { return false; }

    void gather(const trace::Kick& kick) override
    {
        output.clearWritten();
        gathered = runsIn(kick.traces) ? output.ensure(kick.device, kick.width, kick.height) : nullptr;
    }

    void prepare(const TraceFrame&) override {}

    void bind(const TraceFrame&, trace::TraceBindings& bindings) override { bindings.shared.share(LampsRow, gathered, opened, &output); }

    void record(const TraceFrame& frame, gi_d3d12::Recorder& recorder) override
    {
        recorder.dispatch(Kernel::TraceStrandLamps, groups(frame.frame.width, 8), groups(frame.frame.height, 8));
        recorder.barrier();
    }

    void release() noexcept override { opened = {}; }

    void detach() noexcept override
    {
        gathered = nullptr;
        output.reset();
    }

    ID3D11ShaderResourceView* written(UINT width, UINT height) const noexcept { return output.writtenView(width, height); }

private:
    SharedOutput output{DXGI_FORMAT_R32G32B32A32_UINT, "Creating the strands' lights"};
    ID3D11Texture2D* gathered{};
    OpenedTexture opened;
};

StrandLampRays strandLampRays;
}

trace::Trace& trace() noexcept
{
    return strandLampRays;
}

ID3D11ShaderResourceView* reaching(UINT width, UINT height) noexcept
{
    return strandLampRays.written(width, height);
}
}
