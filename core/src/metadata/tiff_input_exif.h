#pragma once

#include "hdrbridge_core.h"

#include <tiffio.h>

namespace hdrbridge {

std::vector<uint8_t> read_camera_ifds(const std::filesystem::path& path, uint32_t width,
                                      uint32_t height, std::vector<uint8_t>* xmp);

std::vector<uint8_t> read_tiff_input_exif(TIFF* tiff, SourceInfo& info);

}  // namespace hdrbridge
