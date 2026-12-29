#pragma once

#include "input_color.h"
#include <cmath>

namespace hdrbridge::detail {

// Normalized RGB signal to scene-linear exposure. A neutral 18% card decodes to 0.18.
using CameraLogDecoder = double (*)(double);

inline CameraLogDecoder camera_log_decoder(InputTransfer transfer) {
  switch (transfer) {
    case InputTransfer::apple_log:
      return [](double v) {
        constexpr double black = -.05641088, sigma = 47.28711236;
        if (v <= 0) return black;
        if (v < sigma * (.01 - black) * (.01 - black)) return std::sqrt(v / sigma) + black;
        return std::exp2((v - .69336945) / .08550479) - .00964052;
      };
    case InputTransfer::logc3:
      // ALEXA Log C V3, Linear Scene Exposure Factor, EI 800.
      return [](double v) {
        if (v <= 5.367655 * .010591 + .092809) return (v - .092809) / 5.367655;
        return (std::pow(10., (v - .385537) / .247190) - .052272) / 5.555556;
      };
    case InputTransfer::logc4:
      return [](double v) {
        if (v < 0) return .1135972086105891 * v - .01805699611991131;
        constexpr double a = (262144. - 16) / 117.45;
        return (std::exp2(14 * (1023 * v - 95) / 928 + 6) - 64) / a;
      };
    case InputTransfer::film_gen5:
      return [](double v) {
        constexpr double d = 8.283605932402494, e = .09246575342465753;
        if (v < d * .005 + e) return (v - e) / d;
        return std::exp((v - .5300133392291939) / .08692876065491224) - .005494072432257808;
      };
    case InputTransfer::canon_log2:
      return [](double v) {
        const double delta = v - .092864125;
        const double magnitude = (std::pow(10., std::abs(delta) / .24136077) - 1) / 87.09937546;
        return .9 * std::copysign(magnitude, delta);
      };
    case InputTransfer::canon_log3:
      return [](double v) {
        if (v < .097465473) return -.9 * (std::pow(10., (.12783901 - v) / .36726845) - 1) / 14.98325;
        if (v <= .15277891) return .9 * (v - .12512219) / 1.9754798;
        return .9 * (std::pow(10., (v - .12240537) / .36726845) - 1) / 14.98325;
      };
    case InputTransfer::dlog:
      return [](double v) {
        if (v <= .14) return (v - .0929) / 6.025;
        return (std::pow(10., 3.89616 * v - 2.27752) - .0108) / .9892;
      };
    case InputTransfer::flog:
      return [](double v) {
        if (v < .100537775223865) return (v - .092864) / 8.735631;
        return (std::pow(10., (v - .790453) / .344676) - .009468) / .555556;
      };
    case InputTransfer::flog2:
      return [](double v) {
        if (v < .100686685370811) return (v - .092864) / 8.799461;
        return (std::pow(10., (v - .384316) / .245281) - .064829) / 5.555556;
      };
    case InputTransfer::llog:
      return [](double v) {
        if (v <= .138) return (v - .09) / 8;
        return (std::pow(10., (v - .6) / .27) - .0115) / 1.3;
      };
    case InputTransfer::log3g10:
      return [](double v) {
        if (v < 0) return v / 15.1927 - .01;
        return (std::pow(10., v / .224282) - 1) / 155.975327 - .01;
      };
    case InputTransfer::nlog:
      return [](double v) {
        const double code = 1023 * v;
        const double x = code / 650;
        return code < 452 ? x * x * x - .0075 : std::exp((code - 619) / 150);
      };
    case InputTransfer::slog3:
      return [](double v) {
        const double code = 1023 * v;
        if (code < 171.2102946929) return (code - 95) * .01125 / (171.2102946929 - 95);
        return .19 * std::pow(10., (code - 420) / 261.5) - .01;
      };
    case InputTransfer::vlog:
      return [](double v) {
        if (v < .181) return (v - .125) / 5.6;
        return std::pow(10., (v - .598206) / .241514) - .00873;
      };
    default:
      return nullptr;
  }
}

}  // namespace hdrbridge::detail
