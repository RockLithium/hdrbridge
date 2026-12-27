#pragma once
#include "canonical/decoded_image.h"

namespace hdrbridge::detail {
DecodedImage read_exr(const std::filesystem::path&, DecodeOptions, std::atomic_bool*, bool header_only = false);
Verification verify_exr(const std::filesystem::path&, std::atomic_bool*);
void write_exr(const std::filesystem::path&, const DecodedImage&, const ConversionOptions&, std::atomic_bool*);
}
