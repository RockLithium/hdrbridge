#pragma once

#include "input_color.h"
#include "color/gamut.h"
#include "color/hdr_transfer.h"
#include "color/luminance_mapping.h"
#include <cmath>
#include <stdexcept>

namespace hdrbridge::detail {

// Construct once per image, after resolving any Auto components from the decoder.
class InputTransform {
 public:
  using RGB = std::array<double, 3>;

  explicit InputTransform(InputColor color) : tc_(color.transfer) {
    if (tc_ == InputTransfer::automatic) throw std::invalid_argument("Unresolved input transfer");
    switch (color.gamut) {
      case InputGamut::rec2020:
        weights_ = transfer::kRec2020LumaWeights;
        identity_ = true;
        break;
      case InputGamut::rec709:
        weights_ = transfer::kRec709LumaWeights;
        matrix_ = kRec709ToRec2020;
        break;
      case InputGamut::p3_d65:
        weights_ = transfer::kP3D65LumaWeights;
        matrix_ = kP3ToRec2020;
        break;
      case InputGamut::dci_p3:
        set_xy(chromaticities_for_primaries(11));
        break;
      case InputGamut::adobe:
        set_xy({.3127,.3290, .64,.33, .21,.71, .15,.06});
        break;
      case InputGamut::prophoto:
        set_xy({.3457,.3585, .7347,.2653, .1596,.8404, .0366,.0001});
        break;
      default: throw std::invalid_argument("Unresolved input gamut");
    }
  }

  InputTransform(InputTransfer tc, std::array<double, 9> matrix, RGB weights)
      : tc_(tc), weights_(weights), matrix_(matrix) {}

  RGB to_rec2020(RGB linear) const {
    return identity_ ? linear : apply_gamut_matrix(matrix_, linear[0], linear[1], linear[2]);
  }

  bool measured_reference() const {
    return tc_ == InputTransfer::st2084 || tc_ == InputTransfer::hlg ||
           tc_ == InputTransfer::linear80 || tc_ == InputTransfer::linear203;
  }

  RGB operator()(RGB signal) const {
    if (tc_ == InputTransfer::hlg) {
      for (double& x : signal) x = transfer::extended_hlg_scene(x);
      const double y = weights_[0]*signal[0] + weights_[1]*signal[1] + weights_[2]*signal[2];
      if (y <= 0) return {};
      const double scale = 1000.0 * std::pow(y, .2);
      for (double& x : signal) x *= scale;
    } else {
      for (double& x : signal) x = decode(x);
    }
    return to_rec2020(signal);
  }

 private:
  void set_xy(const std::array<double, 8>& xy) {
    weights_ = luminance_weights_for_xy(xy);
    matrix_ = rgb_to_rec2020_matrix(xy);
  }

  double decode(double value) const {
    const double x = std::abs(value);
    double linear;
    switch (tc_) {
      case InputTransfer::st2084: return transfer::extended_pq_to_nits(value);
      case InputTransfer::linear80: return 80 * value;
      case InputTransfer::linear203: return kBt2408WhiteNits * value;
      case InputTransfer::adobe: linear = std::pow(x, 563.0/256); break;
      case InputTransfer::gamma18: linear = std::pow(x, 1.8); break;
      case InputTransfer::gamma22: linear = std::pow(x, 2.2); break;
      case InputTransfer::gamma24: linear = std::pow(x, 2.4); break;
      case InputTransfer::gamma26: linear = std::pow(x, 2.6); break;
      case InputTransfer::prophoto: linear = x < 1.0/32 ? x/16 : std::pow(x, 1.8); break;
      case InputTransfer::srgb: linear = x <= .04045 ? x/12.92 : std::pow((x+.055)/1.055, 2.4); break;
      case InputTransfer::rec709: linear = x < .081 ? x/4.5 : std::pow((x+.099)/1.099, 1/.45); break;
      case InputTransfer::rec2020: {
        constexpr double a = 1.09929682680944, b = .018053968510807;
        linear = x < 4.5*b ? x/4.5 : std::pow((x+a-1)/a, 1/.45);
        break;
      }
      default: throw std::invalid_argument("Invalid channel transfer");
    }
    return std::copysign(linear * kBt2408WhiteNits, value);
  }

  InputTransfer tc_;
  RGB weights_{};
  std::array<double, 9> matrix_{};
  bool identity_ = false;
};

}  // namespace hdrbridge::detail
