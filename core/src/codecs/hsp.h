#pragma once

#include "canonical/decoded_image.h"
#include <cstdint>
#include <vector>

namespace hdrbridge::detail {

struct HevcVuiInfo {
  bool has_primaries = false;
  bool has_transfer = false;
  bool has_matrix = false;
  bool has_range = false;
  uint16_t primaries = 2;
  uint16_t transfer = 2;
  uint16_t matrix = 2;
  bool full_range = false;
};

// Lightweight header-only check: true if path is a TIFF container with Panasonic HSP compression 51176.
bool is_panasonic_hsp_file(const std::filesystem::path& path);

// Reuse the validated HEVC SPS VUI parser for HEIF/HIF hvcC boxes.
bool try_parse_hevc_sps_vui(const uint8_t* nal, size_t size, HevcVuiInfo& out);

SourceInfo inspect_hsp_input(const std::filesystem::path& path);

DecodedImage decode_hsp_input(const std::filesystem::path& path,
                              const ProgressCallback& progress,
                              std::atomic_bool* cancel, DecodeOptions decode = {});

// Exposed for unit tests exercising malformed inputs, SPS VUI/cropping, and
// EXIF/XMP/orientation preservation directly from memory.
std::vector<uint8_t> build_heif_from_hsp_bytes(const std::vector<uint8_t>& hsp_bytes);
SourceInfo inspect_hsp_bytes(const std::filesystem::path& path, const std::vector<uint8_t>& hsp_bytes);

}  // namespace hdrbridge::detail
