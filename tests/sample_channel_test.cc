#include <doctest.h>

#include <array>
#include <cstdint>

#include "metrics/sample_channel.h"
#include "video/frame_trace.h"

TEST_CASE("sample channel drains published samples in order") {
  gargoyle::metrics::SampleChannel<gargoyle::video::FrameTrace, 4> channel;

  gargoyle::video::FrameTrace first{};
  first.frame_id = 1;
  gargoyle::video::FrameTrace second{};
  second.frame_id = 2;

  CHECK(channel.publish(first));
  CHECK(channel.publish(second));

  std::array<std::uint64_t, 2> frames{};
  std::size_t index = 0;
  auto const drained = channel.drain([&](auto const& sample) noexcept { frames[index++] = sample.frame_id; });

  CHECK(drained == 2);
  CHECK(frames[0] == 1);
  CHECK(frames[1] == 2);
  CHECK(channel.dropped_samples() == 0);
}

TEST_CASE("sample channel publisher exposes publish-only endpoint") {
  gargoyle::metrics::SampleChannel<gargoyle::video::FrameTrace, 4> channel;
  auto publisher = channel.publisher();

  CHECK(publisher.publish({.frame_id = 7}));

  std::uint64_t frame = 0;
  auto const drained = channel.drain([&](auto const& sample) noexcept { frame = sample.frame_id; });

  CHECK(drained == 1);
  CHECK(frame == 7);
}

TEST_CASE("sample channel drops when the bounded ring is full") {
  gargoyle::metrics::SampleChannel<gargoyle::video::FrameTrace, 2> channel;

  CHECK(channel.publish({.frame_id = 1}));
  CHECK_FALSE(channel.publish({.frame_id = 2}));
  CHECK(channel.dropped_samples() == 1);
}
