#pragma once

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

#include <doctest.h>

#include "net/udp_socket.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace gargoyle::test {

struct NetSocketFixture {
  NetSocketFixture() {
    net::ensure_network_runtime();
  }
};

namespace detail {

#ifdef _WIN32
using NativeSocket = SOCKET;
inline constexpr NativeSocket kInvalidNativeSocket = INVALID_SOCKET;

inline bool native_socket_invalid(NativeSocket s) {
  return s == INVALID_SOCKET;
}

inline void close_native_socket(NativeSocket s) {
  if (s != INVALID_SOCKET) {
    closesocket(s);
  }
}
#else
using NativeSocket = int;
inline constexpr NativeSocket kInvalidNativeSocket = -1;

inline bool native_socket_invalid(NativeSocket s) {
  return s < 0;
}

inline void close_native_socket(NativeSocket s) {
  if (s >= 0) {
    close(s);
  }
}
#endif

}  // namespace detail

inline std::optional<std::uint16_t> find_free_udp_port() {
  detail::NativeSocket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (detail::native_socket_invalid(s)) {
    return std::nullopt;
  }

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(0);

  if (bind(s, reinterpret_cast<sockaddr const*>(&addr), sizeof(addr)) < 0) {
    detail::close_native_socket(s);
    return std::nullopt;
  }

#ifdef _WIN32
  int len = sizeof(addr);
#else
  socklen_t len = sizeof(addr);
#endif
  if (getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) < 0) {
    detail::close_native_socket(s);
    return std::nullopt;
  }

  std::uint16_t const port = ntohs(addr.sin_port);
  detail::close_native_socket(s);
  return port;
}

inline bool send_udp_packet(std::uint16_t port, std::span<std::byte const> payload) {
  detail::NativeSocket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (detail::native_socket_invalid(s)) {
    return false;
  }

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(port);

  int const sent = sendto(s,
                          reinterpret_cast<char const*>(payload.data()),
                          static_cast<int>(payload.size()),
                          0,
                          reinterpret_cast<sockaddr const*>(&addr),
                          sizeof(addr));
  detail::close_native_socket(s);
  return sent == static_cast<int>(payload.size());
}

}  // namespace gargoyle::test
