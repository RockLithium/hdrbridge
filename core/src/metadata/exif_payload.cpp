#include "metadata/exif_payload.h"
#include "metadata/exif_repack.h"

namespace hdrbridge::detail {

std::vector<uint8_t> exif_tiff_payload(const std::vector<uint8_t>& exif, uint32_t width, uint32_t height) {
  try {
    return metadata::repack_exif(exif, width, height);
  } catch (const std::runtime_error&) {
    return {};
  }
}

std::vector<uint8_t> exif_for_jxl(const std::vector<uint8_t>& exif, uint32_t width, uint32_t height) {
  auto tiff = exif_tiff_payload(exif, width, height);
  if (tiff.empty()) return {};
  std::vector<uint8_t> output(4, 0);
  output.insert(output.end(), tiff.begin(), tiff.end());
  return output;
}

std::vector<uint8_t> jpeg_exif_from_heif(const std::vector<uint8_t>& heif_exif,
                                         uint32_t width,
                                         uint32_t height) {
  constexpr size_t kMaxJpegApp1ExifTiffBytes = 65527;
  auto tiff = exif_tiff_payload(heif_exif, width, height);
  if (tiff.empty() || tiff.size() > kMaxJpegApp1ExifTiffBytes) return {};
  std::vector<uint8_t> output{'E', 'x', 'i', 'f', 0, 0};
  output.insert(output.end(), tiff.begin(), tiff.end());
  return output;
}

}  // namespace hdrbridge::detail
