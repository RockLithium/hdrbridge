#include "canonical/cache.h"
#include "infrastructure/pixel_workers.h"
#include "infrastructure/progress.h"
#include "image/alpha.h"
#include "image/resize.h"
#include "color/luminance_mapping.h"
#include "color/scrgb.h"
#if defined(_WIN32) || defined(__ANDROID__)
#include "photo_frame/frame_exif.h"
#endif
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace hdrbridge {

using namespace detail;

PreviewImage decode_preview(const std::filesystem::path& input,
                            uint32_t max_dimension,
                            ProgressCallback progress,
                            std::atomic_bool* cancel, DecodeOptions decode) {
  if (max_dimension == 0) throw std::runtime_error("preview dimensions must be non-zero");
  TimingDiagnostics timings;
  const auto decoded = decode_input(input, progress, cancel, timings, decode);
  const bool is_sdr = decoded->is_sdr();
#if !defined(_WIN32) && !defined(__ANDROID__)
  if (is_sdr) {
    throw std::runtime_error("No HDR data");
  }
#endif
  if (!decoded->has_pixels()) {
    throw std::runtime_error("Input image could not be decoded for preview");
  }
  PreviewImage result;
  result.linear_fp32 = !decoded->linear.empty();
  result.info = decoded->info;
  result.is_sdr = is_sdr;
  result.timings = timings;
  if (decoded->info.width > max_dimension || decoded->info.height > max_dimension) {
    const double scale = std::min(max_dimension / static_cast<double>(decoded->info.width),
                                  max_dimension / static_cast<double>(decoded->info.height));
    result.info.width = std::max(1u, static_cast<uint32_t>(std::lround(decoded->info.width * scale)));
    result.info.height = std::max(1u, static_cast<uint32_t>(std::lround(decoded->info.height * scale)));
    resize_preview(*decoded, result, max_dimension, progress, cancel);
  } else if (result.linear_fp32) {
    const size_t pixels = decoded->linear.size() / 3;
    result.rgba_fp32.resize(pixels * 4);
    parallel_pixel_blocks(pixels, [&](size_t begin, size_t end) {
      check_cancel(cancel);
      for (size_t i = begin; i < end; ++i) {
        for (int c = 0; c < 3; ++c)
          result.rgba_fp32[4*i+c] = decoded->linear[3*i+c] / 128.f;
        result.rgba_fp32[4*i+3] = decoded->alpha.empty() ? 1.f : decoded->alpha[i] / 65535.f;
      }
    });
  } else {
    // pq2020_to_scrgb_half already writes straight RGB + exact straight FP16 alpha
    // via detail::float_to_half so preview shaders apply nonlinear luminance mapping
    // BEFORE compositing over black — matching alpha-preserving PNG/JXR exports.
    result.rgba_fp16 = pq2020_to_scrgb_half(*decoded, progress, cancel);
  }
  result.width = result.info.width;
  result.height = result.info.height;
  // Use the full canonical raster even when the preview has been resized.
  if (is_sdr) {
    result.peak_p9995_nits = result.reference_nits = kBt2408WhiteNits;
  } else {
    const auto stats = decoded->linear.empty() ? measure_hdr_luminance(*decoded, cancel)
        : measure_linear_luminance(decoded->linear, decoded->alpha, cancel);
    result.peak_p9995_nits = stats.p9995;
    result.reference_nits = stats.reference();
  }
#if defined(_WIN32) || defined(__ANDROID__)
  try {
    const auto fields = frame_exif::caption_fields(decoded->exif, decoded->xmp);
    const auto caps = frame_exif::captions(fields);
    result.frame_has_logo = !frame_exif::camera_logo_key(fields.value("Make",std::string{}),
                                                         fields.value("Model",std::string{})).empty();
    result.frame_caption1 = caps.first;
    result.frame_caption2 = caps.second;
  } catch (...) {}
  result.exif = decoded->exif;
  result.xmp = decoded->xmp;
#endif
  return result;
}

}  // namespace hdrbridge
