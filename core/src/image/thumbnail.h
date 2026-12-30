#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace hdrbridge::detail {

// Only display renditions opt in. Keep several samples per displayed pixel so
// the picker can still perform its final reduction in linear light.
struct ThumbnailTarget {
  uint32_t edge = 0;
  bool tile = false;

  double scale(uint32_t w, uint32_t h) const {
    if (!edge || !w || !h) return 1.;
    return tile ? std::min({1., double(edge) / std::min(w, h), 1792. / std::max(w, h)})
                : std::min(1., double(edge) / std::max(w, h));
  }

  struct Grid {
    uint32_t width, height;
    static uint32_t center(uint32_t i, uint32_t extent, uint32_t count) {
      return static_cast<uint32_t>((uint64_t(i) * extent + extent / 2) / count);
    }
  };
  Grid grid(uint32_t w, uint32_t h) const {
    const double s = scale(w, h);
    const unsigned samples = tile ? 3 : 2;
    if (s * samples >= 1.) return {w, h};
    const auto dim = [=](uint32_t n) {
      return std::min(n, samples * static_cast<uint32_t>(std::max(1L, std::lround(n * s))));
    };
    return {dim(w), dim(h)};
  }
};

}  // namespace hdrbridge::detail
