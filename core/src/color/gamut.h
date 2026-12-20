#pragma once

#include "canonical/decoded_image.h"
#include <array>

namespace hdrbridge::detail {

// Full-precision IEEE 754 matrices derived from ITU-R BT.709, Display P3
// (SMPTE EG 432-1), and ITU-R BT.2020 primaries with D65 (0.3127, 0.3290).
inline constexpr std::array<double, 9> kRec709ToRec2020{
    0.62740389593469903, 0.32928303837788375, 0.043313065687417218,
    0.069097289358231978, 0.91954039507545859, 0.011362315566309171,
    0.016391438875150231, 0.088013307877225777, 0.89559525324762401,
};

inline constexpr std::array<double, 9> kRec2020ToRec709{
    1.660491002108434, -0.5876411387885494, -0.072849863319884786,
    -0.12455047452159049, 1.1328998971259601, -0.0083494226043695097,
    -0.018150763354905234, -0.1005788980080074, 1.1187296613629125,
};

inline constexpr std::array<double, 9> kP3ToRec2020{
    0.75383303436172167, 0.19859736905261646, 0.047569596585661844,
    0.045743848965358276, 0.9417772198116936, 0.012478931222948117,
    -0.0012103403545183941, 0.017601717301089996, 0.98360862305342822,
};

inline constexpr std::array<double, 9> kRec2020ToP3{
    1.3435782525843321, -0.28217967052613596, -0.06139858205819624,
    -0.065297452789119359, 1.0757879158485744, -0.010490463059454974,
    0.0028217872617010442, -0.019598494524494192, 1.0167767072627931,
};

inline constexpr std::array<double, 3> apply_gamut_matrix(
    const std::array<double, 9>& m, double r, double g, double b) {
  return {
      m[0] * r + m[1] * g + m[2] * b,
      m[3] * r + m[4] * g + m[5] * b,
      m[6] * r + m[7] * g + m[8] * b,
  };
}

// Standard CICP chromaticities {wx, wy, rx, ry, gx, gy, bx, by}, or all zero if unknown.
std::array<double, 8> chromaticities_for_primaries(uint16_t primaries);

// Luminance weights (Y row of normalized linear RGB -> XYZ matrix) for given chromaticities.
std::array<double, 3> luminance_weights_for_xy(const std::array<double, 8>& xy);

// Luminance weights for a standard CICP primaries code (defaults to BT.2020 if unknown).
std::array<double, 3> luminance_weights_for_primaries(uint16_t primaries);

// Bradford chromatic adaptation 3x3 matrix from source xy white to destination xy white.
std::array<double, 9> bradford_adaptation_matrix(double sx, double sy, double dx, double dy);

// Linear RGB -> Rec.2020 3x3 matrix with Bradford adaptation to D65 when white != D65.
std::array<double, 9> rgb_to_rec2020_matrix(const std::array<double, 8>& xy);

// Inverse of a 3x3 color matrix (throws if singular).
std::array<double, 9> invert_gamut_matrix(const std::array<double, 9>& m);

void convert_rec709_pq_to_rec2020_pq(std::vector<uint16_t>& pixels);

std::vector<uint16_t> convert_rec2020_pq_to_p3_pq(const DecodedImage& decoded);

std::vector<uint16_t> convert_rec2020_pq_to_rec709_pq(const DecodedImage& decoded);

std::vector<uint16_t> convert_rec2020_pq_to_hlg(const DecodedImage& decoded,
                                                 const std::string& gamut);

void convert_hlg_to_rec2020_pq(std::vector<uint16_t>& pixels,
                               uint16_t primaries,
                               const std::array<double, 8>& custom_xy = {});

void convert_pq_to_rec2020_pq(std::vector<uint16_t>& pixels,
                              uint16_t primaries,
                              const std::array<double, 8>& custom_xy = {});

void convert_p3_pq_to_rec2020_pq(std::vector<uint16_t>& pixels);

}  // namespace hdrbridge::detail
