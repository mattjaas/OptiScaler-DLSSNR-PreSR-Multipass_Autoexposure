#pragma once
#include <algorithm>
#include <array>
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
enum class AdaptiveVersion : unsigned { V1, V2, V3, V4, V5, V6, V7, V8 };
inline AdaptiveVersion Version(uint64_t epoch) { return static_cast<AdaptiveVersion>((epoch >> 2) & 7); }
inline bool PaceAtMarker(uint64_t epoch)
{
    return Adaptive(epoch) && Version(epoch) >= AdaptiveVersion::V4 && Version(epoch) <= AdaptiveVersion::V6;
}
inline bool PaceAtSleep(uint64_t epoch) { return Adaptive(epoch) && !PaceAtMarker(epoch); }
inline const char* VariantLabel(uint64_t epoch)
{
    if (!Adaptive(epoch))
        return BypassSleep(epoch) ? "Bypass" : "Native";
    if (Version(epoch) == AdaptiveVersion::V8)
        return "V8";
    if (Version(epoch) == AdaptiveVersion::V7)
        return "V7";
    if (Version(epoch) == AdaptiveVersion::V6)
        return "V6";
    if (Version(epoch) == AdaptiveVersion::V5)
        return "V5";
    if (PaceAtMarker(epoch))
        return "V4";
    return Version(epoch) == AdaptiveVersion::V3 ? "V3" : Version(epoch) == AdaptiveVersion::V2 ? "V2" : "V1";
}
// Single writer (menu). Advance even when returning to the same mode between frames.
inline void SelectSleep(bool bypass, bool adaptive, AdaptiveVersion version = AdaptiveVersion::V1)
{
    const auto next = (SleepEpoch() & ~uint64_t(31)) + 32;
    const unsigned mode = !bypass ? 0 : !adaptive ? 1 : 3 | (static_cast<unsigned>(version) << 2);
    sleepEpoch.store(next | mode, std::memory_order_relaxed);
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
    Metric adaptiveWait, simToGpuEnd, inputToGpuEnd, arrivalToGpuEnd;
    unsigned delayed = 0, arrivalBelow50 = 0;
    unsigned frames = 0;
};

struct FrameTimes
{
    std::array<uint32_t, 1024> values {};
    unsigned count = 0;
    void Add(uint32_t us)
    {
        if (us && us < 500000 && count < values.size())
            values[count++] = us;
    }
    double PercentileMs(unsigned percentile)
    {
        if (!count || !percentile || percentile > 100)
            return -1;
        auto p = values.begin() + (count * percentile + 99) / 100 - 1;
        std::nth_element(values.begin(), p, values.begin() + count);
        return *p / 1000.0;
    }
    double P99Ms() { return PercentileMs(99); }
};

struct GameplaySamples
{
    FrameTimes gpu, cpu, latency;
    unsigned below50 = 0;
    void Reset() { gpu.count = cpu.count = latency.count = below50 = 0; }

    template <class Report> void Add(const Report& r)
    {
        gpu.Add(r.gpuFrameTimeUs);
        if (!r.simStartTime)
            return;
        if (r.simEndTime > r.simStartTime && r.simEndTime - r.simStartTime < 500000)
            cpu.Add(static_cast<uint32_t>(r.simEndTime - r.simStartTime));
        if (r.gpuRenderEndTime > r.simStartTime && r.gpuRenderEndTime - r.simStartTime < 500000 &&
            latency.count < latency.values.size())
        {
            const auto us = static_cast<uint32_t>(r.gpuRenderEndTime - r.simStartTime);
            latency.Add(us);
            below50 += us < 50000;
        }
    }
};

// Match pre-marker time to the delayed driver history by frame ID. Never
// attribute a different frame's wait when a ring slot has been overwritten.
struct MarkerCosts
{
    struct Entry { uint64_t id = 0; double us = 0; };
    std::array<Entry, 256> entries {};
    void Save(uint64_t id, double us)
    {
        if (id && us >= 0 && us < 500000)
            entries[id % entries.size()] = { id, us };
    }
    double Lookup(uint64_t id) const
    {
        const auto& entry = entries[id % entries.size()];
        return id && entry.id == id ? entry.us : -1;
    }
};

struct History
{
    uint64_t lastEnd = 0;
    bool primed = false;

