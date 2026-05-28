#include <doctest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "base/clock.h"
#include "net/packet_view.h"
#include "video/h264/depayloader.h"

using gargoyle::video::AccessUnit;
using gargoyle::video::Codec;
using gargoyle::video::h264::H264RtpDepayloader;
using ReceiveTimestamp = gargoyle::base::TimePoint;

namespace {

// Sink type satisfying AccessUnitSink (noexcept call returning void).
struct CollectorSink {
  std::vector<AccessUnit>* sink;

  void operator()(AccessUnit au) noexcept {
    sink->push_back(std::move(au));
  }
};

std::vector<std::byte> rtp_packet(std::uint16_t sequence,
                                  std::uint32_t timestamp,
                                  bool marker,
                                  std::span<std::byte const> payload) {
  std::vector<std::byte> out;
  out.resize(12);
  out[0] = std::byte{0x80};
  out[1] = std::byte{static_cast<unsigned char>((marker ? 0x80 : 0x00) | 96)};
  out[2] = std::byte{static_cast<unsigned char>((sequence >> 8) & 0xff)};
  out[3] = std::byte{static_cast<unsigned char>(sequence & 0xff)};
  out[4] = std::byte{static_cast<unsigned char>((timestamp >> 24) & 0xff)};
  out[5] = std::byte{static_cast<unsigned char>((timestamp >> 16) & 0xff)};
  out[6] = std::byte{static_cast<unsigned char>((timestamp >> 8) & 0xff)};
  out[7] = std::byte{static_cast<unsigned char>(timestamp & 0xff)};
  out[8] = std::byte{0x12};
  out[9] = std::byte{0x34};
  out[10] = std::byte{0x56};
  out[11] = std::byte{0x78};
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

// Annex-B start code is 00 00 00 01.
std::vector<std::byte> annexb(std::span<std::byte const> nal) {
  std::vector<std::byte> out{std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01}};
  out.insert(out.end(), nal.begin(), nal.end());
  return out;
}

template <class Sink>
void submit(H264RtpDepayloader<Sink>& depayloader,
            std::vector<std::byte> const& packet,
            ReceiveTimestamp receive_time) noexcept {
  depayloader.submit_packet(gargoyle::net::PacketView{
      std::span<std::byte const>{packet.data(), packet.size()},
      receive_time,
  });
}

template <class Sink, std::size_t N>
void submit(H264RtpDepayloader<Sink>& depayloader,
            std::array<std::byte, N> const& packet,
            ReceiveTimestamp receive_time) noexcept {
  depayloader.submit_packet(gargoyle::net::PacketView{
      std::span<std::byte const>{packet.data(), packet.size()},
      receive_time,
  });
}

template <class Sink>
void prime_config(H264RtpDepayloader<Sink>& depayloader,
                  std::vector<AccessUnit>& emitted,
                  std::uint16_t sequence,
                  std::uint32_t timestamp) {
  std::vector<std::byte> payload{std::byte{0x78},
                                 std::byte{0x00},
                                 std::byte{0x02},
                                 std::byte{0x67},
                                 std::byte{0x01},
                                 std::byte{0x00},
                                 std::byte{0x02},
                                 std::byte{0x68},
                                 std::byte{0x02}};
  submit(depayloader, rtp_packet(sequence, timestamp, true, payload), ReceiveTimestamp::clock::now());
  REQUIRE(depayloader.get_config().has_value());
  emitted.clear();
}

}  // namespace

TEST_CASE("single NAL with marker emits one AU containing that NAL after config") {
  std::vector<AccessUnit> emitted;
  H264RtpDepayloader<CollectorSink> depayloader{CollectorSink{&emitted}};
  prime_config(depayloader, emitted, 9, 80);

  std::array slice_payload{std::byte{0x65}, std::byte{0xaa}, std::byte{0xbb}};
  auto packet = rtp_packet(10, 90, true, slice_payload);
  auto const t = ReceiveTimestamp::clock::now();
  submit(depayloader, packet, t);

  REQUIRE(emitted.size() == 1);
  CHECK(emitted[0].rtp_timestamp == 90);
  CHECK(emitted[0].stamps.first_packet_receive == t);
  CHECK(emitted[0].stamps.last_packet_receive == t);
  CHECK(emitted[0].stamps.access_unit_ready != ReceiveTimestamp{});
  CHECK(emitted[0].bytes == annexb(slice_payload));
  CHECK(depayloader.snapshot().rtp_packets == 2);
  CHECK(depayloader.snapshot().nals_processed == 3);
  CHECK(depayloader.snapshot().access_units_emitted == 2);
}

