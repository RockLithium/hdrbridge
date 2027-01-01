#include "color/pq.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <memory>

namespace hdrbridge::detail {

const std::array<double, 65536>& pq_nits_lut() {
  static const auto values = [] {
    auto result = std::make_unique<std::array<double, 65536>>();
    for (size_t i = 0; i < result->size(); ++i) (*result)[i] = inverse_pq(i / 65535.0);
    return result;
  }();
  return *values;
}

// Index the exact half-code boundaries by the exponent and high mantissa
// bits. The index only narrows the search, never interpolates a PQ value.
uint16_t quantize_pq16(double nits) {
  if (!(nits > 0.0)) return 0;
  if (nits >= 10000.0) return 65535;
  struct Table {
    std::array<double, 65535> edge;
    // 2^-32 through 2^14, with 2048 bins per octave.
    std::array<uint16_t, 46 * 2048> first;
    Table() {
      for (size_t i = 0; i < edge.size(); ++i) edge[i] = inverse_pq((i + .5) / 65535.0);
      size_t code = 0;
      for (size_t i = 0; i < first.size(); ++i) {
        const double low = std::bit_cast<double>((uint64_t(i) + (1023 - 32) * 2048) << 41);
        while (code < edge.size() && edge[code] < low) ++code;
        first[i] = static_cast<uint16_t>(code);
      }
    }
  };
  static const auto table = std::make_unique<const Table>();
  if (nits < 0x1p-32) return 0;
  const auto bin = (std::bit_cast<uint64_t>(nits) >> 41) - (1023 - 32) * 2048;
  size_t code = table->first[bin];
  while (code < table->edge.size() && nits >= table->edge[code]) ++code;
  // Use the original forward evaluation where pow/roundoff could break a tie.
  const double guard = nits * 1e-8;
  if ((code && nits - table->edge[code - 1] <= guard) ||
      (code < table->edge.size() && table->edge[code] - nits <= guard))
    return static_cast<uint16_t>(std::llround(forward_pq(nits) * 65535.0));
  return static_cast<uint16_t>(code);
}

}  // namespace hdrbridge::detail
