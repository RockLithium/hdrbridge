#pragma once

#include <array>
#include <cstdint>

namespace hdrbridge::transfer {

enum class Kind : uint8_t {
  unknown = 0,
  pq_st2084,
  hlg_bt2100,
};

Kind from_cicp(uint16_t transfer_characteristics);
const char* name(Kind kind);

// Signed extensions for limited-range RGB. Values outside nominal black
// and white must survive until after the linear gamut transform.
double extended_hlg_scene(double signal);
double extended_pq_to_nits(double signal);
double pq_to_nits(double signal);
double nits_to_pq(double nits);
double extended_nits_to_pq(double nits);

inline constexpr std::array<double, 3> kRec2020LumaWeights{0.2627, 0.6780, 0.0593};
inline constexpr std::array<double, 3> kP3D65LumaWeights{
    0.22897456406974884, 0.6917385218365062, 0.079286914093745};
inline constexpr std::array<double, 3> kRec709LumaWeights{0.2126, 0.7152, 0.0722};

// BT.2100 HLG is scene-referred. These functions include the reference OOTF
// for a 1000-nit display (system gamma 1.2), returning/accepting absolute
// display-linear RGB values in cd/m2 in the specified primaries.
std::array<double, 3> hlg_to_linear_nits(
    const std::array<double, 3>& signal,
    const std::array<double, 3>& luma_weights,
    double peak_nits = 1000.0);
std::array<double, 3> linear_nits_to_hlg(
    const std::array<double, 3>& nits,
    const std::array<double, 3>& luma_weights,
    double peak_nits = 1000.0);

std::array<double, 3> hlg_to_linear_nits(
    const std::array<double, 3>& signal,
    double peak_nits = 1000.0);
std::array<double, 3> linear_nits_to_hlg(
    const std::array<double, 3>& nits,
    double peak_nits = 1000.0);

}  // namespace hdrbridge::transfer
