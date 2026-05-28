# Metrics

The metrics subsystem observes the rest of the application without
affecting its hot paths. It samples atomic counters from the network,
video, and render subsystems, aggregates per-frame trace samples into
HDR histograms, emits a one-line log summary on a configurable cadence,
and publishes a read-optimized buffer to the HUD's metrics panel.

The entire flow runs on a dedicated background thread (`Scheduler`).
Producers and consumers communicate exclusively through lock-free SPSC
data structures.

## Scope

| In scope                                                          | Out of scope                                          |
|-------------------------------------------------------------------|-------------------------------------------------------|
| Per-second log aggregation and per-frame trace histograms         | OS-level instrumentation (perf counters, ETW)         |
| Frame-trace channel from render thread -> metrics thread          | Tracing / OpenTelemetry export                        |
| Triple-buffered UI buffer published to the HUD                    | Persistent CSV / JSON metrics dump (designed but absent) |
| Network rate calculation (mbps, packets/sec)                      | GPU profiler integration                              |
| HDR histogram-based latency percentiles                           | Adaptive sampling, sample decimation                  |

## Status

- All subsystems already publish a `MetricsSnapshot` and report through the
  scheduler. The HUD metrics panel reads from the buffer published by the
  scheduler.
- MAVLink metrics are limited to UDP-level counters; nothing parses the
  payload yet, so per-message rates do not exist.
- `stats.csv` / CSV export referenced in the legacy plan is not implemented.

## Components

```mermaid
classDiagram
    class Scheduler~Mav,Vid,Renderer~ {
        +Scheduler(...)
        +start() void
        +stop() void
        -run_loop(stop_token) void
        -tick() void
        -drain_samples() void
        -collect_raw_snapshot() Snapshot
    }
    class ScheduleConfig {
        +ms drain_interval
        +ms log_interval
        +ms metrics_panel_interval
        +ms metrics_panel_rate_interval
        +ms log_latency_window
        +ms metrics_panel_latency_window
        +bool log_enabled
        +bool metrics_panel_enabled
    }
    class MetricsEngine {
        +record_frame_trace(FrameTrace) void
        +aggregator() FrameLatencyAggregator&
        +process(...) Snapshot
    }
    class FrameLatencyAggregator {
        +record(FrameTrace) void
        +summary(now, window, drops) FrameLatencySummary
        +sample_at_offset(i) RecordedSample*
        +count() size_t
    }
    class DurationHistogram {
        +clear() void
        +record(ms) void
        +summary() DurationSummary
    }
    class SampleChannel~Sample,Cap~ {
        +publisher() Publisher
        +publish(Sample) bool
        +drain(Sink) size_t
        +dropped_samples() uint64
    }
    class Publisher {
        +publish(Sample) bool
    }
    class RateCalculator {
        +build(Snapshot) Snapshot
    }
    class MetricsFormatter {
        +format(UIMetricsBuffer&, Snapshot, engine, net_hist, cap) void
    }
    class UIMetricsBuffer {
        +video_line1/2/3
        +net_line1/2/3
        +stage_line1/2/3
        +latency_history_ms[100]
        +net_history_kbps[100]
        +Snapshot snapshot
        +bool is_valid
    }
    class SnapshotLogger {
        +publish(Snapshot) void
    }
    class MetricsPanelModel {
        +publish_buffer(UIMetricsBuffer) void
        +acquire_latest() UIMetricsBuffer*
        +drain() void
    }

    Scheduler *-- ScheduleConfig
    Scheduler *-- MetricsEngine
    Scheduler *-- RateCalculator
    Scheduler ..> SnapshotLogger : publish per log interval
    Scheduler ..> MetricsFormatter : per panel interval
    Scheduler ..> MetricsPanelModel : publish UIMetricsBuffer
    Scheduler ..> SampleChannel : drain
    MetricsEngine *-- FrameLatencyAggregator
    FrameLatencyAggregator *-- DurationHistogram : 16
    SampleChannel +-- Publisher
    MetricsFormatter ..> UIMetricsBuffer
```

## End-to-end data flow