TEST_CASE("STAP-A expands and the marker bit lands on the AU as a whole") {
  std::vector<AccessUnit> emitted;
  H264RtpDepayloader<CollectorSink> depayloader{CollectorSink{&emitted}};

  // STAP-A: NAL header 0x78 (type 24), then size+nal pairs.
  std::vector<std::byte> payload{std::byte{0x78},
                                 std::byte{0x00},
                                 std::byte{0x02},
                                 std::byte{0x67},
                                 std::byte{0x01},
                                 std::byte{0x00},
                                 std::byte{0x03},
                                 std::byte{0x68},
                                 std::byte{0x02},
                                 std::byte{0x03}};
  auto packet = rtp_packet(20, 180, true, payload);
  submit(depayloader, packet, ReceiveTimestamp::clock::now());

  REQUIRE(emitted.size() == 1);
  std::vector<std::byte> expected;
  auto sps = std::array{std::byte{0x67}, std::byte{0x01}};
  auto pps = std::array{std::byte{0x68}, std::byte{0x02}, std::byte{0x03}};
  auto sps_ab = annexb(sps);
  auto pps_ab = annexb(pps);
  expected.insert(expected.end(), sps_ab.begin(), sps_ab.end());
  expected.insert(expected.end(), pps_ab.begin(), pps_ab.end());
  CHECK(emitted[0].bytes == expected);
  CHECK(depayloader.snapshot().nals_processed == 2);
  CHECK(depayloader.snapshot().access_units_emitted == 1);
}

TEST_CASE("FU-A reassembles into one AU on the end fragment with marker") {
  std::vector<AccessUnit> emitted;
  H264RtpDepayloader<CollectorSink> depayloader{CollectorSink{&emitted}};
  prime_config(depayloader, emitted, 29, 260);

  std::array start_payload{std::byte{0x7c}, std::byte{0x85}, std::byte{0x11}, std::byte{0x22}};
  std::array middle_payload{std::byte{0x7c}, std::byte{0x05}, std::byte{0x33}};
  std::array end_payload{std::byte{0x7c}, std::byte{0x45}, std::byte{0x44}, std::byte{0x55}};

  auto start = rtp_packet(30, 270, false, start_payload);
  auto middle = rtp_packet(31, 270, false, middle_payload);
  auto end = rtp_packet(32, 270, true, end_payload);
  auto const start_t = ReceiveTimestamp::clock::now();
  auto const middle_t = start_t + std::chrono::milliseconds{1};
  auto const end_t = start_t + std::chrono::milliseconds{2};
  submit(depayloader, start, start_t);
  submit(depayloader, middle, middle_t);
  submit(depayloader, end, end_t);

  REQUIRE(emitted.size() == 1);
  std::array expected_nal{
      std::byte{0x65}, std::byte{0x11}, std::byte{0x22}, std::byte{0x33}, std::byte{0x44}, std::byte{0x55}};
  CHECK(emitted[0].bytes == annexb(expected_nal));
  CHECK(emitted[0].stamps.first_packet_receive == start_t);
  CHECK(emitted[0].stamps.last_packet_receive == end_t);
  CHECK(depayloader.snapshot().access_units_emitted == 2);
}

TEST_CASE("FU-A is dropped on sequence gap; no AU emitted") {
  std::vector<AccessUnit> emitted;
  H264RtpDepayloader<CollectorSink> depayloader{CollectorSink{&emitted}};
  prime_config(depayloader, emitted, 39, 350);

  std::array start_payload{std::byte{0x7c}, std::byte{0x85}, std::byte{0x11}};
  std::array end_payload{std::byte{0x7c}, std::byte{0x45}, std::byte{0x22}};

  auto start = rtp_packet(40, 360, false, start_payload);
  auto end = rtp_packet(42, 360, true, end_payload);  // seq 41 missing
  submit(depayloader, start, ReceiveTimestamp::clock::now());
  submit(depayloader, end, ReceiveTimestamp::clock::now());

  CHECK(emitted.empty());
  CHECK(depayloader.snapshot().rtp_sequence_gaps == 1);
  CHECK(depayloader.snapshot().dropped_fragments == 1);
  CHECK(depayloader.snapshot().depayload_drops == 1);
}

TEST_CASE("malformed and unsupported packets are counted, not emitted") {
  std::vector<AccessUnit> emitted;
  H264RtpDepayloader<CollectorSink> depayloader{CollectorSink{&emitted}};

  std::array<std::byte, 3> too_short{std::byte{0x80}, std::byte{0x60}, std::byte{0x00}};
  submit(depayloader, too_short, ReceiveTimestamp::clock::now());

  std::array unsupported_payload{std::byte{0x7a}, std::byte{0x00}};  // nal_type 26 (MVC)
  auto unsupported = rtp_packet(50, 450, false, unsupported_payload);
  submit(depayloader, unsupported, ReceiveTimestamp::clock::now());

  CHECK(emitted.empty());
  CHECK(depayloader.snapshot().malformed_rtp_packets == 1);
  CHECK(depayloader.snapshot().unsupported_payloads == 1);
}

