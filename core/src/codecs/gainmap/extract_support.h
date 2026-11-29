#pragma once

#include "codecs/gainmap/raster.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hdrbridge::gainmap::detail {

size_t checked_gainmap_samples(uint32_t width, uint32_t height, uint32_t channels);
void check_gainmap_cancel(std::atomic_bool* cancel);
std::vector<uint16_t> decode_jpeg_rgb16(const uint8_t* bytes, size_t size,
                                        uint32_t& width, uint32_t& height,
                                        std::atomic_bool* cancel);
GainMapRaster make_raster(SourceInfo info, uint32_t width, uint32_t height,
                          uint32_t channels, std::vector<uint16_t> samples,
                          const char* encoding, std::atomic_bool* cancel);
void normalize_gainmap_orientation(GainMapRaster& raster, uint8_t orientation);

}  // namespace hdrbridge::gainmap::detail
