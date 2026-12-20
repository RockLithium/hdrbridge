#pragma once

#include "canonical/decoded_image.h"
#include "color/pq.h"
#include <algorithm>
#include <cmath>

namespace hdrbridge::detail {

inline void verify_rgb_gainmap_reconstruction(Verification& verification, const DecodedImage& decoded,
                                               const std::vector<uint16_t>& pixels,
                                               const ConversionOptions& options) {
  const uint32_t scale = static_cast<uint32_t>(std::clamp(options.gainmap_scale, 1, 4));
  const uint32_t expected_map_width = (decoded.info.width + scale - 1u) / scale;
  const uint32_t expected_map_height = (decoded.info.height + scale - 1u) / scale;
  const size_t pixel_count = static_cast<size_t>(decoded.info.width) * decoded.info.height;
  verification.passed = pixel_count > 0 && verification.width == decoded.info.width &&
                        verification.height == decoded.info.height &&
                        verification.gain_map_width == expected_map_width &&
                        verification.gain_map_height == expected_map_height &&
                        verification.gain_map_channels == 3 &&
                        decoded.rgb.size() == pixel_count * 3u &&
                        pixels.size() == pixel_count * 3u;
  if (verification.passed) {
    // Both rasters use canonical Rec.2020 PQ16; LUT values are nits.
    // Match the existing reconstruction metrics (linear, 1 = 203 nits).
    const size_t samples = std::min<size_t>(pixel_count, 4096u);
    const auto& nits = pq_nits_lut();
    double squared = 0.0;
    double maximum = 0.0;
    for (size_t sample = 0; sample < samples; ++sample) {
      const size_t pixel = static_cast<size_t>(uint64_t(sample) * pixel_count / samples);
      for (size_t channel = 0; channel < 3; ++channel) {
        const size_t i = pixel * 3u + channel;
        const double error = std::abs(nits[decoded.rgb[i]] -
            nits[pixels[i]]) / 203.0;
        squared += error * error;
        maximum = std::max(maximum, error);
      }
    }
    verification.reconstruction_rmse = std::sqrt(squared / (samples * 3u));
    verification.reconstruction_max_abs_error = maximum;
    verification.passed = std::isfinite(verification.reconstruction_rmse) &&
                          std::isfinite(verification.reconstruction_max_abs_error);
    verification.checks.push_back("linear reconstruction error measured over " +
        std::to_string(samples) + " sampled pixels (1.0 = 203 nits)");
  }
}

}  // namespace hdrbridge::detail
