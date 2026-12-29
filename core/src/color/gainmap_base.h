#pragma once

#include "color/gamut.h"
#include "color/pq.h"
#include "infrastructure/pixel_workers.h"
#include <algorithm>
#include <cstddef>
#include <array>
#include <cmath>
#include <cstdint>

namespace hdrbridge::detail {

inline std::array<double, 3> gainmap_target_nits(double r, double g, double b,
                                                 bool to_p3, bool to_rec709) {
  auto nits = to_p3 ? apply_gamut_matrix(kRec2020ToP3, r, g, b)
      : to_rec709 ? apply_gamut_matrix(kRec2020ToRec709, r, g, b)
                  : std::array<double, 3>{r, g, b};
  for (double& value : nits) value = std::clamp(value, 0.0, 10000.0);
  return nits;
}

struct GainMapCurve {
  explicit GainMapCurve(double peak_nits) {
    const double white = std::max(1.0, peak_nits / 203.0);
    inv_white_sq = 1.0 / (white * white);
    slope = 1.0 - 1.6 * (white - 1.0) * inv_white_sq;
  }

  double scale(const std::array<double, 3>& rgb) const {
    const double x = std::max({rgb[0], rgb[1], rgb[2]}) / 203.0;
    const double s = (slope + x * inv_white_sq) / (1.0 + slope * x);
    return x * s > 1.0 ? 1.0 / x : s;
  }

  double inv_white_sq;
  double slope;
};

class GainMapSource {
 public:
  GainMapSource(const DecodedImage& image, const std::string& gamut)
      : pixels_(image.rgb.data()), alpha_(image.alpha.empty() ? nullptr : image.alpha.data()),
        lut_(pq_nits_lut()),
        p3_(gamut == "p3"), rec709_(gamut == "rec709") {}

  std::array<double, 3> rgb(size_t idx) const {
    return gainmap_target_nits(lut_[pixels_[idx]], lut_[pixels_[idx + 1]],
                               lut_[pixels_[idx + 2]], p3_, rec709_);
  }

  // Weight MaxRGB by opacity for the peak only. Frame compositing needs straight RGB.
  GainMapCurve curve(size_t count, bool reinhard = false) const {
    if (reinhard) {
      GainMapCurve fixed(10000.0);
      fixed.slope = 1.0;
      return fixed;
    }
    using Histogram = std::array<uint32_t, 40001>;
    std::vector<Histogram> bins(default_worker_count());
    const size_t workers = parallel_indexed_blocks(count, [&](size_t worker, size_t begin, size_t end) {
      auto& local = bins[worker];
      for (size_t p = begin; p < end; ++p) {
        const auto v = rgb(3 * p);
        const double alpha = alpha_ ? alpha_[p] / 65535.0 : 1.0;
        ++local[static_cast<size_t>(std::max({v[0], v[1], v[2]}) * alpha * 4.0 + 0.5)];
      }
    });
    const size_t skip = count ? (count - 1) / 2000 : 0;
    size_t seen = 0;
    for (size_t i = bins.front().size(); i-- > 0;) {
      for (size_t w = 0; w < workers; ++w) seen += bins[w][i];
      if (seen > skip) return GainMapCurve(i * 0.25);
    }
    return GainMapCurve(0);
  }

 private:
  const uint16_t* pixels_;
  const uint16_t* alpha_;
  const std::array<double, 65536>& lut_;
  bool p3_, rec709_;
};

inline void write_gainmap_base(const std::array<double, 3>& nits, double scale, uint16_t* base) {
  for (std::size_t c = 0; c < 3; ++c) {
    const double linear = nits[c] * scale / 203.0;
    const double srgb = linear <= 0.0031308 ? 12.92 * linear
        : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
    base[c] = static_cast<uint16_t>(std::lround(std::clamp(srgb, 0.0, 1.0) * 65535.0));
  }
}

}  // namespace hdrbridge::detail