```mermaid
flowchart LR
    subgraph Producers
        Net["UDP receivers<br/>(counters, state)"]
        Vid["VideoPipeline<br/>+ depayloader<br/>+ decoder"]
        Ren["Renderer<br/>(submit/present counters)"]
        Trace["Render thread<br/>FrameTrace publisher"]
    end

    subgraph SchedThread["Metrics scheduler thread"]
        Engine["MetricsEngine<br/>+ FrameLatencyAggregator"]
        Rates["RateCalculator"]
        Fmt["MetricsFormatter"]
        Log["SnapshotLogger"]
    end

    Net -- "snapshot()<br/>(atomic counters)" --> Engine
    Vid -- "snapshot()<br/>(atomic counters)" --> Engine
    Ren -- "snapshot()<br/>(atomic counters)" --> Engine
    Trace -- "FrameTrace<br/>(SampleChannel SPSC)" --> Engine

    Engine -- "Snapshot" --> Rates
    Rates -- "Snapshot" --> Fmt
    Rates -- "Snapshot" --> Log

    subgraph Consumers
        Sp["spdlog (file + stdout)"]
        HUD["HUD MetricsPanel"]
    end

    Log --> Sp
    Fmt -- "UIMetricsBuffer<br/>(triple-buffered)" --> HUD
```

## Scheduler

`Scheduler` ([scheduler.h](../../src/metrics/scheduler.h)) is the only
thread the metrics layer owns. It is templated on the three sources it
samples (MAVLink receiver, video pipeline, renderer) so each `snapshot()`
call stays monomorphic. The constructor takes references; the scheduler
does not own those subsystems.

The thread loops:

1. Compute `next_due()` as `min(next_drain, next_log,
   next_metrics_panel)`, bounded by a 500ms idle cap.
2. `wait_until(next_due)` on a condition variable using the jthread's
   `stop_token`.
3. On wake, call `tick()`:
   - Drain any pending `FrameTrace` samples through `MetricsEngine::record_frame_trace`.
   - If a log tick is due, call `collect_raw_snapshot`, apply `log_rates_` (rate calculator), and `SnapshotLogger::publish`.
   - If a panel tick is due, call `collect_raw_snapshot` again,
     apply `metrics_panel_rates_`, run `MetricsFormatter::format` to
     produce a `UIMetricsBuffer`, and `metrics_panel_.publish_buffer`.
4. Advance the relevant `next_*` deadlines.

```mermaid
sequenceDiagram
    participant Sch as Scheduler thread
    participant Ch as SampleChannel<FrameTrace>
    participant Eng as MetricsEngine
    participant Vid as VideoPipeline
    participant Ren as Renderer
    participant Mav as MAVLink UdpReceiver
    participant Log as SnapshotLogger
    participant Fmt as MetricsFormatter
    participant MP as MetricsPanelModel

    loop until stop_token
        Sch->>Sch: wait_until(next_due)
        Sch->>Ch: drain(record_frame_trace)
        Ch-->>Eng: FrameTrace stream
        alt log tick due
            Sch->>Vid: snapshot()
            Sch->>Mav: snapshot()
            Sch->>Ren: snapshot()
            Sch->>Eng: process(...) -> Snapshot
            Sch->>Log: publish(Snapshot)
        end
        alt panel tick due
            Sch->>Vid: snapshot()
            Sch->>Mav: snapshot()
            Sch->>Ren: snapshot()
            Sch->>Eng: process(...) -> Snapshot
            Sch->>Sch: shift net_history[], append latest mbps
            Sch->>Fmt: format(UIMetricsBuffer, snapshot, ...)
            Sch->>MP: publish_buffer(UIMetricsBuffer)
        end
    end
```

The scheduler reads atomic counter snapshots through each source's
`snapshot()` member. Those calls are non-blocking (`load(memory_order_relaxed)`
on cache-line-isolated atomics) and produce a stable `MetricsSnapshot`
struct that the scheduler bundles into a `metrics::Snapshot`.

### Default intervals

`ScheduleConfig` defaults are tuned for a smooth on-screen panel:

| Field                              | Default        | Effect                                                                |
|------------------------------------|----------------|-----------------------------------------------------------------------|
| `drain_interval`                   | 8 ms           | How often the scheduler wakes to pull frame traces.                   |
| `log_interval`                     | 1000 ms        | Cadence of the once-per-second log line.                              |
| `metrics_panel_interval`           | 8 ms           | Cadence at which the HUD buffer is republished (~120 Hz).             |
| `metrics_panel_rate_interval`      | 500 ms         | Minimum interval before per-Mbps/pkts rates change.                   |
| `log_latency_window`               | 5 s            | Sample window for the log line's latency stats.                       |
| `metrics_panel_latency_window`     | 250 ms         | Sample window for the HUD's latency stats (more responsive).          |

