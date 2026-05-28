#include "net/rtp_header.h"

namespace gargoyle::net {

namespace {
// RTP header specifications (https://datatracker.ietf.org/doc/html/rfc3550)
constexpr std::size_t kMinHeaderSize = 12;
constexpr std::uint8_t kRtpVersion = 2;

constexpr std::uint8_t kVersionShift = 6;
constexpr std::uint8_t kPaddingMask = 0x20;
constexpr std::uint8_t kExtensionMask = 0x10;
constexpr std::uint8_t kCsrcCountMask = 0x0F;

constexpr std::uint8_t kMarkerMask = 0x80;
constexpr std::uint8_t kPayloadTypeMask = 0x7F;

}  // namespace

std::optional<Header> parse_header(std::span<std::byte const> packet) noexcept {
  if (packet.size() < kMinHeaderSize) {
    return std::nullopt;
  }

  unsigned const first = byte_value(packet[0]);
  if ((first >> kVersionShift) != kRtpVersion) {
    return std::nullopt;
  }

  bool const padding = (first & kPaddingMask) != 0;
  bool const extension = (first & kExtensionMask) != 0;
  unsigned const csrc_count = first & kCsrcCountMask;
  std::size_t header_size = kMinHeaderSize + (csrc_count * 4);

  if (packet.size() < header_size) {
    return std::nullopt;
  }

  if (extension) {
    if (packet.size() < header_size + 4) {
      return std::nullopt;
    }
    std::uint16_t const extension_words = read_u16(packet, header_size + 2);
    header_size += 4 + (static_cast<std::size_t>(extension_words) * 4);
    if (packet.size() < header_size) {
      return std::nullopt;
    }
  }

  std::size_t payload_end = packet.size();
  if (padding) {
    unsigned const padding_bytes = byte_value(packet.back());
    if (padding_bytes == 0 || padding_bytes > (packet.size() - header_size)) {
      return std::nullopt;
    }
    payload_end -= padding_bytes;
  }

  if (payload_end <= header_size) {
    return std::nullopt;
  }

  unsigned const second = byte_value(packet[1]);

  Header out{};
  out.payload_type = static_cast<std::uint8_t>(second & kPayloadTypeMask);
  out.marker = (second & kMarkerMask) != 0;
  out.sequence = read_u16(packet, 2);
  out.timestamp = read_u32(packet, 4);
  out.ssrc = read_u32(packet, 8);

  out.payload = packet.subspan(header_size, payload_end - header_size);
  return out;
}

}  // namespace gargoyle::net
