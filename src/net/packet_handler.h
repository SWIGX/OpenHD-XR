#pragma once

// Packet handlers receive a borrowed view into the UdpReceiver thread's stack
// buffer. The view expires when the handler returns.

#include "base/sink_concept.h"
#include "net/packet_view.h"

namespace gargoyle::net {

template <typename T>
concept PacketHandler = base::NoexceptSink<T, PacketView>;

// Shared do-nothing handler. Used by receivers whose payload is parsed
// elsewhere (or, for now, ignored entirely - e.g. the MAVLink stub).
struct NoopPacketHandler {
  void operator()(PacketView) const noexcept {}
};

}  // namespace gargoyle::net
