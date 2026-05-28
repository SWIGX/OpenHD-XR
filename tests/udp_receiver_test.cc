#include "udp_test_utils.h"

#include "net/packet_view.h"
#include "net/udp_receiver.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

using gargoyle::net::UdpReceiverState;
using gargoyle::net::PacketView;
using gargoyle::net::UdpReceiver;
using gargoyle::test::NetSocketFixture;
using gargoyle::test::find_free_udp_port;
using gargoyle::test::send_udp_packet;

namespace {

bool wait_until(std::chrono::milliseconds timeout, auto predicate) {
  auto const deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (predicate()) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{5});
  }
  return predicate();
}

std::span<std::byte const> bytes_of(std::string_view const& s) {
  return std::as_bytes(std::span{s.data(), s.size()});
}

}  // namespace

TEST_CASE_FIXTURE(NetSocketFixture, "udp receiver counts and captures packets") {
  auto const port = find_free_udp_port();
  REQUIRE(port.has_value());

  std::mutex mutex;
  std::array<std::array<std::byte, 32>, 100> captured{};
  std::array<std::size_t, 100> captured_sizes{};
  std::array<gargoyle::base::TimePoint, 100> receive_times{};
  std::size_t captured_count = 0;

  auto handler = [&](PacketView packet) noexcept {
    std::scoped_lock lock{mutex};
    auto payload = packet.bytes;
    if (captured_count >= captured.size() || payload.size() > captured[captured_count].size()) {
      return;
    }
    std::ranges::copy(payload, captured[captured_count].begin());
    captured_sizes[captured_count] = payload.size();
    receive_times[captured_count] = packet.receive_time;
    ++captured_count;
  };

  UdpReceiver rx{handler};
  REQUIRE(rx.start(*port));

  std::vector<std::string> expected;
  expected.reserve(100);
  std::uint64_t expected_bytes = 0;
  for (int i = 0; i < 100; ++i) {
    std::string payload = "packet-" + std::to_string(i);
    expected_bytes += payload.size();
    expected.push_back(payload);
    REQUIRE(send_udp_packet(*port, bytes_of(payload)));
  }

  REQUIRE(wait_until(std::chrono::seconds{1}, [&]() { return rx.snapshot().packets >= 100; }));
  CHECK(rx.snapshot().state == UdpReceiverState::Running);
  CHECK(rx.snapshot().errors == 0);
  CHECK(rx.snapshot().packets == 100);
  CHECK(rx.snapshot().bytes == expected_bytes);
  auto const snapshot = rx.snapshot();
  CHECK(snapshot.packets == 100);
  CHECK(snapshot.bytes == expected_bytes);
  CHECK(snapshot.state == UdpReceiverState::Running);

  std::vector<std::string> actual;
  {
    std::scoped_lock lock{mutex};
    actual.reserve(captured_count);
    for (std::size_t i = 0; i < captured_count; ++i) {
      actual.emplace_back(reinterpret_cast<char const*>(captured[i].data()), captured_sizes[i]);
      CHECK(receive_times[i] != gargoyle::base::TimePoint{});
    }
  }

  std::ranges::sort(expected);
  std::ranges::sort(actual);
  CHECK(actual == expected);
}

TEST_CASE_FIXTURE(NetSocketFixture, "udp receiver shuts down quickly without traffic") {
  auto const port = find_free_udp_port();
  REQUIRE(port.has_value());

  std::chrono::steady_clock::time_point t0;
  {
    UdpReceiver rx{[](PacketView) noexcept {}};
    REQUIRE(rx.start(*port));
    t0 = std::chrono::steady_clock::now();
  }

  auto const elapsed = std::chrono::steady_clock::now() - t0;
  CHECK(elapsed < std::chrono::milliseconds{250});
}

TEST_CASE_FIXTURE(NetSocketFixture, "udp receiver shuts down quickly under traffic") {
  auto const port = find_free_udp_port();
  REQUIRE(port.has_value());

  std::atomic<bool> keep_sending{true};
  std::thread sender;
  std::chrono::steady_clock::time_point t0;

  {
    UdpReceiver rx{[](PacketView) noexcept {}};
    REQUIRE(rx.start(*port));

    sender = std::thread{[&]() {
      std::array<std::byte, 4> payload{
          std::byte{0x01}, std::byte{0x02}, std::byte{0x03}, std::byte{0x04}};
      while (keep_sending.load(std::memory_order_relaxed)) {
        (void)send_udp_packet(*port, payload);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
      }
    }};

    std::this_thread::sleep_for(std::chrono::milliseconds{100});
    t0 = std::chrono::steady_clock::now();
  }

  auto const elapsed = std::chrono::steady_clock::now() - t0;
  keep_sending.store(false, std::memory_order_relaxed);
  sender.join();

  CHECK(elapsed < std::chrono::milliseconds{250});
}
