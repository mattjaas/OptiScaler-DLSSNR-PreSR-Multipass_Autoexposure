#include "pch.h"
#include <framegen/dlssg/FgDiagnostics.h>

// Host only. Synthetic driver timestamps in microseconds.
struct Report
{
    uint64_t gpuRenderStartTime = 0, gpuRenderEndTime = 0;
    uint32_t gpuFrameTimeUs = 0, gpuActiveRenderTimeUs = 0, aiFrameTimeUs = 0;
    uint64_t simStartTime = 0, simEndTime = 0, renderSubmitStartTime = 0, renderSubmitEndTime = 0;
    uint64_t presentStartTime = 0, presentEndTime = 0;
};

int main()
{
    using namespace FgDiagnostics;
    if (Enabled())
        return 1;
    generation.fetch_add(1);
    if (!Enabled())
        return 2;
    History history;
    Window w;
    Report data[4] {};
    data[0] = { 1000, 10000, 10000, 7000, 2000 };
    history.Read(data, w);
    if (w.frames || !history.primed)
        return 3;
    data[1] = { 11500, 20000, 10000, 8000, 1000, 1000, 3000, 4000, 6000, 7000, 7500 };
    history.Read(data, w);
    history.Read(data, w);
    if (w.frames != 1 || w.gpuFrame.MeanMs() != 10 || w.active.MeanMs() != 8 || w.fg.MeanMs() != 1 ||
        w.internalGap.MeanMs() != 0.5 || w.between.MeanMs() != 1.5 || w.simulation.MeanMs() != 2 ||
        w.submit.MeanMs() != 2 || w.present.MeanMs() != 0.5)
        return 4;
    // Missing counters stay unavailable. Overlapping renders have no gap between them.
    data[2] = { 19000, 30000, 10000, 0, 0, 80, 20 };
    data[3] = { 31000, 29000, 10000, 11000, 0 };
    history.Read(data, w);
    if (w.frames != 2 || w.between.MeanMs() != 0.75 || w.active.n != 1 || w.simulation.n != 1 || w.fg.n != 1)
        return 5;
    w = {};
    history.Read(data, w);
    if (w.frames || w.active.MeanMs() != -1)
        return 6;
    history = {};
    history.Read(data, w);
    if (w.frames)
        return 7;
    generation.fetch_add(1);
    if (Enabled())
        return 8;
    std::cout << "PASS: opt-in, history boundaries, duplicates, overlaps, missing counters and GPU gap arithmetic\n";
}
