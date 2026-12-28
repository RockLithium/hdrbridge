#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace hdrbridge::jpeg {

struct Probe {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t bit_depth = 0;
  uint32_t channels = 0;
  bool adobe_present = false;
  uint8_t adobe_transform = 0;  // 0=unknown/CMYK, 1=YCbCr, 2=YCCK
  bool exif_present = false;
  bool xmp_present = false;
  bool icc_present = false;
  std::vector<uint8_t> exif;
  std::vector<uint8_t> xmp;
  std::vector<uint8_t> icc;
};

bool ordinary_xmp(const std::vector<uint8_t>& packet);
using XmpFilter = bool (*)(const std::vector<uint8_t>&);
Probe inspect(const void* data, size_t size, XmpFilter accept_xmp = nullptr);

}  // namespace hdrbridge::jpeg
