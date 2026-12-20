#include "canonical/cache.h"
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
                            std::atomic_bool* cancel) {
  if (max_dimension == 0) throw std::runtime_error("preview dimensions must be non-zero");
  TimingDiagnostics timings;
  const auto decoded = decode_input(input, progress, cancel, timings);
  const bool is_sdr = decoded->info.asset_kind != "direct-hdr" &&
                      decoded->info.asset_kind != "gain-map-hdr";
#if !defined(_WIN32) && !defined(__ANDROID__)
  if (is_sdr) {
    throw std::runtime_error("No HDR data");
  }
#endif
  if (decoded->rgb.empty()) {
    throw std::runtime_error("Input image could not be decoded for preview");
  }
  PreviewImage result;
  result.info = decoded->info;
  result.is_sdr = is_sdr;
  result.timings = timings;
  if (decoded->info.width > max_dimension || decoded->info.height > max_dimension) {
    const double scale = std::min(max_dimension / static_cast<double>(decoded->info.width),
                                  max_dimension / static_cast<double>(decoded->info.height));
    result.info.width = std::max(1u, static_cast<uint32_t>(std::lround(decoded->info.width * scale)));
    result.info.height = std::max(1u, static_cast<uint32_t>(std::lround(decoded->info.height * scale)));
    result.rgba_fp16 = resize_preview_scrgb(*decoded, result.info.width, result.info.height,
                                            max_dimension, progress, cancel);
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
    const auto stats = measure_hdr_luminance(*decoded, cancel);
    result.peak_p9995_nits = stats.p9995;
    result.reference_nits = stats.reference();
  }
#if defined(_WIN32) || defined(__ANDROID__)
  try {
    const auto fields = frame_exif::caption_fields(decoded->exif, decoded->xmp);
    const auto caps = frame_exif::captions(fields);
    result.frame_caption1 = caps.first;
    result.frame_caption2 = caps.second;
  } catch (...) {}
  result.exif = decoded->exif;
  result.xmp = decoded->xmp;
#endif
  return result;
}

}  // namespace hdrbridge
