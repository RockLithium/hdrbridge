#pragma once

#include "canonical/decoded_image.h"
#include "color/gamut.h"
#include "color/hdr_transfer.h"
#include "color/pq.h"
#include "infrastructure/pixel_workers.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace hdrbridge::detail {

inline void decode_limited_hdr(DecodedImage& image, const std::array<int, 3>& depths,
                               const std::array<double, 9>& matrix,
                               const std::array<double, 3>& weights) {
  const bool hlg = image.info.transfer == 18;
  std::array<std::vector<double>, 3> tables;
  std::array<const double*, 3> lut{};
  for (size_t c = 0; c < 3; ++c) {
    const auto match = std::find(depths.begin(), depths.begin() + c, depths[c]);
    if (match != depths.begin() + c) {
      lut[c] = lut[match - depths.begin()];
      continue;
    }
    // Undo full-range expansion to RGB16 before applying the nominal 16..235 interval.
    const double scale = 65535.0 / (256.0 - std::ldexp(1.0, 8 - depths[c]));
    tables[c].resize(65536);
    for (size_t code = 0; code < tables[c].size(); ++code) {
      const double signal = (code / scale - 16.0) / 219.0;
      tables[c][code] = hlg ? transfer::extended_hlg_scene(signal) : transfer::extended_pq_to_nits(signal);
    }
    lut[c] = tables[c].data();
  }
  parallel_pixel_blocks(image.rgb.size() / 3u, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      auto* pixel = image.rgb.data() + 3 * i;
      const double r = lut[0][pixel[0]], g = lut[1][pixel[1]], b = lut[2][pixel[2]];
      const double gain = hlg ? 1000.0 * std::pow(
          std::max(0.0, r * weights[0] + g * weights[1] + b * weights[2]), 0.2) : 1.0;
      const auto rgb = apply_gamut_matrix(matrix, r, g, b);
      for (size_t c = 0; c < 3; ++c)
        pixel[c] = static_cast<uint16_t>(std::llround(forward_pq(rgb[c] * gain) * 65535.0));
    }
  });
}

}  // namespace hdrbridge::detail
