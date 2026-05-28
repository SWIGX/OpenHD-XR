#pragma once


// Superfast Single-producer single-consumer ring buffer.
// Wait-free try_push and try_pop.
// No blocking API, no wakeup API, and no internal allocation.
//
// Capacity must be a power of two, so the index wrap is a single mask.
// Slots are default-constructed; T must be default-constructible and
// move-assignable.
//
// Thread model: exactly one producer thread calls try_push; exactly one
// consumer thread calls try_pop. Either thread may call size_approx(),
// but doing so on the hot path degrades throughput by forcing cross-core
// cache invalidation. Use consumer_available() or producer_free_space()
// for zero-cost batching thresholds.


#include <array>
#include <atomic>
#include <concepts>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>

#include "base/cache.h"

namespace gargoyle::base {

// Capacity must be a power of two. This enables branchless index wrapping via
// bitwise AND, avoiding the conditional branch wrap used in implementations like Rigtorp's SPSCQueue
template <typename T, std::size_t Capacity>
  requires(Capacity > 0 && (Capacity & (Capacity - 1)) == 0) && std::default_initializable<T> && std::movable<T>
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
class SpscRing {
 public:
  enum class PushResult : std::uint8_t { Ok, Full };

  SpscRing() = default;
  ~SpscRing() = default;
  SpscRing(SpscRing const&) = delete;
  SpscRing& operator=(SpscRing const&) = delete;
  SpscRing(SpscRing&&) = delete;
  SpscRing& operator=(SpscRing&&) = delete;

  // Producer thread only.
  PushResult try_push(T value) noexcept(std::is_nothrow_move_assignable_v<T>) {
    // Relaxed load: The producer exclusively writes to tail_. No cross-core
    // synchronization is required
    auto const t = tail_.load(std::memory_order_relaxed);

    auto const next = (t + 1U) & kMask;

    // Fast path: Checking the local head_cache_ prevents cross-core L1 cache
    // invalidation. The atomic acquire load of head_ is only executed when the
    // queue appears full
    if (next == head_cache_) {
      head_cache_ = head_.load(std::memory_order_acquire);
      if (next == head_cache_) {
        return PushResult::Full;
      }
    }

    slots_[t] = std::move(value);

    // Release store: Ensures the payload write is globally visible before the
    // consumer observes the updated tail_ index
    tail_.store(next, std::memory_order_release);
    return PushResult::Ok;
  }

  // Consumer thread only.
  std::optional<T> try_pop() noexcept(std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>) {
    // Relaxed load: The consumer exclusively writes to head_
    auto const h = head_.load(std::memory_order_relaxed);

    // Fast path: Checking the local tail_cache_ prevents cross-core L1 cache
    // invalidation. The atomic acquire load of tail_ is only executed when the
    // queue appears empty
    if (h == tail_cache_) {
      tail_cache_ = tail_.load(std::memory_order_acquire);
      if (h == tail_cache_) {
        return std::nullopt;
      }
    }

    // Move payload. The slot is left in a valid but unspecified state
    // Unlike implementations that explicitly destroy or zero out slots
    // (e.g., Rigtorp's pop()), omitting cleanup here saves store-buffer
    // bandwidth and reduces critical path latency
    std::optional<T> out{std::move(slots_[h])};

    // Release store: Ensures data extraction is complete before the producer
    // observes the freed slot and potentially overwrites it
    head_.store((h + 1U) & kMask, std::memory_order_release);
    return out;
  }

  // Either thread. Accurate, but forces cross-core cache invalidation
  // Avoid use in the hot path
  [[nodiscard]] std::size_t size_approx() const noexcept {
    auto const t = tail_.load(std::memory_order_relaxed);
    auto const h = head_.load(std::memory_order_relaxed);
    // Two's complement unsigned arithmetic handles the wrap-around natively
    return (t - h) & kMask;
  }

  // Consumer thread only. Zero-cost lower bound of available readable elements
  [[nodiscard]] std::size_t consumer_available() const noexcept {
    auto const h = head_.load(std::memory_order_relaxed);
    return (tail_cache_ - h) & kMask;
  }

  // Producer thread only. Zero-cost lower bound of available free slots
  [[nodiscard]] std::size_t producer_free_space() const noexcept {
    auto const t = tail_.load(std::memory_order_relaxed);
    std::size_t const used = (t - head_cache_) & kMask;
    return usable_capacity() - used;
  }

  static constexpr std::size_t capacity() noexcept {
    return Capacity;
  }

  static constexpr std::size_t usable_capacity() noexcept {
    return Capacity - 1U;
  }

 private:
  static constexpr std::size_t kMask = Capacity - 1U;

  // slots_ alignment prevents false sharing with adjacent memory
  alignas(kCacheLineSize) std::array<T, Capacity> slots_{};

  // Consumer state block. Aligned to isolate it on a dedicated cache line
  alignas(kCacheLineSize) std::atomic<std::size_t> head_{0};
  // Shares a cache line with head_ for spatial locality
  std::size_t tail_cache_{0};

  // Producer state block. Aligned to prevent false sharing with the consumer state
  alignas(kCacheLineSize) std::atomic<std::size_t> tail_{0};
  // Shares a cache line with tail_ for spatial locality
  std::size_t head_cache_{0};
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

}  // namespace gargoyle::base
