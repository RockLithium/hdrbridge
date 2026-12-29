#pragma once

#include "canonical/decoded_image.h"

namespace hdrbridge::detail {

void encode_avif(const std::filesystem::path& path, const DecodedImage& decoded,
                 const ConversionOptions& options, const std::vector<uint16_t>& pixels);

// Build the unframed SDR sRGB16 and HDR PQ16 pair in the output gamut.
// JXL computes unframed gain directly from linear samples before PQ16 quantization.
void build_simple_gainmap_pair(const DecodedImage& decoded,
                               const std::string& output_gamut,
                               std::vector<uint16_t>& out_sdr_srgb16,
                               std::vector<uint16_t>* out_hdr_pq16, bool reinhard);

void encode_gainmap_avif(const std::filesystem::path& path,
                         const DecodedImage& decoded,
                         const ConversionOptions& options);

void encode_gainmap_avif_from_pair(const std::filesystem::path& path,
                                   uint32_t width, uint32_t height,
                                   const std::vector<uint16_t>& base_srgb16,
                                   const std::vector<uint16_t>& alternate_pq16,
                                   const DecodedImage& metadata_source,
                                   const ConversionOptions& options);

Verification decode_avif(const std::filesystem::path& path,
                         const std::vector<uint16_t>* expected = nullptr,
                         bool expect_icc_only = false, bool hevc = false,
                         const ConversionOptions* requested = nullptr);

Verification verify_gainmap_avif(const std::filesystem::path& path, const DecodedImage& decoded,
                                 const ConversionOptions& options,
                                std::atomic_bool* cancel);

}  // namespace hdrbridge::detail
