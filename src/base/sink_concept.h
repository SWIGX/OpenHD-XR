#pragma once

// Shared building block for the noexcept value-consuming sinks that show up
// in every layer of the pipeline (packet handlers, access-unit sinks, frame
// latency sample sinks). Each layer keeps its own named concept as a one-line alias
// so call sites stay terse while the actual requirement lives in one place.

#include <concepts>
#include <type_traits>

namespace gargoyle::base {

template <class T, class Arg>
concept NoexceptSink = std::is_nothrow_invocable_r_v<void, T&, Arg>;

}  // namespace gargoyle::base
