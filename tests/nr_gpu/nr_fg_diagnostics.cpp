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
    uint64_t frameID = 0;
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
    if (Version(SleepEpoch()) != AdaptiveVersion::V1)
        return 44;
    const auto original = SleepEpoch();
    SelectSleep(true, true, AdaptiveVersion::V2);
    if (Version(SleepEpoch()) != AdaptiveVersion::V2 || !Adaptive(SleepEpoch()) || sleep() != 0 || calls != 2)
        return 45;
    SelectSleep(true, true, AdaptiveVersion::V3);
    if (std::string(VariantLabel(SleepEpoch())) != "V3" || !Adaptive(SleepEpoch()) || sleep() != 0 || calls != 2)
        return 57;
    if (!PaceAtSleep(SleepEpoch()) || PaceAtMarker(SleepEpoch()))
        return 71;
    SelectSleep(true, true, AdaptiveVersion::V4);
    if (!PaceAtMarker(SleepEpoch()) || PaceAtSleep(SleepEpoch()) || std::string(VariantLabel(SleepEpoch())) != "V4" ||
        sleep() != 0 || calls != 2)
        return 72;
    SelectSleep(true, true, AdaptiveVersion::V5);
    const auto fifth = SleepEpoch();
    SelectSleep(true, true, AdaptiveVersion::V5);
    if (fifth == SleepEpoch() || !PaceAtMarker(SleepEpoch()) || PaceAtSleep(SleepEpoch()) ||
        std::string(VariantLabel(SleepEpoch())) != "V5")
        return 85;
    SelectSleep(true, true, AdaptiveVersion::V6);
    if (!PaceAtMarker(SleepEpoch()) || PaceAtSleep(SleepEpoch()) ||
        std::string(VariantLabel(SleepEpoch())) != "V6" || sleep() != 0 || calls != 2)
        return 95;
    SelectSleep(true, true, AdaptiveVersion::V7);
    if (PaceAtMarker(SleepEpoch()) || !PaceAtSleep(SleepEpoch()) ||
        std::string(VariantLabel(SleepEpoch())) != "V7" || sleep() != 0 || calls != 2)
        return 104;
    SelectSleep(true, true, AdaptiveVersion::V8);
    if (Version(SleepEpoch()) != AdaptiveVersion::V8 || PaceAtMarker(SleepEpoch()) || !PaceAtSleep(SleepEpoch()) ||
        std::string(VariantLabel(SleepEpoch())) != "V8" || sleep() != 0 || calls != 2)
        return 115;
    SelectSleep(true, true);
    if (original == SleepEpoch() || Version(SleepEpoch()) != AdaptiveVersion::V1)
        return 46;
    SelectSleep(true, false, AdaptiveVersion::V3);
    if (Adaptive(SleepEpoch()) || Version(SleepEpoch()) != AdaptiveVersion::V1)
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
    // Representative V2 reporting-window means (us), used only as fixed
    // controller inputs. They cannot reconstruct a game or its per-frame queue.
    AdaptiveBudgetV3 v3;
    for (int i = 0; i < 4; ++i)
        v3.Update(25290, 24350, 20980, 61300, 28290, 7);
    if (v3.Plan(0) != 0)
        return 58;
    for (int i = 0; i < 10; ++i)
        v3.Update(25290, 24350, 20980, 61300, 28290, 7);
    const double healthy = v3.Plan(17000);
    if (healthy < 8600 || healthy > 8641 || v3.Plan(27000) != 0 || v3.Plan(NAN) != 0)
        return 59;
    v3.Update(25290, 24350, 20980, 61300, 29940, 7);
    if (v3.Plan(17000) + 1 < healthy)
        return 60; // One moderately slow frame must not cause abrupt retreat.
    v3.Update(25290, 24350, 20980, 61300, 29940, 7);
    if (v3.Plan(17000) >= healthy)
        return 61;
    v3.Update(30000, 24350, 2000, 62000, 35500, 6);
    if (v3.Plan(17000) > 7000)
        return 62;
    v3.Update(25290, 24350, 20980, 0, 28290, 7);
    if (v3.Plan(0) || v3.warmup)
        return 63;
    // Idealised queue with periodic CPU spikes. Bound each delay and require
    // recovery rather than adding the missed deadline to the next delay.
    for (int i = 0; i < 4; ++i)
        v3.Update(25000, 24000, 23500, 68000, 26700, 7);
    double phase = 0;
    for (int batch = 0; batch < 80; ++batch)
    {
        v3.Update(25000, 24000, 23500 - phase, 68000 - phase, 26700, 7);
        for (int i = 0; i < 7; ++i)
        {
            const bool late = batch % 23 == 0 && i == 2;
            const double work = late ? 31000 : 25000 - phase;
            const double wait = v3.Plan(work);
            if (wait < 0 || wait > 23000 || (late && wait) || (!late && work + wait > 25351))
                return 64;
            phase = wait;
        }
    }
    if (68000 - phase > 50000 || 68000 - phase < 46000)
        return 65;
    v3.ObserveWake(10000, 10200);
    if (v3.wakeError != 50)
        return 66;
    v3.Update(12000, 11520, 8000, 28000, 13000, 13);
    if (v3.Plan(14000) != 0 || v3.Plan(0) > 11041)
        return 67;
    v3.Update(25000, 24000, 10000, 53000, 28000, 0);
    if (v3.Plan(0))
        return 68;
    // V8 changes only the V3 target. Test both bounds and the 47.5 ms plateau.
    for (double period : { 20000.0, 30000.0, 50000.0 })
    {
        AdaptiveBudgetV3 originalV3, v8;
        const double goal = period == 20000 ? 38000 : period == 30000 ? 47500 : 75000;
        for (int i = 0; i < 6; ++i)
        {
            originalV3.Update(period, period, 15000, goal, period, 5);
            v8.Update(period, period, 15000, goal, period, 5, true);
        }
        if (v8.queueError != 0 || v8.Plan(period - 5000) != 5000 || v8.Plan(period) != 0)
            return 116;
        if (period == 20000 ? originalV3.Plan(0) != v8.Plan(0) : originalV3.Plan(period - 5000) >= 5000)
            return 117;
        v8.ObserveWake(5000, 5200);
        if (v8.Plan(period - 5000) != 4950 || v8.Plan(0) > 24000)
            return 118;
    }
    AdaptiveBudgetV7 v7;
    auto updateV7 = [&](double frame, double active, double present, double latency) {
        Window batch;
        for (int i = 0; i < 6; ++i)
        {
            ++batch.frames;
            batch.gpuFrame.Add(frame);
            batch.active.Add(active);
            batch.present.Add(present);
            batch.simToGpuEnd.Add(latency);
        }
        v7.Update(batch);
    };
    for (int i = 0; i < 4; ++i)
        updateV7(28000, 27000, 22000, 64000);
    if (v7.Plan(0))
        return 105;
    // Idealized blocked Present: a wait before simulation displaces
    // equivalent blocking later in the frame, preserving GPU throughput.
    double shifted = 0;
    for (int batch = 0; batch < 40; ++batch)
    {
        updateV7(28000, 27000, 22000 - shifted, 64000 - shifted);
        if (v7.limit > shifted + 2001)
            return 106;
        for (int i = 0; i < 6; ++i)
        {
            const double work = 28000 - shifted;
            shifted = v7.Plan(work);
            if (shifted < 0 || work + shifted > 28351)
                return 107;
            if (shifted >= 250)
                v7.ObserveWake(shifted, shifted);
            else
                shifted = 0; // The timer is not armed for sub-250 us requests.
        }
    }
    if (64000 - shifted >= 50000 || 64000 - shifted < 45500 || v7.Plan(32000) || v7.Plan(NAN))
        return 108;
    updateV7(28000, 27000, 100, 64000);
    if (v7.Plan(0) > shifted * 0.71)
        return 109;
    updateV7(32000, 27000, 15000, 68000);
    if (v7.Plan(0))
        return 110;
    v7.Update({});
    if (v7.controller.warmup || v7.Plan(0))
        return 111;
    for (int i = 0; i < 6; ++i)
        updateV7(48000, 47000, 150, 100000);
    if (v7.Plan(12000))
        return 112;
    updateV7(48000, 47000, 20000, 100000);
    if (v7.Plan(12000) != 2000)
        return 113;
    v7.ObserveWake(2000, 4100);
    if (v7.Plan(0) || v7.controller.warmup)
        return 114;
    AdaptiveBudgetV4 v4;
    if (v4.Accept(0) || !v4.Accept(11) || v4.Accept(11))
        return 73;
    auto updateV4 = [&](double frame, double active, double cpu, double latency) {
        Window batch;
        for (int i = 0; i < 7; ++i)
        {
            ++batch.frames;
            batch.gpuFrame.Add(frame);
            batch.active.Add(active);
            batch.simulation.Add(cpu);
            batch.simToGpuEnd.Add(latency);
        }
        v4.Update(batch);
    };
    // Same 21.95 ms cadence in two gameplay windows. No Sleep or Present required.
    for (int i = 0; i < 4; ++i)
        updateV4(21950, 21440, 19140, 62760);
    if (v4.Plan(17000))
        return 74;
    updateV4(21950, 21440, 19140, 62760);
    if (v4.Plan(20000) < 1900 || v4.Plan(0) > 2461 || v4.Plan(23000) || v4.Plan(NAN))
        return 75;
    updateV4(21950, 21230, 10560, 45990);
    if (v4.Plan(21950) != 0)
        return 76;
    updateV4(21950, 21440, 21800, 62000);
    if (v4.Plan(0))
        return 77;
    updateV4(27000, 20500, 18000, 65000);
    if (v4.Plan(0))
        return 78;
    updateV4(21950, 21440, 16000, 62000);
    v4.Update({});
    if (v4.Plan(0) || !v4.Accept(1) || v4.warmup != 0)
        return 79;
    // Controlled producer with slack, then an abrupt CPU stall. A long
    // iteration must not carry a sleep debt into the following one.
    for (int i = 0; i < 4; ++i)
        updateV4(23500, 22000, 4000, 64790);
    double offset = 0;
    for (int batch = 0; batch < 45; ++batch)
    {
        updateV4(23500, 22000, 4000, 64790 - offset);
        for (int frame = 0; frame < 7; ++frame)
        {
            double us = v4.Plan(23500 - offset);
            if (us < 0 || us > offset + 401 || us > 19151)
                return 82;
            offset = us < 250 ? 0 : us;
        }
    }
    if (64790 - offset > 50000 || 64790 - offset < 46000 || v4.Plan(36000) || v4.Plan(23500) > 400)
        return 83;
    updateV4(23500, 22000, 23000, 65000);
    if (v4.Plan(4000) > 151)
        return 84;

    AdaptiveBudgetV5 v5;
    v5.lastMarker = 10;
    if (!v5.NeedsReset(11, true) || !v5.NeedsReset(9, false) || v5.NeedsReset(11, false))
        return 86;
    v5.nr = true;
    if (!v5.NeedsReset(11, false))
        return 87;
    auto updateV5 = [&](double frame, double active, double latency) {
        Window batch;
        for (int i = 0; i < 7; ++i)
        {
            ++batch.frames;
            batch.gpuFrame.Add(frame);
            batch.active.Add(active);
            batch.simulation.Add(22900);
            batch.simToGpuEnd.Add(latency);
        }
        v5.Update(batch);
    };
    for (int i = 0; i < 4; ++i)
        updateV5(23500, 22200, 64790);
    if (v5.Plan(4000))
        return 88;
    offset = 0;
    for (int i = 0; i < 24; ++i)
    {
        updateV5(23500, 22200, 64790 - offset);
        if (v5.limit > (i + 1) * 1800 || v5.Plan(NAN))
            return 89;
        for (int j = 0; j < 7; ++j)
        {
            const double us = v5.Plan(23500 - offset);
            offset = us >= 250 ? us : 0;
        }
    }
    if (64790 - offset > 50000 || 64790 - offset < 46000)
        return 90;
    updateV5(26000, 22200, 65000);
    if (v5.Plan(4000))
        return 91;
    for (int i = 0; i < 2; ++i)
    {
        updateV5(23500, 22200, 64790);
        if (v5.Plan(4000))
            return 92;
    }
    updateV5(23500, 22200, 64790);
    if (!v5.Plan(4000) || v5.Plan(34000) || v5.Plan(4000))
        return 93;
    for (int i = 0; i < 3; ++i)
        updateV5(23500, 22200, 64790);
    v5.Update({});
    if (v5.Plan(4000))
        return 94;

    AdaptiveBudgetV6 v6;
    auto updateV6 = [&](double entry, double cost, double frame = 23500, double active = 22200) {
        Window batch;
        for (int i = 0; i < 7; ++i)
        {
            ++batch.frames;
            batch.gpuFrame.Add(frame);
            batch.active.Add(active);
            batch.simToGpuEnd.Add(entry - cost);
            batch.arrivalToGpuEnd.Add(entry);
        }
        v6.Update(batch);
    };
    for (int i = 0; i < 4; ++i)
        updateV6(64000, 0);
    if (v6.Plan(0))
        return 96;
    updateV6(64000, 0);
    if (v6.Plan(0) != 2000 || v6.Plan(24000) || v6.Plan(NAN))
        return 97;
    // A shifted driver timestamp alone must not count as a win.
    for (int i = 0; i < 3; ++i)
        updateV6(64000, 2000);
    if (v6.Plan(0) || !v6.cooldown)
        return 98;
    for (int i = 0; i < 6; ++i)
        updateV6(64000, 0);
    updateV6(66000, 500);
    updateV6(62500, 2000);
    updateV6(62000, 2000);
    if (v6.Plan(0) != 2000 || v6.probe)
        return 99;
    updateV6(47000, 2000);
    updateV6(47000, 2000);
    if (v6.probe || v6.limit != 2000)
        return 100;
    updateV6(64000, 2000, 26000);
    if (v6.Plan(0))
        return 101;
    v6 = {};
    for (int i = 0; i < 5; ++i)
        updateV6(81000, 0, 35000, 34000);
    if (!v6.Plan(0))
        return 102;
    Window unmatched;
    unmatched.frames = 1;
    unmatched.simToGpuEnd.Add(80000);
    unmatched.gpuFrame.Add(35000);
    unmatched.active.Add(34000);
    v6.Update(unmatched);
    if (v6.Plan(0))
        return 103;
    MarkerCosts costs;
    costs.Save(263, 3500);
    costs.Save(7, 1200);
    if (costs.Lookup(263) != -1 || costs.Lookup(7) != 1200 || costs.Lookup(0) != -1)
        return 80;
    FrameTimes times;
    if (times.P99Ms() != -1)
        return 54;
    for (unsigned i = 100; i; --i)
        times.Add(i * 1000);
    if (times.P99Ms() != 99 || times.PercentileMs(95) != 95 || times.PercentileMs(0) != -1)
        return 55;
    GameplaySamples samples;
    Report marker {};
    marker.gpuFrameTimeUs = 25000;
    samples.Add(marker);
    marker.simStartTime = 1000;
    marker.simEndTime = 3000;
    marker.gpuRenderEndTime = 51000;
    samples.Add(marker);
    --marker.gpuRenderEndTime;
    samples.Add(marker);
    if (samples.below50 != 1 || samples.latency.count != 2 || samples.cpu.PercentileMs(95) != 2 ||
        samples.latency.PercentileMs(95) != 50 || samples.gpu.count != 3)
        return 69;
    samples.Reset();
    if (samples.below50 || samples.latency.count || samples.gpu.count || samples.cpu.count)
        return 70;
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
    data[1].frameID = 7;
    history.Read(data, w, nullptr, &costs);
    if (w.arrivalToGpuEnd.MeanMs() != 20.2 || w.arrivalToGpuEnd.n != 1 || w.arrivalBelow50 != 1)
        return 81;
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
    std::cout << "PASS: adaptive V1/V2/V3/V4/V5/V6/V7/V8, marker pacing, P99, Sleep bypass, Reflex, GPU clients and gaps\n";
}
