#pragma once

#include "canonical/decoded_image.h"

namespace hdrbridge::detail {

std::string sniff_input_format(const std::filesystem::path& path);

bool has_avif_tmap(const std::filesystem::path& path, const std::string& fmt);

DecodedImage decode_input_uncached(const std::filesystem::path& path,
                                   const ProgressCallback& progress,
                                   std::atomic_bool* cancel);

SourceInfo inspect_any(const std::filesystem::path& path);

}  // namespace hdrbridge::detail
