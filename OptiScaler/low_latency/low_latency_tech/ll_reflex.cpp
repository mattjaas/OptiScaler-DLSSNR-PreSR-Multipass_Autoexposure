#include "pch.h"
#include "ll_reflex.h"

#include <Config.h>
#include <hooks/LibraryLoad_Hooks.h>
#include <nvapi/NvApiHooks.h>
#include <framegen/dlssg/DlssgTelemetry.h>
#include <framegen/dlssg/FgDiagnostics.h>
#include <Util.h>
#include <format>

namespace
{
// Called only for real D3D Reflex. No GPU queries, fences or waits. Poll after
// Sleep or a simulation marker so games without one of the two are covered.
void RecordFgTiming(IUnknown* device, double sleepUs, FgDiagnostics::ReflexMode output, NvAPI_Status setResult,
                    decltype(&NvAPI_D3D_GetSleepStatus) getStatus, uint64_t epoch, double adaptiveUs = -1,
                    uint64_t markerId = 0, double markerCostUs = -1)
{
    using namespace FgDiagnostics;
    struct Capture
    {
        std::mutex mutex;
        uint64_t session = 0;
        uint64_t sleepModeEpoch = 0, skipBase = 0;
        IUnknown* source = nullptr; // identity only
        int multiplier = -1;
        double start = 0, poll = 0;
        History history;
        Window window;
        GameplaySamples times;
        MarkerCosts costs;
        NV_LATENCY_RESULT_PARAMS report {};
    };
    static Capture capture;
    std::unique_lock lock(capture.mutex, std::try_to_lock);
    const auto session = generation.load(std::memory_order_relaxed);
    if (!lock || !(session & 1) || !device || epoch != SleepEpoch())
        return;
    const auto& fg = DlssgTelemetry::Get();
    const bool known = fg.optionsSeen.load(std::memory_order_acquire) && fg.result.load() == 0;
    const int multiplier = !known ? -1 : fg.active.load() ? int(fg.sent.load()) + 1 : 0;
    const double now = Util::MillisecondsNow();
    if (capture.session != session || capture.source != device || capture.multiplier != multiplier ||
        capture.sleepModeEpoch != epoch || now - capture.poll > 1500)
    {
        capture.sleepModeEpoch = epoch;
        capture.skipBase = skippedSleeps.load(std::memory_order_relaxed);
        capture.session = session;
        capture.source = device;
        capture.multiplier = multiplier;
        // Let the driver's delayed history drain after a session or FG change.
        capture.start = now + 500;
        capture.poll = now - 250;
        capture.history = {};
        capture.window = {};
        capture.times.Reset();
        capture.costs = {};
    }

    if (now < capture.start)
        return;
    auto& w = capture.window;
    if (sleepUs >= 0)
        w.sleep.Add(sleepUs);
    if (adaptiveUs >= 0)
    {
        w.adaptiveWait.Add(adaptiveUs);
        w.delayed += adaptiveUs > 0;
    }
    if (markerId)
        capture.costs.Save(markerId, markerCostUs);
    if (now - capture.poll < 250)
        return;
    capture.poll = now;
    auto& report = capture.report;
    report = {};
    report.version = NV_LATENCY_RESULT_PARAMS_VER;
    const auto status = ReflexHooks::nvapiGetLatency(device, &report);
    if (status == NVAPI_OK)
        capture.history.Read(report.frameReport, w, &capture.times, PaceAtMarker(epoch) ? &capture.costs : nullptr);
    if (now - capture.start < 2000)
        return;

    if (generation.load() != session)
        return;
    NV_SET_SLEEP_MODE_PARAMS raw {};
    const bool seen = ReflexHooks::tryGameMode(device, raw);
    const ReflexMode input { seen, raw.bLowLatencyMode != 0, raw.bLowLatencyBoost != 0, raw.minimumIntervalUs };
    NV_GET_SLEEP_STATUS_PARAMS driver {};
    driver.version = NV_GET_SLEEP_STATUS_PARAMS_VER;
    const auto getResult = getStatus ? getStatus(device, &driver) : NVAPI_NO_IMPLEMENTATION;
    const auto force = RealReflexForceState();
    const auto reflex = std::format("Streamline={} | Force={} | {}", StreamlineLabel(),
                                    force == ForceReflex::ForceEnable ? "ON" :
                                    force == ForceReflex::ForceDisable ? "OFF" : "InGame",
                                    ReflexReport(input, output, int(setResult), driver, int(getResult)));
    const auto ms = [](const Metric& m) { return m.n ? std::format("{:.2f}", m.MeanMs()) : std::string("n/a"); };
    const auto mode = multiplier < 0 ? std::string("unknown") : multiplier == 0 ? std::string("off")
                                                                              : std::format("{}x", multiplier);
    const auto skipped = skippedSleeps.load(std::memory_order_relaxed);
    const auto text = std::format(
        "DLSS-G setting {} | last presented {} | {} reports\n"
        "GPU frame {} ms | active {} ms | FG {} ms\n"
        "Gaps in render {} ms | between renders {} ms\n"
        "CPU sim {} ms | submit {} ms | Present {} ms\n"
        "Reflex Sleep {} ms ({} calls) | interval {} us | Bypass={} skipped={}\n"
        "Adaptive={} wait {} ms ({} samples) | Sim to GPU end {} ms | Input to GPU end {} ms | "
        "variant={} | GPU frame P99 {} ms",
        mode, fg.stateSeen.load() ? std::to_string(fg.presented.load()) : "n/a", w.frames, ms(w.gpuFrame),
        ms(w.active), ms(w.fg), ms(w.internalGap), ms(w.between), ms(w.simulation), ms(w.submit), ms(w.present),
        ms(w.sleep), w.sleep.n, output.known ? std::to_string(output.interval) : "n/a",
        BypassSleep(epoch) ? "ON" : "OFF", skipped - capture.skipBase,
        Adaptive(epoch) ? "ON" : "OFF", ms(w.adaptiveWait), w.adaptiveWait.n, ms(w.simToGpuEnd), ms(w.inputToGpuEnd),
        VariantLabel(epoch),
        capture.times.gpu.count ? std::format("{:.2f}", capture.times.gpu.P99Ms()) : "n/a");
    capture.skipBase = skipped;
    if (generation.load() == session && SleepEpoch() == epoch)
    {
        auto& display = Latest();
        {
            std::lock_guard displayLock(display.mutex);
            display.session = session;
            display.sleepModeEpoch = epoch;
            display.updated = now;
            display.text = text + "\nReflex " + reflex;
        }
        auto line = text;
        std::replace(line.begin(), line.end(), '\n', ' ');
        LOG_INFO("[FG timings] {} | NVAPI {} | Reflex known={} lowLatency={} boost={} | peak ms: GPU frame {} "
                 "Present {} Sleep {} | samples: active {} FG {} Present {}",
                 line, int(status), output.known, output.enabled, output.boost, w.gpuFrame.peak / 1000, w.present.peak / 1000,
                 w.sleep.peak / 1000, w.active.n, w.fg.n, w.present.n);
        LOG_INFO("[FG Reflex] DLSS-G {} | {}", mode, reflex);
        auto& samples = capture.times;
        const auto p95 = [](FrameTimes& values) {
            return values.count ? std::format("{:.2f}", values.PercentileMs(95)) : std::string("n/a");
        };
        LOG_INFO("[FG gameplay] variant={} | P95 ms: GPU frame {} CPU sim {} Sim to GPU end {} | "
                 "Sim to GPU end <50ms={}/{} | adaptive wait peak ms={} | site={} delayed={}/{} | "
                 "Marker entry to GPU end {} ms ({} matched) | entry <50ms={}/{}",
                 VariantLabel(epoch), p95(samples.gpu), p95(samples.cpu), p95(samples.latency),
                 samples.below50, samples.latency.count,
                 w.adaptiveWait.n ? std::format("{:.2f}", w.adaptiveWait.peak / 1000) : "n/a",
                 PaceAtMarker(epoch) ? "SIMULATION_START" : PaceAtSleep(epoch) ? "Sleep" : "none",
                 w.delayed, w.adaptiveWait.n, ms(w.arrivalToGpuEnd), w.arrivalToGpuEnd.n,
                 w.arrivalBelow50, w.arrivalToGpuEnd.n);
    }
    capture.times.Reset();
    capture.start = now;
    w = {};
}
} // namespace

