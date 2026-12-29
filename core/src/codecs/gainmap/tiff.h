#pragma once

#include "codecs/gainmap/reconstructed_hdr.h"
#include "codecs/gainmap/raster.h"

struct tiff;

namespace hdrbridge::gainmap {

bool has_tiff_gain_map_subifd(tiff* image);
bool is_adobe_gainmap_tiff(const std::filesystem::path& path);
SourceInfo inspect_adobe_gainmap_tiff(const std::filesystem::path& path);
ReconstructedHdr reconstruct_adobe_gainmap_tiff(
    const std::filesystem::path& path,
    std::atomic_bool* cancel = nullptr, bool fp32 = false, bool base_only = false);

GainMapRaster extract_tiff_gainmap(const std::filesystem::path& path,
                                   std::atomic_bool* cancel);

}  // namespace hdrbridge::gainmap
