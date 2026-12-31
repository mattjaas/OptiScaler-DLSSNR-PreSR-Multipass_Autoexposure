# Diagnosing lower GPU usage with DLSS-G

Open **Frame Generation → DLSS-G diagnostics** and enable **Log FG timings (this session)**.
The switch starts off each launch. The menu can be closed while recording. Turn it off
to stop. Only the timing report needs a DirectX game sending Sleep or simulation markers through
OptiScaler's NVIDIA Reflex output. The control is disabled outside D3D11 and D3D12.

Use the same scene, resolution, refresh rate, frame cap and Reflex settings. After
warming up, record 20 seconds each with FG off, on, on, then off. Let each change
settle before comparing windows. Save the lines containing `[FG timings]` from
`OptiScaler.log` at Info level together with the corresponding `[FG capture]` lines.
Record displayed FPS separately.

## Bypass Reflex Sleep

**Bypass Reflex Sleep** in the same card is an independent, experimental D3D11/D3D12
switch. It starts off at launch and is never saved to a profile. While on, intercepted
NVAPI D3D Sleep calls return success without calling the driver. This applies even
when logging or FG is off. It leaves SetSleepMode, markers, Vulkan and other wait
mechanisms alone. It can increase input latency, disturb pacing or remove a cap
implemented via Reflex Sleep. Turn it off after testing.

Keep FG and the scene fixed. Enable timing logs and compare bypass off, on, then
off for 20 seconds each. Wait for fresh timing windows after each change. The
timing report resets on toggle, while the capture worker continues. `Bypass=ON`
shows the setting. `skipped` counts intercepted D3D calls skipped across the process
since the previous report or reset, including the initial warmup. A zero count
does not confirm a bypass took place. Skipped calls contribute no Sleep duration.

## Adaptive CPU wait

With native DLSS-G active, select **Bypass Reflex Sleep** and then **Adaptive CPU wait**
on the D3D Reflex output. Both switches default to off each launch. Turning off the
parent clears both. Adaptive mode works independently of logging. V1–V3 and V7–V8 wait on
the D3D Reflex output's Sleep path. V4–V6 wait at simulation start. Missing FG
telemetry or sustained missing timing data leaves full bypass.

The controller polls NVAPI frame history at most once per 160 ms while active.
The original V1 learns the GPU's non-active fraction over three batches with no added wait.
It gradually shifts waiting to the Sleep call before simulation, using a Windows
high-resolution timer without spinning. It reduces the delay when GPU gaps grow
or Present has little remaining wait. The requested delay is bounded by 60% of
the estimated frame period and 16 ms. These are experimental tuning choices.
The timer is reused until output teardown. The controller resets on mode changes,
long pauses and FG multiplier changes.

Keep bypass on and compare adaptive off/on/on/off in the same scene. Allow at
least 6 seconds after each change, then record 20 seconds per segment. Compare
GPU frame time, active time and gaps with the average actual adaptive wait,
Present and the intervals from input sampling or simulation start to GPU render
completion. Missing timestamps show n/a. These intervals exclude display latency.
Check mouse response and frame pacing in motion too. A shorter Present alone
does not prove an improvement. Revert to full bypass if throughput suffers.

### Choosing an adaptive variant

Leave **Bypass Reflex Sleep** and **Adaptive CPU wait** enabled. Choose V1 through V8
under **Adaptive variant**. The selector requires active native DLSS-G and D3D
Reflex output. The options are session-only. Clearing either parent returns the
selection to V1. Each change resets timing history.

V2 learns the baseline over four batches, then schedules the next release relative
to the previous one. It targets a simulation-to-GPU-end interval of about 2.1
rendered frames. It uses small timing adjustments, compensates for observed timer
overshoot and shortens the wait when GPU gaps or peak times rise. Requests are
limited to 82% of the estimated period and 19 ms. Missing simulation markers
disable the extra wait. The target does not guarantee a particular latency or FPS.

V3 targets about 1.9 rendered frames from simulation start to GPU completion.
After four warmup batches it filters the queue timing error and spreads small
corrections across frames. It tolerates a single moderate peak and retreats on
repeated peaks, large GPU gaps or very short Present. The wait is recalculated
on each Sleep call, so elapsed CPU work reduces the remaining wait. The request
cannot exceed 92% of the estimated period or 24 ms. Missing simulation markers
leave full bypass active. Reaching 50 ms depends on the workload and frame rate.