`Gargoyle::run_with_renderer` overrides `log_latency_window` and
`metrics_panel_latency_window` from `AppConfig` (read from
`gargoyle.toml`). `log_enabled` and `metrics_panel_enabled` are
currently hardcoded at the call site: the metrics panel is always
enabled, and the per-second log line is always on. Exposing
`log_enabled` through `[metrics] log_enabled` in `gargoyle.toml` is the
intended way to silence the snapshot log line without touching the
global spdlog level.

## Frame trace channel

The render thread is the sole producer of `video::FrameTrace` samples.
Each presented frame is published through `metrics::FrameTracePublisher`,
a typed `Publisher` handle into a `SampleChannel<FrameTrace, 512>`:

```mermaid
flowchart LR
    Render["render thread<br/>present_frame()"] -- "publisher_.publish(trace)" --> Pub["FrameTracePublisher"]
    Pub --> Ring["SpscRing<FrameTrace, 512>"]
    Ring -- "try_pop" --> Drain["Scheduler::drain_samples"]
    Drain --> Engine["FrameLatencyAggregator::record"]
```

- The channel capacity is 512 (`metrics::kFrameTraceSampleCapacity` in
  [constants.h](../../src/metrics/constants.h)). At a 250 ms drain
  interval and 90 Hz frames, the headroom is several full drains.
- The renderer holds a `Publisher`-typed value; the channel itself
  lives on the scheduler side. `Publisher` is a small handle (single
  pointer) so it is cheap to copy and store inside the renderer.
- If the producer outruns the consumer, `try_push` returns false and the
  channel increments a `dropped_samples` counter. The aggregator's
  summary reports this count so the HUD can surface "trace_drops"
  separately from "frame drops" (those are owned by the decoder/render
  subsystems).

## Frame latency aggregator

`FrameLatencyAggregator` is a fixed-size ring of `RecordedSample`s
(1024 slots, in [video.h](../../src/metrics/domain/video.h)). Each
trace is converted into a `FrameStageDurationsMs` (the per-stage
millisecond deltas computed from `FrameTimestamps`) and stored with the
presented-at timestamp.

```mermaid
classDiagram
    class FrameLatencyAggregator {
        -samples_[1024] RecordedSample
        -count_, write_index_
        -latest_seen_
        -DurationHistogram x 16
        +record(FrameTrace)
        +summary(now, window, drops) FrameLatencySummary
        +sample_at_offset(i) RecordedSample*
        +count() size_t
    }
    class FrameStageDurationsMs {
        +packet_receive_ms
        +depayload_ms
        +decoder_submit_ms
        +decoder_queue_ms
        +decoder_start_ms
        +decode_ms
        +decoder_output_ms
        +render_queue_ms
        +blt_ms
        +compose_ms
        +render_ms
        +present_ms
        +pipeline_ms
        +d3d_copy_gpu_ms
        +d3d_blt_gpu_ms
        +gl_draw_gpu_ms
    }
    class FrameLatencySummary {
        +samples
        +dropped_traces
        +latest_frame_id, latest_rtp_timestamp
        +latest_stage_durations
        +DurationSummary x 16
        +presented_fps
        +latest_trace_age_ms
        +stale
    }
    FrameLatencyAggregator ..> FrameStageDurationsMs : computes
    FrameLatencyAggregator ..> FrameLatencySummary : produces
```

`summary(now, window, drops)` walks the ring and, for each sample within
the window, records into 16 `DurationHistogram` instances (one per
stage). The histograms are reused across calls; `clear()` resets the
HDR histogram state without freeing memory. The result is a
`FrameLatencySummary` with mean, p50, p95, p99, and max for each stage,
plus the FPS implied by the in-window sample timestamps.

### Why a time window, not a sample count

Several distinct concerns push the aggregator toward a wall-clock window
rather than a fixed sample count:

- **Stall robustness.** If the pipeline stops producing frames, a
  count-based window never rolls over and freezes the displayed
  latency at the last good value. A time window correctly reports
  `samples == 0`, sets `stale = true`, and still carries
  `latest_trace_age_ms` from `latest_seen_` so the HUD can show
  "last frame was N ms ago" during the stall.
- **Rates need wall-clock intervals.** `RateCalculator` produces Mbps
  and packets-per-second by diffing two `net::MetricsSnapshot`s and
  dividing by the elapsed time. There is no equivalent in
  "samples per N frames"; the rate output is only meaningful against
  a real duration. The latency aggregator using the same notion keeps
  every metric in the snapshot interval-consistent.
