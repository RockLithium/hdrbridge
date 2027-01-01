#include "color/hdr_transfer.h"
#include "color/pq.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

int main() {
  using hdrbridge::transfer::hlg_to_linear_nits;
  using hdrbridge::transfer::linear_nits_to_hlg;
  using hdrbridge::transfer::nits_to_pq;
  using hdrbridge::transfer::pq_to_nits;

  // Check both sides of every half-code boundary, including the region
  // where inverse and forward double-precision evaluation can disagree.
  for (int i = 0; i < 65535; ++i) {
    const double edge = pq_to_nits((i + 0.5) / 65535.0);
    for (double nits : {pq_to_nits(i / 65535.0), edge, std::nextafter(edge, 0.0),
                        std::nextafter(edge, 10000.0), edge * .9999999, edge * 1.0000001}) {
      if (hdrbridge::detail::quantize_pq16(nits) != std::llround(nits_to_pq(nits) * 65535.0)) {
        std::cerr << "PQ16 mismatch at code " << i << " for " << nits << " nit\n";
        return 1;
      }
    }
  }
  if (hdrbridge::detail::quantize_pq16(-1.0) || hdrbridge::detail::quantize_pq16(11000.0) != 65535)
    return 1;

  double max_hlg_signal_error = 0.0;
  double max_pq_signal_error = 0.0;
  for (int r = 0; r <= 16; ++r) {
    for (int g = 0; g <= 16; ++g) {
      for (int b = 0; b <= 16; ++b) {
        const std::array<double, 3> source{
            r / 16.0, g / 16.0, b / 16.0};
        const auto nits = hlg_to_linear_nits(source);
        const auto roundtrip = linear_nits_to_hlg(nits);
        for (size_t c = 0; c < 3; ++c) {
          max_hlg_signal_error = std::max(
              max_hlg_signal_error, std::abs(roundtrip[c] - source[c]));
          const double pq = nits_to_pq(nits[c]);
          max_pq_signal_error = std::max(
              max_pq_signal_error, std::abs(pq_to_nits(pq) - nits[c]));
        }
      }
    }
  }

  for (const auto& weights : {hdrbridge::transfer::kRec2020LumaWeights,
                              hdrbridge::transfer::kP3D65LumaWeights,
                              hdrbridge::transfer::kRec709LumaWeights}) {
    for (const std::array<double, 3>& input : {
             std::array<double, 3>{10000, 300, 80}, {300, 1000, 80},
             {100, 50, 1000}, {2000, 100, 1500}, {0, 0, 1000},
             {10000, 10000, 10000}}) {
      const auto signal = linear_nits_to_hlg(input, weights);
      const auto output = hlg_to_linear_nits(signal, weights);
      for (size_t c = 0; c < 3; ++c) {
        if (input[c] >= 1000 ? signal[c] != 1.0
                             : !(std::abs(output[c] - input[c]) < 1e-8)) {
          std::cerr << "HLG clipping error channel " << c << " input "
                    << input[c] << " output " << output[c] << '\n';
          return 1;
        }
      }
    }
  }

  const auto reference_white = hlg_to_linear_nits({0.75, 0.75, 0.75});
  const double white_error = std::abs(reference_white[1] - 203.0);
  std::cout << "maxHlgSignalRoundtripError=" << max_hlg_signal_error << '\n'
            << "maxPqNitsRoundtripError=" << max_pq_signal_error << '\n'
            << "hlg75ReferenceWhiteNits=" << reference_white[1] << '\n';
  if (max_hlg_signal_error > 2e-12 || max_pq_signal_error > 2e-8 ||
      white_error > 0.25) {
    return 1;
  }
  return 0;
}