struct Reflex::Pacer
{
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                         TIMER_MODIFY_STATE | SYNCHRONIZE);
    uint64_t epoch = 0;
    unsigned multiplier = 0;
    double lastReturn = 0, lastPoll = 0, lastValid = 0;
    FgDiagnostics::AdaptiveBudget budget;
    FgDiagnostics::AdaptiveBudgetV2 v2;
    FgDiagnostics::AdaptiveBudgetV3 v3;
    FgDiagnostics::AdaptiveBudgetV4 v4;
    FgDiagnostics::AdaptiveBudgetV5 v5;
    FgDiagnostics::AdaptiveBudgetV6 v6;
    FgDiagnostics::AdaptiveBudgetV7 v7;
    FgDiagnostics::History history;
    NV_LATENCY_RESULT_PARAMS report {};

    ~Pacer()
    {
        if (timer)
            CloseHandle(timer);
    }

    void Reset(uint64_t next, unsigned fg)
    {
        epoch = next;
        multiplier = fg;
        lastReturn = lastPoll = lastValid = 0;
        budget = {};
        v2 = {};
        v3 = {};
        v4 = {};
        v5 = {};
        v6 = {};
        v7 = {};
        history = {};
    }

    double Wait(IUnknown* device, uint64_t next, unsigned fg, uint64_t markerId)
    {
        const double now = Util::MillisecondsNow();
        if (epoch != next || multiplier != fg || now - lastReturn > 100 || now < lastReturn)
            Reset(next, fg);
        if (!timer)
            return -1;
        const auto version = FgDiagnostics::Version(next);
        const bool useV2 = version == FgDiagnostics::AdaptiveVersion::V2;
        const bool useV8 = version == FgDiagnostics::AdaptiveVersion::V8;
        const bool useV3 = version == FgDiagnostics::AdaptiveVersion::V3 || useV8;
        const bool useV4 = version == FgDiagnostics::AdaptiveVersion::V4;
        const bool useV5 = version == FgDiagnostics::AdaptiveVersion::V5;
        const bool useV6 = version == FgDiagnostics::AdaptiveVersion::V6;
        const bool useV7 = version == FgDiagnostics::AdaptiveVersion::V7;
        if (useV5 || useV6)
        {
            if (!markerId || markerId == v5.lastMarker)
                return -1;
            const bool nr = Config::Instance()->DlssNrEnabled.value_or_default();
            if (v5.NeedsReset(markerId, nr))
                Reset(next, fg);
            v5.nr = nr;
            v5.lastMarker = markerId;
        }
        if (useV4 && !v4.Accept(markerId))
            return -1;
        if (!lastPoll || now - lastPoll >= 160)
        {
            lastPoll = now;
            report = {};
            report.version = NV_LATENCY_RESULT_PARAMS_VER;
            FgDiagnostics::Window w;
            if (ReflexHooks::nvapiGetLatency(device, &report) == NVAPI_OK)
                history.Read(report.frameReport, w, nullptr, useV6 ? &v6.costs : nullptr);
            if (useV7)
                v7.Update(w);
            else if (useV6)
                v6.Update(w);
            else if (useV5)
                v5.Update(w);
            else if (useV4)
                v4.Update(w);
            else if (w.frames && w.active.n == w.frames && w.gpuFrame.n == w.frames && w.present.n == w.frames)
            {
                lastValid = now;
                if (useV3)
                    v3.Update(w.gpuFrame.sum / w.frames, w.active.sum / w.frames, w.present.sum / w.frames,
                              w.simToGpuEnd.n == w.frames ? w.simToGpuEnd.sum / w.frames : 0, w.gpuFrame.peak, w.frames,
                              useV8);
                else if (useV2)
                    v2.Update(w.gpuFrame.sum / w.frames, w.active.sum / w.frames, w.present.sum / w.frames,
                              w.simToGpuEnd.n == w.frames ? w.simToGpuEnd.sum / w.frames : 0, w.gpuFrame.peak);
                else
                    budget.Update(w.gpuFrame.sum / w.frames, w.active.sum / w.frames, w.present.sum / w.frames);
            }
            else if (now - lastValid > 350)
            {
                budget = {};
                v2 = {};
                v3 = {};
            }
        }

        const double start = Util::MillisecondsNow();
        const double elapsed = (start - lastReturn) * 1000;
        const double us = useV7 ? v7.Plan(elapsed) : useV6 ? v6.Plan(elapsed) : useV5 ? v5.Plan(elapsed) :
                          useV4 ? v4.Plan(elapsed) : useV3 ? v3.Plan(elapsed) :
                          useV2 ? v2.Plan(elapsed) : budget.Plan(elapsed);
        lastReturn = start;
        if (us < 250 || next != FgDiagnostics::SleepEpoch())
            return 0;
        LARGE_INTEGER due {};
        due.QuadPart = -static_cast<LONGLONG>(us * 10);
        if (!SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0))
            return -1;
        const auto result = WaitForSingleObject(timer, static_cast<DWORD>(us / 1000) + 3);
        lastReturn = Util::MillisecondsNow();
        if (result != WAIT_OBJECT_0)
        {
            CancelWaitableTimer(timer);
            budget = {};
            v2 = {};
            v3 = {};
            v4 = {};
            v5 = {};
            v6 = {};
            v7 = {};
        }
        else if (useV7)
            v7.ObserveWake(us, (lastReturn - start) * 1000);
        else if (useV6)
            v6.ObserveWake(us, (lastReturn - start) * 1000);
        else if (useV5)
            v5.ObserveWake(us, (lastReturn - start) * 1000);
        else if (useV4)
            v4.ObserveWake(us, (lastReturn - start) * 1000);
        else if (useV3)
            v3.ObserveWake(us, (lastReturn - start) * 1000);
        else if (useV2)
            v2.ObserveWake(us, (lastReturn - start) * 1000);
        return (lastReturn - start) * 1000;
    }
};

