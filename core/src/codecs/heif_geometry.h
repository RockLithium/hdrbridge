#pragma once

#include "image/aperture.h"
#include "hdrbridge_core.h"
#include <libheif/heif_tiling.h>
#include <libheif/heif.h>
#include <libheif/heif_properties.h>

namespace hdrbridge::detail {

inline void read_heif_tiling(const heif_image_handle* handle, SourceInfo& info) {
  heif_image_tiling tiling{};
  tiling.version = 1;
  const heif_error tile_error = heif_image_handle_get_image_tiling(handle, 1, &tiling);
  if (tile_error.code == heif_error_Ok) {
    info.grid_columns = tiling.num_columns;
    info.grid_rows = tiling.num_rows;
    info.tile_width = tiling.tile_width;
    info.tile_height = tiling.tile_height;
    info.is_grid = tiling.num_columns > 1 || tiling.num_rows > 1;
  }
}

inline void heif_storage_size(const heif_context* context, const heif_image_handle* handle,
                              uint32_t& width, uint32_t& height) {
  int w = heif_image_handle_get_ispe_width(handle);
  int h = heif_image_handle_get_ispe_height(handle);
  if (w <= 0 || h <= 0) {
    // Presentation dimensions are safe only when no container transform was applied.
    const auto id = heif_image_handle_get_item_id(handle);
    if (heif_item_get_transformation_properties(context, id, nullptr, 0) != 0)
      throw std::runtime_error("HEIF transform requires valid storage dimensions");
    w = heif_image_handle_get_width(handle);
    h = heif_image_handle_get_height(handle);
    if (w <= 0 || h <= 0) throw std::runtime_error("invalid HEIF storage dimensions");
  }
  width = static_cast<uint32_t>(w);
  height = static_cast<uint32_t>(h);
}

struct HeifGeometry {
  Aperture crop;
  uint8_t orientation;
};

inline HeifGeometry heif_geometry(const heif_context* context, const heif_image_handle* handle,
                                  uint32_t width, uint32_t height) {
  const auto id = heif_image_handle_get_item_id(handle);
  const int count = heif_item_get_transformation_properties(context, id, nullptr, 0);
  std::vector<heif_property_id> properties(count);
  if (count) heif_item_get_transformation_properties(context, id, properties.data(), count);
  // Track the two display axes in storage coordinates, including their signs.
  int u = 1, v = 2;
  Aperture crop{0, 0, width, height};
  for (auto property : properties) {
    const auto type = heif_item_get_property_type(context, id, property);
    if (type == heif_item_property_type_transform_rotation) {
      const int angle = heif_item_get_property_transform_rotation_ccw(context, id, property);
      for (int i = 0; i < angle; i += 90) {
        std::swap(u, v);
        v = -v;
      }
    } else if (type == heif_item_property_type_transform_mirror) {
      const auto direction = heif_item_get_property_transform_mirror(context, id, property);
      if (direction == heif_transform_mirror_direction_horizontal) u = -u;
      else if (direction == heif_transform_mirror_direction_vertical) v = -v;
      else throw std::runtime_error("invalid HEIF mirror direction");
    } else if (type == heif_item_property_type_transform_crop) {
      const bool swapped = u == 2 || u == -2;
      int left = 0, top = 0, right = 0, bottom = 0;
      heif_item_get_property_transform_crop_borders(context, id, property,
          swapped ? crop.height : crop.width, swapped ? crop.width : crop.height,
          &left, &top, &right, &bottom);
      const auto trim = [&](int axis, int start, int end) {
        auto& size = (axis == 1 || axis == -1) ? crop.width : crop.height;
        auto& origin = (axis == 1 || axis == -1) ? crop.x : crop.y;
        if (start < 0 || end < 0 || uint64_t(start) + end >= size)
          throw std::runtime_error("invalid HEIF clean aperture");
        origin += axis < 0 ? end : start;
        size -= start + end;
      };
      trim(u, left, right);
      trim(v, top, bottom);
    }
  }
  const uint8_t orientation = u == 1 ? (v > 0 ? 1 : 4) : u == -1 ? (v > 0 ? 2 : 3)
                            : u == 2 ? (v > 0 ? 5 : 8) : (v > 0 ? 6 : 7);
  return {crop, orientation};
}

}  // namespace hdrbridge::detail
