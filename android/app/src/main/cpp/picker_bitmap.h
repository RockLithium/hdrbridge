#pragma once

#include "canonical/input.h"
#include "codecs/jxr.h"
#include "color/gainmap_base.h"
#include "hdrbridge_threads.h"
#include "infrastructure/pixel_workers.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace hdrbridge::android_preview {

struct PickerBitmap {
  int width, height;
  float peak = 1.f;
  std::vector<uint8_t> base, gain;
};

struct PickerWorkers {
  unsigned previous = worker_limit;
  explicit PickerWorkers(unsigned limit) { worker_limit = std::clamp(default_worker_count() / 2, 1u, limit); }
  ~PickerWorkers() { worker_limit = previous; }
};

// The viewer can retain a single decoded source, but only the visible region
// becomes a bitmap. This also works above Android's maximum texture size.
inline PickerBitmap picker_region(const detail::DecodedImage& image, bool hdr,
    int left, int top, int width, int height, int ow, int oh, std::atomic_bool* cancel) {
  using namespace detail;
  if (left < 0 || top < 0 || width < 1 || height < 1 ||
      uint64_t(left) + width > image.info.width || uint64_t(top) + height > image.info.height ||
      ow < 1 || oh < 1 || ow > 4096 || oh > 4096 || !image.has_pixels())
    throw std::invalid_argument("Invalid image region");
  PickerBitmap out{ow, oh};
  const double ratio = std::max(double(ow)/width, double(oh)/height);
  out.base.resize(out.width * out.height * 4);
  const auto pitch = (out.width + 3) & ~3;
  const bool use_gain = hdr && !image.is_sdr();
  if (use_gain) out.gain.resize(pitch * out.height);
  const auto& lut = pq_nits_lut();
  const int samples = std::clamp(int(std::round(1. / ratio)), 1, 4);
  const double inv = 1. / (samples * samples);
  // Display P3, one log gain per pixel. SDR white in the shared pipeline is 203 nit.
  const double log_range = std::log2(10000. / 203.);
  const GainMapCurve sdr_curve(1000.);
  std::vector<float> peaks(default_worker_count(), 1.f);
  parallel_indexed_row_blocks(out.height, out.width, [&](size_t worker, size_t begin, size_t end) {
    float peak = 1.f;
    for (int y = static_cast<int>(begin); y < static_cast<int>(end); ++y) {
      if (cancel->load()) return;
      for (int x = 0; x < out.width; ++x) {
        std::array<double, 3> sum{};
        for (int j = 0; j < samples; ++j) {
          const size_t sy = top + (y + (j + .5) / samples) * height / out.height;
          for (int i = 0; i < samples; ++i) {
            const size_t sx = left + (x + (i + .5) / samples) * width / out.width;
            const size_t p = sy * image.info.width + sx;
            const double alpha = image.alpha.empty() ? 1. : image.alpha[p] / 65535.;
            for (int c = 0; c < 3; ++c) {
              const auto k = 3*p+c;
              sum[c] += alpha * (image.linear.empty() ? lut[image.rgb[k]] : image.linear[k]);
            }
          }
        }
        auto rgb = gainmap_target_nits(sum[0]*inv, sum[1]*inv, sum[2]*inv, true, false);
        const double boost = std::max(1., std::max({rgb[0], rgb[1], rgb[2]}) / 203.);
        if (use_gain) {
          peak = std::max(peak, static_cast<float>(boost));
          out.gain[y*pitch+x] = static_cast<uint8_t>(std::lround(255 * std::log2(boost) / log_range));
        }
        const double scale = use_gain || image.is_sdr() ? 1. / boost : sdr_curve.scale(rgb);
        uint16_t pixel[3];
        write_gainmap_base(rgb, scale, pixel);
        auto* dest = &out.base[4*(y*out.width+x)];
        for (int c = 0; c < 3; ++c) dest[c] = (pixel[c] + 128u) / 257u;
        dest[3] = 255;
      }
    }
    peaks[worker] = peak;
  });
  out.peak = *std::max_element(peaks.begin(), peaks.end());
  return out;
}

// An in-memory, display-only rendition. Never populate the editor's full-image cache.
inline PickerBitmap picker_bitmap(const std::string& path, int edge, bool hdr, bool tile, std::atomic_bool* cancel) {
  using namespace detail;
  if (edge < 1 || edge > 4096) throw std::invalid_argument("Invalid thumbnail size");
  const ThumbnailTarget target{static_cast<uint32_t>(edge), tile};
  PickerWorkers budget(edge >= 1920 ? 4 : 3);
  auto image = sniff_input_format(path) == "jxr" ? decode_jxr_thumbnail(path, edge, tile)
                                                : decode_input_uncached(path, {}, cancel, {}, false, target);
  if (cancel->load()) return {};
  const auto w = image.info.width, h = image.info.height;
  if (!w || !h || !image.has_pixels()) throw std::runtime_error("Missing thumbnail pixels");
  const double ratio = target.scale(w, h);
  return picker_region(image, hdr, 0, 0, w, h, std::max(1, int(std::lround(w * ratio))),
                       std::max(1, int(std::lround(h * ratio))), cancel);
}

}  // namespace hdrbridge::android_preview
