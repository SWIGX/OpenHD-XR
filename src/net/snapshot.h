#pragma once

#include <cstdint>
#include <string_view>

namespace gargoyle::net {

enum class UdpReceiverState : std::uint8_t {
  NotStarted,
  Running,
  Stopping,
  Stopped,
  Error,
  Unknown,
};

constexpr std::string_view to_string(UdpReceiverState state) noexcept {
  switch (state) {
    case UdpReceiverState::NotStarted: return "NotStarted";
    case UdpReceiverState::Running: return "Running";
    case UdpReceiverState::Stopping: return "Stopping";
    case UdpReceiverState::Stopped: return "Stopped";
    case UdpReceiverState::Error: return "Error";
    case UdpReceiverState::Unknown: return "Unknown";
  }
  return "Unknown";
}

struct MetricsSnapshot {
  std::uint64_t packets = 0;
  std::uint64_t bytes = 0;
  std::uint64_t errors = 0;
  UdpReceiverState state = UdpReceiverState::Unknown;
};

}  // namespace gargoyle::net
