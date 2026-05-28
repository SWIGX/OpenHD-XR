#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

#include "base/cache_isolated_atomic.h"
#include "base/spsc_ring.h"

namespace gargoyle::metrics {

// Single-producer/single-consumer sample queue. The app publishes presented
// frame traces; the metrics owner drains samples and reads only the dropped
// sample counter.
template <class Sample, std::size_t Capacity>
class SampleChannel {
 public:
  // Concrete publish-only endpoint. Its type remains tied to the channel
  // instantiation, so publish calls stay monomorphic.
  class Publisher {
   public:
    bool publish(Sample sample) noexcept {
      return channel_->publish(std::move(sample));
    }

   private:
    friend class SampleChannel;

    explicit Publisher(SampleChannel& channel) noexcept
        : channel_{&channel} {}

    SampleChannel* channel_;
  };

  [[nodiscard]] Publisher publisher() noexcept {
    return Publisher{*this};
  }

  bool publish(Sample sample) noexcept {
    if (samples_.try_push(std::move(sample)) != base::SpscRing<Sample, Capacity>::PushResult::Ok) {
      counters_.dropped_samples.increment();
      return false;
    }
    return true;
  }

  template <class Sink>
  std::size_t drain(Sink&& sink) noexcept {
    std::size_t drained = 0;
    while (auto sample = samples_.try_pop()) {
      sink(*sample);
      ++drained;
    }
    return drained;
  }

  [[nodiscard]] std::uint64_t dropped_samples() const noexcept {
    return counters_.dropped_samples.load();
  }

 private:
  base::SpscRing<Sample, Capacity> samples_;

  // Cache-line isolated producer-side counters sampled by metrics.
  struct Counters {
    base::CacheIsolatedAtomicU64 dropped_samples;
  };

  Counters counters_;
};

}  // namespace gargoyle::metrics
