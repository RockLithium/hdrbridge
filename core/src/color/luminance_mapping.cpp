#include "finite_float.h"
#include "color/luminance_mapping.h"
#include "color/gamut.h"
#include "color/half_float.h"
#include "color/hdr_transfer.h"
#include "color/pq.h"
#include "infrastructure/pixel_workers.h"
#include "infrastructure/progress.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace hdrbridge::detail {
namespace {

constexpr double kScRgbWhiteNits = 80.0;
constexpr double kMinMidtoneFollow = 0.005;
constexpr double kMaxMidtoneFollow = 0.995;

inline double clamp_midtone_follow(double b) {
  return std::isfinite(b) ? std::clamp(b, kMinMidtoneFollow, kMaxMidtoneFollow) : 0.5;
}

template<bool extended = false>
inline double map_luminance_nits_precomputed(double y_nits, double p_nits, double t_nits,
                                             double P, double T, double bias,
                                             double& out_delta_pq) {
  out_delta_pq = 0.0;
  if (!std::isfinite(y_nits) || y_nits <= 0.0) return 0.0;
  const double x = extended ? transfer::extended_nits_to_pq(y_nits) : transfer::nits_to_pq(y_nits);
  double y_pq = x;
  if (t_nits > p_nits) {
    const double u = std::clamp(x / P, 0.0, 1.0);
    y_pq = x + (T - P) * schlick_bias(u, bias);
  } else if (x <= P) {
    const double k = 1.0 / bias - 2.0;
    const double A = T * k;
    const double Q = P + (T + x) * k;
    const double C = x * (k + 1.0);
    const double disc = std::max(Q * Q - 4.0 * A * C, 0.0);
    const double u = (2.0 * C) / std::max(Q + std::sqrt(disc), 1e-12);
    y_pq = T * std::clamp(u, 0.0, 1.0);
  } else {
    y_pq = std::max(x - (P - T), 0.0);
  }
  out_delta_pq = y_pq - x;
  return transfer::extended_pq_to_nits(y_pq);
}

inline double luma2020(const std::array<double, 3>& rgb) {
  return 0.2627 * rgb[0] + 0.6780 * rgb[1] + 0.0593 * rgb[2];
}

inline std::array<double, 3> rgb2020_to_ictcp(const std::array<double, 3>& rgb_nits) {
  const double r = std::max(rgb_nits[0], 0.0);
  const double g = std::max(rgb_nits[1], 0.0);
  const double b = std::max(rgb_nits[2], 0.0);
  const double l = 0.412109375 * r + 0.523925781 * g + 0.063964844 * b;
  const double m = 0.166748047 * r + 0.720458984 * g + 0.112792969 * b;
  const double s = 0.024169922 * r + 0.075439453 * g + 0.900390625 * b;
  const double lp = transfer::nits_to_pq(l);
  const double mp = transfer::nits_to_pq(m);
  const double sp = transfer::nits_to_pq(s);
  return {
      0.5 * lp + 0.5 * mp,
      1.61376953125 * lp - 3.323486328125 * mp + 1.709716796875 * sp,
      4.378173828125 * lp - 4.24560546875 * mp - 0.132568359375 * sp,
  };
}

inline std::array<double, 3> ictcp_to_rgb2020(const std::array<double, 3>& ictcp) {
  const double I = ictcp[0];
  const double Ct = ictcp[1];
  const double Cp = ictcp[2];
  const double lp = std::clamp(I + 0.0086090370379328 * Ct + 0.111029625003026 * Cp, 0.0, 1.0);
  const double mp = std::clamp(I - 0.0086090370379328 * Ct - 0.111029625003026 * Cp, 0.0, 1.0);
  const double sp = std::clamp(I + 0.560031335710679 * Ct - 0.320627174987319 * Cp, 0.0, 1.0);
  const double l = transfer::pq_to_nits(lp);
  const double m = transfer::pq_to_nits(mp);
  const double s = transfer::pq_to_nits(sp);
  return {
      3.436606694 * l - 2.50645212 * m + 0.06984542 * s,
      -0.79132956 * l + 1.98360045 * m - 0.19227090 * s,
      -0.02594990 * l - 0.09891371 * m + 1.12486361 * s,
  };
}

}  // namespace

