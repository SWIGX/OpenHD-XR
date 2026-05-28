#include <doctest.h>

#include <chrono>
#include <thread>

#include "base/spsc_ring.h"

using gargoyle::base::SpscRing;
using PushResult4 = SpscRing<int, 4>::PushResult;

TEST_CASE("spsc ring single-thread push and pop FIFO") {
  SpscRing<int, 4> r;
  CHECK(r.try_push(1) == PushResult4::Ok);
  CHECK(r.try_push(2) == PushResult4::Ok);
  CHECK(r.try_push(3) == PushResult4::Ok);
  auto a = r.try_pop();
  auto b = r.try_pop();
  auto c = r.try_pop();
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  REQUIRE(c.has_value());
  CHECK(*a == 1);
  CHECK(*b == 2);
  CHECK(*c == 3);
  CHECK_FALSE(r.try_pop().has_value());
}

TEST_CASE("spsc ring returns Full on overflow without dropping data") {
  SpscRing<int, 4> r;
  CHECK(r.try_push(1) == PushResult4::Ok);
  CHECK(r.try_push(2) == PushResult4::Ok);
  CHECK(r.try_push(3) == PushResult4::Ok);
  CHECK(r.try_push(4) == PushResult4::Full);
  auto a = r.try_pop();
  REQUIRE(a.has_value());
  CHECK(*a == 1);
  CHECK(r.try_push(4) == PushResult4::Ok);
}

TEST_CASE("spsc ring producer-consumer correctness across threads") {
  constexpr int kCount = 1'000'000;
  SpscRing<int, 64> r;
  using PushResult64 = SpscRing<int, 64>::PushResult;
  std::jthread producer{[&r] {
    for (int i = 0; i < kCount; ++i) {
      while (r.try_push(i) != PushResult64::Ok) { std::this_thread::yield(); }
    }
  }};
  int next = 0;
  while (next < kCount) {
    if (auto v = r.try_pop(); v.has_value()) {
      CHECK(*v == next);
      ++next;
    } else {
      std::this_thread::yield();
    }
  }
  producer.join();
  CHECK(next == kCount);
}

TEST_CASE("spsc ring handles index wrap-around correctly") {
  SpscRing<int, 4> r;
  // Capacity 4 means 3 usable slots
  // Loop 10 times to force the internal indices past the boundary (which wraps at 4)
  for (int i = 0; i < 10; ++i) {
    CHECK(r.try_push(i) == PushResult4::Ok);
    CHECK(r.try_push(i + 1) == PushResult4::Ok);

    auto a = r.try_pop();
    auto b = r.try_pop();

    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(*a == i);
    CHECK(*b == i + 1);
  }
}

TEST_CASE("spsc ring sizing APIs report conservative estimates") {
  SpscRing<int, 4> r;

  CHECK(r.size_approx() == 0);
  CHECK(r.producer_free_space() == 3);
  CHECK(r.consumer_available() == 0);

  r.try_push(1);
  r.try_push(2);

  CHECK(r.size_approx() == 2);
  // These rely on cached index updates. In a single thread, the cache
  // updates deterministically during the push/pop operations
  CHECK(r.producer_free_space() == 1);

  // Consumer hasn't popped yet, so its cache hasn't updated
  // It should safely report 0 available until it hits a slow path
  CHECK(r.consumer_available() == 0);

  r.try_pop(); // This pop will hit the slow path, update the cache, and see both items

  CHECK(r.consumer_available() == 1);  // 2 total pushed, 1 popped
  CHECK(r.size_approx() == 1);
}
