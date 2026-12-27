#pragma once
#include <optional>

#include "hdrbridge_core.h"

namespace hdrbridge::detail {

struct DecodedImage {
  SourceInfo info;
  std::vector<uint16_t> rgb;
  std::vector<float> linear;
  std::optional<bool> measured_reference;
  bool is_sdr() const {
    return !measured_reference.value_or(info.asset_kind == "direct-hdr" || info.asset_kind == "gain-map-hdr");
  }
  bool has_pixels() const { return !rgb.empty() || !linear.empty(); }
  // Straight, full-range alpha retained independently from the canonical RGB
  // master. RGB color math remains unchanged; output policy decides whether
  // alpha is preserved or composited.
  std::vector<uint16_t> alpha;
  // Associated EXR color at exactly zero coverage cannot be unpremultiplied.
  std::vector<bool> additive_alpha;
  std::vector<uint8_t> exif;
  std::vector<uint8_t> xmp;
  TimingDiagnostics timings;
  bool gain_map_formula_checked = false;
  double gain_map_formula_max_error = 0.0;
  bool transfer_measured = false;
  double transfer_conversion_rmse = 0.0;
  double transfer_conversion_max_abs_error = 0.0;
  double source_to_canonical_rmse = 0.0;
  double source_to_canonical_max_abs_error = 0.0;
};

}  // namespace hdrbridge::detail