    // NVAPI returns a rolling history, oldest first. Seed with the last completed
    // frame to exclude reports preceding the switch. Ignore repeated and partial
    // reports. Frame IDs can restart when a game recreates its swapchain.
    template <class Reports> void Read(const Reports& reports, Window& w, GameplaySamples* times = nullptr,
                                       const MarkerCosts* costs = nullptr)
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
            if (costs && r.simStartTime && end > r.simStartTime)
            {
                const double cost = costs->Lookup(r.frameID);
                if (cost >= 0)
                {
                    const double arrival = double(end - r.simStartTime) + cost;
                    w.arrivalToGpuEnd.Add(arrival);
                    w.arrivalBelow50 += arrival < 50000;
                }
            }
            w.inputToGpuEnd.Span(r.inputSampleTime, end);
            w.submit.Span(r.renderSubmitStartTime, r.renderSubmitEndTime);
            w.present.Span(r.presentStartTime, r.presentEndTime);
            if (r.gpuFrameTimeUs)
                w.gpuFrame.Add(r.gpuFrameTimeUs);
            if (times)
                times->Add(r);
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

// V2 targets a release time relative to the preceding simulation, using
// simulation-to-render completion as feedback. All times are microseconds.
struct AdaptiveBudgetV2
{
    unsigned warmup = 0;
    double baseline = 0, period = 0, correction = 0, overshoot = 0;

    void Update(double frame, double active, double present, double simToEnd, double peak)
    {
        if (!(frame >= 2500 && frame <= 60000 && active > 0 && active <= frame &&
              present >= 0 && present <= 2 * frame && simToEnd >= active && simToEnd <= 8 * frame &&
              peak >= frame - 1 && peak < 500000))
        {
            *this = {};
            return;
        }
        const double gap = 1 - active / frame;
        if (warmup < 4)
        {
            baseline += std::min(gap, 0.06) * 0.25;
            ++warmup;
            return;
        }
        const double estimate = active / (1 - baseline);
        // Follow a faster scene immediately. Filter isolated slow frames.
        period = period == 0 ? estimate : std::min(estimate, period + 0.35 * (estimate - period));
        const double excess = gap - baseline;
        const double error = simToEnd - 2.10 * period;
        const double step = std::min(350.0, period * 0.015);
        if (excess > 0.025 || present < 900 || peak > 1.17 * period)
        {
            correction = -std::min(period * 0.12, std::max(500.0, excess * period));
            return;
        }
        // Small phase changes spread over multiple frames avoid a large
        // one-frame stall. Stop growing the queue correction near the target.
        double target = std::clamp(error * 0.035, -2 * step, step);
        if (excess > 0.007 || peak > 1.10 * period || present < 1800)
            target = std::min(target, -0.5 * step);
        correction += (target < correction ? 0.75 : 0.40) * (target - correction);
    }

    double Plan(double sinceLastReturn) const
    {
        if (!(period > 0 && sinceLastReturn >= 0 && sinceLastReturn < 100000))
            return 0;
        const double remaining = period + correction - overshoot - sinceLastReturn;
        return std::clamp(remaining, 0.0, std::min(19000.0, period * 0.82));
    }

    void ObserveWake(double requested, double elapsed)
    {
        if (elapsed >= requested && elapsed - requested < 2000)
            overshoot += 0.2 * (std::min(500.0, elapsed - requested) - overshoot);
    }
};

// V3 adjusts the time between simulation starts, in microseconds. A delay
// applied for a whole polling interval accumulates over several frames.
struct AdaptiveBudgetV3
{
    unsigned warmup = 0, slowBatches = 0;
    double baseline = 0, period = 0, correction = 0, wakeError = 0;
    double filteredGap = 0, queueError = 0;

