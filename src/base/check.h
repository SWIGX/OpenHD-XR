#pragma once

// Invariant-enforcement macros, routed through spdlog so failures appear in
// the same log stream as everything else.
//
// GG_CHECK(cond)            - always-on assertion; logs + aborts on failure.
// GG_CHECK(cond, fmt, ...)  - same, but with a spdlog-style context message.
// GG_DCHECK(cond[, fmt...]) - debug-only; expands to a no-op under NDEBUG.
// GG_FATAL(fmt, ...)        - unconditional log + abort. Use for unreachable
//                             code paths or explicit "we cannot continue".
//
// The condition itself is always stringified and logged so failures identify
// themselves without needing a message. When extra args are passed they are
// emitted as a second log line through spdlog, preserving full format
// semantics (no string-literal concatenation tricks).

#include <cstdlib>

#include "base/log.h"

#define GG_CHECK(cond, ...)                                                                                            \
  do {                                                                                                                 \
    if (!(cond)) {                                                                                                     \
      GG_ERROR("CHECK failed: " #cond);                                                                                \
      __VA_OPT__(GG_ERROR(__VA_ARGS__);)                                                                               \
      std::abort();                                                                                                    \
    }                                                                                                                  \
  } while (0)

#ifdef NDEBUG
#define GG_DCHECK(cond, ...) ((void)0)
#else
#define GG_DCHECK(cond, ...) GG_CHECK(cond __VA_OPT__(, ) __VA_ARGS__)
#endif

#define GG_FATAL(...)                                                                                                  \
  do {                                                                                                                 \
    GG_ERROR(__VA_ARGS__);                                                                                             \
    std::abort();                                                                                                      \
  } while (0)
