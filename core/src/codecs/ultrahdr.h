#pragma once

#include "canonical/decoded_image.h"
#include "image/hdr_stats.h"

namespace hdrbridge::detail {

std::vector<uint8_t> encode_ultrahdr(const DecodedImage& decoded, const ConversionOptions& options,
                                     const HdrStats& stats);

// Calls libultrahdr's exact internal toneMap() in memory to produce the unframed
// Display P3 sRGB16 (byte * 257) base matching normal unframed Ultra HDR export.
std::vector<uint16_t> build_ultrahdr_sdr_base_srgb16(
    const std::vector<uint16_t>& hdr_target_pq16,
    uint32_t width, uint32_t height,
    const std::string& hdr_gamut);

std::vector<uint8_t> encode_ultrahdr_with_base(
    const DecodedImage& hdr_canonical,
    const std::vector<uint16_t>& hdr_target_pq16,
    const std::vector<uint16_t>& sdr_base_srgb16,
    const std::string& sdr_gamut,
    const ConversionOptions& options,
    const HdrStats& stats);

void check_ultrahdr_scale(Verification& result, int scale);

Verification decode_ultrahdr(const std::vector<uint8_t>& bytes,
                             const DecodedImage* expected = nullptr,
                             const HdrStats* expected_stats = nullptr,
                             const ConversionOptions* expected_options = nullptr);

}  // namespace hdrbridge::detail
