# Diagnosing lower GPU usage with DLSS-G

Open **Frame Generation → DLSS-G diagnostics** and enable **Log FG timings (this session)**.
The switch starts off each launch. The menu can be closed while recording. Turn it off
to stop. The feature needs a DirectX game sending Sleep or simulation markers through
OptiScaler's NVIDIA Reflex output. The control is disabled outside D3D11 and D3D12.

Use the same scene, resolution, refresh rate, frame cap and Reflex settings. After
warming up, record 20 seconds each with FG off, on, on, then off. Let each change
settle before comparing windows. Save the lines containing `[FG timings]` from
`OptiScaler.log` at Info level. Record displayed FPS and GPU utilisation separately.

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