V4 uses the D3D Reflex SIMULATION_START marker with a nonzero frame ID, even
when the game does not call Sleep. It bypasses Sleep without an additional wait
there. The marker is forwarded after the wait. V4 warms up over four batches,
aims for 48 ms bounded to 1.90–2.25 rendered frames, and limits delay using
elapsed CPU time, the available simulation timing and GPU workload. Long CPU
simulation, large idle gaps, severe frame spikes or missing timing batches
can suppress waiting. V4 does not require long Present calls. The requested
wait is capped at 90% of the estimated period and 24 ms.

V5 uses the same marker as V4. It learns the GPU idle fraction over four
batches, then raises the wait ceiling by up to 1.8 ms per healthy batch.
It uses elapsed time since the last release without subtracting the entire
simulation duration. The simulation-to-GPU-end target is 47.5 ms bounded
to 1.32–2.10 GPU frame periods. Excess idle time or frame spikes reduce
the wait. Large stalls suspend waiting for two healthy batches. Changing
the NR enable switch resets the timing history in either direction.

V6 matches pre-marker time to NVAPI frame IDs even with logging off. It
estimates queue pressure from marker entry to GPU completion minus GPU active
time, divided by the estimated frame period. This includes CPU work and is
only a proxy. After four warmup batches, V6 tests a higher wait ceiling
when the interval exceeds 47.5 ms and pressure exceeds 0.55 periods.
It skips one mixed batch and evaluates two more. An increase in measured
wait of over 0.25 ms must save at least 0.25 ms including that wait.
A regression over 0.5 ms also rolls back the trial. GPU idle time and
frame spikes reduce or suspend waiting. Missing matches suspend waiting.
Changing NR or the FG multiplier clears the controller and frame history.

V7 runs the V3 controller only on D3D Reflex Sleep calls. Without Sleep it
does no pacing or controller polling. Optional timing logs can still collect
markers. The simulation-to-GPU-end target is 47.5 ms bounded to 1.5–1.9
estimated frame periods. V7 limits the next batch using the previous mean
wait (including skipped waits) and Present time, reserving at least 1 ms
or 5% of a period for variation. Growth is capped at 2 ms or 8% of a period,
whichever is smaller. Extra GPU gaps, repeated slow frames and short Present
reduce the limit. Missing reports or excessive timer overshoot restart warmup.

V8 runs the original V3 controller with only its target changed to V7's
47.5 ms bounded to 1.5–1.9 estimated frame periods. It retains V3's wait
limits, filtering and wake correction. It only paces on Sleep calls.

In `[FG gameplay]`, `site` identifies where the selected variant can wait.
`delayed` counts actual waits over eligible samples. In V4–V6, `skipped=0` is
normal if the game stops calling Sleep. `Marker entry to GPU end` adds the
measured pre-marker overhead and wait to the simulation interval using matching
driver frame IDs. Check the matched count. Neither metric proves a reduction
in input latency. If input is sampled before this marker, a shorter reported
simulation interval may simply reflect the shifted timestamp and input latency
can increase. Compare steering response and actual displayed frame pacing.

Compare V3/V8/V8/V3 to isolate the target change, or V7/V8/V8/V7 to isolate
the wait limits, with the same camera and settings. Check `skipped` and
`delayed` to distinguish active pacing from periods without Sleep. Repeat the same NR
switch at the same point in each run and analyze each load separately.
Allow 6 seconds to settle
and record 20 seconds per segment. Then repeat a 60–90 second gameplay route
with turns and changing CPU load for each mode. Keep the route comparison
separate from static results. The log shows `variant` and the nearest-rank
GPU frame P99 in each reporting window. With fewer than 100 samples this is the
maximum. This is a render completion interval, not a displayed frame interval.
Compare actual displayed FPS, camera motion and mouse response as well.

With logging enabled, `[FG gameplay]` includes per-window P95 values for GPU
frame time, CPU simulation markers and simulation-to-GPU-end time.
`Sim to GPU end <50ms` excludes the pre-marker wait. The separate
`entry <50ms` fraction includes it for matched frames. Sum numerators
and denominators separately across windows. Missing markers can yield 0/0.
Percentiles use up to 1024 valid samples per metric per window. They cannot
be averaged to obtain a whole-run percentile. The CPU interval includes waits
between markers and does not measure CPU utilisation.

