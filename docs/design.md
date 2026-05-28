# Design Principles

Project-wide conventions that aren't tied to a specific subsystem. The
goal of this document is to make the rules of the codebase explicit so a
new contributor doesn't have to infer them from reading every file.

This is a living document; sections will be added as conventions
stabilize.

## Error model

- **No exceptions for control flow.** Subsystem APIs return `bool`
  (`start`, `initialize`, `submit_packet`), a typed enum
  (`DecoderSubmitResult`, `UdpReceiverState`), or an `std::optional<T>`
  (`take_latest_frame`, `H264RtpDepayloader::get_config`). Callers
  branch on the return value; they never wrap the call in `try` /
  `catch`.
- **Exceptions are tolerated at one place only**: the TOML parser
  (`toml::parse_file` may throw `toml::parse_error`). `app::load_config`
  catches it and converts to the `std::expected` error path. No other
  code in the project catches exceptions.
- **Logs on transitions, not occurrences.** Failure paths log once when
  a subsystem enters a failed state (e.g. `UdpReceiverState::Error`,
  the decoder's `failed` flag). Per-occurrence errors (a malformed RTP
  packet, a parse error, a sequence gap) bump a counter and stay
  silent. The metrics layer surfaces the counter; the log stays
  readable.

## Hot-path discipline

The hot paths in this codebase are:

- The UDP receive loop (`UdpReceiver::recv_loop`).
- The H.264 depayloader (`submit_packet`).
- The decoder pump (`avcodec_send_packet` / `avcodec_receive_frame`).
- The render loop (`wait_frame` -> `submit_video_frame` ->
  `update_hud` -> `present_frame`).

Rules they all follow:

- **No allocations.** Per-packet, per-AU, per-frame work goes into
  preallocated storage (the access unit pool, the decoder slot pool,
  fixed-size SPSC rings). Resizing or `new`ing on the hot path is a potential performance regression.
- **No logging.** Log macros (`GG_INFO`, `GG_DEBUG`, ...) are reserved
  for lifecycle events, state transitions, and configuration. Diagnostic
  logging that is genuinely needed on the hot path is gated behind a
  `base::DiagGate` (an env-var-controlled throttle; see
  `src/base/diag.h`) so it stays off by default - this can be enabled when diagnostics are needed during development.
- **No virtual dispatch.** Composition between stages uses compile-time
  concepts and value-typed sinks (`base::NoexceptSink`). The depayloader
  is templated on its access-unit sink; the UDP receiver is templated
  on its packet handler; the decoder and video texture are selected by
  a compile-time typedef. `std::function` does not appear on a per-packet
  or per-frame path.
- **No cross-thread sharing of mutable state without an SPSC primitive.**
  Cross-thread queues use `base::SpscRing` or `base::BlockingSpscQueue`. The SPSC ring was carefully optimized and benchmarked.
  Counters use `base::CacheIsolatedAtomicU64` so the producer's
  increment and the metrics thread's read never share a cache line. False sharing causes major performance regression in real-time systems. The triple-buffered `MetricsPanelModel` uses two `std::atomic<int>` indices
  and no mutex.

## Logging

Logging goes through spdlog via the macros in `src/base/log.h`:

```cpp
GG_TRACE / GG_DEBUG / GG_INFO / GG_WARN / GG_ERROR
```

Each translation unit declares its subsystem with `GG_LOG_CONTEXT`:

```cpp
#define GG_LOG_CONTEXT "video"
#include "base/log.h"
```

The macros expand to `SPDLOG_LOGGER_*` calls against
`base::get_logger("video")`, which lazily creates a named color logger
on first use. If a TU does not define `GG_LOG_CONTEXT`, the default
context `"gargoyle"` is used.

### Known issues

The logging layer is functional but has rough edges that are worth
cleaning up:

1. **`GG_LOG_CONTEXT` defined in a header.** `src/net/udp_receiver.h`
   defines `GG_LOG_CONTEXT` if it has not already been set. This is
   convenient for templates that need to log from a header, but the
   macro then leaks into every translation unit that transitively
   includes the header. The cleaner fix is either a per-class logger
   reference passed in at construction, or a per-template
   `static const char[]` context tag used by an alternative log macro.
2. **Inconsistent coverage.** Most `.cc` files set `GG_LOG_CONTEXT`,
   but not all do. Lines logged from those TUs end up tagged
   `"gargoyle"` rather than a specific subsystem, which makes filtering
   by subsystem unreliable.
3. **Lookup cost per log call.** `get_logger(context)` calls
   `spdlog::get(name)` on every log macro expansion. spdlog's registry
   is mutex-protected; the cost is small but constant and non-zero. A
   thread-local cache, or a `static spdlog::logger*` resolved once per
   TU, would remove it.
4. **No per-subsystem disable.** Every named logger uses the same
   global level set by `base::log_init`. There is no way to silence
   one subsystem (for example the per-second metrics snapshot line)
   without raising the global level. The metrics layer has a
   `ScheduleConfig::log_enabled` flag for exactly this case, but the
   flag is currently hardcoded `true` in `Gargoyle::run_with_renderer`
   and not exposed in `gargoyle.toml`. Surfacing it as
   `[metrics] log_enabled = false` is the simplest first step.