Reflex::Reflex() = default;
Reflex::~Reflex() = default;

double Reflex::adaptiveWait(uint64_t epoch, uint64_t markerId, double entry)
{
    std::unique_lock lock(pacerMutex, std::try_to_lock);
    if (!lock)
        return -1;
    const auto& fg = DlssgTelemetry::Get();
    if (!fg.optionsSeen.load(std::memory_order_acquire) || !fg.active.load() || fg.result.load() != 0)
    {
        if (pacer)
            pacer->Reset(0, 0);
        return -1;
    }
    if (!pacer)
        pacer = std::make_unique<Pacer>();
    const double waited = pacer->Wait(device, epoch, fg.sent.load() + 1, markerId);
    if (waited >= 0 && FgDiagnostics::Version(epoch) == FgDiagnostics::AdaptiveVersion::V6)
        pacer->v6.costs.Save(markerId, (Util::MillisecondsNow() - entry) * 1000);
    return waited;
}

bool ReflexDriverReady()
{
    if (NvApiHooks::o_NvAPI_QueryInterface == nullptr)
        LibraryLoadHooks::LoadNvApi();

    // fakenvapi's Reflex is a translation of its own, only the driver's is Reflex. UseFakenvapi's fallback query is
    // fakenvapi's without it being the main nvapi.
    if (NvApiHooks::o_NvAPI_QueryInterface == nullptr || fakenvapi::isUsingAsMainNvapi() ||
        NvApiHooks::o_NvAPI_QueryInterface == (PFN_NvApi_QueryInterface) fakenvapi::queryInterface)
    {
        return false;
    }

    auto queryInterface = NvApiHooks::o_NvAPI_QueryInterface;

    // The outputs' calls go to the driver past the hooks (ReflexHooks::nvapi*)
    if (!ReflexHooks::ensureTable(queryInterface))
        return false;

    // NvAPI_Initialize is counted: once is enough next to the game's
    static std::atomic_bool initialized = false;

    if (initialized.load())
        return true;

    auto initialize = GET_INTERFACE(NvAPI_Initialize, queryInterface);
    initialized = initialize != nullptr && initialize() == NVAPI_OK;
    return initialized.load();
}

