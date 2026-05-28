#pragma once

// Borrowed view of a UDP datagram plus the wall-clock TimePoint at which
// the receive call returned. The byte span lives in the receive thread's
// stack buffer and is invalidated when the handler call returns; "View"
// in the name signals the non-owning lifetime.

#include "base/clock.h"

#include <cstddef>
#include <span>

namespace gargoyle::net {

struct PacketView {
  std::span<std::byte const> bytes;
  base::TimePoint receive_time{};
};

}  // namespace gargoyle::net
