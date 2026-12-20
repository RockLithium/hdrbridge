#include "color/gamut.h"
#include "color/hdr_transfer.h"
#include "color/pq.h"
#include "infrastructure/pixel_workers.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace hdrbridge::detail {
namespace {

constexpr std::array<double, 8> kRec709Xy{.3127, .3290, .6400, .3300, .3000, .6000, .1500, .0600};
constexpr std::array<double, 8> kRec2020Xy{.3127, .3290, .7080, .2920, .1700, .7970, .1310, .0460};
constexpr std::array<double, 8> kP3D65Xy{.3127, .3290, .6800, .3200, .2650, .6900, .1500, .0600};
constexpr std::array<double, 8> kXyzXy{1.0 / 3.0, 1.0 / 3.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0};

constexpr std::array<double, 9> kIdentity3{1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};

bool is_xyz_xy(const std::array<double, 8>& xy) {
  return std::abs(xy[0] - kXyzXy[0]) < 1e-6 && std::abs(xy[1] - kXyzXy[1]) < 1e-6 &&
         std::abs(xy[2] - 1.0) < 1e-6 && std::abs(xy[3]) < 1e-6 &&
         std::abs(xy[4]) < 1e-6 && std::abs(xy[5] - 1.0) < 1e-6 &&
         std::abs(xy[6]) < 1e-6 && std::abs(xy[7]) < 1e-6;
}

const std::array<double, 65536>& hlg_scene_lut() {
  static const auto lut = [] {
    constexpr double kHlgA = 0.17883277;
    constexpr double kHlgB = 1.0 - 4.0 * kHlgA;
    const double kHlgC = 0.5 - kHlgA * std::log(4.0 * kHlgA);
    auto table = std::make_unique<std::array<double, 65536>>();
    for (size_t i = 0; i < table->size(); ++i) {
      const double v = static_cast<double>(i) / 65535.0;
      (*table)[i] = v <= 0.5
          ? v * v / 3.0
          : (std::exp((v - kHlgC) / kHlgA) + kHlgB) / 12.0;
    }
    return table;
  }();
  return *lut;
}

constexpr std::array<double, 9> mat_mul(const std::array<double, 9>& a,
                                        const std::array<double, 9>& b) {
  std::array<double, 9> r{};
  for (size_t row = 0; row < 3; ++row) {
    for (size_t col = 0; col < 3; ++col) {
      r[row * 3 + col] = a[row * 3 + 0] * b[0 * 3 + col] +
                         a[row * 3 + 1] * b[1 * 3 + col] +
                         a[row * 3 + 2] * b[2 * 3 + col];
    }
  }
  return r;
}

std::array<double, 9> mat_inv(const std::array<double, 9>& m) {
  const double c00 =  (m[4] * m[8] - m[5] * m[7]);
  const double c01 = -(m[3] * m[8] - m[5] * m[6]);
  const double c02 =  (m[3] * m[7] - m[4] * m[6]);
  const double det = m[0] * c00 + m[1] * c01 + m[2] * c02;
  if (!std::isfinite(det) || std::abs(det) < 1e-18)
    throw std::runtime_error("degenerate color primaries matrix");
  const double inv = 1.0 / det;
  return {
       c00 * inv, -(m[1] * m[8] - m[2] * m[7]) * inv,  (m[1] * m[5] - m[2] * m[4]) * inv,
       c01 * inv,  (m[0] * m[8] - m[2] * m[6]) * inv, -(m[0] * m[5] - m[2] * m[3]) * inv,
       c02 * inv, -(m[0] * m[7] - m[1] * m[6]) * inv,  (m[0] * m[4] - m[1] * m[3]) * inv,
  };
}

std::array<double, 9> rgb_to_xyz_matrix(const std::array<double, 8>& xy) {
  if (is_xyz_xy(xy)) return kIdentity3;
  const double wx = xy[0], wy = xy[1];
  if (wy <= 1e-9) return kIdentity3;
  const double Xw = wx / wy;
  const double Yw = 1.0;
  const double Zw = (1.0 - wx - wy) / wy;
  const auto col = [](double x, double y) -> std::array<double, 3> {
    // Solve scale factors in homogeneous XYZ, including y = 0 or y < 0.
    return {x, y, 1.0 - x - y};
  };
  const auto r = col(xy[2], xy[3]);
  const auto g = col(xy[4], xy[5]);
  const auto b = col(xy[6], xy[7]);
  const std::array<double, 9> M{r[0], g[0], b[0], r[1], g[1], b[1], r[2], g[2], b[2]};
  const auto Minv = mat_inv(M);
  const auto s = apply_gamut_matrix(Minv, Xw, Yw, Zw);
  return {
      s[0] * r[0], s[1] * g[0], s[2] * b[0],
      s[0] * r[1], s[1] * g[1], s[2] * b[1],
      s[0] * r[2], s[1] * g[2], s[2] * b[2],
  };
}

std::array<double, 9> bradford_adapt(double sx, double sy, double dx, double dy) {
  if (std::abs(sx - dx) < 1e-6 && std::abs(sy - dy) < 1e-6) return kIdentity3;
  constexpr std::array<double, 9> M{
       0.8951,  0.2664, -0.1614,
      -0.7502,  1.7135,  0.0367,
       0.0389, -0.0685,  1.0296};
  constexpr std::array<double, 9> Minv{
       0.9869929, -0.1470543,  0.1599627,
       0.4323053,  0.5183603,  0.0492912,
      -0.0085287,  0.0400428,  0.9684867};
  const auto src = apply_gamut_matrix(M, sx / sy, 1.0, (1.0 - sx - sy) / sy);
  const auto dst = apply_gamut_matrix(M, dx / dy, 1.0, (1.0 - dx - dy) / dy);
  const std::array<double, 9> D{
      src[0] ? dst[0] / src[0] : 1.0, 0.0, 0.0,
      0.0, src[1] ? dst[1] / src[1] : 1.0, 0.0,
      0.0, 0.0, src[2] ? dst[2] / src[2] : 1.0};
  return mat_mul(Minv, mat_mul(D, M));
}

bool valid_xy(const std::array<double, 8>& xy) {
  if (xy == std::array<double, 8>{}) return false;  // no custom primaries
  if (!std::all_of(xy.begin(), xy.end(), [](double v) { return std::isfinite(v); }) ||
      xy[1] <= 1e-6)
    throw std::runtime_error("invalid chromaticity or white point");
  return true;
}

}  // namespace

