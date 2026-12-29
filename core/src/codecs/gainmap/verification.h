#pragma once

#include "codecs/verification_stats.h"
#include "canonical/decoded_image.h"
#include "color/pq.h"
#include "codecs/gainmap/reconstructed_hdr.h"
#include <algorithm>
#include <cmath>

namespace hdrbridge::detail {

inline Verification verify_rgb_gainmap(const gainmap::ReconstructedHdr& reconstructed,
                                       const DecodedImage* decoded, int scale, bool avif, bool hevc = false) {
  const auto& info = reconstructed.info;
  const auto& pixels = reconstructed.rec2020_pq_rgb;
  Verification verification;
  verification.width = info.width;
  verification.height = info.height;
  verification.bit_depth = info.base_bit_depth;
  verification.pixel_format = hevc ? "HEVC base + ISO gain map" : avif ? "AV1 base + ISO gain map" : "JPEG XL SDR base + jhgm gain map";
  verification.color_encoding = "ISO 21496-1 gain-map HDR";
  verification.gain_map_width = info.gain_map_width;
  verification.gain_map_height = info.gain_map_height;
  verification.gain_map_channels = info.gain_map_channels;
  verification.hdr_capacity_max = info.hdr_capacity_max;
  const size_t pixel_count = pixels.size() / 3;
  auto matches = [&](uint32_t divisor) {
    return info.width && info.height && (info.width - 1) / divisor + 1 == info.gain_map_width &&
           (info.height - 1) / divisor + 1 == info.gain_map_height;
  };
  const bool geometry = scale ? ((scale == 1 || scale == 2 || scale == 4) && matches(scale))
                              : matches(1) || matches(2) || matches(4);
  verification.passed = pixel_count && pixels.size() % 3 == 0 && uint64_t(info.width) * info.height == pixel_count &&
      geometry && (!hevc || info.gain_map_family == "iso-heif-tmap") && info.gain_map_channels == 3 &&
      (!decoded || (info.width == decoded->info.width && info.height == decoded->info.height &&
                    decoded->rgb.size() == pixels.size()));
  verification.checks.push_back(hevc ? "HEIC tmap links an HEVC base and an HEVC gain map" : avif ? "AVIF tmap relationship and gain-map metadata parsed"
                                     : "JPEG XL jhgm bundle and ISO metadata parsed");
  verification.checks.push_back(verification.passed ? "RGB gain-map geometry and reconstruction checked"
                                                    : "gain-map geometry, channels or reconstruction mismatch");
  if (measure_reconstruction && verification.passed) {
    const auto* nits = decoded ? &pq_nits_lut() : nullptr;
    const auto stats = scan_verification_rows(info.height, info.width, [&](VerificationStats& local, size_t y) {
      const size_t start = y * info.width * 3u;
      for (size_t i = start; i < start + size_t(info.width) * 3u; ++i) {
        local.minimum = std::min(local.minimum, double(pixels[i]));
        local.maximum = std::max(local.maximum, double(pixels[i]));
        if (decoded) local.compare(((*nits)[decoded->rgb[i]] - (*nits)[pixels[i]]) / 203.0);
      }
    });
    verification.range_measured = true;
    verification.min_value = stats.minimum;
    verification.max_value = stats.maximum;
    if (!decoded) return verification;
    verification.reconstruction_space = "linear Rec.2020 RGB (1 = 203 nits)";
    verification.reconstruction_rmse = std::sqrt(double(stats.squared / pixels.size()));
    verification.reconstruction_max_abs_error = stats.max_error;
    verification.passed = std::isfinite(verification.reconstruction_rmse) &&
                          std::isfinite(verification.reconstruction_max_abs_error);
    verification.checks.push_back("linear reconstruction error measured over " +
        std::to_string(pixel_count) + " pixels (full raster) (1.0 = 203 nits)");
  }
  if (verification.passed && decoded) {
    const bool black = verification.range_measured ? verification.max_value == 0.0 : is_black_rgb(pixels);
    if (black && !is_black_rgb(decoded->rgb)) verification.checks.push_back(kBlackReconstruction);
  }
  return verification;
}

}  // namespace hdrbridge::detail
