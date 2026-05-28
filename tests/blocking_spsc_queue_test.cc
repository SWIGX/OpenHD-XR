#include <doctest.h>

#include "base/blocking_spsc_queue.h"

#include <atomic>
#include <chrono>
#include <thread>

using gargoyle::base::BlockingSpscQueue;
using PushResult4 = BlockingSpscQueue<int, 4>::PushResult;

TEST_CASE("blocking spsc queue preserves fifo order") {
  BlockingSpscQueue<int, 4> q;
  CHECK(q.try_push(1) == PushResult4::Ok);
  CHECK(q.try_push(2) == PushResult4::Ok);
  CHECK(q.try_push(3) == PushResult4::Ok);
  CHECK(q.try_push(4) == PushResult4::Full);

  auto a = q.try_pop();
  auto b = q.try_pop();
  auto c = q.try_pop();
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  REQUIRE(c.has_value());
  CHECK(*a == 1);
  CHECK(*b == 2);
  CHECK(*c == 3);
  CHECK_FALSE(q.try_pop().has_value());
}

TEST_CASE("blocking spsc queue close unblocks waiting consumer") {
  BlockingSpscQueue<int, 4> q;
  std::atomic popped{false};
  std::jthread consumer{[&q, &popped] {
    auto v = q.wait_pop();
    CHECK_FALSE(v.has_value());
    popped.store(true, std::memory_order_release);
  }};
  std::this_thread::sleep_for(std::chrono::milliseconds{10});
  q.close();
  consumer.join();
  CHECK(popped.load(std::memory_order_acquire));
  CHECK(q.try_push(1) == PushResult4::Closed);
}

TEST_CASE("blocking spsc queue drains pending data after close") {
  BlockingSpscQueue<int, 4> q;
  CHECK(q.try_push(7) == PushResult4::Ok);
  q.close();
  auto a = q.wait_pop();
  REQUIRE(a.has_value());
  CHECK(*a == 7);
  CHECK_FALSE(q.wait_pop().has_value());
}

TEST_CASE("blocking spsc queue try_push unblocks wait_pop") {
  BlockingSpscQueue<int, 4> q;
  std::atomic thread_started{false};

  std::jthread consumer{[&thread_started, &q] {
    thread_started.store(true, std::memory_order_release);
    auto v = q.wait_pop();
    REQUIRE(v.has_value());
    CHECK(*v == 42);
  }};

  // Wait for thread to spin up and block
  while (!thread_started.load(std::memory_order_acquire)) {
    std::this_thread::yield();
  }
  std::this_thread::sleep_for(std::chrono::milliseconds{5}); // Give wait() time to park

  CHECK(q.try_push(42) == PushResult4::Ok);
  consumer.join();
}

TEST_CASE("blocking spsc queue producer-consumer stress test") {
  constexpr int kCount = 1'000'000;
  BlockingSpscQueue<int, 64> q;

  std::jthread producer{[&q] {
    for (int i = 0; i < kCount; ++i) {
      while (q.try_push(i) != BlockingSpscQueue<int, 64>::PushResult::Ok) {
        std::this_thread::yield(); // Spin on full
      }
    }
  }};

  for (int i = 0; i < kCount; ++i) {
    auto v = q.wait_pop();
    REQUIRE(v.has_value());
    CHECK(*v == i);
  }

  producer.join();
}
