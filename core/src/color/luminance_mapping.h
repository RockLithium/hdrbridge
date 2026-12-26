#pragma once

#include "canonical/decoded_image.h"
#include "hdrbridge_core.h"
#include <array>
#include <cstdint>
#include <vector>

namespace hdrbridge::detail {

inline constexpr double kBt2408WhiteNits = 203.0;
inline constexpr double kPqMaxNits = 10000.0;

struct LuminanceParams {
  std::string mode = "identity";  // "identity" | "nits" | "mult"
  double target_nits = 1000.0;
  double multiplier = 1.0;
  double midtone_follow = 0.50;
  double color_boost = 0.0;

  static LuminanceParams from_options(const ConversionOptions& options) {
    LuminanceParams p;
    p.mode = options.luma_mode;
    p.target_nits = options.luma_target_nits;
    p.multiplier = options.luma_multiplier;
    p.midtone_follow = options.luma_midtone_follow;
    p.color_boost = options.luma_color_boost;
    return p;
  }
};

// Exact P99.95 Rec.2020 linear luminance in nits for canonical Rec.2020/PQ RGB16.
// For SDR inputs (non-HDR), callers should use kBt2408WhiteNits (203.0).
struct HdrLuminance {
  double p9995 = 0.0;
  double maximum = 0.0;
  // A black percentile can hide isolated highlights. Only black has no reference.
  double reference() const { return p9995 > 0.0 ? p9995 : maximum; }
};
HdrLuminance measure_hdr_luminance(const DecodedImage& decoded, std::atomic_bool* cancel = nullptr);
double measure_p9995_nits_scrgb(const std::vector<uint16_t>& rgba_fp16,
                                uint32_t width, uint32_t height, std::atomic_bool* cancel = nullptr);

double schlick_bias(double u, double b);

// Up-mapping (T > P): y = F(x; P -> T, b) = x + (T - P) * SchlickBias(clamp(x / P, 0, 1), b).
// Down-mapping (T < P): exact closed-form inverse x = F^-1(y; T -> P, b) via Citardauq formula.
double map_luminance_nits(double y_nits, double ref_peak_nits, double target_peak_nits,
                          double midtone_follow, double& out_delta_pq);

// Resolves the authoritative target peak in nits for a given source reference peak.
double resolve_target_peak_nits(const LuminanceParams& params, double ref_peak_nits, bool fp32 = false);

// Interleaved signed Rec.2020, one unit per nit.
HdrLuminance measure_linear_luminance(const std::vector<float>& rgb, const std::vector<uint16_t>& alpha,
                                      std::atomic_bool* cancel = nullptr);
double linear_luminance_percentile(const std::vector<float>& rgb, const std::vector<uint16_t>& alpha,
                                   double percentile, std::atomic_bool* cancel = nullptr, double* maximum = nullptr);
bool apply_linear_luminance_mapping(std::vector<float>& rgb, const LuminanceParams& params,
                                    double reference, std::atomic_bool* cancel = nullptr);

// Applies luminance mapping + optional BT.2100 ICtCp color boost in-place on
// canonical Rec.2020/PQ RGB16 pixels. Returns true if pixels were modified,
// false if bypassed as an identity transform.
bool apply_luminance_mapping(DecodedImage& image,
                             const LuminanceParams& params,
                             double ref_peak_nits,
                             std::atomic_bool* cancel = nullptr);

}  // namespace hdrbridge::detail