    void Update(double frame, double active, double present, double simToEnd, double peak, unsigned frames,
                bool useV7Target = false)
    {
        if (!(frames && frame >= 2500 && frame <= 60000 && active > 0 && active <= frame &&
              present >= 0 && present <= 2 * frame && simToEnd >= active && simToEnd <= 8 * frame &&
              peak >= frame - 1 && peak < 500000))
        {
            *this = {};
            return;
        }

        const double gap = 1 - active / frame;
        if (warmup < 4)
        {
            baseline += std::min(gap, 0.06) * 0.25;
            ++warmup;
            return;
        }

        // Use the active workload to keep a longer idle interval from becoming
        // the next frame target. Follow large drops immediately on scene changes.
        const double estimate = std::min(frame, active / (1 - baseline));
        if (!period || estimate < period * 0.93 || estimate > period * 1.15)
        {
            period = estimate;
            correction = queueError = filteredGap = 0;
            slowBatches = 0;
        }
        else
            period += (estimate < period ? 0.55 : 0.4) * (estimate - period);

        filteredGap += 0.35 * (gap - baseline - filteredGap);
        const double goal = useV7Target ? std::clamp(47500.0, 1.50 * period, 1.90 * period) : 1.90 * period;
        const double error = simToEnd - goal;
        queueError += 0.55 * (error - queueError);
        const bool slow = peak > 1.16 * period || gap > baseline + 0.016;
        slowBatches = slow ? std::min(3u, slowBatches + 1) : 0;
        if (gap > baseline + 0.05 || present < 600 || peak > 1.45 * period)
        {
            correction = -std::min(1600.0, period * 0.06);
            queueError = 0;
            return;
        }

        // Spread the change over the expected number of frames. A single
        // moderate peak does not undo the accumulated shift.
        const double step = std::min(350.0, 0.015 * period);
        const double deadband = 0.025 * period;
        const double adjusted = queueError - std::clamp(queueError, -deadband, deadband);
        double target = std::clamp(0.35 * adjusted / frames, -2 * step, step);
        if (filteredGap > 0.009 || slowBatches >= 2 || present < 1600)
            target = std::min(target, -0.5 * step);
        correction += (target < correction ? 0.65 : 0.45) * (target - correction);
    }

    double Plan(double sinceLastReturn) const
    {
        if (!(period > 0 && sinceLastReturn >= 0 && sinceLastReturn < 100000))
            return 0;
        return std::clamp(period + correction - wakeError - sinceLastReturn, 0.0, std::min(24000.0, 0.92 * period));
    }

    void ObserveWake(double requested, double elapsed)
    {
        if (elapsed >= requested && elapsed - requested < 2000)
            wakeError += 0.25 * (std::min(500.0, elapsed - requested) - wakeError);
    }
};

// V7 runs exclusively at Sleep. Shift a small part of observed Present
// blocking into the next batch, keeping a reserve for CPU timing variation.
struct AdaptiveBudgetV7
{
    AdaptiveBudgetV3 controller;
    Metric waits;
    double limit = 0;

    void Update(const Window& w)
    {
        const unsigned n = w.frames;
        const double paid = waits.n ? waits.sum / waits.n : 0;
        waits = {};
        if (!n || w.gpuFrame.n != n || w.active.n != n || w.present.n != n || w.simToGpuEnd.n != n)
        {
            *this = {};
            return;
        }
        const double frame = w.gpuFrame.sum / n, active = w.active.sum / n;
        const double present = w.present.sum / n, latency = w.simToGpuEnd.sum / n;
        const double previous = controller.period;
        controller.Update(frame, active, present, latency, w.gpuFrame.peak, n, true);
        const double period = controller.period;
        limit = 0;
        if (!period)
            return;
        const double excess = 1 - active / frame - controller.baseline;
        if ((previous && (period < 0.93 * previous || period > 1.15 * previous)) ||
            excess > 0.035 || w.gpuFrame.peak > 1.40 * period || latency < 1.35 * period)
        {
            controller.correction = controller.queueError = 0;
            return;
        }
        if (excess > 0.010 || controller.slowBatches >= 2 || present < 600)
        {
            limit = paid * 0.70;
            controller.correction = std::min(0.0, controller.correction);
            return;
        }
        const double reserve = std::max(1000.0, 0.05 * period);
        const double step = std::min(2000.0, 0.08 * period);
        limit = std::max(0.0, paid + std::clamp(present - reserve, -step, step));
    }

    double Plan(double elapsed)
    {
        const double request = std::min(limit, controller.Plan(elapsed));
        if (request < 250)
            waits.Add(0);
        return request;
    }

    void ObserveWake(double requested, double elapsed)
    {
        if (elapsed >= requested + 2000)
        {
            *this = {};
            return;
        }
        waits.Add(elapsed);
        controller.ObserveWake(requested, elapsed);
    }
};

// V4 uses only simulation markers. Present can be near zero even with a
// long render queue. Estimate available headroom from actual GPU work,
// simulation duration and the time already spent since the previous release.
struct AdaptiveBudgetV4
{
    unsigned warmup = 0;
    double baseline = 0, period = 0, phase = 0, wakeError = 0, limit = 0;
    uint64_t lastMarker = 0;

    bool Accept(uint64_t id)
    {
        if (!id || id == lastMarker)
            return false;
        if (id < lastMarker)
            *this = {};
        lastMarker = id;
        return true;
    }