## Reflex

Each timing window includes a separate `[FG Reflex]` snapshot. These are the latest
observations at report time, not averages. Ignore windows spanning an FG change.

- Streamline shows the game's last observed Reflex option before overrides, when
  the Streamline hook sees it. This is not a direct read of the game's menu.
- Input is the last game-side D3D SetSleepMode request on the same device, before
  OptiScaler adjusts it. A missing request, device mismatch or busy lock yields n/a.
- Force is the current OptiScaler Reflex override. Output is the last mode sent by
  the D3D Reflex output with its requested cap in microseconds. A nonzero setResult
  indicates failure. Other callers can change the driver state independently.
- Driver comes from a direct GetSleepStatus call once per timing window. A failed
  query shows n/a and its error code. This API exposes low latency, game sleep,
  the latest sleep interval, FG multiplier, fullscreen VRR, forced VSync and iFlip.
  It does not report Boost. The sleep interval is distinct from a requested cap
  and from the CPU wall time in Sleep.

The switch does not change Reflex settings. Last-request metadata is retained
when the game sets a mode before monitoring. No additional polling occurs while off.

## Capture and overlays

The same switch starts a below-normal priority worker. It samples about every two
seconds even without Reflex. Off signals cancellation without waiting on the render
thread. After any in-flight call finishes the worker releases its counters, driver
library references and thread. No worker, timer, process scan or counter query runs
by default. The existing Reflex enable check is unchanged.

- Apps lists recognised recording, overlay and monitoring programs with PIDs.
  Modules lists known DLLs loaded in the game. Neither proves recording.
  While logging, GPU clients may appear by executable basename and PID. No screen
  pixels, window titles or paths are collected. Review logs before sharing.
- GPU processes ranks up to ten PIDs by their busiest engine on the primary
  adapter, including usage of at least 0.1%. 3D and Compute show separate
  physical GPU and engine indices. Each shows game and other usage on that
  engine. Other clients at or above 0.5% are listed individually. Components
  running inside the game share its PID. Missing counters appear as n/a.
  Engines can overlap. Do not add their percentages or subtract one from NVML.
- Copy and VideoEncode use Windows GPU Engine counters on the primary adapter.
  Each shows the busiest engine after summing clients on that engine. Client
  percentages sum across engines and can exceed 100%. Small unknown clients
  below 1% are omitted from the breakdown. Missing counters appear as n/a.
- NVIDIA indices are NVML device indices, which can differ from Windows numbering.
  NVML GPU represents the entire device. GPU and NVENC usage are driver samples
  with independent averaging periods, distinct from Windows engine counters.
  Sessions show encoder owners, resolution and average FPS when available.
  An encoder may be active for streaming or another application. Software recording
  can leave NVENC idle.

For example, disable Moments capture while keeping FG on and repeat the same
camera movement. Compare encoder sessions, Copy, GPU and frame timings before
and after. Re-enable capture and repeat to check whether the effect returns.

The driver history is sampled at most four times a second. Each line summarises
about two seconds of fresh reports. A new session, device or reported FG setting
starts with a half-second warm-up and discards existing history. The first
window can take longer. The FG setting is the last successful Streamline request.
Last presented is the most recent Streamline count, which can be stale.

- GPU frame measures time between GPU render completions. Active counts render work
  inside the driver's render interval. FG is the driver's separate AI frame time.
- Gaps in render subtract active time from the render interval. Between renders
  measures the positive gap from the previous completion to this render start.
  Other queues, FG and unrelated work may run in both gaps. Neither is whole-card idle time.
- CPU simulation, submission and Present come from driver markers. Reflex Sleep
  measures wall time around the actual driver Sleep call. Interval is the requested
  minimum in microseconds. Zero does not exclude other caps.
- Durations are means in milliseconds. The log adds peaks and sample counts.
  Stages can overlap. Do not sum them. Missing markers and zero GPU counters show
  as `n/a`. Without Reflex calls there is no timing report.

Large Sleep or Present times near a fixed displayed FPS suggest checking caps and
sync first. Longer gaps alone cannot identify a stalled queue. Confirm a suspected
queue dependency with a GPU timeline. This diagnostic adds no GPU submissions or waits.
