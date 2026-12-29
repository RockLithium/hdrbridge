#pragma once

#include "infrastructure/pixel_workers.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace hdrbridge::detail {

#if defined(__ANDROID__) || defined(__EMSCRIPTEN__)
inline constexpr bool measure_reconstruction = false;
#else
inline constexpr bool measure_reconstruction = true;
#endif

inline constexpr char kBlackReconstruction[] = "non-black HDR input reconstructed as black";

inline bool is_black_rgb(const std::vector<uint16_t>& rgb) {
  return !rgb.empty() && std::all_of(rgb.begin(), rgb.end(), [](uint16_t code) { return code == 0; });
}

struct VerificationStats {
  double minimum = std::numeric_limits<double>::infinity();
  double maximum = -std::numeric_limits<double>::infinity();
  bool finite = true;
  long double squared = 0;
  double max_error = 0;

  void compare(double error) {
    squared += static_cast<long double>(error) * error;
    max_error = std::max(max_error, std::abs(error));
  }
};

template<class Scan>
VerificationStats scan_verification_rows(size_t height, size_t width, Scan scan) {
  std::vector<VerificationStats> parts(default_worker_count());
  parallel_indexed_row_blocks(height, width, [&](size_t worker, size_t begin, size_t end) {
    VerificationStats local;
    for (size_t y = begin; y < end; ++y) scan(local, y);
    parts[worker] = local;
  });
  VerificationStats total;
  for (const auto& part : parts) {
    total.minimum = std::min(total.minimum, part.minimum);
    total.maximum = std::max(total.maximum, part.maximum);
    total.finite &= part.finite;
    total.squared += part.squared;
    total.max_error = std::max(total.max_error, part.max_error);
  }
  return total;
}

}  // namespace hdrbridge::detail