bool Reflex::init(IUnknown* pDevice)
{
    if (pDevice == nullptr)
        return false;

    if (!ReflexDriverReady())
    {
        LOG_INFO("Reflex needs NVIDIA's nvapi");
        return false;
    }

    auto queryInterface = NvApiHooks::o_NvAPI_QueryInterface;

    o_SetAsyncFrameMarker = GET_INTERFACE(NvAPI_D3D12_SetAsyncFrameMarker, queryInterface);
    o_GetSleepStatus = GET_INTERFACE(NvAPI_D3D_GetSleepStatus, queryInterface);
    o_SetReflexSync = GET_INTERFACE(NvAPI_D3D_SetReflexSync, queryInterface); // Optional, R530+

    if (o_SetAsyncFrameMarker == nullptr || o_GetSleepStatus == nullptr)
        return false;

    device = pDevice;
    LOG_INFO("Reflex initialized");
    return true;
}

void Reflex::deinit()
{
    {
        std::lock_guard lock(pacerMutex);
        pacer.reset();
    }
    // Leave the driver without low latency for the next output
    if (device != nullptr)
    {
        NV_SET_SLEEP_MODE_PARAMS params {};
        params.version = NV_SET_SLEEP_MODE_PARAMS_VER;
        ReflexHooks::nvapiSetSleepMode(device, &params);
    }

    device = nullptr;
    last_set_result = NVAPI_NO_IMPLEMENTATION;
    LOG_INFO("Reflex deinitialized");
}

