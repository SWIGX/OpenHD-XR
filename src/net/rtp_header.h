#pragma once

// Generic RTP header parsing (RFC 3550). Codec-agnostic; serves video
// (H.264, H.265) and audio (Opus, etc.) the same way. Codec-specific
// payload handling lives in per-codec depayloaders.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace gargoyle::net {

constexpr std::uint8_t byte_value(std::byte b) noexcept {
  return std::to_integer<std::uint8_t>(b);
}

constexpr std::uint16_t read_u16(std::span<std::byte const> bytes, std::size_t offset) noexcept {
  return static_cast<std::uint16_t>(
      (byte_value(bytes[offset]) << 8) |
       byte_value(bytes[offset + 1])
  );
}

constexpr std::uint32_t read_u32(std::span<std::byte const> bytes, std::size_t offset) noexcept {
  return (byte_value(bytes[offset]) << 24) |
         (byte_value(bytes[offset + 1]) << 16) |
         (byte_value(bytes[offset + 2]) << 8) |
          byte_value(bytes[offset + 3]);
}

struct Header {
  std::span<std::byte const> payload;
  std::uint32_t timestamp = 0;
  std::uint32_t ssrc = 0;
  std::uint16_t sequence = 0;
  std::uint8_t payload_type = 0;
  bool marker = false;
};

// Parses an RTP packet. Returns nullopt and increments malformed_counter
// when the packet is too short, the version is wrong, the
// extension/CSRC/padding fields disagree with the total length, or the
// resulting payload is empty.
std::optional<Header> parse_header(std::span<std::byte const> packet) noexcept;

}  // namespace gargoyle::net
