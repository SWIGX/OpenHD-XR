#include "net/udp_socket.h"

#include "base/log.h"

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
#  include <cerrno>
#  include <netinet/in.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

namespace gargoyle::net {

namespace {

#ifdef _WIN32
struct WinsockGuard {
  WinsockGuard() noexcept {
    int const r = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (r != 0) {
      GG_ERROR("WSAStartup failed: {}", r);
      ok = false;
      return;
    }
    ok = true;
  }
  ~WinsockGuard() {
    if (ok) {
      WSACleanup();
    }
  }
  WinsockGuard(WinsockGuard const&) = delete;
  WinsockGuard& operator=(WinsockGuard const&) = delete;
  WSADATA wsa{};
  bool ok = false;
};

bool ensure_winsock() noexcept {
  static WinsockGuard guard;
  return guard.ok;
}

using NativeSocket = SOCKET;

NativeSocket to_native(SocketHandle h) {
  return static_cast<NativeSocket>(static_cast<std::uintptr_t>(h));
}

SocketHandle from_native(NativeSocket s) {
  return static_cast<SocketHandle>(s);
}

int last_socket_error() {
  return WSAGetLastError();
}
#else
using NativeSocket = int;

NativeSocket to_native(SocketHandle h) {
  return static_cast<NativeSocket>(h);
}

SocketHandle from_native(NativeSocket s) {
  return static_cast<SocketHandle>(s);
}

int last_socket_error() {
  return errno;
}
#endif

}  // namespace

void ensure_network_runtime() noexcept {
#ifdef _WIN32
  (void)ensure_winsock();
#endif
}

bool bind_udp_socket(std::uint16_t port, SocketHandle& out_handle) {
  out_handle = kInvalidSocket;

#ifdef _WIN32
  if (!ensure_winsock()) {
    return false;
  }
#endif

  NativeSocket s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
  if (s == INVALID_SOCKET) {
#else
  if (s < 0) {
#endif
    GG_ERROR("socket(AF_INET, SOCK_DGRAM) failed: {}", last_socket_error());
    return false;
  }

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(port);

  if (::bind(s, reinterpret_cast<sockaddr const*>(&addr), sizeof(addr)) < 0) {
    GG_ERROR("bind udp:{} failed: {}", port, last_socket_error());
    close_socket(from_native(s));
    return false;
  }

  out_handle = from_native(s);
  return true;
}

bool set_recv_timeout_ms(SocketHandle h, int ms) {
  auto const s = to_native(h);
#ifdef _WIN32
  DWORD timeout = static_cast<DWORD>(ms);
  if (::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<char const*>(&timeout),
                   static_cast<int>(sizeof(timeout))) == SOCKET_ERROR) {
    GG_ERROR("setsockopt(SO_RCVTIMEO={}ms) failed: {}", ms, last_socket_error());
    return false;
  }
#else
  timeval timeout{};
  timeout.tv_sec = ms / 1000;
  timeout.tv_usec = (ms % 1000) * 1000;
  if (::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) {
    GG_ERROR("setsockopt(SO_RCVTIMEO={}ms) failed: {}", ms, last_socket_error());
    return false;
  }
#endif
  return true;
}

bool set_recv_buffer_bytes(SocketHandle h, int bytes) {
  auto const s = to_native(h);
  if (::setsockopt(s, SOL_SOCKET, SO_RCVBUF,
#ifdef _WIN32
                   reinterpret_cast<char const*>(&bytes),
                   static_cast<int>(sizeof(bytes))) == SOCKET_ERROR) {
#else
                   &bytes,
                   sizeof(bytes)) < 0) {
#endif
    GG_ERROR("setsockopt(SO_RCVBUF={}B) failed: {}", bytes, last_socket_error());
    return false;
  }
  return true;
}

int get_recv_buffer_bytes(SocketHandle h) {
  auto const s = to_native(h);
  int bytes = 0;
#ifdef _WIN32
  int len = sizeof(bytes);
  if (::getsockopt(s, SOL_SOCKET, SO_RCVBUF,
                   reinterpret_cast<char*>(&bytes), &len) == SOCKET_ERROR) {
#else
  socklen_t len = sizeof(bytes);
  if (::getsockopt(s, SOL_SOCKET, SO_RCVBUF, &bytes, &len) < 0) {
#endif
    GG_ERROR("getsockopt(SO_RCVBUF) failed: {}", last_socket_error());
    return -1;
  }
  return bytes;
}

RecvResult recvfrom_into(SocketHandle h, std::span<std::byte> buf, std::size_t& out_bytes) {
  out_bytes = 0;
  auto const s = to_native(h);
  sockaddr_in from{};
#ifdef _WIN32
  int from_len = sizeof(from);
  int const n = ::recvfrom(s,
                           reinterpret_cast<char*>(buf.data()),
                           static_cast<int>(buf.size()),
                           0,
                           reinterpret_cast<sockaddr*>(&from),
                           &from_len);
  if (n == SOCKET_ERROR) {
    int const err = WSAGetLastError();
    if (err == WSAETIMEDOUT || err == WSAEINTR) {
      return RecvResult::TimedOut;
    }
    GG_ERROR("recvfrom failed: {}", err);
    return RecvResult::Error;
  }
#else
  socklen_t from_len = sizeof(from);
  ssize_t const n = ::recvfrom(s,
                               buf.data(),
                               buf.size(),
                               0,
                               reinterpret_cast<sockaddr*>(&from),
                               &from_len);
  if (n < 0) {
    int const err = errno;
    if (err == EAGAIN || err == EWOULDBLOCK || err == EINTR) {
      return RecvResult::TimedOut;
    }
    GG_ERROR("recvfrom failed: {}", err);
    return RecvResult::Error;
  }
#endif

  out_bytes = static_cast<std::size_t>(n);
  return RecvResult::Ok;
}

void close_socket(SocketHandle h) noexcept {
  if (h == kInvalidSocket) {
    return;
  }
#ifdef _WIN32
  ::closesocket(to_native(h));
#else
  ::close(to_native(h));
#endif
}

}  // namespace gargoyle::net