bool Reflex::is_enabled()
{
    auto force = RealReflexForceState();
    return force != ForceReflex::InGame ? force == ForceReflex::ForceEnable : low_latency_enabled;
}

void Reflex::apply_sleep_mode()
{
    if (device == nullptr || !sleep_mode_known)
        return;

    NV_SET_SLEEP_MODE_PARAMS params {};
    params.version = NV_SET_SLEEP_MODE_PARAMS_VER;
    params.bLowLatencyMode = is_enabled();
    params.bLowLatencyBoost = sleep_mode.low_latency_boost;
    params.minimumIntervalUs = sleep_mode.minimum_interval_us;
    params.bUseMarkersToOptimize = sleep_mode.use_markers_to_optimize;
    params.bUseMinQueueTime = sleep_mode.use_min_queue_time;

    auto result = ReflexHooks::nvapiSetSleepMode(device, &params);
    last_set_result = result;
    applied_enabled = params.bLowLatencyMode;

    LOG_INFO("Reflex sleep mode, low latency: {}, boost: {}, interval: {} us, result: {}", (int) params.bLowLatencyMode,
             (int) params.bLowLatencyBoost, params.minimumIntervalUs, (int) result);
}

void Reflex::get_sleep_status(SleepParams* sleep_params)
{
    NV_GET_SLEEP_STATUS_PARAMS status {};
    status.version = NV_GET_SLEEP_STATUS_PARAMS_VER;

    if (device == nullptr || o_GetSleepStatus(device, &status) != NVAPI_OK)
    {
        sleep_params->low_latency_enabled = is_enabled();
        return;
    }

    sleep_params->low_latency_enabled = status.bLowLatencyMode;
    sleep_params->fullscreen_vrr = status.bFsVrr;
    sleep_params->control_panel_vsync_override = status.bCplVsyncOn;
    sleep_params->sleep_interval_us = status.sleepIntervalUs;
    sleep_params->use_game_sleep = status.bUseGameSleep;
    sleep_params->fullscreen_i_flip = status.bFullscreenIFlip;
    sleep_params->fg_multiplier = status.fgMultiplier;
}

void Reflex::set_sleep_mode(SleepMode* sleep_mode)
{
    // Some games set the same sleep mode every frame
    if (sleep_mode_known && is_enabled() == applied_enabled && *sleep_mode == this->sleep_mode)
        return;

    low_latency_enabled = sleep_mode->low_latency_enabled;
    this->sleep_mode = *sleep_mode;
    sleep_mode_known = true;
    apply_sleep_mode();
}