- **`presented_fps` follows the same rule.** It is computed from
  `(samples - 1) / (latest_in_window - earliest_in_window)` over the
  in-window sample span, not from the metrics tick rate or any frame
  count. The HUD's 250 ms window therefore reports the actual
  short-term frame delivery rate; the log's 5 s window reports a
  longer rolling average.
- **Different consumers can pick different windows over the same
  data.** The scheduler invokes `summary()` twice per tick when both
  a log line and a HUD publication are due, with
  `log_latency_window` and `metrics_panel_latency_window`
  respectively. The HUD ends up responsive (250 ms default) while the
  log line stays smooth (5 s default), without storing two parallel
  sample rings.
- **`RateCalculator::minimum_interval` smooths burst noise.** UDP
  delivery is bursty: a 100 ms quiet period followed by a clump of
  packets makes a count-based Mbps oscillate between zero and a spike.
  The HUD's rate calculator uses a 500 ms minimum interval, so it
  reuses the previous interval's rates when the elapsed time is too
  short to compute new ones meaningfully. The same fits naturally
  inside the time-window contract.

### HDR histograms

`DurationHistogram` ([duration_histogram.h](../../src/metrics/duration_histogram.h))
wraps `hdr_histogram` from the vendored hdr_histogram_c. Each stage's
duration is stored as microseconds with a +1 offset (so exact-zero
samples are still recorded), supporting a range of 1us to ~10 seconds
with two significant digits. This gives accurate p95/p99 readings
without the storage cost of keeping every sample.

The summary fields exposed to the rest of the metrics layer are
`mean_ms`, `max_ms`, `p50_ms`, `p95_ms`, `p99_ms`, and the count.

## Snapshot model

`metrics::Snapshot` is the batch the scheduler hands to logger,
formatter, and rate calculator:

```mermaid
classDiagram
    class Snapshot {
        +uint64 sequence
        +TimePoint collect_begin
        +TimePoint collect_end
        +double interval_seconds
        +NetworkRates video_net
        +NetworkRates mavlink_net
        +video::MetricsSnapshot video
        +net::MetricsSnapshot mavlink_network
        +render::MetricsSnapshot render
        +FrameLatencySummary frame_latency
    }
    class video_MetricsSnapshot {
        +net::MetricsSnapshot network
        +h264::MetricsSnapshot stream
        +decoder::MetricsSnapshot decoder
    }
    class render_MetricsSnapshot {
        +frames_submitted
        +frames_presented
        +texture_update_failures
        +present_calls
    }
    class h264_MetricsSnapshot {
        +rtp_packets, malformed_rtp_packets
        +rtp_sequence_gaps
        +malformed_payloads, unsupported_payloads
        +dropped_fragments, depayload_drops
        +nals_processed
        +access_units_emitted
        +access_units_dropped_before_config
        +access_units_dropped_pool_exhausted
        +access_units_dropped_overflow
    }
    class decoder_MetricsSnapshot {
        +configure_failures
        +submit_accepted, submit_full, submit_failures
        +decoded_frames
        +decode_failures
        +frame_overwrites
        +configured, failed
    }
    class net_MetricsSnapshot {
        +packets, bytes, errors
        +UdpReceiverState state
    }
    class NetworkRates {
        +packets_per_second
        +mbps
    }
    Snapshot *-- video_MetricsSnapshot
    Snapshot *-- render_MetricsSnapshot
    Snapshot *-- net_MetricsSnapshot : mavlink_network
    Snapshot *-- NetworkRates : video_net + mavlink_net
    video_MetricsSnapshot *-- h264_MetricsSnapshot
    video_MetricsSnapshot *-- decoder_MetricsSnapshot
    video_MetricsSnapshot *-- net_MetricsSnapshot
```

Each subsystem owns the inner snapshot type that describes its own
counters. The metrics layer composes them and adds the per-frame
latency summary. The struct is plain-data and trivially copyable;
the scheduler keeps it on the stack for the duration of a tick.

## Rate calculator

`RateCalculator` ([rate_calculator.h](../../src/metrics/rate_calculator.h))
turns counter pairs (current bytes/packets versus the previous tick) into
`NetworkRates` (mbps, packets per second). It holds the previous counter
sample and timestamp and applies an optional `minimum_interval` so very
short intervals don't produce noisy rates.

The scheduler runs two independent rate calculators: one for the
per-second log (`log_rates_`), one for the HUD panel (`metrics_panel_rates_`,
500 ms minimum interval).

## UI buffer publication

