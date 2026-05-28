#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace gargoyle::video {

// Sized for: 1 in-depayloader assembly + up to 64 queued AUs (decoder queue
// capacity) + a few held briefly by FFmpeg via AVBufferRef. 96 leaves comfortable
// headroom. Per-slot capacity covers a worst-case H.264 IDR keyframe at typical
// FPV bitrates (under ~25 Mbps) without being wasteful.
inline constexpr std::size_t kAccessUnitPoolSlots = 96;
inline constexpr std::size_t kAccessUnitBufferBytes = 512 * 1024;
inline constexpr std::size_t kAccessUnitBufferPaddingBytes = 64;

class AccessUnitPool;

class AccessUnitBuffer {
 public:
  // Opaque slot handle. Callers treat it as a pointer to pass through C APIs
  // (e.g., AVBufferRef opaque) so that release is O(1) without a pool-wide scan.
  struct Slot {
    std::unique_ptr<std::byte[]> storage;
    std::atomic<bool> free{true};
  };

  AccessUnitBuffer() = default;
  ~AccessUnitBuffer() { reset(); }

  AccessUnitBuffer(AccessUnitBuffer const&) = delete;
  AccessUnitBuffer& operator=(AccessUnitBuffer const&) = delete;

  AccessUnitBuffer(AccessUnitBuffer&& other) noexcept { move_from(other); }

  AccessUnitBuffer& operator=(AccessUnitBuffer&& other) noexcept {
    if (this != &other) {
      reset();
      move_from(other);
    }
    return *this;
  }

  [[nodiscard]] explicit operator bool() const noexcept { return data_ != nullptr; }
  [[nodiscard]] std::byte* data() noexcept { return data_; }
  [[nodiscard]] std::byte const* data() const noexcept { return data_; }
  [[nodiscard]] std::byte* padding_begin() noexcept { return data_ + size_; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
  [[nodiscard]] std::span<std::byte const> span() const noexcept { return {data_, size_}; }
  [[nodiscard]] Slot* slot() const noexcept { return slot_; }

  [[nodiscard]] bool equals(std::span<std::byte const> bytes) const noexcept {
    if (size_ != bytes.size()) {
      return false;
    }
    if (size_ == 0) {
      return true;
    }
    return std::equal(data_, data_ + size_, bytes.begin());
  }

  void clear() noexcept { size_ = 0; }

  void truncate(std::size_t size) noexcept {
    if (size < size_) {
      size_ = size;
    }
  }

  [[nodiscard]] bool append(std::byte value) noexcept {
    if (size_ + 1U > capacity_) {
      return false;
    }
    data_[size_++] = value;
    return true;
  }

  [[nodiscard]] bool append(std::span<std::byte const> bytes) noexcept {
    if (bytes.size() > capacity_ - size_) {
      return false;
    }
    for (std::byte value : bytes) {
      data_[size_++] = value;
    }
    return true;
  }

  // Transfers slot ownership to an external owner (e.g., AVBufferRef). The
  // caller MUST arrange for release_slot(slot()) when done so the slot returns
  // to the pool. Pass the result of slot() as the C-API opaque pointer.
  void detach() noexcept {
    slot_ = nullptr;
    data_ = nullptr;
    size_ = 0;
    capacity_ = 0;
  }

  void reset() noexcept {
    if (slot_ != nullptr) {
      release_slot(slot_);
    }
    slot_ = nullptr;
    data_ = nullptr;
    size_ = 0;
    capacity_ = 0;
  }

  // O(1) release suitable for a custom AVBufferRef free callback. Safe from any
  // thread; the pool itself must outlive any outstanding leases.
  static void release_slot(Slot* slot) noexcept {
    if (slot != nullptr) {
      slot->free.store(true, std::memory_order_release);
    }
  }

 private:
  friend class AccessUnitPool;

  AccessUnitBuffer(Slot* slot, std::byte* data, std::size_t capacity) noexcept
      : slot_{slot}, data_{data}, capacity_{capacity} {}

  void move_from(AccessUnitBuffer& other) noexcept {
    slot_ = other.slot_;
    data_ = other.data_;
    size_ = other.size_;
    capacity_ = other.capacity_;
    other.slot_ = nullptr;
    other.data_ = nullptr;
    other.size_ = 0;
    other.capacity_ = 0;
  }

  Slot* slot_ = nullptr;
  std::byte* data_ = nullptr;
  std::size_t size_ = 0;
  std::size_t capacity_ = 0;
};

[[nodiscard]] inline bool operator==(AccessUnitBuffer const& lhs, std::span<std::byte const> rhs) noexcept {
  return lhs.equals(rhs);
}

[[nodiscard]] inline bool operator==(std::span<std::byte const> lhs, AccessUnitBuffer const& rhs) noexcept {
  return rhs.equals(lhs);
}

[[nodiscard]] inline bool operator==(AccessUnitBuffer const& lhs, std::vector<std::byte> const& rhs) noexcept {
  return lhs.equals(std::span<std::byte const>{rhs.data(), rhs.size()});
}

[[nodiscard]] inline bool operator==(std::vector<std::byte> const& lhs, AccessUnitBuffer const& rhs) noexcept {
  return rhs == lhs;
}

// Lifetime contract: the pool MUST outlive any consumer that holds a Slot*
// (e.g., FFmpeg via AVBufferRef). In practice this is satisfied by tearing
// down decoders (shutdown drains FFmpeg's internal refs) before destroying
// the owning depayloader.
class AccessUnitPool {
 public:
  AccessUnitPool() {
    for (auto& slot : slots_) {
      slot.storage = std::make_unique_for_overwrite<std::byte[]>(
          kAccessUnitBufferBytes + kAccessUnitBufferPaddingBytes);
    }
  }

  AccessUnitPool(AccessUnitPool const&) = delete;
  AccessUnitPool& operator=(AccessUnitPool const&) = delete;

  [[nodiscard]] AccessUnitBuffer acquire() noexcept {
    std::uint32_t const start = next_slot_;
    for (std::uint32_t n = 0; n < kAccessUnitPoolSlots; ++n) {
      std::uint32_t const index = (start + n) % kAccessUnitPoolSlots;
      bool expected = true;
      if (slots_[index].free.compare_exchange_strong(
              expected, false, std::memory_order_acquire, std::memory_order_relaxed)) {
        next_slot_ = (index + 1U) % kAccessUnitPoolSlots;
        return AccessUnitBuffer{&slots_[index], slots_[index].storage.get(), kAccessUnitBufferBytes};
      }
    }
    return {};
  }

 private:
  std::array<AccessUnitBuffer::Slot, kAccessUnitPoolSlots> slots_{};
  std::uint32_t next_slot_ = 0;
};

}  // namespace gargoyle::video