std::array<double, 8> chromaticities_for_primaries(uint16_t primaries) {
  switch (primaries) {
    case 1: return kRec709Xy;
    case 4: return {.3100, .3160, .6700, .3300, .2100, .7100, .1400, .0800};  // BT.470M
    case 5: return {.3127, .3290, .6400, .3300, .2900, .6000, .1500, .0600};  // BT.470BG
    case 6:
    case 7: return {.3127, .3290, .6300, .3400, .3100, .5950, .1550, .0700};  // SMPTE 170M/240M
    case 8: return {.3100, .3160, .6810, .3190, .2430, .6920, .1450, .0490};  // Film
    case 9: return kRec2020Xy;
    case 10: return kXyzXy;                                                   // CIE 1931 XYZ / SMPTE ST 428-1
    case 11: return {.3140, .3510, .6800, .3200, .2650, .6900, .1500, .0600}; // DCI-P3
    case 12: return kP3D65Xy;                                                 // Display P3 / P3-D65
    case 22: return {.3127, .3290, .6300, .3400, .2950, .6050, .1550, .0770}; // EBU Tech 3213
    default: return {};
  }
}

std::array<double, 3> luminance_weights_for_xy(const std::array<double, 8>& xy) {
  if (!valid_xy(xy)) return transfer::kRec2020LumaWeights;
  const auto m = rgb_to_xyz_matrix(xy);
  const double sum = m[3] + m[4] + m[5];
  if (sum <= 1e-12) return transfer::kRec2020LumaWeights;
  return {m[3] / sum, m[4] / sum, m[5] / sum};
}

std::array<double, 3> luminance_weights_for_primaries(uint16_t primaries) {
  if (primaries == 9) return transfer::kRec2020LumaWeights;
  if (primaries == 10) return {0.0, 1.0, 0.0};
  if (primaries == 12) return transfer::kP3D65LumaWeights;
  if (primaries == 1) return transfer::kRec709LumaWeights;
  const auto xy = chromaticities_for_primaries(primaries);
  return valid_xy(xy) ? luminance_weights_for_xy(xy) : transfer::kRec2020LumaWeights;
}

std::array<double, 9> bradford_adaptation_matrix(double sx, double sy, double dx, double dy) {
  return bradford_adapt(sx, sy, dx, dy);
}

