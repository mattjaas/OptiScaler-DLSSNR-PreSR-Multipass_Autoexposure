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
  Modules lists known DLLs loaded in the game. Neither proves recording. Only
  allowlisted names are logged. Other clients are shown by PID. No screen pixels,
  window titles or paths are collected.
- Copy and VideoEncode use Windows GPU Engine counters on the primary adapter.
  Each shows the busiest engine after summing clients on that engine. Client
  percentages sum across engines and can exceed 100%. Small unknown clients
  below 1% are omitted from the breakdown. Missing counters appear as n/a.
- NVIDIA indices are NVML device indices, which can differ from Windows numbering.
  GPU and NVENC usage are driver samples with independent averaging periods.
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
