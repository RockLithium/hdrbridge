#pragma once

#include "codecs/gainmap/gainmap_probe.h"
#include "image/thumbnail.h"
#include "codecs/gainmap/reconstructed_hdr.h"
#include "codecs/gainmap/raster.h"

namespace hdrbridge::gainmap {

GainMapAuxiliaryProbe probe_heif_gainmap(const std::filesystem::path& path);
SourceInfo inspect_heif_gainmap(const std::filesystem::path& path);
ReconstructedHdr reconstruct_heif_gainmap(
    const std::filesystem::path& path,
    std::atomic_bool* cancel = nullptr, bool fp32 = false, bool verify_heic = false, bool base_only = false,
    hdrbridge::detail::ThumbnailTarget thumbnail = {});
GainMapRaster extract_heif_gainmap(const std::filesystem::path& path,
                                   std::atomic_bool* cancel, bool decode_pixels = true);

}  // namespace hdrbridge::gainmap