    void Update(const Window& w)
    {
        const unsigned n = w.frames;
        limit = 0;
        if (!n || w.gpuFrame.n != n || w.active.n != n || w.simToGpuEnd.n != n)
            return;
        const double frame = w.gpuFrame.sum / n, active = w.active.sum / n;
        const double latency = w.simToGpuEnd.sum / n;
        if (!(frame >= 2500 && frame <= 60000 && active > 0 && active <= frame &&
              latency >= active && latency <= 8 * frame))
            return;
        const double gap = 1 - active / frame;
        if (warmup < 4)
        {
            baseline += std::min(gap, 0.075) * 0.25;
            ++warmup;
            return;
        }
        const double estimate = std::min(frame, active / (1 - baseline));
        if (!period || estimate < period * 0.93 || estimate > period * 1.12)
        {
            period = estimate;
            phase = 0;
        }
        else
            period += (estimate < period ? 0.7 : 0.45) * (estimate - period);

        // Aim for 48 ms when the cadence permits it. Avoid needlessly
        // chasing an even shorter queue at high frame rates.
        const double target = std::clamp(48000.0, 1.90 * period, 2.25 * period);
        const double error = latency - target;
        const double cpu = w.simulation.n ? w.simulation.sum / w.simulation.n : 0;
        const double excess = gap - baseline;
        if (excess > 0.045 || w.gpuFrame.peak > 1.45 * period || cpu >= 0.99 * period ||
            latency < 1.72 * period)
        {
            phase = 0;
            return;
        }
        // Move the release gradually. Stop increasing it on persistent idle
        // time and retreat before queue depletion. Never sleep to catch up.
        const double step = std::min(400.0, period * 0.018);
        double correction = std::clamp(0.35 * error / n, -2 * step, step);
        if (excess > 0.012 || w.gpuFrame.peak > 1.22 * period || cpu > 0.95 * period)
            correction = std::min(correction, -step);
        phase += (correction < phase ? 0.8 : 0.55) * (correction - phase);
        limit = std::clamp(period - cpu - 350, 0.0, std::min(24000.0, 0.90 * period));
    }

    double Plan(double elapsed) const
    {
        if (!(elapsed >= 0 && elapsed < period + phase))
            return 0;
        return std::clamp(period + phase - wakeError - elapsed, 0.0, limit);
    }
    void ObserveWake(double requested, double elapsed)
    {
        if (elapsed >= requested && elapsed - requested < 2000)
            wakeError += 0.25 * (std::min(500.0, elapsed - requested) - wakeError);
    }
};

// V5 learns the natural idle fraction before delaying simulation. The CPU
// marker duration can include blocking, so use actual elapsed time at entry.
struct AdaptiveBudgetV5
{
    uint64_t lastMarker = 0;
    bool nr = false;
    unsigned warmup = 0, cooldown = 0;
    double baseline = 0, period = 0, phase = 0, limit = 0, wakeError = 0;

    bool NeedsReset(uint64_t id, bool enabled) const
    {
        return lastMarker && (id < lastMarker || nr != enabled);
    }

    void Retreat()
    {
        phase = limit = 0;
        cooldown = 2;
    }

    void Update(const Window& w)
    {
        const unsigned n = w.frames;
        if (!n || w.gpuFrame.n != n || w.active.n != n || w.simToGpuEnd.n != n)
            return Retreat();
        const double frame = w.gpuFrame.sum / n, active = w.active.sum / n;
        const double latency = w.simToGpuEnd.sum / n;
        if (!(frame >= 2500 && frame <= 60000 && active > 0 && active <= frame &&
              latency >= active && latency <= 8 * frame))
            return Retreat();
        const double gap = 1 - active / frame;
        if (warmup < 4)
        {
            baseline += std::min(gap, 0.075) * 0.25;
            ++warmup;
            return;
        }
        // Never learn a longer period from idle time introduced by pacing.
        const double estimate = std::min(frame, active / (1 - baseline));
        if (period && (estimate < 0.90 * period || estimate > 1.15 * period))
        {
            period = estimate;
            return Retreat();
        }
        period = period ? period + (estimate < period ? 0.8 : 0.5) * (estimate - period) : estimate;
        const double excess = gap - baseline;
        if (excess > 0.035 || w.gpuFrame.peak > 1.40 * period || latency < 1.25 * period)
            return Retreat();
        if (cooldown)
        {
            --cooldown;
            return;
        }
        const double target = std::clamp(47500.0, 1.32 * period, 2.10 * period);
        const double step = std::min(350.0, 0.015 * period);
        double correction = std::clamp(0.35 * (latency - target) / n, -2 * step, step);
        if (excess > 0.010 || w.gpuFrame.peak > 1.20 * period)
        {
            correction = std::min(correction, -step);
            limit *= 0.75;
        }
        else
            limit = std::min({ limit + 1800, 0.90 * period, 24000.0 });
        phase += (correction < phase ? 0.85 : 0.55) * (correction - phase);
    }

