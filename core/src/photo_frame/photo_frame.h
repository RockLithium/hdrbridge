#pragma once

#include "canonical/decoded_image.h"
#include "hdrbridge_core.h"

namespace hdrbridge::detail {

bool frame_has_caption(const DecodedImage&, const ConversionOptions&);

struct GainMapFramePair {
  DecodedImage hdr;               // framed canonical Rec.2020 PQ16
  std::vector<uint16_t> converted_hdr;  // Only needed outside Rec.2020.
  std::vector<uint16_t> sdr_rgb;  // framed SDR in target sdr_gamut (sRGB16)
  const std::vector<uint16_t>& target_hdr() const {
    return converted_hdr.empty() ? hdr.rgb : converted_hdr;
  }
  void release_encoding_planes() {
    std::vector<uint16_t>().swap(sdr_rgb);
    std::vector<uint16_t>().swap(converted_hdr);
  }
  int origin_x = 0, origin_y = 0, source_w = 0, source_h = 0;
  unsigned hdr_interior_error = 0, sdr_interior_error = 0, decoration_error = 0;
};

DecodedImage compose_photo_frame_decoded(const DecodedImage& source,
                                         const ConversionOptions& options,
                                         const ProgressCallback& progress,
                                         std::atomic_bool* cancel);

GainMapFramePair compose_gainmap_photo_frame_pair(
    const DecodedImage& canonical_hdr,
    const std::vector<uint16_t>& unframed_hdr_pq16,
    const std::vector<uint16_t>& unframed_sdr_srgb16,
    const std::string& hdr_gamut,
    const std::string& sdr_gamut,
    const ConversionOptions& options,
    const ProgressCallback& progress,
    std::atomic_bool* cancel);

}  // namespace hdrbridge::detail
