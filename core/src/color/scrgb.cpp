#include "color/scrgb.h"
#include "color/gamut.h"
#include "color/pq.h"
#include "color/half_float.h"
#include "infrastructure/progress.h"
#include "infrastructure/pixel_workers.h"
#include <algorithm>

namespace hdrbridge::detail {

std::vector<uint16_t> pq2020_to_scrgb_half(const DecodedImage& decoded,
                                            const ProgressCallback& progress,
                                            std::atomic_bool* cancel) {
  const size_t pixels = static_cast<size_t>(decoded.info.width) * decoded.info.height;
  std::vector<uint16_t> rgba(pixels * 4u);
  report(progress, 44, "Transforming Rec.2020/PQ to linear FP16 scRGB");
  const auto& lut = pq_nits_lut();
  const auto sample_nits = [&](size_t i) -> double {
    return decoded.linear.empty() ? lut[decoded.rgb[i]] : static_cast<double>(decoded.linear[i]);
  };
  parallel_pixel_blocks(pixels, [&](size_t begin, size_t end) {
    check_cancel(cancel);
    for (size_t p = begin; p < end; ++p) {
      const double r = sample_nits(p * 3u) / 80.0;
      const double g = sample_nits(p * 3u + 1u) / 80.0;
      const double b = sample_nits(p * 3u + 2u) / 80.0;
      const auto scrgb = apply_gamut_matrix(kRec2020ToRec709, r, g, b);
      const float sr = static_cast<float>(std::clamp(scrgb[0], -65504.0, 65504.0));
      const float sg = static_cast<float>(std::clamp(scrgb[1], -65504.0, 65504.0));
      const float sb = static_cast<float>(std::clamp(scrgb[2], -65504.0, 65504.0));
      rgba[p * 4u] = float_to_half(sr);
      rgba[p * 4u + 1u] = float_to_half(sg);
      rgba[p * 4u + 2u] = float_to_half(sb);
      const float alpha = decoded.alpha.size() == pixels
          ? decoded.alpha[p] / 65535.0f : 1.0f;
      rgba[p * 4u + 3u] = float_to_half(alpha);
    }
  });
  report(progress, 62, "Linear FP16 scRGB transform complete");
  return rgba;
}

}  // namespace hdrbridge::detail
