#include "image/orientation.h"
#include "infrastructure/pixel_workers.h"

#include <avif/avif.h>

#include <algorithm>
#include <cstring>
#include <regex>
#include <stdexcept>

namespace hdrbridge::orientation {

namespace {

struct Coordinates {
  uint32_t x;
  uint32_t y;
};

Coordinates destination_for(uint32_t x, uint32_t y, uint32_t width,
                            uint32_t height, uint8_t orientation) {
  switch (orientation) {
    case 1: return {x, y};
    case 2: return {width - 1u - x, y};
    case 3: return {width - 1u - x, height - 1u - y};
    case 4: return {x, height - 1u - y};
    case 5: return {y, x};
    case 6: return {height - 1u - y, x};
    case 7: return {height - 1u - y, width - 1u - x};
    case 8: return {y, width - 1u - x};
    default: throw std::runtime_error("unsupported EXIF orientation");
  }
}

template <typename Sample, size_t Channels>
void normalize_raster_impl(const Sample* src, Sample* dst,
                           uint32_t width, uint32_t height,
                           uint32_t output_width, uint8_t orientation) {
  if (orientation <= 4) {
    detail::parallel_row_blocks(height, width, [&](size_t begin, size_t end) {
      for (size_t y = begin; y < end; ++y) {
        const uint32_t uy = static_cast<uint32_t>(y);
        for (uint32_t x = 0; x < width; ++x) {
          const Coordinates destination = destination_for(x, uy, width, height, orientation);
          const size_t source_index = (y * width + x) * Channels;
          const size_t destination_index =
              (static_cast<size_t>(destination.y) * output_width + destination.x) * Channels;
          for (size_t c = 0; c < Channels; ++c) {
            dst[destination_index + c] = src[source_index + c];
          }
        }
      }
    });
    return;
  }
  // Tile 32x32 blocks to keep transpose writes cache-friendly on large rasters.
  constexpr uint32_t kTile = 32u;
  const size_t tile_rows = (static_cast<size_t>(height) + kTile - 1u) / kTile;
  detail::parallel_row_blocks(tile_rows, static_cast<size_t>(width) * kTile,
                              [&](size_t begin, size_t end) {
    for (size_t ty = begin; ty < end; ++ty) {
      const uint32_t y0 = static_cast<uint32_t>(ty * kTile);
      const uint32_t y1 = std::min(y0 + kTile, height);
      for (uint32_t x0 = 0; x0 < width; x0 += kTile) {
        const uint32_t x1 = std::min(x0 + kTile, width);
        for (uint32_t y = y0; y < y1; ++y) {
          for (uint32_t x = x0; x < x1; ++x) {
            const Coordinates destination = destination_for(x, y, width, height, orientation);
            const size_t source_index = (static_cast<size_t>(y) * width + x) * Channels;
            const size_t destination_index =
                (static_cast<size_t>(destination.y) * output_width + destination.x) * Channels;
            for (size_t c = 0; c < Channels; ++c) {
              dst[destination_index + c] = src[source_index + c];
            }
          }
        }
      }
    }
  });
}

}  // namespace

RasterTransformResult normalize_rgb16(std::vector<uint16_t>& rgb,
                                      uint32_t width,
                                      uint32_t height,
                                      uint8_t exif_orientation) {
  if (width == 0 || height == 0 ||
      rgb.size() != static_cast<size_t>(width) * height * 3u) {
    throw std::runtime_error("invalid RGB16 raster for orientation normalization");
  }
  if (exif_orientation == 0) exif_orientation = 1;
  if (exif_orientation == 1) return {width, height, false};
  if (exif_orientation > 8) throw std::runtime_error("invalid EXIF orientation value");

  const bool swaps_axes = exif_orientation >= 5;
  const uint32_t output_width = swaps_axes ? height : width;
  const uint32_t output_height = swaps_axes ? width : height;
  std::vector<uint16_t> output(rgb.size());
  normalize_raster_impl<uint16_t, 3u>(
      rgb.data(), output.data(), width, height, output_width, exif_orientation);
  rgb.swap(output);
  return {output_width, output_height, true};
}

RasterTransformResult normalize_rgb_float(std::vector<float>& rgb,
                                          uint32_t width,
                                          uint32_t height,
                                          uint8_t exif_orientation) {
  if (width == 0 || height == 0 ||
      rgb.size() != static_cast<size_t>(width) * height * 3u) {
    throw std::runtime_error("invalid float RGB raster for orientation normalization");
  }
  if (exif_orientation == 0) exif_orientation = 1;
  if (exif_orientation == 1) return {width, height, false};
  if (exif_orientation > 8) throw std::runtime_error("invalid EXIF orientation value");

  const bool swaps_axes = exif_orientation >= 5;
  const uint32_t output_width = swaps_axes ? height : width;
  const uint32_t output_height = swaps_axes ? width : height;
  std::vector<float> output(rgb.size());
  normalize_raster_impl<float, 3u>(
      rgb.data(), output.data(), width, height, output_width, exif_orientation);
  rgb.swap(output);
  return {output_width, output_height, true};
}

RasterTransformResult normalize_plane16(std::vector<uint16_t>& plane,
                                        uint32_t width,
                                        uint32_t height,
                                        uint8_t exif_orientation) {
  if (width == 0 || height == 0 ||
      plane.size() != static_cast<size_t>(width) * height) {
    throw std::runtime_error("invalid 16-bit plane for orientation normalization");
  }
  if (exif_orientation == 0) exif_orientation = 1;
  if (exif_orientation == 1) return {width, height, false};
  if (exif_orientation > 8) throw std::runtime_error("invalid EXIF orientation value");
  const bool swaps_axes = exif_orientation >= 5;
  const uint32_t output_width = swaps_axes ? height : width;
  const uint32_t output_height = swaps_axes ? width : height;
  std::vector<uint16_t> output(plane.size());
  normalize_raster_impl<uint16_t, 1u>(
      plane.data(), output.data(), width, height, output_width, exif_orientation);
  plane.swap(output);
  return {output_width, output_height, true};
}

uint8_t read_exif_orientation(const std::vector<uint8_t>& exif) {
  if (exif.empty()) return 1;
  size_t offset = 0;
  if (avifGetExifOrientationOffset(exif.data(), exif.size(), &offset) != AVIF_RESULT_OK ||
      offset >= exif.size()) {
    return 1;
  }
  const uint8_t value = exif[offset];
  return value >= 1 && value <= 8 ? value : 1;
}

bool has_exif_orientation(const std::vector<uint8_t>& exif) {
  if (exif.empty()) return false;
  size_t offset = 0;
  return avifGetExifOrientationOffset(exif.data(), exif.size(), &offset) == AVIF_RESULT_OK &&
         offset < exif.size();
}

void set_exif_orientation_to_one(std::vector<uint8_t>& exif) {
  if (exif.empty()) return;
  size_t offset = 0;
  if (avifGetExifOrientationOffset(exif.data(), exif.size(), &offset) == AVIF_RESULT_OK &&
      offset < exif.size()) {
    exif[offset] = 1;
  }
}

void set_xmp_orientation_to_one(std::vector<uint8_t>& xmp) {
  if (xmp.empty()) return;
  std::string text(xmp.begin(), xmp.end());
  text = std::regex_replace(text,
      std::regex(R"((tiff|exif):Orientation\s*=\s*[\"'][1-8][\"'])",
                 std::regex::icase),
      "$1:Orientation=\"1\"");
  text = std::regex_replace(text,
      std::regex(R"(<(tiff|exif):Orientation>\s*[1-8]\s*</(tiff|exif):Orientation>)",
                 std::regex::icase),
      "<$1:Orientation>1</$2:Orientation>");
  xmp.assign(text.begin(), text.end());
}

}  // namespace hdrbridge::orientation