template <typename LumaFn>
double exact_percentile_from_luma(size_t count, std::atomic_bool* cancel, LumaFn&& luma_at, double* maximum = nullptr,
                                  double percentile = .9995) {
  check_cancel(cancel);
  if (!count) return 0.0;
  // Pass 1: per-worker 512 KiB histogram over strictly monotonic positive IEEE-754 float bits.
  // Zero pow()/log() calls and full 100% pixel coverage.
  const size_t max_workers = std::max<size_t>(1u, default_worker_count());
  std::vector<std::vector<uint64_t>> worker_hists(max_workers, std::vector<uint64_t>(65536u, 0u));
  std::vector<float> maxima(max_workers, 0.0f);
  const size_t workers = parallel_indexed_blocks(count, [&](size_t worker, size_t begin, size_t end) {
    auto& local_hist = worker_hists[worker];
    float peak = 0.0f;
    for (size_t i = begin; i < end; ++i) {
      if (((i - begin) & 16383u) == 0) check_cancel(cancel);
      const double y = luma_at(i);
      const float yf = (y > 0.0 && std::isfinite(y)) ? static_cast<float>(y) : 0.0f;
      uint32_t bits = 0;
      std::memcpy(&bits, &yf, sizeof(bits));
      ++local_hist[bits >> 16u];
      peak = std::max(peak, yf);
    }
    maxima[worker] = peak;
  });
  if (maximum) *maximum = *std::max_element(maxima.begin(), maxima.end());
  std::vector<uint64_t> hist(65536u, 0u);
  for (size_t w = 0; w < workers; ++w) {
    for (size_t bin = 0; bin < 65536u; ++bin) hist[bin] += worker_hists[w][bin];
  }
  const uint64_t target_rank = static_cast<uint64_t>(
      std::min(static_cast<size_t>(std::llround(percentile * static_cast<double>(count - 1u))),
               count - 1u));
  uint64_t cumulative = 0;
  size_t win_bin = 0;
  uint64_t rank_in_bin = 0;
  for (size_t bin = 0; bin < 65536u; ++bin) {
    if (cumulative + hist[bin] > target_rank) {
      win_bin = bin;
      rank_in_bin = target_rank - cumulative;
      break;
    }
    cumulative += hist[bin];
  }
  if (hist[win_bin] == 0 || win_bin == 0) return 0.0;
  // Refine the high-word bucket by its low word. Even a flat image needs
  // only the existing per-worker histograms, independent of pixel count.
  check_cancel(cancel);
  const size_t active = parallel_indexed_blocks(count, [&](size_t worker, size_t begin, size_t end) {
    auto& local = worker_hists[worker];
    std::fill(local.begin(), local.end(), 0);
    for (size_t i = begin; i < end; ++i) {
      if (((i - begin) & 16383u) == 0) check_cancel(cancel);
      const double y = luma_at(i);
      if (!(y > 0.0 && std::isfinite(y))) continue;
      const float yf = static_cast<float>(y);
      uint32_t bits;
      std::memcpy(&bits, &yf, sizeof(bits));
      if ((bits >> 16u) == win_bin) ++local[bits & 0xffffu];
    }
  });
  check_cancel(cancel);
  for (uint32_t lo = 0; lo < 65536u; ++lo) {
    uint64_t frequency = 0;
    for (size_t w = 0; w < active; ++w) frequency += worker_hists[w][lo];
    if (rank_in_bin < frequency) {
      const uint32_t bits = (static_cast<uint32_t>(win_bin) << 16u) | lo;
      float result;
      std::memcpy(&result, &bits, sizeof(result));
      return result;
    }
    rank_in_bin -= frequency;
  }
  throw std::logic_error("inconsistent luminance histogram");
}

HdrLuminance measure_hdr_luminance(const DecodedImage& decoded, std::atomic_bool* cancel) {
  const size_t count = static_cast<size_t>(decoded.info.width) * decoded.info.height;
  if (!count || decoded.rgb.size() < count * 3u) return {};
  const auto& lut = pq_nits_lut();
  const bool has_alpha = !decoded.alpha.empty() && decoded.alpha.size() >= count;
  HdrLuminance stats;
  stats.p9995 = exact_percentile_from_luma(count, cancel, [&](size_t i) {
    const double r = lut[decoded.rgb[i * 3u + 0u]];
    const double g = lut[decoded.rgb[i * 3u + 1u]];
    const double b = lut[decoded.rgb[i * 3u + 2u]];
    double y = 0.2627 * r + 0.6780 * g + 0.0593 * b;
    if (has_alpha) y *= static_cast<double>(decoded.alpha[i]) / 65535.0;
    return y;
  }, &stats.maximum);
  return stats;
}

double measure_p9995_nits_scrgb(const std::vector<uint16_t>& rgba_fp16,
                                uint32_t width, uint32_t height, std::atomic_bool* cancel) {
  const size_t count = static_cast<size_t>(width) * height;
  if (!count || rgba_fp16.size() < count * 4u) return 0.0;
  return exact_percentile_from_luma(count, cancel, [&](size_t i) {
    // Preserve signed scRGB during Rec.709 -> Rec.2020 transform so wide-gamut colors
    // match canonical Rec.2020 luminance without clipping negative components early.
    const double r = static_cast<double>(half_to_float_finite(rgba_fp16[i * 4u + 0u]));
    const double g = static_cast<double>(half_to_float_finite(rgba_fp16[i * 4u + 1u]));
    const double b = static_cast<double>(half_to_float_finite(rgba_fp16[i * 4u + 2u]));
    const auto c20 = apply_gamut_matrix(kRec709ToRec2020, r, g, b);
    const double a = std::clamp(
        static_cast<double>(half_to_float_finite(rgba_fp16[i * 4u + 3u])), 0.0, 1.0);
    const double y = std::max(luma2020(c20), 0.0) * a;
    return y * kScRgbWhiteNits;
  });
}

