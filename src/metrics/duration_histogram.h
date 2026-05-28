#pragma once

#include <hdr/hdr_histogram.h>

namespace gargoyle::metrics {

struct DurationSummary {
  std::size_t samples = 0;
  double mean_ms = 0.0;
  double max_ms = 0.0;
  double p50_ms = 0.0;
  double p95_ms = 0.0;
  double p99_ms = 0.0;
};

// Generic histogram wrapper for calculating durations using HdrHistogram.
class DurationHistogram {
 public:
  DurationHistogram() {
    // Store milliseconds as microseconds. Values are offset by one so exact
    // zero-duration samples can still be counted by hdr_histogram.
    hdr_init(1, 10000001, 2, &hist_);
  }

  ~DurationHistogram() {
    if (hist_)
      hdr_close(hist_);
  }

  DurationHistogram(DurationHistogram const&) = delete;
  DurationHistogram& operator=(DurationHistogram const&) = delete;

  DurationHistogram(DurationHistogram&& other) noexcept
      : hist_{other.hist_} {
    other.hist_ = nullptr;
  }

  DurationHistogram& operator=(DurationHistogram&& other) noexcept {
    if (this != &other) {
      if (hist_)
        hdr_close(hist_);
      hist_ = other.hist_;
      other.hist_ = nullptr;
    }
    return *this;
  }

  void clear() noexcept {
    if (hist_) {
      hdr_reset(hist_);
    }
  }

  void record(double ms) noexcept {
    if (ms < 0)
      ms = 0;
    if (hist_) {
      hdr_record_value(hist_, static_cast<std::int64_t>(ms * 1000.0) + 1);
    }
  }

  [[nodiscard]] DurationSummary summary() const noexcept {
    DurationSummary out{};
    if (!hist_)
      return out;

    out.samples = hist_->total_count;
    if (out.samples == 0)
      return out;

    out.mean_ms = (hdr_mean(hist_) - 1.0) / 1000.0;
    out.max_ms = static_cast<double>(hdr_max(hist_) - 1) / 1000.0;
    out.p50_ms = static_cast<double>(hdr_value_at_percentile(hist_, 50.0) - 1) / 1000.0;
    out.p95_ms = static_cast<double>(hdr_value_at_percentile(hist_, 95.0) - 1) / 1000.0;
    out.p99_ms = static_cast<double>(hdr_value_at_percentile(hist_, 99.0) - 1) / 1000.0;

    return out;
  }

 private:
  struct hdr_histogram* hist_ = nullptr;
};

}  // namespace gargoyle::metrics
