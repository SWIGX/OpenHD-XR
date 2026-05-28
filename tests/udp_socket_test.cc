#include "udp_test_utils.h"

#include "net/udp_socket.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <span>
#include <string_view>

using gargoyle::net::RecvResult;
using gargoyle::net::SocketHandle;
using gargoyle::net::bind_udp_socket;
using gargoyle::net::close_socket;
using gargoyle::net::get_recv_buffer_bytes;
using gargoyle::net::kInvalidSocket;
using gargoyle::net::recvfrom_into;
using gargoyle::net::set_recv_buffer_bytes;
using gargoyle::net::set_recv_timeout_ms;
using gargoyle::test::NetSocketFixture;
using gargoyle::test::find_free_udp_port;
using gargoyle::test::send_udp_packet;

TEST_CASE_FIXTURE(NetSocketFixture, "udp socket bind and close round trip") {
  auto const port = find_free_udp_port();
  REQUIRE(port.has_value());

  SocketHandle h = kInvalidSocket;
  CHECK(bind_udp_socket(*port, h));
  CHECK(h != kInvalidSocket);
  close_socket(h);

  h = kInvalidSocket;
  CHECK(bind_udp_socket(*port, h));
  CHECK(h != kInvalidSocket);
  close_socket(h);
}

TEST_CASE_FIXTURE(NetSocketFixture, "udp socket recv buffer can be set and read") {
  auto const port = find_free_udp_port();
  REQUIRE(port.has_value());

  SocketHandle h = kInvalidSocket;
  REQUIRE(bind_udp_socket(*port, h));

  CHECK(set_recv_buffer_bytes(h, 4 * 1024 * 1024));
  int const granted = get_recv_buffer_bytes(h);
  CHECK(granted >= 8192);

  close_socket(h);
}

TEST_CASE_FIXTURE(NetSocketFixture, "udp socket recv timeout returns TimedOut") {
  auto const port = find_free_udp_port();
  REQUIRE(port.has_value());

  SocketHandle h = kInvalidSocket;
  REQUIRE(bind_udp_socket(*port, h));
  REQUIRE(set_recv_timeout_ms(h, 50));

  std::array<std::byte, 128> buf{};
  std::size_t n = 0;
  auto const start = std::chrono::steady_clock::now();
  CHECK(recvfrom_into(h, buf, n) == RecvResult::TimedOut);
  auto const elapsed = std::chrono::steady_clock::now() - start;

  CHECK(n == 0);
  CHECK(elapsed < std::chrono::milliseconds{500});

  close_socket(h);
}

TEST_CASE_FIXTURE(NetSocketFixture, "udp socket receives one datagram") {
  auto const port = find_free_udp_port();
  REQUIRE(port.has_value());

  SocketHandle h = kInvalidSocket;
  REQUIRE(bind_udp_socket(*port, h));
  REQUIRE(set_recv_timeout_ms(h, 500));

  constexpr std::string_view payload = "hello-udp";
  auto const payload_bytes = std::as_bytes(std::span{payload.data(), payload.size()});
  REQUIRE(send_udp_packet(*port, payload_bytes));

  std::array<std::byte, 128> buf{};
  std::size_t n = 0;
  CHECK(recvfrom_into(h, buf, n) == RecvResult::Ok);
  REQUIRE(n == payload.size());
  CHECK(std::memcmp(buf.data(), payload.data(), n) == 0);

  close_socket(h);
}
