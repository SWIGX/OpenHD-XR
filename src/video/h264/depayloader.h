#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "base/cache_isolated_atomic.h"
#include "net/rtp_header.h"
#include "video/h264/snapshot.h"
#include "video/video_types.h"

namespace gargoyle::video::h264 {

namespace detail {
// H.264 NAL types and bitmasks from RFC 6184.
inline constexpr std::uint8_t kNalTypeMask = 0x1F;
inline constexpr std::uint8_t kFuStartMask = 0x80;
inline constexpr std::uint8_t kFuEndMask = 0x40;
inline constexpr std::uint8_t kFuIndicatorMask = 0xE0;

inline constexpr std::uint8_t kNalSps = 7;
inline constexpr std::uint8_t kNalPps = 8;
inline constexpr std::uint8_t kNalAud = 9;
inline constexpr std::uint8_t kNalStapA = 24;
inline constexpr std::uint8_t kNalFuA = 28;
}  // namespace detail

// Codec-specific RTP depayloader. It converts H.264 RTP payloads into
// Annex-B access units and captures SPS/PPS decoder configuration.
template <AccessUnitSink S>
class H264RtpDepayloader {
 public:
  explicit H264RtpDepayloader(S sink) noexcept(std::is_nothrow_move_constructible_v<S>)
      : sink_{std::move(sink)} {}

  H264RtpDepayloader(H264RtpDepayloader const&) = delete;
  H264RtpDepayloader& operator=(H264RtpDepayloader const&) = delete;

  void submit_packet(net::PacketView p) noexcept {
    auto header = net::parse_header(p.bytes);

    if (!header) {
      counters_.malformed_rtp_packets.increment();
      return;
    }

    counters_.rtp_packets.increment();

    bool skip_fragment_after_gap = false;
    if (last_sequence_ && static_cast<std::uint16_t>(*last_sequence_ + 1) != header->sequence) {
      counters_.rtp_sequence_gaps.increment();
      if (fu_active_ && header->payload.size() >= 2) {
        std::uint8_t const nal_type = net::byte_value(header->payload[0]) & detail::kNalTypeMask;
        std::uint8_t const fu_header = net::byte_value(header->payload[1]);
        bool const starts_new_fragment = (fu_header & detail::kFuStartMask) != 0;
        skip_fragment_after_gap = (nal_type == detail::kNalFuA) && !starts_new_fragment;
      }
      drop_active_fragment();
    }
    last_sequence_ = header->sequence;
    if (skip_fragment_after_gap) {
      return;
    }

    if (au_started_ && header->timestamp != au_rtp_timestamp_) {
      flush_au();
    }

    if (!au_started_) {
      begin_au(header->timestamp, p.receive_time);
    }

    au_stamps_.last_packet_receive = p.receive_time;
    handle_h264(*header);

    if (header->marker) {
      flush_au();
    }
  }

  [[nodiscard]] std::optional<DecoderConfig> get_config() const noexcept {
    if (!config_.is_complete()) {
      return std::nullopt;
    }
    return config_;
  }

  [[nodiscard]] MetricsSnapshot snapshot() const noexcept {
    return MetricsSnapshot{
        .rtp_packets = counters_.rtp_packets.load(),
        .malformed_rtp_packets = counters_.malformed_rtp_packets.load(),
        .rtp_sequence_gaps = counters_.rtp_sequence_gaps.load(),
        .malformed_payloads = counters_.malformed_payloads.load(),
        .unsupported_payloads = counters_.unsupported_payloads.load(),
        .dropped_fragments = counters_.dropped_fragments.load(),
        .depayload_drops = counters_.depayload_drops.load(),
        .nals_processed = counters_.nals_processed.load(),
        .access_units_emitted = counters_.access_units_emitted.load(),
        .access_units_dropped_before_config = counters_.access_units_dropped_before_config.load(),
        .access_units_dropped_pool_exhausted = counters_.access_units_dropped_pool_exhausted.load(),
        .access_units_dropped_overflow = counters_.access_units_dropped_overflow.load(),
    };
  }

