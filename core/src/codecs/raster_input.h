#pragma once

#include "canonical/decoded_image.h"
#include <string_view>

namespace hdrbridge::detail {

inline bool is_raster_input(std::string_view format) {
  return format == "webp" || format == "bmp" || format == "gif";
}

DecodedImage decode_raster_input(const std::filesystem::path& path, std::string_view format, hdrbridge::DecodeOptions options = {});

}  // namespace hdrbridge::detail
