#include <doctest.h>

#include "base/cache_isolated_atomic.h"

TEST_CASE("cache isolated atomic u64 supports relaxed increment add set and load") {
  gargoyle::base::CacheIsolatedAtomicU64 counter;
  CHECK(counter.load() == 0);

  counter.increment();
  counter.add(4);
  CHECK(counter.load() == 5);

  counter.set(12);
  CHECK(counter.load() == 12);
}

TEST_CASE("cache isolated atomic u64 is cache-line isolated") {
  CHECK(alignof(gargoyle::base::CacheIsolatedAtomicU64) >=
        gargoyle::base::kCacheLineSize);
  CHECK(sizeof(gargoyle::base::CacheIsolatedAtomicU64) >=
        gargoyle::base::kCacheLineSize);
}