double schlick_bias(double u, double b) {
  if (!std::isfinite(u)) return 0.0;
  const double uc = std::clamp(u, 0.0, 1.0);
  const double bc = clamp_midtone_follow(b);
  return uc / (((1.0 / bc) - 2.0) * (1.0 - uc) + 1.0);
}

double map_luminance_nits(double y_nits, double ref_peak_nits, double target_peak_nits,
                          double midtone_follow, double& out_delta_pq) {
  out_delta_pq = 0.0;
  if (!std::isfinite(y_nits) || y_nits <= 0.0) return 0.0;
  if (!std::isfinite(ref_peak_nits) || ref_peak_nits <= 0.0) return y_nits;
  const double p_nits = ref_peak_nits;
  const double t_nits = std::isfinite(target_peak_nits)
      ? std::clamp(target_peak_nits, 0.0, kPqMaxNits) : p_nits;
  if (t_nits == p_nits) return std::min(y_nits, kPqMaxNits);
  const double P = transfer::nits_to_pq(p_nits);
  const double T = transfer::nits_to_pq(t_nits);
  const double bias = clamp_midtone_follow(midtone_follow);
  return map_luminance_nits_precomputed(y_nits, p_nits, t_nits, P, T, bias, out_delta_pq);
}

double resolve_target_peak_nits(const LuminanceParams& params, double ref_peak_nits, bool fp32) {
  if (!std::isfinite(ref_peak_nits) || ref_peak_nits <= 0.0) return 0.0;
  if (params.mode == "nits") {
    return std::isfinite(params.target_nits)
        ? std::clamp(params.target_nits, 0.0, kPqMaxNits) : ref_peak_nits;
  }
  if (params.mode == "mult") {
    const double mult = std::isfinite(params.multiplier)
        ? std::clamp(params.multiplier, 0.0, 50.0) : 1.0;
    return std::clamp(ref_peak_nits * mult, 0.0, fp32 ? double(std::numeric_limits<float>::max()) : kPqMaxNits);
  }
  return ref_peak_nits;
}

template<bool extended = false>
static std::array<double, 3> map_rgb(const std::array<double, 3>& c20,
                                     double p_nits, double t_nits, double P, double T,
                                     double bias, double color_boost) {
  const double y = luma2020(c20);
  if (y <= 0.0) return c20;
  double delta_pq = 0.0;
  const double y_out = map_luminance_nits_precomputed<extended>(y, p_nits, t_nits, P, T, bias, delta_pq);
  const double scale = y_out / y;
  auto mapped = c20;
  for (double& c : mapped) if (c != 0.0) c *= scale;
  const auto original = mapped;
  if constexpr (extended) {
    if (color_boost <= 0.0 || delta_pq <= 0.0) return mapped;
  }
  for (double& c : mapped) c = std::clamp(c, 0.0, kPqMaxNits);
  const auto bounded = mapped;
  if (color_boost > 0.0 && delta_pq > 0.0) {
    const double base_y = luma2020(mapped);
    auto ic = rgb2020_to_ictcp(mapped);
    const double gain = 1.0 + color_boost * 4.0 * delta_pq;
    ic[1] *= gain;
    ic[2] *= gain;
    auto expanded = ictcp_to_rgb2020(ic);
    // Negative RGB can cancel the entire luminance of saturated blues.
    // Restore Y only from nonnegative channels, then clip overexposure.
    for (double& c : expanded) c = std::max(c, 0.0);
    const double expanded_y = luma2020(expanded);
    if (expanded_y > 0.0) {
      const double norm = base_y / expanded_y;
      for (size_t c = 0; c < 3; ++c)
        mapped[c] = std::min(expanded[c] * norm, kPqMaxNits);
    }
  }
  if constexpr (extended) {
    // Only the ICtCp increment is computed inside the PQ domain.
    for (size_t c = 0; c < 3; ++c) mapped[c] = original[c] + (mapped[c] - bounded[c]);
  }
  return mapped;
}

HdrLuminance measure_linear_luminance(const std::vector<float>& rgb, const std::vector<uint16_t>& alpha,
                                      std::atomic_bool* cancel) {
  HdrLuminance stats;
  stats.p9995 = linear_luminance_percentile(rgb, alpha, .9995, cancel, &stats.maximum);
  return stats;
}

