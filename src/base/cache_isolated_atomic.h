#pragma once

#include <atomic>
#include <cstdint>

#include "base/cache.h"

namespace gargoyle::base {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

// Cache-line-sized atomic uint64_t used for values sampled across threads.
// The padding avoids false sharing between hot producer writes and metrics
// reads from another core.
class alignas(kCacheLineSize) CacheIsolatedAtomicU64 {
 public:
  void increment() noexcept {
    add(1);
  }

  void add(std::uint64_t delta) noexcept {
    value_.fetch_add(delta, std::memory_order_relaxed);
  }

  void set(std::uint64_t value) noexcept {
    value_.store(value, std::memory_order_relaxed);
  }

  [[nodiscard]] std::uint64_t load() const noexcept {
    return value_.load(std::memory_order_relaxed);
  }

 private:
  std::atomic<std::uint64_t> value_{0};
};

// Generic cache-line-isolated atomic. Same false-sharing protection as the
// U64 counter above, but with explicit memory ordering for state values
// shared between a hot producer and observer threads.
template <typename T>
class alignas(kCacheLineSize) CacheIsolatedAtomic {
 public:
  CacheIsolatedAtomic() = default;

  explicit CacheIsolatedAtomic(T initial) noexcept
      : value_{initial} {}

  void store(T desired, std::memory_order order) noexcept {
    value_.store(desired, order);
  }

  [[nodiscard]] T load(std::memory_order order) const noexcept {
    return value_.load(order);
  }

  bool compare_exchange_strong(T& expected, T desired, std::memory_order success, std::memory_order failure) noexcept {
    return value_.compare_exchange_strong(expected, desired, success, failure);
  }

 private:
  std::atomic<T> value_{};
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

}  // namespace gargoyle::base
