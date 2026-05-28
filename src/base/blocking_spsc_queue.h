#pragma once


// Blocking single-producer single-consumer ring buffer.
// Wraps SpscRing to provide thread-blocking semantics via C++20 atomic wait/notify.
//
// Architecture: Implements an eventcount pattern using Dekker's algorithm.
// The producer only incurs the overhead of an OS-level wakeup if the consumer
// explicitly declares it is asleep. This preserves the wait-free throughput
// of the underlying lock-free ring during active workloads.
//
// Thread model: Exactly one producer thread calls try_push or close.
// Exactly one consumer thread calls try_pop or wait_pop.
//
// Closure: Calling close() permanently marks the queue as closed and wakes
// a blocked consumer. The consumer can continue to pop elements until the
// queue is fully drained, after which wait_pop returns std::nullopt.


#include <atomic>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>

#include "base/spsc_ring.h"

namespace gargoyle::base {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

template <typename T, std::size_t Capacity>
class BlockingSpscQueue {
 public:
  enum class PushResult : std::uint8_t { Ok, Full, Closed };

  BlockingSpscQueue() = default;
  BlockingSpscQueue(BlockingSpscQueue const&) = delete;
  BlockingSpscQueue& operator=(BlockingSpscQueue const&) = delete;
  BlockingSpscQueue(BlockingSpscQueue&&) = delete;
  BlockingSpscQueue& operator=(BlockingSpscQueue&&) = delete;

  PushResult try_push(T value) noexcept(std::is_nothrow_move_assignable_v<T>) {
    if (closed_.load(std::memory_order_acquire)) {
      return PushResult::Closed;
    }

    auto const result = ring_.try_push(std::move(value));
    if (result == RingPushResult::Full) {
      return PushResult::Full;
    }

    // Full memory barrier: Ensures the payload and tail_ update inside
    // try_push are globally visible before we check if the consumer is sleeping
    std::atomic_thread_fence(std::memory_order_seq_cst);

    // Fast path: Only trigger OS-level wakeup if consumer declared it is asleep
    if (sleeping_.load(std::memory_order_relaxed)) {
      sleeping_.store(false, std::memory_order_relaxed);
      sleeping_.notify_one();
    }

    return PushResult::Ok;
  }

  std::optional<T> try_pop() noexcept(std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_assignable_v<T>) {
    return ring_.try_pop();
  }

  std::optional<T> wait_pop() noexcept(std::is_nothrow_move_constructible_v<T> &&
                                       std::is_nothrow_move_assignable_v<T>) {
    while (true) {
      // Fast path: Opportunistic pop without touching wait states
      if (auto value = ring_.try_pop(); value.has_value()) {
        return value;
      }

      if (closed_.load(std::memory_order_acquire)) {
        if (auto value = ring_.try_pop(); value.has_value()) {
          return value;
        }
        return std::nullopt;
      }

      // Prepare to sleep. memory_order_seq_cst is critical here to prevent
      // the double-check load from being reordered above this store
      sleeping_.store(true, std::memory_order_seq_cst);

      // Double-check: The queue might have received data between the first
      // pop failure and declaring the sleep state
      if (auto value = ring_.try_pop(); value.has_value()) {
        sleeping_.store(false, std::memory_order_relaxed);
        return value;
      }

      if (closed_.load(std::memory_order_acquire)) {
        sleeping_.store(false, std::memory_order_relaxed);
        continue;  // Loop around to drain and return nullopt
      }

      // Sleep efficiently via OS futex until producer calls notify_one()
      sleeping_.wait(true, std::memory_order_relaxed);
    }
  }

  void close() noexcept {
    closed_.store(true, std::memory_order_release);
    // Wake consumer so it can see the closed flag and exit
    sleeping_.store(false, std::memory_order_relaxed);
    sleeping_.notify_one();
  }

  [[nodiscard]] bool closed() const noexcept {
    return closed_.load(std::memory_order_acquire);
  }

  [[nodiscard]] std::size_t size_approx() const noexcept {
    return ring_.size_approx();
  }

  static constexpr std::size_t capacity() noexcept {
    return SpscRing<T, Capacity>::capacity();
  }

  static constexpr std::size_t usable_capacity() noexcept {
    return SpscRing<T, Capacity>::usable_capacity();
  }

 private:
  using RingPushResult = typename SpscRing<T, Capacity>::PushResult;

  SpscRing<T, Capacity> ring_;

  // Align to prevent false sharing with the ring buffer internals
  alignas(64) std::atomic<bool> closed_{false};
  alignas(64) std::atomic<bool> sleeping_{false};
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

}  // namespace gargoyle::base