double linear_luminance_percentile(const std::vector<float>& rgb, const std::vector<uint16_t>& alpha,
                                   double percentile, std::atomic_bool* cancel, double* maximum) {
  const size_t count = rgb.size() / 3;
  if (rgb.size() % 3 || (!alpha.empty() && alpha.size() != count))
    throw std::invalid_argument("Invalid linear image dimensions");
  return exact_percentile_from_luma(count, cancel, [&](size_t i) {
    const double y = luma2020({rgb[3*i], rgb[3*i+1], rgb[3*i+2]});
    return alpha.empty() ? y : y * (alpha[i] / 65535.0);
  }, maximum, percentile);
}

bool apply_linear_luminance_mapping(std::vector<float>& rgb, const LuminanceParams& params,
                                    double reference, std::atomic_bool* cancel) {
  if (rgb.size() % 3) throw std::invalid_argument("Invalid linear RGB buffer");
  if (rgb.empty() || !std::isfinite(reference) || reference <= 0.0) return false;
  const double target = resolve_target_peak_nits(params, reference, true);
  if (target == reference) return false;
  const double P = transfer::extended_nits_to_pq(reference);
  const double T = transfer::extended_nits_to_pq(target);
  const double bias = clamp_midtone_follow(params.midtone_follow);
  const double boost = std::isfinite(params.color_boost) ? std::clamp(params.color_boost, 0.0, 1.0) : 0.0;
  parallel_pixel_blocks(rgb.size() / 3, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      if ((i & 16383u) == 0u) check_cancel(cancel);
      auto* p = rgb.data() + 3*i;
      const auto result = map_rgb<true>({p[0], p[1], p[2]}, reference, target, P, T, bias, boost);
      for (size_t c = 0; c < 3; ++c) p[c] = finite_float(result[c]);
    }
  });
  return true;
}

bool apply_luminance_mapping(DecodedImage& image,
                             const LuminanceParams& params,
                             double ref_peak_nits,
                             std::atomic_bool* cancel) {
  if (params.mode == "identity") return false;
  if (!std::isfinite(ref_peak_nits) || ref_peak_nits <= 0.0) return false;
  const double p_nits = ref_peak_nits;
  const double t_nits = resolve_target_peak_nits(params, p_nits);
  if (t_nits == p_nits) {
    return false;
  }
  const double color_boost = std::isfinite(params.color_boost)
      ? std::clamp(params.color_boost, 0.0, 1.0) : 0.0;
  const double bias = clamp_midtone_follow(params.midtone_follow);
  const double P = transfer::nits_to_pq(p_nits);
  const double T = transfer::nits_to_pq(t_nits);
  const size_t count = static_cast<size_t>(image.info.width) * image.info.height;
  if (!count || image.rgb.size() < count * 3u) return false;
  const auto& lut = pq_nits_lut();
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      if ((i & 16383u) == 0u) check_cancel(cancel);
      const std::array<double, 3> c20{
          lut[image.rgb[i * 3u + 0u]],
          lut[image.rgb[i * 3u + 1u]],
          lut[image.rgb[i * 3u + 2u]],
      };
      const auto mapped = map_rgb(c20, p_nits, t_nits, P, T, bias, color_boost);
      image.rgb[i * 3u + 0u] = static_cast<uint16_t>(
          std::llround(transfer::nits_to_pq(mapped[0]) * 65535.0));
      image.rgb[i * 3u + 1u] = static_cast<uint16_t>(
          std::llround(transfer::nits_to_pq(mapped[1]) * 65535.0));
      image.rgb[i * 3u + 2u] = static_cast<uint16_t>(
          std::llround(transfer::nits_to_pq(mapped[2]) * 65535.0));
    }
  });
  return true;
}

}  // namespace hdrbridge::detail

std::array<double, 3> hdrbridge::map_preview_rgb(const std::array<double, 3>& rgb,
                                                 double reference, double target,
                                                 double bias, double boost, bool fp32) {
  if (!(reference > 0.0) || !std::isfinite(reference) || !std::isfinite(target) || target == reference) return rgb;
  if (fp32) {
    auto mapped = detail::map_rgb<true>(rgb, reference, target, transfer::extended_nits_to_pq(reference),
        transfer::extended_nits_to_pq(target), detail::clamp_midtone_follow(bias), std::clamp(boost, 0.0, 1.0));
    for (double& c : mapped) c = finite_float(c);
    return mapped;
  }
  return detail::map_rgb(rgb, reference, target, transfer::nits_to_pq(reference),
                         transfer::nits_to_pq(target), detail::clamp_midtone_follow(bias),
                         std::clamp(boost, 0.0, 1.0));
}
