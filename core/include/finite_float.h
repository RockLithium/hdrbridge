#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

namespace hdrbridge {

inline float finite_float(double value) {
  constexpr double limit = (std::numeric_limits<float>::max)();
  if (std::isnan(value)) return 0.f;
  return static_cast<float>(std::clamp(value, -limit, limit));
}

}  // namespace hdrbridge
