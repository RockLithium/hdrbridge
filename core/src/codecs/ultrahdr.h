#pragma once

#include "canonical/decoded_image.h"
#include "image/hdr_stats.h"

namespace hdrbridge::detail {

std::vector<uint8_t> encode_ultrahdr(const DecodedImage& decoded, const ConversionOptions& options,
                                     const HdrStats& stats, std::vector<uint16_t> base = {});

std::vector<uint8_t> encode_ultrahdr_with_base(
    const DecodedImage& hdr_canonical,
    std::vector<uint16_t> converted_hdr,
    std::vector<uint16_t> sdr_base_srgb16,
    const ConversionOptions& options,
    const HdrStats& stats);

void check_ultrahdr_scale(Verification& result, int scale);

Verification decode_ultrahdr(const std::vector<uint8_t>& bytes,
                             const DecodedImage* expected = nullptr,
                             const HdrStats* expected_stats = nullptr,
                             const ConversionOptions* expected_options = nullptr);

}  // namespace hdrbridge::detail