TEST_CASE("packet-level drops only update counters") {
  std::vector<AccessUnit> emitted;
  H264RtpDepayloader<CollectorSink> depayloader{CollectorSink{&emitted}};

  auto const malformed_time = ReceiveTimestamp::clock::now();
  std::array<std::byte, 3> too_short{std::byte{0x80}, std::byte{0x60}, std::byte{0x00}};
  submit(depayloader, too_short, malformed_time);

  std::array unsupported_payload{std::byte{0x7a}, std::byte{0x00}};
  auto unsupported = rtp_packet(50, 450, false, unsupported_payload);
  auto const unsupported_time = malformed_time + std::chrono::milliseconds{1};
  submit(depayloader, unsupported, unsupported_time);

  CHECK(emitted.empty());
  CHECK(depayloader.snapshot().malformed_rtp_packets == 1);
  CHECK(depayloader.snapshot().depayload_drops == 1);
  CHECK(depayloader.snapshot().unsupported_payloads == 1);
}

TEST_CASE("get_config returns nullopt until SPS+PPS, then the captured config") {
  std::vector<AccessUnit> emitted;
  H264RtpDepayloader<CollectorSink> depayloader{CollectorSink{&emitted}};

  // Slice before parameter sets - tracker stays not-ready.
  std::array slice{std::byte{0x65}, std::byte{0x11}};
  submit(depayloader, rtp_packet(60, 600, true, slice), ReceiveTimestamp::clock::now());
  CHECK_FALSE(depayloader.get_config().has_value());
  CHECK(emitted.empty());
  CHECK(depayloader.snapshot().access_units_dropped_before_config == 1);

  // SPS arrives alone (no marker, no following NAL yet).
  std::array sps{std::byte{0x67}, std::byte{0x42}, std::byte{0x00}};
  submit(depayloader, rtp_packet(61, 700, false, sps), ReceiveTimestamp::clock::now());
  CHECK_FALSE(depayloader.get_config().has_value());

  // PPS arrives - now the config is ready.
  std::array pps{std::byte{0x68}, std::byte{0xce}};
  submit(depayloader, rtp_packet(62, 700, false, pps), ReceiveTimestamp::clock::now());
  auto cfg = depayloader.get_config();
  REQUIRE(cfg.has_value());
  CHECK(cfg->codec == Codec::H264);
  CHECK(cfg->h264_sps == std::vector<std::byte>{std::byte{0x67}, std::byte{0x42}, std::byte{0x00}});
  CHECK(cfg->h264_pps == std::vector<std::byte>{std::byte{0x68}, std::byte{0xce}});
}

TEST_CASE("AU flushes on RTP timestamp change") {
  std::vector<AccessUnit> emitted;
  H264RtpDepayloader<CollectorSink> depayloader{CollectorSink{&emitted}};
  prime_config(depayloader, emitted, 69, 900);

  // First slice, no marker, ts=1000.
  std::array slice_a{std::byte{0x61}, std::byte{0xaa}};
  submit(depayloader, rtp_packet(70, 1000, false, slice_a), ReceiveTimestamp::clock::now());
  CHECK(emitted.empty());

  // Second slice, ts=2000 - timestamp change forces flush of the first.
  std::array slice_b{std::byte{0x61}, std::byte{0xbb}};
  submit(depayloader, rtp_packet(71, 2000, true, slice_b), ReceiveTimestamp::clock::now());
  REQUIRE(emitted.size() == 2);
  CHECK(emitted[0].rtp_timestamp == 1000);
  CHECK(emitted[0].bytes == annexb(slice_a));
  CHECK(emitted[1].rtp_timestamp == 2000);
  CHECK(emitted[1].bytes == annexb(slice_b));
}

TEST_CASE("AUD is dropped from AU bytes; SPS/PPS are forwarded") {
  std::vector<AccessUnit> emitted;
  H264RtpDepayloader<CollectorSink> depayloader{CollectorSink{&emitted}};

  std::array aud{std::byte{0x09}, std::byte{0xf0}};                   // type 9
  std::array sps{std::byte{0x67}, std::byte{0x42}, std::byte{0x00}};  // type 7
  std::array pps{std::byte{0x68}, std::byte{0xce}};                   // type 8
  std::array slice{std::byte{0x65}, std::byte{0x11}};                 // type 5

  auto t = ReceiveTimestamp::clock::now();
  submit(depayloader, rtp_packet(80, 3000, false, aud), t);
  submit(depayloader, rtp_packet(81, 3000, false, sps), t);
  submit(depayloader, rtp_packet(82, 3000, false, pps), t);
  submit(depayloader, rtp_packet(83, 3000, true, slice), t);

  REQUIRE(emitted.size() == 1);
  std::vector<std::byte> expected;
  auto sps_ab = annexb(sps);
  auto pps_ab = annexb(pps);
  auto slc_ab = annexb(slice);
  expected.insert(expected.end(), sps_ab.begin(), sps_ab.end());
  expected.insert(expected.end(), pps_ab.begin(), pps_ab.end());
  expected.insert(expected.end(), slc_ab.begin(), slc_ab.end());
  CHECK(emitted[0].bytes == expected);
}