    double Plan(double elapsed)
    {
        if (period && elapsed > 1.35 * period)
            Retreat();
        if (!(elapsed >= 0 && elapsed < period + phase))
            return 0;
        return std::clamp(period + phase - wakeError - elapsed, 0.0, limit);
    }

    void ObserveWake(double requested, double elapsed)
    {
        if (elapsed >= requested + 2000)
            Retreat();
        else if (elapsed >= requested)
            wakeError += 0.25 * (std::min(500.0, elapsed - requested) - wakeError);
    }
};

// V6 evaluates each increase against completed frames including the time
// spent before SIMULATION_START. Queue pressure is a proxy, not a fence count.
struct AdaptiveBudgetV6
{
    MarkerCosts costs;
    unsigned warmup = 0, cooldown = 0, probe = 0;
    double baseline = 0, period = 0, limit = 0, phase = 0, wakeError = 0;
    double savedLimit = 0, reference = 0, referenceCost = 0, referencePeriod = 0;
    double trial = 0, trialCost = 0;

    void Retreat()
    {
        probe = 0;
        cooldown = 3;
        limit = phase = 0;
    }

    void Update(const Window& w)
    {
        const unsigned n = w.frames;
        if (!n || w.gpuFrame.n != n || w.active.n != n || w.simToGpuEnd.n != n || w.arrivalToGpuEnd.n != n)
            return Retreat();
        const double frame = w.gpuFrame.sum / n, active = w.active.sum / n;
        const double latency = w.arrivalToGpuEnd.sum / n, sim = w.simToGpuEnd.sum / n;
        if (!(frame >= 2500 && frame <= 60000 && active > 0 && active <= frame &&
              sim >= active && latency >= sim && latency <= 8 * frame))
            return Retreat();
        const double gap = 1 - active / frame;
        if (warmup < 4)
        {
            baseline += std::min(gap, 0.075) * 0.25;
            ++warmup;
            return;
        }
        const double estimate = std::min(frame, active / (1 - baseline));
        if (period && (estimate < 0.90 * period || estimate > 1.12 * period))
        {
            period = estimate;
            return Retreat();
        }
        period = period ? period + (estimate < period ? 0.8 : 0.5) * (estimate - period) : estimate;
        if (gap > baseline + 0.03 || w.gpuFrame.peak > 1.35 * period || sim < 1.25 * period)
            return Retreat();
        const double cap = std::min(0.85 * period, 24000.0);
        limit = std::min(limit, cap);
        if (gap > baseline + 0.009 || w.gpuFrame.peak > 1.18 * period)
        {
            limit *= 0.6;
            phase = 0;
            probe = 0;
            cooldown = 2;
            return;
        }
        if (cooldown)
        {
            --cooldown;
            return;
        }
        const double cost = latency - sim;
        const double queued = (latency - active) / period;
        if (probe)
        {
            // Discard the first mixed batch, then compare two settled batches.
            if (++probe == 2)
            {
                phase = 0;
                return;
            }
            if (period < 0.95 * referencePeriod || period > 1.05 * referencePeriod)
                return Retreat();
            trial += latency * 0.5;
            trialCost += cost * 0.5;
            if (probe < 4)
                return;
            probe = 0;
            if (trial > reference + 500 || (trialCost > referenceCost + 250 && trial > reference - 250))
            {
                limit = std::min(savedLimit, cap);
                cooldown = 5;
                return;
            }
            cooldown = 1;
            return;
        }
        if (latency <= 47500 || queued < 0.55 || limit >= cap)
            return;
        savedLimit = limit;
        reference = latency;
        referenceCost = cost;
        referencePeriod = period;
        trial = trialCost = 0;
        probe = 1;
        limit = std::min(cap, limit + std::clamp((latency - 47500) * 0.15, 500.0, 2000.0));
        phase = std::min(250.0, period * 0.01);
    }

    double Plan(double elapsed)
    {
        if (period && elapsed > 1.35 * period)
            Retreat();
        if (!(elapsed >= 0 && elapsed < period + phase))
            return 0;
        return std::clamp(period + phase - wakeError - elapsed, 0.0, limit);
    }

    void ObserveWake(double requested, double elapsed)
    {
        if (elapsed >= requested + 2000)
            Retreat();
        else if (elapsed >= requested)
            wakeError += 0.25 * (std::min(500.0, elapsed - requested) - wakeError);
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
