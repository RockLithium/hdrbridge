#pragma once

#include "canonical/decoded_image.h"
#include "infrastructure/source_revision.h"
#include <memory>

namespace hdrbridge::detail {

DecodedImage take_working_image(const std::shared_ptr<const DecodedImage>& input,
                                bool replace_rgb = false);

std::shared_ptr<const DecodedImage> decode_input(
    const std::filesystem::path& path,
    const ProgressCallback& progress,
    std::atomic_bool* cancel,
    TimingDiagnostics& timings, DecodeOptions options = {}, SourceRevision* input_revision = nullptr);

}  // namespace hdrbridge::detail