void Reflex::sleep(std::optional<uint32_t> frame_id)
{
    if (device == nullptr)
        return;

    // Force State in the menu can change at any time
    if (sleep_mode_known && is_enabled() != applied_enabled)
        apply_sleep_mode();

    const auto epoch = FgDiagnostics::SleepEpoch();
    const double adaptiveUs = FgDiagnostics::PaceAtSleep(epoch) ? adaptiveWait(epoch) : -1;
    if (!FgDiagnostics::Enabled())
    {
        ReflexHooks::nvapiSleep(device, epoch);
        return;
    }
    const double start = FgDiagnostics::BypassSleep(epoch) ? 0 : Util::MillisecondsNow();
    const auto result = ReflexHooks::nvapiSleep(device, epoch);
    const double sleepUs = !FgDiagnostics::BypassSleep(epoch) && result == NVAPI_OK
                               ? (Util::MillisecondsNow() - start) * 1000 : -1;
    RecordFgTiming(device, sleepUs,
                   { sleep_mode_known, applied_enabled, sleep_mode.low_latency_boost, sleep_mode.minimum_interval_us },
                   last_set_result, o_GetSleepStatus, epoch, adaptiveUs);
}

void Reflex::set_marker(IUnknown* pDevice, const MarkerParams& marker_params)
{
    NV_LATENCY_MARKER_PARAMS params {};
    params.version = NV_LATENCY_MARKER_PARAMS_VER;
    params.frameID = marker_params.frame_id;
    params.markerType = (NV_LATENCY_MARKER_TYPE) marker_params.marker_type; // Enums match

    if (auto target = pDevice != nullptr ? pDevice : device)
    {
        if (params.markerType != SIMULATION_START)
        {
            ReflexHooks::nvapiSetLatencyMarker(target, &params);
            return;
        }
        const auto epoch = FgDiagnostics::SleepEpoch();
        const bool pace = FgDiagnostics::PaceAtMarker(epoch) && device && device == target && params.frameID;
        const bool log = FgDiagnostics::Enabled();
        const bool feedback = pace && FgDiagnostics::Version(epoch) == FgDiagnostics::AdaptiveVersion::V6;
        const double entry = pace && (log || feedback) ? Util::MillisecondsNow() : 0;
        const double adaptiveUs = pace ? adaptiveWait(epoch, params.frameID, entry) : -1;
        const double cost = pace && log ? (Util::MillisecondsNow() - entry) * 1000 : -1;
        ReflexHooks::nvapiSetLatencyMarker(target, &params);
        if (log)
            RecordFgTiming(device ? device : target, -1,
                           { sleep_mode_known, applied_enabled, sleep_mode.low_latency_boost, sleep_mode.minimum_interval_us },
                           last_set_result, o_GetSleepStatus, epoch, adaptiveUs, pace ? params.frameID : 0, cost);
    }
}

void Reflex::set_async_marker(IUnknown* pCommandQueue, const MarkerParams& marker_params)
{
    NV_ASYNC_FRAME_MARKER_PARAMS params {};
    params.version = NV_ASYNC_FRAME_MARKER_PARAMS_VER;
    params.frameID = marker_params.frame_id;
    params.markerType = (NV_LATENCY_MARKER_TYPE) marker_params.marker_type;

    if (pCommandQueue != nullptr)
        o_SetAsyncFrameMarker((ID3D12CommandQueue*) pCommandQueue, &params);
}

void Reflex::set_reflex_sync(uint32_t frameMultiplier) const
{
    if (o_SetReflexSync == nullptr || device == nullptr)
        return;

    // Only the multiplier, the rest stays 0 as DLSSG sends it
    NV_SET_REFLEX_SYNC_PARAMS params {};
    params.version = NV_SET_REFLEX_SYNC_PARAMS_VER;
    params.fgMultiplier = (NvU8) frameMultiplier;

    auto result = o_SetReflexSync(device, &params);

    // Once per change: whether the driver knows the generated frames
    static std::atomic<uint32_t> lastLogged { 0 };

    if (lastLogged.exchange(frameMultiplier) != frameMultiplier)
        LOG_INFO("Reflex Sync frame multiplier: {}, result: {}", frameMultiplier, (int) result);
}

NvAPI_Status Reflex::get_latency(NV_LATENCY_RESULT_PARAMS* latency_params) const
{
    if (device == nullptr)
        return NVAPI_INVALID_ARGUMENT;

    return ReflexHooks::nvapiGetLatency(device, latency_params);
}
