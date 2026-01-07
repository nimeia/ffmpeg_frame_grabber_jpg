#include "ffg_common.hpp"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <iomanip>
#include <sstream>

extern "C" {
#include <libavutil/error.h>
}

namespace ffg {

Timer::Timer() : t0(clock::now()) {}

void Timer::reset() { t0 = clock::now(); }

double Timer::ms() const {
  using namespace std::chrono;
  return duration<double, std::milli>(clock::now() - t0).count();
}

std::string ff_err2str(int err) {
  char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
  av_strerror(err, buf, sizeof(buf));
  return std::string(buf);
}

static std::tm local_tm_now() {
  using namespace std::chrono;
  auto now = system_clock::now();
  std::time_t tt = system_clock::to_time_t(now);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &tt);
#else
  localtime_r(&tt, &tm);
#endif
  return tm;
}

std::string date_ymd() {
  auto tm = local_tm_now();
  std::ostringstream oss;
  oss << std::put_time(&tm, "%Y-%m-%d");
  return oss.str();
}

std::string datetime_compact_ms() {
  using namespace std::chrono;
  auto now = system_clock::now();
  auto ms_part = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;

  std::time_t tt = system_clock::to_time_t(now);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &tt);
#else
  localtime_r(&tt, &tm);
#endif

  std::ostringstream oss;
  oss << std::put_time(&tm, "%Y%m%d_%H%M%S") << '_' << std::setw(3) << std::setfill('0')
      << ms_part.count();
  return oss.str();
}

std::filesystem::path ensure_date_dir(const std::filesystem::path& base_out) {
  std::filesystem::path p = base_out / date_ymd();
  std::error_code ec;
  std::filesystem::create_directories(p, ec);
  return p;
}

std::filesystem::path make_image_path(const std::filesystem::path& base_out,
                                      const std::string& prefix,
                                      int seq,
                                      int64_t pts,
                                      const std::string& ext) {
  auto dir = ensure_date_dir(base_out);
  std::ostringstream name;
  name << prefix << '_' << datetime_compact_ms() << "_seq" << seq << "_pts" << pts << '.'
       << ext;
  return dir / name.str();
}

void Stats::add(double v_ms) { v.push_back(v_ms); }

bool Stats::empty() const { return v.empty(); }

size_t Stats::count() const { return v.size(); }

double Stats::avg() const {
  if (v.empty()) return 0.0;
  double sum = 0.0;
  for (double x : v) sum += x;
  return sum / static_cast<double>(v.size());
}

double Stats::min() const {
  if (v.empty()) return 0.0;
  return *std::min_element(v.begin(), v.end());
}

double Stats::max() const {
  if (v.empty()) return 0.0;
  return *std::max_element(v.begin(), v.end());
}

} // namespace ffg
