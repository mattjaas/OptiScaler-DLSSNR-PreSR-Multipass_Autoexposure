#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace FgDiagnostics
{
// Odd generations are active. Rapid Off/On must start a fresh measurement even
// if the renderer never saw the intervening Off. No config, file or profile state.
inline std::atomic<uint64_t> generation { 0 };
inline bool Enabled() { return (generation.load(std::memory_order_relaxed) & 1) != 0; }

struct Metric
{
    double sum = 0, peak = 0;
    unsigned n = 0;
    void Add(double us)
    {
        if (!(us >= 0 && us < 500000))
            return;
        sum += us;
        peak = std::max(peak, us);
        ++n;
    }
    double MeanMs() const { return n ? sum / (1000.0 * n) : -1; }
    void Span(uint64_t start, uint64_t end)
    {
        if (start && end >= start)
            Add(double(end - start));
    }
};

struct Window
{
    Metric sleep, simulation, submit, present, gpuFrame, active, internalGap, between, fg;
    unsigned frames = 0;
};

struct History
{
    uint64_t lastEnd = 0;
    bool primed = false;

    // NVAPI returns a rolling history, oldest first. Seed with the last completed
    // frame to exclude reports preceding the switch. Ignore repeated and partial
    // reports. Frame IDs can restart when a game recreates its swapchain.
    template <class Reports> void Read(const Reports& reports, Window& w)
    {
        for (const auto& r : reports)
        {
            const uint64_t start = r.gpuRenderStartTime, end = r.gpuRenderEndTime;
            if (!start || end <= start || end <= lastEnd)
                continue;
            lastEnd = end;
            if (!primed || end - start >= 500000)
                continue;
            ++w.frames;
            w.simulation.Span(r.simStartTime, r.simEndTime);
            w.submit.Span(r.renderSubmitStartTime, r.renderSubmitEndTime);
            w.present.Span(r.presentStartTime, r.presentEndTime);
            if (r.gpuFrameTimeUs)
                w.gpuFrame.Add(r.gpuFrameTimeUs);
            if (r.gpuActiveRenderTimeUs && r.gpuActiveRenderTimeUs <= end - start)
            {
                w.active.Add(r.gpuActiveRenderTimeUs);
                w.internalGap.Add(double(end - start - r.gpuActiveRenderTimeUs));
            }
            // Infer the previous end from the driver's own interval, never
            // from two samples that may have a missing frame between them.
            if (r.gpuFrameTimeUs && r.gpuFrameTimeUs < 500000)
                w.between.Add(r.gpuFrameTimeUs > end - start ? double(r.gpuFrameTimeUs - (end - start)) : 0.0);
            if (r.aiFrameTimeUs)
                w.fg.Add(r.aiFrameTimeUs);
        }
        primed = lastEnd != 0;
    }
};

struct Display
{
    std::mutex mutex;
    uint64_t session = 0;
    double updated = 0;
    std::string text;
};
inline Display& Latest()
{
    static Display display;
    return display;
}
} // namespace FgDiagnostics
