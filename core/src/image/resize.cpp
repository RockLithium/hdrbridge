#include "image/resize.h"
#include "color/gamut.h"
#include "color/pq.h"
#include "color/half_float.h"
#include "infrastructure/progress.h"
#include "infrastructure/pixel_workers.h"
#include <algorithm>
#include <cmath>

namespace hdrbridge::detail {

namespace {

struct BilinearCoordSample {
  uint32_t lower = 0;
  uint32_t upper = 0;
  double fraction = 0.0;
};

BilinearCoordSample bilinear_coord_sample(double coordinate, uint32_t size) {
  const double floor_coordinate = std::floor(coordinate);
  const int64_t raw_lower = static_cast<int64_t>(floor_coordinate);
  const int64_t max_index = static_cast<int64_t>(size) - 1;
  return {
      static_cast<uint32_t>(std::clamp(raw_lower, int64_t{0}, max_index)),
      static_cast<uint32_t>(std::clamp(raw_lower + 1, int64_t{0}, max_index)),
      std::clamp(coordinate - floor_coordinate, 0.0, 1.0),
  };
}

}  // namespace

DecodedImage resize_linear_hdr_to_fit(const DecodedImage& source,
                                      uint32_t max_dimension) {
  if (source.info.width <= max_dimension && source.info.height <= max_dimension) {
    return source;
  }
  const double scale = std::min(
      max_dimension / static_cast<double>(source.info.width),
      max_dimension / static_cast<double>(source.info.height));
  DecodedImage output;
  output.info = source.info;
  output.info.width = std::max(1u, static_cast<uint32_t>(
      std::lround(source.info.width * scale)));
  output.info.height = std::max(1u, static_cast<uint32_t>(
      std::lround(source.info.height * scale)));
  output.exif = source.exif;
  output.xmp = source.xmp;
  output.rgb.resize(static_cast<size_t>(output.info.width) * output.info.height * 3u);
  const auto& lut = pq_nits_lut();
  parallel_row_blocks(output.info.height, output.info.width, [&](size_t begin, size_t end) {
  for (size_t y = begin; y < end; ++y) {
    const auto sy = bilinear_coord_sample((y + 0.5) / scale - 0.5, source.info.height);
    for (uint32_t x = 0; x < output.info.width; ++x) {
      const auto sx = bilinear_coord_sample((x + 0.5) / scale - 0.5, source.info.width);
      const size_t destination =
          (static_cast<size_t>(y) * output.info.width + x) * 3u;
      for (size_t c = 0; c < 3; ++c) {
        const double a = lut[source.rgb[(static_cast<size_t>(sy.lower) * source.info.width + sx.lower) * 3u + c]];
        const double b = lut[source.rgb[(static_cast<size_t>(sy.lower) * source.info.width + sx.upper) * 3u + c]];
        const double d = lut[source.rgb[(static_cast<size_t>(sy.upper) * source.info.width + sx.lower) * 3u + c]];
        const double e = lut[source.rgb[(static_cast<size_t>(sy.upper) * source.info.width + sx.upper) * 3u + c]];
        const double top = a + (b - a) * sx.fraction;
        const double bottom = d + (e - d) * sx.fraction;
        output.rgb[destination + c] = static_cast<uint16_t>(std::llround(
            forward_pq(top + (bottom - top) * sy.fraction) * 65535.0));
      }
    }
  }
  });
  return output;
}

// Resample in premultiplied linear light, then unpremultiply to preserve
// straight alpha before converting to the display's scRGB representation.
void resize_preview(const DecodedImage& source, PreviewImage& result, uint32_t max_dimension,
                    const ProgressCallback& progress, std::atomic_bool* cancel) {
  const double scale = std::min(max_dimension / static_cast<double>(source.info.width),
                                max_dimension / static_cast<double>(source.info.height));
  const auto width = result.info.width, height = result.info.height;
  const size_t count = static_cast<size_t>(width) * height;
  const bool has_alpha = source.alpha.size() ==
      static_cast<size_t>(source.info.width) * source.info.height;
  const auto& lut = pq_nits_lut();
  const auto sample_nits = [&](size_t i) -> double {
    return source.linear.empty() ? lut[source.rgb[i]] : static_cast<double>(source.linear[i]);
  };
  auto& rgba = result.rgba_fp16;
  if (result.linear_fp32) result.rgba_fp32.resize(count * 4);
  else rgba.resize(count * 4);
  report(progress, 44, "Resampling linear HDR preview");
  parallel_row_blocks(height, width, [&](size_t begin, size_t end) {
    for (size_t y = begin; y < end; ++y) {
      check_cancel(cancel);
      const auto sy = bilinear_coord_sample((static_cast<double>(y) + 0.5) / scale - 0.5,
                                            source.info.height);
      const size_t sy_lo_row = static_cast<size_t>(sy.lower) * source.info.width;
      const size_t sy_hi_row = static_cast<size_t>(sy.upper) * source.info.width;
      const size_t dst_row = y * width;
      for (uint32_t x = 0; x < width; ++x) {
        const auto sx = bilinear_coord_sample((x + 0.5) / scale - 0.5, source.info.width);
        const size_t samples[] = {sy_lo_row + sx.lower, sy_lo_row + sx.upper,
                                  sy_hi_row + sx.lower, sy_hi_row + sx.upper};
        double alpha_out = 1.0;
        double rgb[3]{0.0, 0.0, 0.0};
        if (has_alpha) {
          const double a0 = source.alpha[samples[0]] / 65535.0;
          const double a1 = source.alpha[samples[1]] / 65535.0;
          const double a2 = source.alpha[samples[2]] / 65535.0;
          const double a3 = source.alpha[samples[3]] / 65535.0;
          const double a_top = a0 + (a1 - a0) * sx.fraction;
          const double a_bottom = a2 + (a3 - a2) * sx.fraction;
          alpha_out = a_top + (a_bottom - a_top) * sy.fraction;
          if (alpha_out > 1e-6) {
            const double inv_a = 1.0 / (alpha_out * 80.0);
            for (size_t c = 0; c < 3; ++c) {
              const double v0 = sample_nits(samples[0] * 3u + c) * a0;
              const double v1 = sample_nits(samples[1] * 3u + c) * a1;
              const double v2 = sample_nits(samples[2] * 3u + c) * a2;
              const double v3 = sample_nits(samples[3] * 3u + c) * a3;
              const double top = v0 + (v1 - v0) * sx.fraction;
              const double bottom = v2 + (v3 - v2) * sx.fraction;
              rgb[c] = (top + (bottom - top) * sy.fraction) * inv_a;
            }
          }
        } else {
          for (size_t c = 0; c < 3; ++c) {
            const double v0 = sample_nits(samples[0] * 3u + c);
            const double v1 = sample_nits(samples[1] * 3u + c);
            const double v2 = sample_nits(samples[2] * 3u + c);
            const double v3 = sample_nits(samples[3] * 3u + c);
            const double top = v0 + (v1 - v0) * sx.fraction;
            const double bottom = v2 + (v3 - v2) * sx.fraction;
            rgb[c] = (top + (bottom - top) * sy.fraction) / 80.0;
          }
        }
        const size_t p = dst_row + x;
        if (result.linear_fp32) {
          for (int c = 0; c < 3; ++c) result.rgba_fp32[4*p+c] = float(rgb[c] * (80.0 / 128.0));
          result.rgba_fp32[4*p+3] = float(alpha_out);
          continue;
        }
        const auto scrgb = apply_gamut_matrix(kRec2020ToRec709, rgb[0], rgb[1], rgb[2]);
        rgba[p * 4u] = float_to_half(static_cast<float>(std::clamp(scrgb[0], -65504.0, 65504.0)));
        rgba[p * 4u + 1u] = float_to_half(static_cast<float>(std::clamp(scrgb[1], -65504.0, 65504.0)));
        rgba[p * 4u + 2u] = float_to_half(static_cast<float>(std::clamp(scrgb[2], -65504.0, 65504.0)));
        rgba[p * 4u + 3u] = float_to_half(static_cast<float>(std::clamp(alpha_out, 0.0, 1.0)));
      }
    }
  });
  report(progress, 62, "Linear preview resampling complete");
}

}  // namespace hdrbridge::detail
