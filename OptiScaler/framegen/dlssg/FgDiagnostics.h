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

// Separate from logging so an A/B switch does not restart the capture worker.
inline std::atomic<uint64_t> sleepEpoch { 0 };
inline std::atomic<uint64_t> skippedSleeps { 0 };
inline uint64_t SleepEpoch() { return sleepEpoch.load(std::memory_order_relaxed); }
inline bool BypassSleep(uint64_t epoch) { return (epoch & 1) != 0; }
inline bool Adaptive(uint64_t epoch) { return (epoch & 3) == 3; }
// Single writer (menu). Advance even when returning to the same mode between frames.
inline void SelectSleep(bool bypass, bool adaptive)
{
    const auto next = (SleepEpoch() & ~uint64_t(3)) + 4;
    sleepEpoch.store(next | (bypass ? (adaptive ? 3 : 1) : 0), std::memory_order_relaxed);
}

template <typename Result, typename Call>
Result RunD3DSleep(uint64_t epoch, Result success, Call call)
{
    if (!BypassSleep(epoch))
        return call();
    if (Enabled())
        skippedSleeps.fetch_add(1, std::memory_order_relaxed);
    return success;
}

// The game may only set this at startup, before the user opens the diagnostics card.
enum class StreamlineMode : uint8_t { Unknown, Off, On, Boost };
inline std::atomic<StreamlineMode> gameStreamline { StreamlineMode::Unknown };
inline const char* StreamlineLabel()
{
    switch (gameStreamline.load(std::memory_order_relaxed))
    {
    case StreamlineMode::Off: return "OFF";
    case StreamlineMode::On: return "ON";
    case StreamlineMode::Boost: return "ON+Boost";
    default: return "n/a";
    }
}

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
    Metric adaptiveWait, simToGpuEnd, inputToGpuEnd;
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
            w.simToGpuEnd.Span(r.simStartTime, end);
            w.inputToGpuEnd.Span(r.inputSampleTime, end);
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

// All budgets in microseconds. Learn the normal non-active fraction with full bypass
// first. Retreat faster than we advance to avoid turning the delay into an FPS cap.
struct AdaptiveBudget
{
    unsigned warmup = 0;
    double baseline = 0, delay = 0, period = 0;

    void Update(double frame, double active, double present)
    {
        if (!(frame >= 2500 && frame <= 60000 && active > 0 && active <= frame &&
              present >= 0 && present <= 2 * frame))
        {
            *this = {};
            return;
        }
        const double gap = 1 - active / frame;
        if (warmup < 3)
        {
            baseline += std::min(gap, 0.06) / 3;
            ++warmup;
            return;
        }
        period = active / (1 - baseline);
        const double excess = gap - baseline;
        if (excess > 0.025 || present < 800)
            delay = std::max(0.0, delay - std::max(1500.0, frame * excess * 1.5));
        else if (excess < 0.01 && present > 1800)
            delay += std::min(800.0, (present - 1500) * 0.25);
        delay = std::min({ delay, 0.60 * period, 16000.0 });
    }

    double Plan(double sinceLastReturn) const
    {
        if (!(sinceLastReturn >= 0 && sinceLastReturn < period + 800))
            return 0;
        // Present can consume the entire period before the first wait. Allow one
        // ramp step to move that boundary, but skip frames that are already late.
        return std::min(delay, period + 800 - sinceLastReturn);
    }
};

struct Display
{
    std::mutex mutex;
    uint64_t session = 0;
    uint64_t sleepModeEpoch = 0;
    double updated = 0;
    std::string text;
};

struct ReflexMode
{
    bool known, enabled, boost;
    uint32_t interval;

    std::string Describe() const
    {
        if (!known)
            return "n/a";
        return std::string(enabled ? "ON" : "OFF") + " boost=" + (boost ? "ON" : "OFF") +
               " capUs=" + std::to_string(interval);
    }
};

// GetSleepStatus has no Boost field. Never substitute output values on driver failure.
template <typename Status>
std::string ReflexReport(ReflexMode input, ReflexMode output, int setResult, const Status& driver, int getResult)
{
    std::string line = "Input=" + input.Describe() + " | Output=" + output.Describe();
    if (output.known)
        line += " setResult=" + std::to_string(setResult);
    line += " | Driver=";
    if (getResult != 0)
        return line + "n/a getResult=" + std::to_string(getResult);
    line += driver.bLowLatencyMode ? "ON" : "OFF";
    line += std::string(" gameSleep=") + (driver.bUseGameSleep ? "yes" : "no") +
            " sleepUs=" + std::to_string(driver.sleepIntervalUs) + " fgMultiplier=" +
            std::to_string(driver.fgMultiplier) + " VRR=" + (driver.bFsVrr ? "yes" : "no") +
            " forcedVSync=" + (driver.bCplVsyncOn ? "yes" : "no") +
            " iFlip=" + (driver.bFullscreenIFlip ? "yes" : "no");
    return line;
}
inline Display& Latest()
{
    static Display display;
    return display;
}
} // namespace FgDiagnostics
