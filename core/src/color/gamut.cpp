#include "color/gamut.h"
#include "color/pq.h"
#include "infrastructure/pixel_workers.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace hdrbridge::detail {

void convert_rec709_pq_to_rec2020_pq(std::vector<uint16_t>& pixels) {
  const auto& lut = pq_nits_lut();
  parallel_pixel_blocks(pixels.size() / 3u, [&](size_t begin, size_t end) {
  for (size_t p = begin; p < end; ++p) {
    const double r = lut[pixels[p * 3u]];
    const double g = lut[pixels[p * 3u + 1u]];
    const double b = lut[pixels[p * 3u + 2u]];
    const auto rec2020 = apply_gamut_matrix(kRec709ToRec2020, r, g, b);
    for (size_t c = 0; c < 3; ++c) pixels[p * 3u + c] =
        static_cast<uint16_t>(std::llround(forward_pq(
            std::clamp(rec2020[c], 0.0, 10000.0)) * 65535.0));
  }
  });
}

std::vector<uint16_t> convert_rec2020_pq_to_p3_pq(const DecodedImage& decoded) {
  const auto& lut = pq_nits_lut();
  std::vector<uint16_t> output(decoded.rgb.size());
  const size_t count = static_cast<size_t>(decoded.info.width) * decoded.info.height;
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
  for (size_t p = begin; p < end; ++p) {
    const double r = lut[decoded.rgb[p * 3u]];
    const double g = lut[decoded.rgb[p * 3u + 1u]];
    const double b = lut[decoded.rgb[p * 3u + 2u]];
    const auto p3 = apply_gamut_matrix(kRec2020ToP3, r, g, b);
    for (size_t c = 0; c < 3; ++c) {
      output[p * 3u + c] = static_cast<uint16_t>(std::llround(
          forward_pq(std::clamp(p3[c], 0.0, 10000.0)) * 65535.0));
    }
  }
  });
  return output;
}

std::vector<uint16_t> convert_rec2020_pq_to_rec709_pq(const DecodedImage& decoded) {
  const auto& lut = pq_nits_lut();
  std::vector<uint16_t> output(decoded.rgb.size());
  const size_t count = static_cast<size_t>(decoded.info.width) * decoded.info.height;
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
  for (size_t p = begin; p < end; ++p) {
    const double r = lut[decoded.rgb[p * 3u]];
    const double g = lut[decoded.rgb[p * 3u + 1u]];
    const double b = lut[decoded.rgb[p * 3u + 2u]];
    const auto rec709 = apply_gamut_matrix(kRec2020ToRec709, r, g, b);
    for (size_t c = 0; c < 3; ++c) {
      output[p * 3u + c] = static_cast<uint16_t>(std::llround(
          forward_pq(std::clamp(rec709[c], 0.0, 10000.0)) * 65535.0));
    }
  }
  });
  return output;
}

std::vector<uint16_t> convert_rec2020_pq_to_hlg(const DecodedImage& decoded,
                                                 const std::string& gamut) {
  const auto& lut = pq_nits_lut();
  std::vector<uint16_t> output(decoded.rgb.size());
  const size_t count = static_cast<size_t>(decoded.info.width) * decoded.info.height;
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
  for (size_t p = begin; p < end; ++p) {
    const double r = lut[decoded.rgb[p * 3u]];
    const double g = lut[decoded.rgb[p * 3u + 1u]];
    const double b = lut[decoded.rgb[p * 3u + 2u]];
    std::array<double, 3> linear{r, g, b};
    if (gamut == "p3") {
      linear = apply_gamut_matrix(kRec2020ToP3, r, g, b);
    } else if (gamut == "rec709") {
      linear = apply_gamut_matrix(kRec2020ToRec709, r, g, b);
    }
    for (double& value : linear) value = std::max(value, 0.0);
    const auto signal = transfer::linear_nits_to_hlg(linear);
    for (size_t c = 0; c < 3; ++c) {
      output[p * 3u + c] = static_cast<uint16_t>(std::llround(signal[c] * 65535.0));
    }
  }
  });
  return output;
}

void convert_p3_pq_to_rec2020_pq(std::vector<uint16_t>& pixels) {
  const auto& lut = pq_nits_lut();
  parallel_pixel_blocks(pixels.size() / 3u, [&](size_t begin, size_t end) {
  for (size_t p = begin; p < end; ++p) {
    const double r = lut[pixels[p * 3u]];
    const double g = lut[pixels[p * 3u + 1u]];
    const double b = lut[pixels[p * 3u + 2u]];
    const auto rec2020 = apply_gamut_matrix(kP3ToRec2020, r, g, b);
    for (size_t c = 0; c < 3; ++c) {
      pixels[p * 3u + c] = static_cast<uint16_t>(std::llround(
          forward_pq(std::clamp(rec2020[c], 0.0, 10000.0)) * 65535.0));
    }
  }
  });
}

}  // namespace hdrbridge::detail