 private:
  // Cache-line isolated depayload-thread counters sampled by snapshot().
  struct Counters {
    base::CacheIsolatedAtomicU64 rtp_packets;
    base::CacheIsolatedAtomicU64 malformed_rtp_packets;
    base::CacheIsolatedAtomicU64 rtp_sequence_gaps;
    base::CacheIsolatedAtomicU64 malformed_payloads;
    base::CacheIsolatedAtomicU64 unsupported_payloads;
    base::CacheIsolatedAtomicU64 dropped_fragments;
    base::CacheIsolatedAtomicU64 depayload_drops;
    base::CacheIsolatedAtomicU64 nals_processed;
    base::CacheIsolatedAtomicU64 access_units_emitted;
    base::CacheIsolatedAtomicU64 access_units_dropped_before_config;
    base::CacheIsolatedAtomicU64 access_units_dropped_pool_exhausted;
    base::CacheIsolatedAtomicU64 access_units_dropped_overflow;
  };

  void record_payload_drop(bool malformed) noexcept {
    counters_.depayload_drops.increment();
    if (malformed) {
      counters_.malformed_payloads.increment();
    } else {
      counters_.unsupported_payloads.increment();
    }
  }

  void begin_au(std::uint32_t timestamp, base::TimePoint receive_time) noexcept {
    au_buffer_ = au_pool_.acquire();
    au_rtp_timestamp_ = timestamp;
    au_stamps_ = {};
    au_stamps_.first_packet_receive = receive_time;
    au_started_ = true;
    au_dropped_ = false;
    if (!au_buffer_) {
      au_dropped_ = true;
      counters_.depayload_drops.increment();
      counters_.access_units_dropped_pool_exhausted.increment();
    }
  }

  void handle_h264(net::Header const& header) noexcept {
    if (header.payload.empty()) {
      record_payload_drop(true);
      return;
    }

    std::uint8_t const nal_type = net::byte_value(header.payload[0]) & detail::kNalTypeMask;
    if (nal_type >= 1 && nal_type <= 23) {
      process_nal(header.payload);
      return;
    }
    if (nal_type == detail::kNalStapA) {
      handle_stap_a(header);
      return;
    }
    if (nal_type == detail::kNalFuA) {
      handle_fu_a(header);
      return;
    }
    record_payload_drop(nal_type == 0);
  }

  void handle_stap_a(net::Header const& header) noexcept {
    std::size_t offset = 1;
    while (offset < header.payload.size()) {
      if (offset + 2 > header.payload.size()) {
        record_payload_drop(true);
        return;
      }
      std::uint16_t const nal_size = net::read_u16(header.payload, offset);
      offset += 2;
      if (nal_size == 0 || offset + nal_size > header.payload.size()) {
        record_payload_drop(true);
        return;
      }
      process_nal(header.payload.subspan(offset, nal_size));
      offset += nal_size;
    }
  }

  void handle_fu_a(net::Header const& header) noexcept {
    if (header.payload.size() < 2) {
      record_payload_drop(true);
      return;
    }
    std::uint8_t const fu_indicator = net::byte_value(header.payload[0]);
    std::uint8_t const fu_header = net::byte_value(header.payload[1]);
    bool const start = (fu_header & detail::kFuStartMask) != 0;
    bool const end = (fu_header & detail::kFuEndMask) != 0;
    std::uint8_t const nal_type = fu_header & detail::kNalTypeMask;

    if ((start && end) || nal_type == 0) {
      record_payload_drop(true);
      drop_active_fragment();
      return;
    }

    if (start) {
      if (fu_active_) {
        drop_active_fragment();
      }
      if (!au_buffer_ || au_dropped_) {
        return;
      }
      static constexpr std::byte kStartCode[4]{std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01}};
      fu_watermark_ = au_buffer_.size();
      fu_active_ = true;
      if (!au_buffer_.append(kStartCode) ||
          !au_buffer_.append(static_cast<std::byte>((fu_indicator & detail::kFuIndicatorMask) | nal_type)) ||
          !au_buffer_.append(header.payload.subspan(2))) {
        counters_.depayload_drops.increment();
        counters_.access_units_dropped_overflow.increment();
        drop_active_fragment(false);
      }
      return;
    }

    if (!fu_active_) {
      counters_.depayload_drops.increment();
      counters_.dropped_fragments.increment();
      return;
    }

