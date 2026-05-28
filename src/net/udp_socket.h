#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace gargoyle::net {

// Platform-neutral socket handle used by the UDP socket wrapper.
using SocketHandle = std::intptr_t;
inline constexpr SocketHandle kInvalidSocket = -1;

enum class RecvResult {
  Ok,
  TimedOut,
  Error,
};

// Initializes the platform's network runtime if needed. Idempotent and
// thread-safe. On Windows triggers WSAStartup once for the process; on
// POSIX systems is a no-op. bind_udp_socket calls this internally; raw
// socket consumers (e.g. tests using ::socket directly) call it explicitly.
void ensure_network_runtime() noexcept;

bool bind_udp_socket(std::uint16_t port, SocketHandle& out_handle);
bool set_recv_timeout_ms(SocketHandle h, int ms);
bool set_recv_buffer_bytes(SocketHandle h, int bytes);
int get_recv_buffer_bytes(SocketHandle h);
RecvResult recvfrom_into(SocketHandle h, std::span<std::byte> buf, std::size_t& out_bytes);
void close_socket(SocketHandle h) noexcept;

}  // namespace gargoyle::net
