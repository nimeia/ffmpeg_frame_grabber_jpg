#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ffg {

struct Timer {
  Timer();
  double ms() const; // elapsed milliseconds
  void reset();

private:
  using clock = std::chrono::steady_clock;
  clock::time_point t0;
};

std::string ff_err2str(int err);

// Local time helpers
std::string date_ymd(); // "YYYY-MM-DD"
std::string datetime_compact_ms(); // "YYYYMMDD_HHMMSS_mmm"

std::filesystem::path ensure_date_dir(const std::filesystem::path& base_out);
std::filesystem::path make_image_path(const std::filesystem::path& base_out,
                                      const std::string& prefix,
                                      int seq,
                                      int64_t pts,
                                      const std::string& ext);

struct Stats {
  void add(double v_ms);
  bool empty() const;
  double avg() const;
  double min() const;
  double max() const;
  size_t count() const;

private:
  std::vector<double> v;
};

} // namespace ffg
