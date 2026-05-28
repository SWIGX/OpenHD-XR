#pragma once

#include "app/config.h"
#include "net/packet_handler.h"
#include "net/udp_receiver.h"
#include "video/video_pipeline.h"

namespace gargoyle::app {

class Gargoyle {
 public:
  explicit Gargoyle(AppConfig const& config);

  Gargoyle(Gargoyle const&) = delete;
  Gargoyle& operator=(Gargoyle const&) = delete;

  int run();

 private:
  [[nodiscard]] bool start_subsystems();
  void stop_subsystems() noexcept;

  template <class R>
  int run_with_renderer();

  AppConfig config_;
  video::VideoPipeline<> video_pipeline_;
  net::UdpReceiver<net::NoopPacketHandler> mavlink_rx_;
};

}  // namespace gargoyle::app
