#pragma once

#include "canonical/decoded_image.h"

namespace hdrbridge::detail {

DecodedImage resize_linear_hdr_to_fit(const DecodedImage& source,
                                      uint32_t max_dimension);

void resize_preview(const DecodedImage& source, PreviewImage& result, uint32_t max_dimension,
                    const ProgressCallback& progress, std::atomic_bool* cancel);

}  // namespace hdrbridge::detail
