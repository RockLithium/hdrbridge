#include "codecs/gainmap/raster.h"
#include "codecs/gainmap/avif.h"
#include "codecs/gainmap/tiff.h"
#include "codecs/gainmap/jxl.h"
#include "codecs/gainmap/heif.h"
#include "codecs/gainmap/jpeg.h"
#include "canonical/input.h"
#include <stdexcept>

namespace hdrbridge::gainmap {

GainMapRaster extract_gain_map(const std::filesystem::path& path,
                               std::atomic_bool* cancel,
                               bool decode_pixels) {
  const std::string fmt = hdrbridge::detail::sniff_input_format(path);
  if (hdrbridge::detail::has_avif_tmap(path, fmt)) return extract_avif_gainmap(path, cancel);
  if (fmt == "tiff" && is_adobe_gainmap_tiff(path)) return extract_tiff_gainmap(path, cancel);
  if (fmt == "jxl" && is_iso_gainmap_jxl(path)) return extract_jxl_gainmap(path, cancel, decode_pixels);
  if (fmt == "heif" || fmt == "avif") {
    if (probe_heif_gainmap(path).detected) return extract_heif_gainmap(path, cancel, decode_pixels);
  }
  if (fmt == "jpeg") {
    return extract_jpeg_gainmap(path, cancel, decode_pixels);
  }
  throw std::runtime_error("No supported Gain Map was found in this file");
}

}  // namespace hdrbridge::gainmap