std::array<double, 9> rgb_to_rec2020_matrix(const std::array<double, 8>& xy) {
  if (!valid_xy(xy)) return kIdentity3;
  const auto src_to_xyz = rgb_to_xyz_matrix(xy);
  const auto adapt = bradford_adapt(xy[0], xy[1], kRec2020Xy[0], kRec2020Xy[1]);
  const auto xyz_to_2020 = mat_inv(rgb_to_xyz_matrix(kRec2020Xy));
  return mat_mul(xyz_to_2020, mat_mul(adapt, src_to_xyz));
}

std::array<double, 9> invert_gamut_matrix(const std::array<double, 9>& m) {
  return mat_inv(m);
}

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
  const auto target_weights = gamut == "p3" ? transfer::kP3D65LumaWeights
      : gamut == "rec709" ? transfer::kRec709LumaWeights
      : transfer::kRec2020LumaWeights;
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
    const auto signal = transfer::linear_nits_to_hlg(linear, target_weights);
    for (size_t c = 0; c < 3; ++c) {
      output[p * 3u + c] = static_cast<uint16_t>(std::llround(signal[c] * 65535.0));
    }
  }
  });
  return output;
}

void convert_hlg_to_rec2020_pq(std::vector<uint16_t>& pixels,
                               uint16_t primaries,
                               const std::array<double, 8>& custom_xy) {
  const bool use_custom = valid_xy(custom_xy);
  const auto weights = use_custom ? luminance_weights_for_xy(custom_xy)
                                  : luminance_weights_for_primaries(primaries);
  const bool is_2020 = !use_custom && (primaries == 9 || primaries == 0 || primaries == 2);
  const auto matrix = use_custom ? rgb_to_rec2020_matrix(custom_xy)
      : primaries == 12 ? kP3ToRec2020
      : primaries == 1 ? kRec709ToRec2020
      : primaries == 9 ? kIdentity3
      : rgb_to_rec2020_matrix(chromaticities_for_primaries(primaries));
  const auto& hlg_lut = hlg_scene_lut();
  const size_t count = pixels.size() / 3u;
  constexpr double kHlgPeakNits = 1000.0;
  constexpr double kHlgGammaMinusOne = 0.2;
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    for (size_t p = begin; p < end; ++p) {
      const double sr = hlg_lut[pixels[p * 3u]];
      const double sg = hlg_lut[pixels[p * 3u + 1u]];
      const double sb = hlg_lut[pixels[p * 3u + 2u]];
      const double scene_y = std::max(0.0, weights[0] * sr + weights[1] * sg + weights[2] * sb);
      std::array<double, 3> nits{0.0, 0.0, 0.0};
      if (scene_y > 0.0) {
        const double ootf = kHlgPeakNits * std::pow(scene_y, kHlgGammaMinusOne);
        nits = {sr * ootf, sg * ootf, sb * ootf};
        if (!is_2020) nits = apply_gamut_matrix(matrix, nits[0], nits[1], nits[2]);
      }
      for (size_t c = 0; c < 3; ++c) {
        pixels[p * 3u + c] = static_cast<uint16_t>(std::llround(
            forward_pq(std::clamp(nits[c], 0.0, 10000.0)) * 65535.0));
      }
    }
  });
}

void convert_pq_to_rec2020_pq(std::vector<uint16_t>& pixels,
                              uint16_t primaries,
                              const std::array<double, 8>& custom_xy) {
  const bool use_custom = valid_xy(custom_xy);
  if (!use_custom && (primaries == 9 || primaries == 0 || primaries == 2)) return;
  if (!use_custom && primaries == 12) { convert_p3_pq_to_rec2020_pq(pixels); return; }
  if (!use_custom && primaries == 1) { convert_rec709_pq_to_rec2020_pq(pixels); return; }
  const auto xy = use_custom ? custom_xy : chromaticities_for_primaries(primaries);
  if (!valid_xy(xy)) return;
  const auto matrix = rgb_to_rec2020_matrix(xy);
  const auto& lut = pq_nits_lut();
  const size_t count = pixels.size() / 3u;
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    for (size_t p = begin; p < end; ++p) {
      const auto rec2020 = apply_gamut_matrix(
          matrix, lut[pixels[p * 3u]], lut[pixels[p * 3u + 1u]], lut[pixels[p * 3u + 2u]]);
      for (size_t c = 0; c < 3; ++c) {
        pixels[p * 3u + c] = static_cast<uint16_t>(std::llround(
            forward_pq(std::clamp(rec2020[c], 0.0, 10000.0)) * 65535.0));
      }
    }
  });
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
