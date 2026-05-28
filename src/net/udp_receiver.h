#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <thread>
#include <utility>

#ifndef GG_LOG_CONTEXT
#define GG_LOG_CONTEXT "net"
#endif

#include "base/cache_isolated_atomic.h"
#include "base/clock.h"
#include "base/log.h"
#include "net/packet_handler.h"
#include "net/packet_view.h"
#include "net/snapshot.h"
#include "net/udp_socket.h"

namespace gargoyle::net {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

template <PacketHandler H>
class UdpReceiver {
 public:
  explicit UdpReceiver(H handler)
      : handler_(std::move(handler)) {}

  ~UdpReceiver() {
    stop();
  }

  UdpReceiver(UdpReceiver const&) = delete;
  UdpReceiver& operator=(UdpReceiver const&) = delete;
  UdpReceiver(UdpReceiver&&) = delete;
  UdpReceiver& operator=(UdpReceiver&&) = delete;

  bool start(std::uint16_t port) {
    auto fail_init = [&]() {
      if (socket_ != kInvalidSocket) {
        close_socket(socket_);
        socket_ = kInvalidSocket;
      }
      state_.store(UdpReceiverState::Error, std::memory_order_release);
      return false;
    };

    if (!bind_udp_socket(port, socket_)) {
      return fail_init();
    }

    constexpr int kRequestedRcvBuf = 4 * 1024 * 1024;
    if (!set_recv_buffer_bytes(socket_, kRequestedRcvBuf)) {
      return fail_init();
    }
    int const granted = get_recv_buffer_bytes(socket_);
    GG_INFO("udp:{} bound, SO_RCVBUF requested {}B granted {}B", port, kRequestedRcvBuf, granted);

    if (!set_recv_timeout_ms(socket_, kRecvTimeoutMs)) {
      return fail_init();
    }

    port_ = port;
    stop_.store(false, std::memory_order_release);
    state_.store(UdpReceiverState::Running, std::memory_order_release);
    thread_ = std::thread{&UdpReceiver::recv_loop, this};
    GG_INFO("udp:{} recv thread started", port);
    return true;
  }

  [[nodiscard]] std::uint16_t port() const noexcept {
    return port_;
  }

  [[nodiscard]] MetricsSnapshot snapshot() const noexcept {
    return MetricsSnapshot{
        .packets = counters_.packets.load(),
        .bytes = counters_.bytes.load(),
        .errors = counters_.errors.load(),
        .state = state_.load(std::memory_order_relaxed),
    };
  }

  void stop() {
    stop_.store(true, std::memory_order_release);
    if (thread_.joinable()) {
      thread_.join();
    }
    if (socket_ != kInvalidSocket) {
      close_socket(socket_);
      socket_ = kInvalidSocket;
    }
  }

 private:
  static constexpr int kRecvTimeoutMs = 100;
  static constexpr std::size_t kRecvBufBytes = 65536;

  void recv_loop() {
    std::array<std::byte, kRecvBufBytes> buf{};
    while (!stop_.load(std::memory_order_acquire)) {
      std::size_t n = 0;
      auto const r = recvfrom_into(socket_, buf, n);
      switch (r) {
        case RecvResult::TimedOut: continue;
        case RecvResult::Error:
          counters_.errors.increment();
          state_.store(UdpReceiverState::Error, std::memory_order_release);
          GG_ERROR("udp:{} receiver entered Error state", port_);
          return;
        case RecvResult::Ok:
          auto const receive_time = base::now();
          counters_.packets.increment();
          counters_.bytes.add(n);
          handler_(PacketView{std::span<std::byte const>(buf.data(), n), receive_time});
          break;
      }
    }
    state_.store(UdpReceiverState::Stopped, std::memory_order_release);
  }

  H handler_;
  SocketHandle socket_ = kInvalidSocket;
  std::uint16_t port_ = 0;

  // Private exit signal for the recv loop. Recv thread reads each iteration;
  // only stop() writes it.
  std::atomic<bool> stop_{false};

  // Cache-line isolated so the recv-thread hot read and metrics-thread
  // sampling never share a line with adjacent members.
  base::CacheIsolatedAtomic<UdpReceiverState> state_{UdpReceiverState::NotStarted};

  // Cache-line isolated receive-thread counters sampled by snapshot().
  struct Counters {
    base::CacheIsolatedAtomicU64 packets;
    base::CacheIsolatedAtomicU64 bytes;
    base::CacheIsolatedAtomicU64 errors;
  };

  Counters counters_;
  std::thread thread_;
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

}  // namespace gargoyle::net