    if (!au_buffer_ || au_dropped_) {
      return;
    }
    if (!au_buffer_.append(header.payload.subspan(2))) {
      counters_.depayload_drops.increment();
      counters_.access_units_dropped_overflow.increment();
      drop_active_fragment(false);
      return;
    }

    if (end) {
      fu_active_ = false;
      // Reconstructed NAL bytes start after the 4-byte Annex-B start code we
      // wrote at FU start; inspect them for SPS/PPS so fragmented parameter
      // sets are still captured into DecoderConfig.
      static constexpr std::size_t kStartCodeBytes = 4;
      if (au_buffer_.size() > fu_watermark_ + kStartCodeBytes) {
        capture_parameter_sets(au_buffer_.span().subspan(fu_watermark_ + kStartCodeBytes));
      }
      fu_watermark_ = 0;
    }
  }

  void capture_parameter_sets(std::span<std::byte const> nal_bytes) noexcept {
    if (nal_bytes.empty()) {
      return;
    }
    std::uint8_t const nal_type = std::to_integer<std::uint8_t>(nal_bytes[0]) & detail::kNalTypeMask;
    if (nal_type == detail::kNalSps) {
      config_.codec = Codec::H264;
      config_.h264_sps.assign(nal_bytes.begin(), nal_bytes.end());
    } else if (nal_type == detail::kNalPps) {
      config_.codec = Codec::H264;
      config_.h264_pps.assign(nal_bytes.begin(), nal_bytes.end());
    }
  }

  void process_nal(std::span<std::byte const> nal_bytes) noexcept {
    if (nal_bytes.empty()) {
      record_payload_drop(true);
      return;
    }
    counters_.nals_processed.increment();

    std::uint8_t const nal_type = std::to_integer<std::uint8_t>(nal_bytes[0]) & detail::kNalTypeMask;
    capture_parameter_sets(nal_bytes);

    if (nal_type == detail::kNalAud) {
      return;
    }

    if (!au_buffer_ || au_dropped_) {
      return;
    }
    static constexpr std::byte kStartCode[4]{std::byte{0x00}, std::byte{0x00}, std::byte{0x00}, std::byte{0x01}};
    if (!au_buffer_.append(kStartCode) || !au_buffer_.append(nal_bytes)) {
      counters_.depayload_drops.increment();
      counters_.access_units_dropped_overflow.increment();
      au_buffer_.reset();
      au_dropped_ = true;
    }
  }

  void flush_au() noexcept {
    if (!au_started_) {
      return;
    }
    if (fu_active_) {
      drop_active_fragment();
    }
    if (au_dropped_) {
      au_started_ = false;
      au_dropped_ = false;
      return;
    }
    if (!au_buffer_ || au_buffer_.size() == 0) {
      au_started_ = false;
      return;
    }
    if (!config_.is_complete()) {
      au_buffer_.reset();
      au_started_ = false;
      counters_.access_units_dropped_before_config.increment();
      return;
    }
    AccessUnit au{};
    au.bytes = std::move(au_buffer_);
    au.rtp_timestamp = au_rtp_timestamp_;
    au.stamps = au_stamps_;
    au.stamps.access_unit_ready = base::now();

    au_started_ = false;
    counters_.access_units_emitted.increment();
    sink_(std::move(au));
  }

  void drop_active_fragment(bool count_drop = true) noexcept {
    if (!fu_active_) {
      return;
    }
    if (count_drop) {
      counters_.depayload_drops.increment();
    }
    counters_.dropped_fragments.increment();
    fu_active_ = false;
    if (au_buffer_) {
      au_buffer_.truncate(fu_watermark_);
    }
    fu_watermark_ = 0;
  }

  [[no_unique_address]] S sink_;
  Counters counters_{};

  std::optional<std::uint16_t> last_sequence_;

  bool fu_active_ = false;
  std::size_t fu_watermark_ = 0;

  AccessUnitPool au_pool_;
  AccessUnitBuffer au_buffer_;
  FrameTimestamps au_stamps_{};
  std::uint32_t au_rtp_timestamp_ = 0;
  bool au_started_ = false;
  bool au_dropped_ = false;

  DecoderConfig config_{Codec::H264, {}, {}, {}, {}, {}};
};

}  // namespace gargoyle::video::h264