The HUD's render thread reads the metrics panel at the renderer's frame
rate (90-120 Hz). To avoid any synchronization between the metrics
thread and the render thread, `MetricsPanelModel` uses a triple-buffer
exchange:

```mermaid
stateDiagram-v2
    note left of slot0
        3 buffer slots: 0, 1, 2
        Indices: write, ready, free
    end note

    slot0 : slot 0 (write)
    slot1 : slot 1 (ready)
    slot2 : slot 2 (free)

    [*] --> Init
    Init --> StateA : init: write=0, ready=1, free=2
    StateA : Writer fills slot 0
    StateA --> StateB : publish: exchange ready<-write (ret prev_ready)<br/>write := free, free := prev_ready
    StateB : Writer fills slot 2<br/>Reader sees slot 0 as ready
    StateB --> StateC : publish again
    StateC : Writer fills slot 1<br/>Reader sees slot 2 as ready
    StateC --> StateA : ...
```

Implementation in [metrics_panel_model.h](../../src/hud/metrics_panel_model.h):

- `write_idx_` and `ready_idx_` are `std::atomic<int>`.
- `free_idx_` is plain `int` (only ever touched by the publisher).
- `publish_buffer` writes the buffer, `exchange`s the new `ready_idx_`
  (release order), and rotates `write_idx_` to the previously ready
  slot.
- `acquire_latest` does an acquire load of `ready_idx_` and returns a
  pointer to that slot; the renderer holds the pointer only until the
  next frame, so there is no torn-read risk.

`UIMetricsBuffer` is large (a Snapshot copy plus pre-formatted lines and
two 100-entry float arrays for the sparkline graphs), so storing three
copies is the price of avoiding a lock or copy on the render thread.

## What gets shown vs what gets logged

The two consumers see different but overlapping subsets:

```mermaid
flowchart LR
    Snap["metrics::Snapshot"] --> Log["SnapshotLogger"]
    Snap --> FmtIn["MetricsFormatter"]
    Log --> Spd["spdlog (net / video / metrics loggers)"]

    subgraph LogContents["Log line content"]
        L1["net log: video pkt/s, Mbps, errors,<br/>mavlink pkt/s, Mbps, errors"]
        L2["video log: counters per stage,<br/>config state, frame_overwrites"]
        L3["video log (per-frame): latest pipeline timings"]
        L4["metrics log (window): mean / p50 / p95 / p99 / age"]
    end
    Spd --> L1
    Spd --> L2
    Spd --> L3
    Spd --> L4

    FmtIn --> UI["UIMetricsBuffer"]
    UI --> Hud["HUD metrics panel"]
    subgraph HudContents["HUD content"]
        H1["Video: FPS / decoded / overwrites,<br/>submits, mean p95 p99 ms"]
        H2["Network: video Kbps, RTP gaps,<br/>MAVLink"]
        H3["Stages: per-stage ms breakdown"]
        H4["Sparkline graphs (latency, Kbps)"]
        H5["Stacked bottleneck bar (NET/DEC/REN)"]
    end
    Hud --> H1
    Hud --> H2
    Hud --> H3
    Hud --> H4
    Hud --> H5
```

## Cross-thread synchronization summary

| Boundary                                                      | Mechanism                                                              |
|---------------------------------------------------------------|------------------------------------------------------------------------|
| Render thread -> Scheduler (frame traces)                     | `SampleChannel` (wraps `SpscRing<FrameTrace, 512>`)                    |
| Counters (any producer) -> Scheduler                          | `CacheIsolatedAtomicU64` per counter; cache-line aligned to avoid false sharing |
| State enums -> Scheduler                                      | `CacheIsolatedAtomic<UdpReceiverState>` with explicit memory orders     |
| Scheduler -> HUD render thread (UI buffer)                    | `MetricsPanelModel` triple-buffer with atomic index exchange           |
| Scheduler shutdown                                            | `std::jthread` + `std::stop_token`; `condition_variable_any::wait_until` |

No mutex is held on the metrics hot path. The only mutex (`Scheduler::mutex_`)
guards the start/stop transitions of the jthread and the wait predicate; it
is not touched by tick processing.

## Cross-references

- Where frame trace fields are set: [video_pipeline.md](video_pipeline.md),
  section "Trace timestamps", and [render.md](render.md), section
  "Per-frame sequence".
- HUD consumer of `UIMetricsBuffer`: [hud.md](hud.md), section
  "Metrics panel".
- `CacheIsolatedAtomicU64` / `SpscRing` primitives: see `src/base/`
  ([README.md](README.md) section "src/base").
