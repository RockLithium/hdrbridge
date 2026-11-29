#include "codecs/gainmap/extract_support.h"
#include "image/orientation.h"
#include <algorithm>
#include <limits>
#include <memory>
#include <stdexcept>

#include <jpeglib.h>
#include <setjmp.h>

namespace hdrbridge::gainmap::detail {

size_t checked_gainmap_samples(uint32_t width, uint32_t height, uint32_t channels) {
  const size_t max_samples = std::vector<uint16_t>().max_size();
  if (!width || !height || !channels || width > max_samples / channels / height) {
    throw std::runtime_error("gain-map raster dimensions exceed platform capacity or are invalid");
  }
  return static_cast<size_t>(width) * height * channels;
}

void check_gainmap_cancel(std::atomic_bool* cancel) {
  if (cancel && cancel->load()) throw std::runtime_error("gain-map extraction cancelled");
}

std::vector<uint16_t> decode_jpeg_rgb16(const uint8_t* bytes, size_t size,
                                        uint32_t& width, uint32_t& height,
                                        std::atomic_bool* cancel) {
  if (!bytes || size == 0 || size > std::numeric_limits<unsigned long>::max()) {
    throw std::runtime_error("embedded gain-map JPEG is empty or too large");
  }
  struct ErrorManager {
    jpeg_error_mgr base{};
    jmp_buf jump{};
    char message[JMSG_LENGTH_MAX]{};
  };
  struct JpegDecodeState {
    ErrorManager error;
    jpeg_decompress_struct decoder{};
    std::vector<uint8_t> row;
    std::vector<uint16_t> samples;
    ~JpegDecodeState() { jpeg_destroy_decompress(&decoder); }
  };
  const auto state = std::make_unique<JpegDecodeState>();
  state->decoder.err = jpeg_std_error(&state->error.base);
  state->error.base.error_exit = [](j_common_ptr common) {
    auto* manager = reinterpret_cast<ErrorManager*>(common->err);
    (*common->err->format_message)(common, manager->message);
    longjmp(manager->jump, 1);
  };
  if (setjmp(state->error.jump)) {
    throw std::runtime_error(std::string("embedded gain-map JPEG decode failed: ") +
                             state->error.message);
  }
  jpeg_create_decompress(&state->decoder);
  jpeg_mem_src(&state->decoder, const_cast<unsigned char*>(bytes), static_cast<unsigned long>(size));
  if (jpeg_read_header(&state->decoder, TRUE) != JPEG_HEADER_OK) {
    throw std::runtime_error("embedded gain-map JPEG header is invalid");
  }
  const size_t sample_count = checked_gainmap_samples(
      state->decoder.image_width, state->decoder.image_height, 3u);
  if (!jpeg_start_decompress(&state->decoder)) {
    throw std::runtime_error("embedded gain-map JPEG could not start decoding");
  }
  width = state->decoder.output_width;
  height = state->decoder.output_height;
  const int components = state->decoder.output_components;
  if (!width || !height || (components != 1 && components != 3 && components != 4)) {
    throw std::runtime_error("embedded gain-map JPEG has an unsupported pixel layout");
  }
  state->row.resize(static_cast<size_t>(width) * components);
  state->samples.resize(sample_count);
  while (state->decoder.output_scanline < state->decoder.output_height) {
    check_gainmap_cancel(cancel);
    JSAMPROW row_ptr = state->row.data();
    jpeg_read_scanlines(&state->decoder, &row_ptr, 1);
    const uint32_t y = state->decoder.output_scanline - 1u;
    for (uint32_t x = 0; x < width; ++x) {
      const uint8_t value_r = state->row[static_cast<size_t>(x) * components];
      const uint8_t value_g = components == 1 ? value_r : state->row[static_cast<size_t>(x) * components + 1u];
      const uint8_t value_b = components == 1 ? value_r : state->row[static_cast<size_t>(x) * components + 2u];
      const size_t p = (static_cast<size_t>(y) * width + x) * 3u;
      state->samples[p] = static_cast<uint16_t>(value_r) * 257u;
      state->samples[p + 1u] = static_cast<uint16_t>(value_g) * 257u;
      state->samples[p + 2u] = static_cast<uint16_t>(value_b) * 257u;
    }
  }
  jpeg_finish_decompress(&state->decoder);
  return std::move(state->samples);
}

GainMapRaster make_raster(SourceInfo info, uint32_t width, uint32_t height,
                          uint32_t channels, std::vector<uint16_t> samples,
                          const char* encoding, std::atomic_bool* cancel) {
  check_gainmap_cancel(cancel);
  if (!width || !height || samples.empty()) {
    throw std::runtime_error("gain-map decoder returned an empty raster");
  }
  GainMapRaster result;
  result.info = std::move(info);
  result.channels = channels == 1 ? 1u : 3u;
  result.encoding = encoding ? encoding : "decoded gain-map raster";
  result.width = width;
  result.height = height;
  const size_t rgb_samples = checked_gainmap_samples(width, height, 3u);
  if (result.channels == 1) {
    if (samples.size() != rgb_samples / 3u) {
      throw std::runtime_error("gain-map mono raster size is inconsistent");
    }
    result.rgb16.resize(rgb_samples);
    for (size_t i = 0; i < samples.size(); ++i) {
      result.rgb16[i * 3u] = samples[i];
      result.rgb16[i * 3u + 1u] = samples[i];
      result.rgb16[i * 3u + 2u] = samples[i];
    }
  } else {
    if (samples.size() != rgb_samples) {
      throw std::runtime_error("gain-map RGB raster size is inconsistent");
    }
    result.rgb16 = std::move(samples);
  }
  return result;
}

void normalize_gainmap_orientation(GainMapRaster& raster, uint8_t orientation) {
  if (orientation <= 1 || orientation > 8) return;
  const auto transformed = orientation::normalize_rgb16(
      raster.rgb16, raster.width, raster.height, orientation);
  raster.width = transformed.width;
  raster.height = transformed.height;
  raster.info.orientation_normalized = true;
}

}  // namespace hdrbridge::gainmap::detail
