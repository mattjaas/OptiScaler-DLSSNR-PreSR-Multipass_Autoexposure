#include "pch.h"
#include <framegen/dlssg/FgDiagnostics.h>
#include <framegen/dlssg/FgCapture.h>

// Host only. Synthetic driver timestamps in microseconds.
struct Report
{
    uint64_t gpuRenderStartTime = 0, gpuRenderEndTime = 0;
    uint32_t gpuFrameTimeUs = 0, gpuActiveRenderTimeUs = 0, aiFrameTimeUs = 0;
    uint64_t simStartTime = 0, simEndTime = 0, renderSubmitStartTime = 0, renderSubmitEndTime = 0;
    uint64_t presentStartTime = 0, presentEndTime = 0;
    uint64_t inputSampleTime = 0;
};

int main()
{
    using namespace FgDiagnostics;
    if (Enabled())
        return 1;
    int calls = 0;
    auto sleep = [&] { return RunD3DSleep(SleepEpoch(), 0, [&] { ++calls; return -3; }); };
    if (BypassSleep(SleepEpoch()) || sleep() != -3 || calls != 1)
        return 30;
    SelectSleep(true, false);
    if (sleep() != 0 || calls != 1 || skippedSleeps.load() != 0 || Enabled())
        return 31;
    generation.fetch_add(1);
    if (sleep() != 0 || calls != 1 || skippedSleeps.load() != 1)
        return 32;
    const auto prior = SleepEpoch();
    SelectSleep(false, false);
    if (sleep() != -3 || calls != 2 || skippedSleeps.load() != 1 || !Enabled())
        return 33;
    SelectSleep(true, false);
    if (prior == SleepEpoch() || !BypassSleep(SleepEpoch()))
        return 34;
    SelectSleep(true, true);
    if (!Adaptive(SleepEpoch()) || sleep() != 0 || calls != 2)
        return 35;
    if (AdaptiveV2(SleepEpoch()))
        return 44;
    const auto original = SleepEpoch();
    SelectSleep(true, true, true);
    if (!AdaptiveV2(SleepEpoch()) || !Adaptive(SleepEpoch()) || sleep() != 0 || calls != 2)
        return 45;
    SelectSleep(true, true);
    if (original == SleepEpoch() || AdaptiveV2(SleepEpoch()))
        return 46;
    SelectSleep(true, false, true);
    if (Adaptive(SleepEpoch()) || AdaptiveV2(SleepEpoch()))
        return 47;
    SelectSleep(false, true);
    if (Adaptive(SleepEpoch()) || BypassSleep(SleepEpoch()))
        return 36;
    AdaptiveBudget budget;
    for (int i = 0; i < 3; ++i)
        budget.Update(24800, 23791, 23940);
    if (budget.Plan(2000) != 0)
        return 37;
    for (int i = 0; i < 30; ++i)
        budget.Update(24800, 23791, 23940);
    const double steady = budget.Plan(3000);
    if (steady < 14879 || steady > 14881 || budget.Plan(24800) < 799 || budget.Plan(26000) != 0 ||
        budget.Plan(-100) != 0 || budget.Plan(NAN) != 0)
        return 38;
    // At a fixed Present cadence the initial wait must grow, even when the CPU
    // spends a whole frame in Present. A late frame must not be delayed further.
    double previous = 0;
    for (int i = 0; i < 30; ++i)
        previous = budget.Plan(24800 - previous);
    if (previous != steady || budget.Plan(30000) != 0)
        return 43;
    budget.Update(31670, 23963, 90);
    if (budget.Plan(3000) >= steady / 2)
        return 39;
    budget.Update(24800, 23791, NAN);
    if (budget.Plan(0) || budget.warmup)
        return 40;
    for (int i = 0; i < 40; ++i)
        budget.Update(50000, 49000, 46000);
    if (budget.Plan(0) != 16000)
        return 41;
    budget.Update(20000, 21000, 500);
    if (budget.Plan(0))
        return 42;
    AdaptiveBudgetV2 v2;
    for (int i = 0; i < 4; ++i)
        v2.Update(23000, 22000, 22000, 67000, 24000);
    if (v2.Plan(0) != 0)
        return 48;
    // Controlled simulation: a 23 ms GPU cadence and a wall-clock Present
    // absorbing the unused time. Test convergence, not measured game latency.
    double shift = 0;
    for (int batch = 0; batch < 35; ++batch)
    {
        v2.Update(23000, 22000, 22000 - shift, 67000 - shift, 24000);
        for (int i = 0; i < 7; ++i)
        {
            double wait = v2.Plan(23000 - shift);
            if (wait < 0 || wait > 19000 || wait > shift + 351)
                return 49;
            shift = wait;
        }
    }
    if (shift < 17500 || shift > 18900 || v2.Plan(27000) || v2.Plan(NAN))
        return 50;
    v2.ObserveWake(10000, 10200);
    if (v2.overshoot != 40)
        return 51;
    v2.Update(24000, 22000, 7000, 52000, 28000);
    if (v2.Plan(10000) >= 12500)
        return 52;
    v2.Update(23000, 22000, 15000, 0, 24000);
    if (v2.Plan(1) || v2.warmup)
        return 53;
    FrameTimes times;
    if (times.P99Ms() != -1)
        return 54;
    for (unsigned i = 100; i; --i)
        times.Add(i * 1000);
    if (times.P99Ms() != 99)
        return 55;
    generation.fetch_add(1);
    struct Driver
    {
        bool bLowLatencyMode = true, bUseGameSleep = false;
        unsigned sleepIntervalUs = 17234;
        uint8_t fgMultiplier = 2;
        bool bFsVrr = true, bCplVsyncOn = false, bFullscreenIFlip = true;
    } driver;
    if (std::string(StreamlineLabel()) != "n/a")
        return 25;
    gameStreamline = StreamlineMode::Boost;
    if (std::string(StreamlineLabel()) != "ON+Boost")
        return 26;
    gameStreamline = StreamlineMode::Unknown;
    const ReflexMode requested { true, true, false, 0 }, sent { true, false, false, 16667 };
    const auto report = ReflexReport(requested, sent, -1, driver, 0);
    if (report != "Input=ON boost=OFF capUs=0 | Output=OFF boost=OFF capUs=16667 setResult=-1 | "
                  "Driver=ON gameSleep=no sleepUs=17234 fgMultiplier=2 VRR=yes forcedVSync=no iFlip=yes")
        return 27;
    if (ReflexReport({}, {}, 0, driver, -3) != "Input=n/a | Output=n/a | Driver=n/a getResult=-3")
        return 28;
    driver.bLowLatencyMode = false;
    if (ReflexReport(sent, requested, 0, driver, 0).find("Driver=OFF") == std::string::npos)
        return 29;
    if (!FgCapture::KnownProcess(L"steelseriesgg.EXE") || FgCapture::KnownProcess(L"notobs64.exe"))
        return 21;
    FgCapture::Sample sample;
    LUID adapter { 42, 0 };
    sample.Read(adapter, L"pid_3_luid_0x00000000_0x0000002b_phys_0_eng_1_engtype_Copy", 44);
    sample.Read(adapter, L"pid_3_luid_0x0_0x2a_phys_0_eng_1_engtype_Copy", NAN);
    sample.Read(adapter, L"pid_3_luid_0x0_0x2a_phys_0_eng_1_engtype_3D", 78);
    if (sample.copy.Peak() != -1 || sample.encode.Peak() != -1)
        return 22;
    sample.Read(adapter, L"pid_3_luid_0x00000000_0x0000002a_phys_0_eng_1_engtype_Copy", 44);
    sample.Read(adapter, L"pid_4_luid_0x0_0x2a_phys_0_eng_1_engtype_Copy#1", 10);
    sample.Read(adapter, L"pid_4_luid_0x0_0x2a_phys_1_eng_1_engtype_Copy", 40);
    sample.Read(adapter, L"pid_5_luid_0x0_0x2a_phys_0_eng_3_engtype_videoencode", 0);
    if (sample.copy.Peak() != 54 || sample.copy.clients[4] != 50 || sample.encode.Peak() != 0)
        return 23;
    sample.Read(adapter, L"pid_5_luid_0x0_0x2a_phys_0_eng_3_engtype_VideoEncode", 102);
    if (sample.encode.Peak() != 100)
        return 24;
    sample.Read(adapter, L"pid_4_luid_0x0_0x2a_phys_0_eng_1_engtype_3D", 2);
    sample.Read(adapter, L"pid_4_luid_0x0_0x2a_phys_0_eng_2_engtype_Compute_0", 40);
    sample.Read(adapter, L"pid_4_luid_0x0_0x2a_phys_0_eng_3_engtype_Compute_1", 15);
    sample.Read(adapter, L"pid_4_luid_0x0_0x2b_phys_0_eng_4_engtype_3D", 99);
    if (sample.graphics.at({0, 1}).Usage(3) != 78 || sample.graphics.at({0, 1}).Others(3) != 2 ||
        sample.compute.size() != 2 || sample.compute.at({0, 2}).Others(3) != 40 ||
        sample.busiest.at(4).value != 40 || sample.graphics.size() != 1)
        return 56;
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
    data[1].inputSampleTime = 500;
    history.Read(data, w);
    history.Read(data, w);
    if (w.frames != 1 || w.gpuFrame.MeanMs() != 10 || w.active.MeanMs() != 8 || w.fg.MeanMs() != 1 ||
        w.internalGap.MeanMs() != 0.5 || w.between.MeanMs() != 1.5 || w.simulation.MeanMs() != 2 ||
        w.submit.MeanMs() != 2 || w.present.MeanMs() != 0.5 || w.simToGpuEnd.MeanMs() != 19 ||
        w.inputToGpuEnd.MeanMs() != 19.5 || w.inputToGpuEnd.n != 1)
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
    std::cout << "PASS: adaptive V1/V2, P99, Sleep bypass, Reflex, GPU clients, history and GPU gaps\n";
}
