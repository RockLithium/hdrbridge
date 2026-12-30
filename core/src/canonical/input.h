#pragma once

#include "canonical/decoded_image.h"
#include "image/thumbnail.h"

namespace hdrbridge::detail {

// Signature only. HSP shares the TIFF signature until we inspect the IFD.
std::string sniff_input_header(const uint8_t* sig, size_t n);
std::string sniff_input_format(const std::filesystem::path& path);

bool has_avif_tmap(const std::filesystem::path& path, const std::string& fmt);

DecodedImage decode_input_uncached(const std::filesystem::path& path,
                                   const ProgressCallback& progress,
                                   std::atomic_bool* cancel, DecodeOptions options = {}, bool base_only = false,
                                   ThumbnailTarget thumbnail = {});

SourceInfo inspect_any(const std::filesystem::path& path, WorkingFormat working);

}  // namespace hdrbridge::detail
