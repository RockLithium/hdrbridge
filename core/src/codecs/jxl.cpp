#include "codecs/jxl.h"
#include "codecs/gainmap/jxl.h"
#include "codecs/jxl_metadata_boxes.h"
#include "color/pq.h"
#include "codecs/gainmap/verification.h"
#include "color/gamut.h"
#include "color/gainmap_base.h"
#include "color/luminance_mapping.h"
#include "color/signaling.h"
#include "color/sdr_input.h"
#include "color/icc_profile.h"
#include "image/orientation.h"
#include "infrastructure/pixel_workers.h"
#include "infrastructure/progress.h"
#include "infrastructure/files.h"
#include "infrastructure/timing.h"
#include "infrastructure/big_endian.h"
#include "metadata/exif_payload.h"
#include "metadata/source_metadata.h"
#include "hdrbridge_threads.h"
#include <jxl/cms.h>
#include <jxl/color_encoding.h>
#include <jxl/decode_cxx.h>
#include <jxl/encode_cxx.h>
#include <jxl/resizable_parallel_runner_cxx.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>

namespace hdrbridge::detail {

static void add_jxl_metadata_boxes(JxlEncoder* encoder,
                                   const DecodedImage& decoded,
                                   const ConversionOptions& options) {
  if (options.copy_exif && !decoded.exif.empty()) {
    const JxlBoxType type = {'E', 'x', 'i', 'f'};
    const auto exif = exif_for_jxl(decoded.exif, decoded.info.width, decoded.info.height);
    if (!exif.empty() &&
        JxlEncoderAddBox(encoder, type, exif.data(), exif.size(), JXL_FALSE) !=
            JXL_ENC_SUCCESS) {
      throw std::runtime_error("cannot add JXL Exif box");
    }
  }
  if (options.copy_xmp && !decoded.xmp.empty()) {
    const JxlBoxType type = {'x', 'm', 'l', ' '};
    if (JxlEncoderAddBox(encoder, type, decoded.xmp.data(), decoded.xmp.size(),
                         JXL_FALSE) != JXL_ENC_SUCCESS) {
      throw std::runtime_error("cannot add JXL XMP box");
    }
  }
}

static JxlEncoderFrameSettings* jxl_frame_settings(JxlEncoder* encoder, int effort,
                                                   bool lossless, float quality) {
  auto* frame = JxlEncoderFrameSettingsCreate(encoder, nullptr);
  if (!frame || JxlEncoderFrameSettingsSetOption(frame, JXL_ENC_FRAME_SETTING_EFFORT,
                                                std::clamp(effort, 1, 10)) != JXL_ENC_SUCCESS)
    throw std::runtime_error("cannot configure JPEG XL frame");
  const auto status = lossless ? JxlEncoderSetFrameLossless(frame, JXL_TRUE)
      : JxlEncoderSetFrameDistance(frame, std::max(0.01f, 1.0f - quality) * 4.0f);
  if (status != JXL_ENC_SUCCESS) throw std::runtime_error("cannot set JPEG XL quality");
  return frame;
}

// libjxl's fast PQ inverse lifts black before XYB quantization. Use our PQ16
// table for the encoder's PQ -> linear sRGB step, keeping its per-thread buffers.
static JxlCmsInterface pq16_encoder_cms() {
  static const auto& lut = pq_nits_lut();
  static const auto& base = *JxlGetDefaultCms();
  struct Transform {
    void* inner;
    JxlPrimaries primaries;
    double scale;
  };
  auto cms = base;
  cms.init = [](void* data, size_t threads, size_t width, const JxlColorProfile* src,
                const JxlColorProfile* dst, float target) -> void* {
    auto* inner = base.init(data, threads, width, src, dst, target);
    if (!inner) return nullptr;
    const auto& in = src->color_encoding;
    const auto& out = dst->color_encoding;
    const bool pq16 = target > 0 && src->num_channels == 3 && dst->num_channels == 3 &&
        in.color_space == JXL_COLOR_SPACE_RGB && out.color_space == JXL_COLOR_SPACE_RGB &&
        in.white_point == JXL_WHITE_POINT_D65 && out.white_point == JXL_WHITE_POINT_D65 &&
        in.transfer_function == JXL_TRANSFER_FUNCTION_PQ &&
        (in.primaries == JXL_PRIMARIES_2100 || in.primaries == JXL_PRIMARIES_P3) &&
        out.transfer_function == JXL_TRANSFER_FUNCTION_LINEAR && out.primaries == JXL_PRIMARIES_SRGB;
    auto* t = new (std::nothrow) Transform{inner, in.primaries, pq16 ? 1.0 / target : 0.0};
    if (!t) base.destroy(inner);
    return t;
  };
  cms.get_src_buf = [](void* data, size_t thread) {
    return base.get_src_buf(static_cast<Transform*>(data)->inner, thread);
  };
  cms.get_dst_buf = [](void* data, size_t thread) {
    return base.get_dst_buf(static_cast<Transform*>(data)->inner, thread);
  };
  cms.run = [](void* data, size_t thread, const float* src, float* dst, size_t count) -> JXL_BOOL {
    const auto& t = *static_cast<Transform*>(data);
    if (!t.scale) return base.run(t.inner, thread, src, dst, count);
    const auto nits = [](float v) { return lut[static_cast<size_t>(std::clamp(v, 0.f, 1.f) * 65535.f + .5f)]; };
    for (size_t i = 0; i < count; ++i, src += 3, dst += 3) {
      std::array<double, 3> rgb{nits(src[0]), nits(src[1]), nits(src[2])};
      if (t.primaries == JXL_PRIMARIES_P3) rgb = apply_gamut_matrix(kP3ToRec2020, rgb[0], rgb[1], rgb[2]);
      rgb = apply_gamut_matrix(kRec2020ToRec709, rgb[0], rgb[1], rgb[2]);
      for (int c = 0; c < 3; ++c) dst[c] = static_cast<float>(rgb[c] * t.scale);
    }
    return JXL_TRUE;
  };
  cms.destroy = [](void* data) {
    auto* t = static_cast<Transform*>(data);
    base.destroy(t->inner);
    delete t;
  };
  return cms;
}

std::vector<uint8_t> encode_jxl(const DecodedImage& decoded, const ConversionOptions& options,
                                const std::vector<uint16_t>& pixels) {
  auto encoder = JxlEncoderMake(nullptr);
  auto runner = JxlResizableParallelRunnerMake(nullptr);
  if (!encoder || !runner) throw std::runtime_error("cannot create JPEG XL encoder");
  if (JxlEncoderSetParallelRunner(encoder.get(), JxlResizableParallelRunner, runner.get()) != JXL_ENC_SUCCESS) {
    throw std::runtime_error("cannot attach JPEG XL parallel runner");
  }
  JxlResizableParallelRunnerSetThreads(runner.get(), codec_background_workers());
  if (JxlEncoderUseContainer(encoder.get(), JXL_TRUE) != JXL_ENC_SUCCESS) throw std::runtime_error("cannot enable JXL container");
  if (JxlEncoderUseBoxes(encoder.get()) != JXL_ENC_SUCCESS) throw std::runtime_error("cannot enable JXL metadata boxes");

  JxlBasicInfo basic{};
  JxlEncoderInitBasicInfo(&basic);
  basic.xsize = decoded.info.width;
  basic.ysize = decoded.info.height;
  basic.bits_per_sample = 16;
  basic.exponent_bits_per_sample = 0;
  basic.num_color_channels = 3;
  basic.num_extra_channels = 0;
  basic.uses_original_profile = options.lossless || options.diagnostic_icc_only ? JXL_TRUE : JXL_FALSE;
  if (!basic.uses_original_profile && options.output_transfer == "pq")
    JxlEncoderSetCms(encoder.get(), pq16_encoder_cms());
  if (JxlEncoderSetBasicInfo(encoder.get(), &basic) != JXL_ENC_SUCCESS) throw std::runtime_error("cannot set JXL basic info");

  if (options.diagnostic_icc_only) {
    const auto icc = make_windows_compatible_pq_icc(options.output_gamut == "p3");
    if (JxlEncoderSetICCProfile(encoder.get(), icc.data(), icc.size()) != JXL_ENC_SUCCESS) {
      throw std::runtime_error("cannot set actual ICC-coded JPEG XL profile");
    }
  } else {
    JxlColorEncoding color{};
    color.color_space = JXL_COLOR_SPACE_RGB;
    color.white_point = JXL_WHITE_POINT_D65;
    color.primaries = options.output_gamut == "rec709" ? JXL_PRIMARIES_SRGB :
                      options.output_gamut == "p3" ? JXL_PRIMARIES_P3 : JXL_PRIMARIES_2100;
    color.transfer_function = options.output_transfer == "hlg"
        ? JXL_TRANSFER_FUNCTION_HLG : JXL_TRANSFER_FUNCTION_PQ;
    color.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
    if (JxlEncoderSetColorEncoding(encoder.get(), &color) != JXL_ENC_SUCCESS) {
      throw std::runtime_error("cannot set JPEG XL structured color encoding");
    }
  }

  auto* frame = jxl_frame_settings(encoder.get(), options.effort, options.lossless, options.image_quality);
  const JxlPixelFormat format{3, JXL_TYPE_UINT16, JXL_NATIVE_ENDIAN, 0};
  if (JxlEncoderAddImageFrame(frame, &format, pixels.data(), pixels.size() * sizeof(uint16_t)) != JXL_ENC_SUCCESS) {
    throw std::runtime_error("cannot add JXL RGB16 frame");
  }
  JxlEncoderCloseFrames(encoder.get());
  add_jxl_metadata_boxes(encoder.get(), decoded, options);
  JxlEncoderCloseBoxes(encoder.get());
  JxlEncoderCloseInput(encoder.get());

  std::vector<uint8_t> output(1u << 20);
  uint8_t* next = output.data();
  size_t available = output.size();
  for (;;) {
    const JxlEncoderStatus status = JxlEncoderProcessOutput(encoder.get(), &next, &available);
    if (status == JXL_ENC_SUCCESS) break;
    if (status != JXL_ENC_NEED_MORE_OUTPUT) throw std::runtime_error("JPEG XL encoding failed");
    const size_t used = static_cast<size_t>(next - output.data());
    output.resize(output.size() * 2u);
    next = output.data() + used;
    available = output.size() - used;
  }
  output.resize(static_cast<size_t>(next - output.data()));
  return output;
}

static std::vector<uint8_t> encode_jxl_gainmap_raster(uint32_t width, uint32_t height,
                                               const std::vector<uint16_t>& pixels,
                                               uint32_t channels,
                                               const JxlColorEncoding& color,
                                               bool is_base,
                                               bool lossless, float quality, int effort,
                                               const DecodedImage* metadata_source = nullptr,
                                               const ConversionOptions* metadata_options = nullptr) {
  auto encoder = JxlEncoderMake(nullptr);
  auto runner = JxlResizableParallelRunnerMake(nullptr);
  if (!encoder || !runner) throw std::runtime_error("cannot create gain-map JPEG XL encoder");
  if (JxlEncoderSetParallelRunner(encoder.get(), JxlResizableParallelRunner, runner.get()) != JXL_ENC_SUCCESS)
    throw std::runtime_error("cannot attach gain-map JPEG XL runner");
  JxlResizableParallelRunnerSetThreads(runner.get(), codec_background_workers());
  if (is_base && JxlEncoderUseContainer(encoder.get(), JXL_TRUE) != JXL_ENC_SUCCESS)
    throw std::runtime_error("cannot enable gain-map JPEG XL container");
  const bool add_boxes = is_base && metadata_source && metadata_options &&
      ((metadata_options->copy_exif && !metadata_source->exif.empty()) ||
       (metadata_options->copy_xmp && !metadata_source->xmp.empty()));
  if (add_boxes && JxlEncoderUseBoxes(encoder.get()) != JXL_ENC_SUCCESS)
    throw std::runtime_error("cannot enable gain-map JPEG XL metadata boxes");
  JxlBasicInfo basic{};
  JxlEncoderInitBasicInfo(&basic);
  basic.xsize = width; basic.ysize = height; basic.bits_per_sample = 16;
  basic.num_color_channels = channels; basic.num_extra_channels = 0;
  basic.uses_original_profile = lossless ? JXL_TRUE : JXL_FALSE;
  if (JxlEncoderSetBasicInfo(encoder.get(), &basic) != JXL_ENC_SUCCESS ||
      JxlEncoderSetColorEncoding(encoder.get(), &color) != JXL_ENC_SUCCESS)
    throw std::runtime_error("cannot configure gain-map JPEG XL raster");
  auto* frame = jxl_frame_settings(encoder.get(), effort, lossless, quality);
  const JxlPixelFormat format{channels, JXL_TYPE_UINT16, JXL_NATIVE_ENDIAN, 0};
  if (JxlEncoderAddImageFrame(frame, &format, pixels.data(), pixels.size() * sizeof(uint16_t)) != JXL_ENC_SUCCESS)
    throw std::runtime_error("cannot add gain-map JPEG XL raster");
  if (add_boxes) {
    JxlEncoderCloseFrames(encoder.get());
    add_jxl_metadata_boxes(encoder.get(), *metadata_source, *metadata_options);
    JxlEncoderCloseBoxes(encoder.get());
  }
  JxlEncoderCloseInput(encoder.get());
  std::vector<uint8_t> output(1u << 20);
  uint8_t* next = output.data(); size_t available = output.size();
  for (;;) {
    const auto status = JxlEncoderProcessOutput(encoder.get(), &next, &available);
    if (status == JXL_ENC_SUCCESS) break;
    if (status != JXL_ENC_NEED_MORE_OUTPUT) throw std::runtime_error("gain-map JPEG XL encoding failed");
    const size_t used = static_cast<size_t>(next - output.data());
    output.resize(output.size() * 2u); next = output.data() + used; available = output.size() - used;
  }
  output.resize(static_cast<size_t>(next - output.data()));
  return output;
}

static void append_be16(std::vector<uint8_t>& out, uint16_t value) {
  out.push_back(static_cast<uint8_t>(value >> 8)); out.push_back(static_cast<uint8_t>(value));
}
static void append_be32(std::vector<uint8_t>& out, uint32_t value) {
  out.push_back(static_cast<uint8_t>(value >> 24)); out.push_back(static_cast<uint8_t>(value >> 16));
  out.push_back(static_cast<uint8_t>(value >> 8)); out.push_back(static_cast<uint8_t>(value));
}
// libjxl can wrap a level-10 still in a container even without UseContainer.
// The jhgm payload requires a naked codestream.
static std::span<const uint8_t> jxl_map_codestream(std::span<const uint8_t> data) {
  while (data.size() >= 8 && std::memcmp(data.data(), "\xff\x0a", 2) != 0) {
    const size_t size = be32(data.data());
    if (size < 8 || size > data.size()) break;
    if (std::memcmp(data.data() + 4, "jxlc", 4) == 0) {
      data = data.subspan(8, size - 8);
      break;
    }
    data = data.subspan(size);
  }
  if (data.size() < 2 || data[0] != 0xff || data[1] != 0x0a)
    throw std::runtime_error("missing JPEG XL gain-map codestream");
  return data;
}

template<class ReadGain>
static std::vector<uint8_t> pack_gainmap_jxl_bundle(
    const DecodedImage& metadata_source,
    const std::vector<uint16_t>& base,
    const ReadGain& read_gain,
    double minimum_gain, double maximum_gain, double peak_nits,
    const ConversionOptions& options) {
  const double offset = options.preserve_sdr_base ? 1.0 / 64 : 0.0;
  const uint32_t width = metadata_source.info.width;
  const uint32_t height = metadata_source.info.height;
  const uint32_t scale = static_cast<uint32_t>(std::clamp(options.gainmap_scale, 1, 4));
  const uint32_t map_width = std::max(1u, (width + scale - 1u) / scale);
  const uint32_t map_height = std::max(1u, (height + scale - 1u) / scale);
  const uint32_t channels = options.multi_channel_gainmap ? 3u : 1u;
  std::vector<uint16_t> map(static_cast<size_t>(map_width) * map_height * channels);
  const size_t map_pixels = static_cast<size_t>(map_width) * map_height;
  parallel_pixel_blocks(map_pixels, [&](size_t begin, size_t end) {
    for (size_t target = begin; target < end; ++target) {
      const uint32_t x = static_cast<uint32_t>(target % map_width);
      const uint32_t y = static_cast<uint32_t>(target / map_width);
      // Integer overlap lengths in units of 1/map_width and 1/map_height.
      const uint64_t left = uint64_t(x) * width, right = left + width;
      const uint64_t top = uint64_t(y) * height, bottom = top + height;
      double sums[3]{};
      for (uint64_t sy = top / map_height; sy * map_height < bottom; ++sy) {
        const auto dy = std::min(bottom, (sy + 1) * map_height) - std::max(top, sy * map_height);
        for (uint64_t sx = left / map_width; sx * map_width < right; ++sx) {
          const auto dx = std::min(right, (sx + 1) * map_width) - std::max(left, sx * map_width);
          const double weight = double(dx) * dy;
          const auto gain = read_gain(size_t(sy * width + sx) * 3u);
          if (channels == 1) sums[0] += weight * std::max({gain[0], gain[1], gain[2]});
          else for (size_t c = 0; c < 3; ++c) sums[c] += weight * gain[c];
        }
      }
      for (size_t c = 0; c < channels; ++c) {
        const double normalized = (sums[c] / (double(width) * height) - minimum_gain) / (maximum_gain - minimum_gain);
        map[target * channels + c] = static_cast<uint16_t>(
            std::lround(std::clamp(normalized, 0.0, 1.0) * 65535.0));
      }
    }
  });
  JxlColorEncoding base_color{}; base_color.color_space = JXL_COLOR_SPACE_RGB;
  base_color.white_point = JXL_WHITE_POINT_D65;
  base_color.primaries = options.output_gamut == "rec709" ? JXL_PRIMARIES_SRGB :
                         options.output_gamut == "p3" ? JXL_PRIMARIES_P3 : JXL_PRIMARIES_2100;
  base_color.transfer_function = JXL_TRANSFER_FUNCTION_SRGB;
  base_color.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
  JxlColorEncoding map_color{}; map_color.color_space = channels == 1 ? JXL_COLOR_SPACE_GRAY : JXL_COLOR_SPACE_RGB;
  map_color.white_point = JXL_WHITE_POINT_D65; map_color.primaries = JXL_PRIMARIES_SRGB;
  map_color.transfer_function = JXL_TRANSFER_FUNCTION_LINEAR;
  map_color.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
  auto base_bytes = encode_jxl_gainmap_raster(width, height, base, 3,
                                               base_color, true, options.lossless,
                                               options.image_quality, options.effort,
                                               &metadata_source, &options);
  auto map_bytes = encode_jxl_gainmap_raster(map_width, map_height, map, channels,
                                              map_color, false, options.lossless,
                                              options.gainmap_quality / 100.0f, options.effort);
  const auto codestream = jxl_map_codestream(map_bytes);
  std::vector<uint8_t> metadata;
  append_be16(metadata, 0); append_be16(metadata, 0);
  metadata.push_back(static_cast<uint8_t>(0x40 | (channels == 3 ? 0x80 : 0)));
  // Skia expects an explicit denominator for every ISO 21496-1 rational.
  const auto fraction = [&](double value, uint32_t denominator = 1000000u) {
    append_be32(metadata, static_cast<uint32_t>(std::llround(value * denominator)));
    append_be32(metadata, denominator);
  };
  fraction(0.0);
  // Display headroom follows the HDR peak, even when the gain is negative.
  // Keep the two headrooms distinct below SDR white so the map still applies.
  const double headroom = std::log2(std::max(1.0, peak_nits / 203.0));
  fraction(std::max(1.0 / 128, headroom), 1u << 20);
  for (uint32_t c = 0; c < channels; ++c) {
    fraction(minimum_gain);
    fraction(maximum_gain);
    fraction(1.0);
    fraction(offset);
    fraction(offset);
  }
  std::vector<uint8_t> payload;
  payload.push_back(0); append_be16(payload, static_cast<uint16_t>(metadata.size()));
  payload.insert(payload.end(), metadata.begin(), metadata.end());
  payload.push_back(0); append_be32(payload, 0);
  payload.insert(payload.end(), codestream.begin(), codestream.end());
  append_be32(base_bytes, static_cast<uint32_t>(payload.size() + 8u));
  base_bytes.insert(base_bytes.end(), {'j','h','g','m'});
  base_bytes.insert(base_bytes.end(), payload.begin(), payload.end());
  return base_bytes;
}

std::vector<uint8_t> encode_gainmap_jxl(const DecodedImage& decoded,
                                        const ConversionOptions& options) {
  const size_t pixel_count = static_cast<size_t>(decoded.info.width) * decoded.info.height;
  const GainMapSource source(decoded, options.output_gamut);
  const auto curve = source.curve(pixel_count, options.reinhard_base);
  std::vector<uint16_t> base(pixel_count * 3u);
  struct Range {
    double minimum_scale = 1.0, peak_nits = 0.0;
  };
  std::vector<Range> ranges(default_worker_count());
  const size_t gain_workers = parallel_indexed_blocks(
      pixel_count, [&](size_t worker, size_t begin, size_t end) {
        Range range;
        for (size_t p = begin; p < end; ++p) {
          const size_t idx = p * 3u;
          const auto rgb = source.rgb(idx);
          const double scale = curve.scale(rgb);
          range.minimum_scale = std::min(range.minimum_scale, scale);
          range.peak_nits = std::max({range.peak_nits, rgb[0], rgb[1], rgb[2]});
          write_gainmap_base(rgb, scale, base.data() + idx);
        }
        ranges[worker] = range;
      });
  Range total;
  for (size_t worker = 0; worker < gain_workers; ++worker) {
    total.minimum_scale = std::min(total.minimum_scale, ranges[worker].minimum_scale);
    total.peak_nits = std::max(total.peak_nits, ranges[worker].peak_nits);
  }
  const double maximum_gain = std::max(1.0, -std::log2(total.minimum_scale));
  // Undo the common RGB scale before base quantization, without a full gain buffer.
  const auto read_gain = [&](size_t idx) {
    const float gain = static_cast<float>(-std::log2(curve.scale(source.rgb(idx))));
    return std::array<float, 3>{gain, gain, gain};
  };
  return pack_gainmap_jxl_bundle(decoded, base, read_gain, 0.0, maximum_gain, total.peak_nits, options);
}

std::vector<uint8_t> encode_gainmap_jxl_from_pair(const DecodedImage& metadata_source,
                                                  const std::vector<uint16_t>& base_srgb16,
                                                  const std::vector<uint16_t>& hdr_pq16,
                                                  const ConversionOptions& options) {
  const size_t pixel_count = static_cast<size_t>(metadata_source.info.width) * metadata_source.info.height;
  if (!pixel_count || base_srgb16.size() != pixel_count * 3u || hdr_pq16.size() != pixel_count * 3u) {
    throw std::runtime_error("invalid paired SDR/HDR buffers for Gain Map JXL encoding");
  }
  static const auto& srgb_lut = []() -> const std::array<double, 65536>& {
    static const std::array<double, 65536> table = [] {
      std::array<double, 65536> t{};
      for (size_t i = 0; i < t.size(); ++i) {
        const double srgb = static_cast<double>(i) / 65535.0;
        t[i] = srgb <= 0.04045 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
      }
      return t;
    }();
    return table;
  }();
  const auto& lut = pq_nits_lut();
  const auto gain_at = [&](size_t i) {
    const double hdr = std::clamp(lut[hdr_pq16[i]], 0.0, 10000.0) / 203.0;
    const double base = srgb_lut[base_srgb16[i]];
    if (options.preserve_sdr_base)
      return std::log2((hdr + 1.0/64) / (base + 1.0/64));
    // Suppress quantization noise in the paired SDR/HDR decorations.
    return base >= 1e-6 && hdr > base * (1.0 + 1e-4) ? std::log2(hdr / base) : 0.0;
  };
  struct Range {
    double minimum = 0, maximum = 1;
    uint16_t peak = 0;
  };
  std::vector<Range> ranges(default_worker_count());
  const size_t gain_workers = parallel_indexed_blocks(
      pixel_count, [&](size_t worker, size_t begin, size_t end) {
        Range range;
        for (size_t i = begin * 3; i < end * 3; ++i) {
          const double value = gain_at(i);
          range.maximum = std::max(range.maximum, value);
          range.peak = std::max(range.peak, hdr_pq16[i]);
          if (options.preserve_sdr_base) range.minimum = std::min(range.minimum, value);
        }
        ranges[worker] = range;
      });
  Range total;
  for (size_t worker = 0; worker < gain_workers; ++worker) {
    total.maximum = std::max(total.maximum, ranges[worker].maximum);
    total.minimum = std::min(total.minimum, ranges[worker].minimum);
    total.peak = std::max(total.peak, ranges[worker].peak);
  }
  const auto read_gain = [&](size_t idx) {
    return std::array<float, 3>{float(gain_at(idx)), float(gain_at(idx + 1)), float(gain_at(idx + 2))};
  };
  return pack_gainmap_jxl_bundle(metadata_source, base_srgb16, read_gain,
                                 total.minimum, total.maximum, lut[total.peak], options);
}

Verification decode_jxl(const std::vector<uint8_t>& data, const std::vector<uint16_t>* expected) {
  Verification verification;
  auto decoder = JxlDecoderMake(nullptr);
  auto runner = JxlResizableParallelRunnerMake(nullptr);
  if (!decoder || !runner) throw std::runtime_error("cannot create JXL decoder");
  if (JxlDecoderSetParallelRunner(decoder.get(), JxlResizableParallelRunner, runner.get()) != JXL_DEC_SUCCESS) throw std::runtime_error("cannot attach JXL decoder runner");
  JxlResizableParallelRunnerSetThreads(runner.get(), codec_background_workers());
  const int events = JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING | JXL_DEC_FULL_IMAGE;
  if (JxlDecoderSubscribeEvents(decoder.get(), events) != JXL_DEC_SUCCESS) throw std::runtime_error("cannot subscribe JXL events");
  if (JxlDecoderSetInput(decoder.get(), data.data(), data.size()) != JXL_DEC_SUCCESS) throw std::runtime_error("cannot set JXL input");
  JxlDecoderCloseInput(decoder.get());
  const JxlPixelFormat format{3, JXL_TYPE_UINT16, JXL_NATIVE_ENDIAN, 0};
  std::vector<uint16_t> pixels;
  JxlBasicInfo basic{};
  JxlColorEncoding color{};
  for (;;) {
    const JxlDecoderStatus status = JxlDecoderProcessInput(decoder.get());
    if (status == JXL_DEC_ERROR || status == JXL_DEC_NEED_MORE_INPUT) throw std::runtime_error("JPEG XL verification decode failed");
    if (status == JXL_DEC_BASIC_INFO) {
      if (JxlDecoderGetBasicInfo(decoder.get(), &basic) != JXL_DEC_SUCCESS) throw std::runtime_error("cannot read JXL info");
      verification.width = basic.xsize;
      verification.height = basic.ysize;
      verification.bit_depth = basic.bits_per_sample;
    } else if (status == JXL_DEC_COLOR_ENCODING) {
      if (JxlDecoderGetColorAsEncodedProfile(decoder.get(), JXL_COLOR_PROFILE_TARGET_ORIGINAL, &color) == JXL_DEC_SUCCESS) {
        verification.color_encoding =
            color.transfer_function == JXL_TRANSFER_FUNCTION_HLG &&
                    color.primaries == JXL_PRIMARIES_2100 ? "Rec.2020/HLG" :
            color.transfer_function == JXL_TRANSFER_FUNCTION_HLG &&
                    color.primaries == JXL_PRIMARIES_P3 ? "Display P3/HLG" :
            color.transfer_function == JXL_TRANSFER_FUNCTION_PQ &&
                    color.primaries == JXL_PRIMARIES_2100 ? "Rec.2020/PQ" :
            color.transfer_function == JXL_TRANSFER_FUNCTION_PQ &&
                    color.primaries == JXL_PRIMARIES_P3 ? "Display P3/PQ" : "unexpected";
      } else {
        size_t icc_size = 0;
        if (JxlDecoderGetICCProfileSize(decoder.get(), JXL_COLOR_PROFILE_TARGET_ORIGINAL,
                                       &icc_size) == JXL_DEC_SUCCESS && icc_size > 0) {
          std::vector<uint8_t> icc(icc_size);
          if (JxlDecoderGetColorAsICCProfile(decoder.get(), JXL_COLOR_PROFILE_TARGET_ORIGINAL,
                                            icc.data(), icc.size()) == JXL_DEC_SUCCESS) {
            const auto signal = parse_icc_signal(icc.data(), icc.size());
            if (signal.cicp_present && (signal.transfer == 16 || signal.transfer == 18)) {
              verification.color_encoding = signal.transfer == 18
                  ? (signal.primaries == 12 ? "Display P3/HLG ICC" : signal.primaries == 9
                                             ? "Rec.2020/HLG ICC" : "unexpected ICC")
                  : (signal.primaries == 12 ? "Display P3/PQ ICC" : signal.primaries == 9
                                             ? "Rec.2020/PQ ICC" : "unexpected ICC");
            }
          }
        }
      }
    } else if (status == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
      size_t size = 0;
      if (JxlDecoderImageOutBufferSize(decoder.get(), &format, &size) != JXL_DEC_SUCCESS) throw std::runtime_error("cannot size JXL output");
      pixels.resize((size + sizeof(uint16_t) - 1u) / sizeof(uint16_t));
      if (JxlDecoderSetImageOutBuffer(decoder.get(), &format, pixels.data(), size) != JXL_DEC_SUCCESS) throw std::runtime_error("cannot set JXL output");
    } else if (status == JXL_DEC_SUCCESS) {
      break;
    }
  }
  verification.pixel_format = "RGB uint16";
  verification.exact_roundtrip = expected && expected->size() == pixels.size() &&
                                 std::memcmp(expected->data(), pixels.data(), pixels.size() * sizeof(uint16_t)) == 0;
  verification.checks.push_back(verification.width && verification.height ? "dimensions parse" : "dimensions missing");
  verification.checks.push_back(verification.bit_depth == 16 ? "16-bit integer" : "unexpected bit depth");
  const bool pq_profile = verification.color_encoding == "Rec.2020/PQ" ||
                          verification.color_encoding == "Display P3/PQ" ||
                          verification.color_encoding == "Rec.2020/PQ ICC" ||
                          verification.color_encoding == "Display P3/PQ ICC";
  const bool hlg_profile = verification.color_encoding == "Rec.2020/HLG" ||
                           verification.color_encoding == "Display P3/HLG" ||
                           verification.color_encoding == "Rec.2020/HLG ICC" ||
                           verification.color_encoding == "Display P3/HLG ICC";
  verification.checks.push_back(pq_profile || hlg_profile
      ? verification.color_encoding + " profile" : "profile mismatch");
  if (expected) verification.checks.push_back(verification.exact_roundtrip ? "exact RGB16 encoder-buffer roundtrip" : "RGB16 roundtrip mismatch");
  verification.passed = verification.width > 0 && verification.height > 0 && verification.bit_depth == 16 &&
                        (pq_profile || hlg_profile) && (!expected || verification.exact_roundtrip);
  return verification;
}

static std::vector<uint8_t> jxl_icc_profile(const JxlDecoder* decoder,
                                           JxlColorProfileTarget target) {
  size_t size = 0;
  if (JxlDecoderGetICCProfileSize(decoder, target, &size) != JXL_DEC_SUCCESS || !size) return {};
  std::vector<uint8_t> icc(size);
  if (JxlDecoderGetColorAsICCProfile(decoder, target, icc.data(), size) != JXL_DEC_SUCCESS) icc.clear();
  return icc;
}

static uint16_t jxl_primaries(const JxlColorEncoding& color) {
  if (color.primaries == JXL_PRIMARIES_P3) {
    return color.white_point == JXL_WHITE_POINT_DCI ? 11 : 12;
  }
  return color.primaries == JXL_PRIMARIES_2100 ? 9 :
         color.primaries == JXL_PRIMARIES_SRGB ? 1 : 0;
}

DecodedImage decode_jxl_input(const std::filesystem::path& path, DecodeOptions options) {
  const auto data = read_file(path);
  auto decoder = JxlDecoderMake(nullptr);
  auto runner = JxlResizableParallelRunnerMake(nullptr);
  if (!decoder || !runner) throw std::runtime_error("cannot create JPEG XL input decoder");
  if (JxlDecoderSetParallelRunner(decoder.get(), JxlResizableParallelRunner, runner.get()) != JXL_DEC_SUCCESS) {
    throw std::runtime_error("cannot attach JPEG XL input runner");
  }
  JxlResizableParallelRunnerSetThreads(runner.get(), codec_background_workers());
  if (JxlDecoderSetDecompressBoxes(decoder.get(), JXL_TRUE) != JXL_DEC_SUCCESS ||
      JxlDecoderSubscribeEvents(decoder.get(), JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING |
                                               JXL_DEC_FULL_IMAGE | JXL_DEC_BOX) != JXL_DEC_SUCCESS ||
      JxlDecoderSetInput(decoder.get(), data.data(), data.size()) != JXL_DEC_SUCCESS) {
    throw std::runtime_error("cannot initialize JPEG XL input decode");
  }
  JxlDecoderCloseInput(decoder.get());
  JxlPixelFormat format{3, JXL_TYPE_UINT16, JXL_NATIVE_ENDIAN, 0};
  DecodedImage decoded;
  decoded.info.path = path; decoded.info.format = "JPEG XL"; decoded.info.container_brand = "JXL ";
  decoded.info.asset_kind = "non-HDR"; decoded.info.codec = "JPEG XL"; decoded.info.chroma = "4:4:4 RGB";
  decoded.info.pixel_format = "RGB integer";
  decoded.info.color_signal_kind = "Unknown";
  decoded.info.exif_status = "absent";
  decoded.info.xmp_status = "absent";
  decoded.info.icc_status = "absent";
  JxlColorEncoding color{};
  bool structured_available = false;
  std::vector<uint8_t> original_icc;
  IccSignal parsed_orig_icc;
  JxlBasicInfo basic{};
#if defined(_WIN32) || defined(__ANDROID__)
  JxlColorEncoding pixel_color{};
  bool pixel_structured = false;
  std::vector<uint8_t> pixel_icc;
  std::vector<uint16_t> raw_u16;
  std::vector<float> raw_f32;
  std::vector<float> black_f32;
  bool is_float_input = false;
  bool is_gray_input = false;
  bool has_black_channel = false;
  size_t black_channel_index = 0;
  bool black_alpha_premultiplied = false;
  bool has_alpha_input = false;
  size_t raw_channels = 3u;
#endif
  JxlMetadataBoxes metadata(decoder.get(), decoded.exif, decoded.xmp);
  for (;;) {
    const JxlDecoderStatus status = JxlDecoderProcessInput(decoder.get());
    if (status == JXL_DEC_ERROR || status == JXL_DEC_NEED_MORE_INPUT) throw std::runtime_error("JPEG XL input decode failed");
    if (status == JXL_DEC_BASIC_INFO) {
      if (JxlDecoderGetBasicInfo(decoder.get(), &basic) != JXL_DEC_SUCCESS) throw std::runtime_error("cannot read JPEG XL input info");
      decoded.info.width = basic.xsize; decoded.info.height = basic.ysize; decoded.info.bit_depth = basic.bits_per_sample;
      decoded.info.profile = (basic.num_color_channels == 1 ? "Gray" : "RGB") +
          std::to_string(basic.bits_per_sample);
      decoded.info.pixel_format = (basic.num_color_channels == 1 ? "Gray" : "RGB") +
          std::to_string(basic.bits_per_sample) +
          (basic.alpha_bits ? "A" : "") +
          (basic.exponent_bits_per_sample ? " float" : " integer");
      decoded.info.original_orientation = static_cast<uint8_t>(basic.orientation);
      decoded.info.orientation_status = "present";
#if defined(_WIN32) || defined(__ANDROID__)
      is_float_input = basic.exponent_bits_per_sample > 0;
      is_gray_input = basic.num_color_channels == 1;
      has_alpha_input = basic.alpha_bits > 0;
      black_alpha_premultiplied = basic.alpha_premultiplied != 0;
      decoded.info.is_float = is_float_input;
      decoded.info.has_alpha = has_alpha_input;
      decoded.info.color_model = is_gray_input ? "Gray" : "RGB";
      if (is_gray_input) decoded.info.chroma = has_alpha_input ? "grayscale + alpha" : "grayscale";
      for (uint32_t i = 0; i < basic.num_extra_channels; ++i) {
        JxlExtraChannelInfo extra{};
        if (JxlDecoderGetExtraChannelInfo(decoder.get(), i, &extra) == JXL_DEC_SUCCESS &&
            extra.type == JXL_CHANNEL_BLACK) {
          has_black_channel = true;
          hdrbridge::detail::require_auto_cmyk(options);
          black_channel_index = i;
          decoded.info.color_model = "CMYK";
          decoded.info.chroma = has_alpha_input ? "CMYK + alpha" : "CMYK";
          decoded.info.pixel_format = "CMYK" + std::to_string(basic.bits_per_sample) +
              (has_alpha_input ? "A" : "") + (is_float_input ? " float" : " integer");
        }
      }
      raw_channels = (is_gray_input ? 1u : 3u) + (has_alpha_input ? 1u : 0u);
      format.num_channels = static_cast<uint32_t>(raw_channels);
      format.data_type = is_float_input ? JXL_TYPE_FLOAT : JXL_TYPE_UINT16;
#else
      decoded.info.has_alpha = basic.alpha_bits != 0;
      if (decoded.info.has_alpha) format.num_channels = 4;
#endif
    } else if (status == JXL_DEC_COLOR_ENCODING) {
      structured_available = JxlDecoderGetColorAsEncodedProfile(
          decoder.get(), JXL_COLOR_PROFILE_TARGET_ORIGINAL, &color) == JXL_DEC_SUCCESS;
      if (!structured_available) {
        original_icc = jxl_icc_profile(decoder.get(), JXL_COLOR_PROFILE_TARGET_ORIGINAL);
      }
      parsed_orig_icc = parse_icc_signal(original_icc.data(), original_icc.size());
#if defined(_WIN32) || defined(__ANDROID__)
      if (!structured_available && !basic.uses_original_profile &&
          parsed_orig_icc.valid && !parsed_orig_icc.is_cmyk) {
        if (hdr_transfer(parsed_orig_icc.transfer)) {
          // Without a CMS attached, libjxl decodes XYB+ICC images to linear/sRGB by default.
          // Request Rec.2020 PQ output directly so XYB HDR luminance & wide gamut are preserved.
          JxlColorEncoding target{};
          target.color_space = parsed_orig_icc.is_gray ? JXL_COLOR_SPACE_GRAY : JXL_COLOR_SPACE_RGB;
          target.white_point = JXL_WHITE_POINT_D65;
          target.primaries = JXL_PRIMARIES_2100;
          target.transfer_function = JXL_TRANSFER_FUNCTION_PQ;
          target.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
          if (JxlDecoderSetOutputColorProfile(decoder.get(), &target, nullptr, 0) != JXL_DEC_SUCCESS) {
            throw std::runtime_error("cannot set JPEG XL HDR output color profile");
          }
        } else if (!parsed_orig_icc.is_gray &&
                   (parsed_orig_icc.primaries == 9 || parsed_orig_icc.primaries == 11 ||
                    parsed_orig_icc.primaries == 12)) {
          // Wide-gamut SDR XYB+ICC without CMS: request matching primaries when safe.
          JxlColorEncoding target{};
          target.color_space = JXL_COLOR_SPACE_RGB;
          target.white_point = parsed_orig_icc.primaries == 11 ? JXL_WHITE_POINT_DCI : JXL_WHITE_POINT_D65;
          target.primaries = parsed_orig_icc.primaries == 9 ? JXL_PRIMARIES_2100 : JXL_PRIMARIES_P3;
          target.transfer_function = (is_float_input && parsed_orig_icc.sdr_transfer == 8)
              ? JXL_TRANSFER_FUNCTION_LINEAR : JXL_TRANSFER_FUNCTION_SRGB;
          target.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
          (void)JxlDecoderSetOutputColorProfile(decoder.get(), &target, nullptr, 0);
        }
      }
      pixel_structured = JxlDecoderGetColorAsEncodedProfile(
          decoder.get(), JXL_COLOR_PROFILE_TARGET_DATA, &pixel_color) == JXL_DEC_SUCCESS;
      if (!pixel_structured || pixel_color.transfer_function == JXL_TRANSFER_FUNCTION_DCI) {
        pixel_icc = jxl_icc_profile(decoder.get(), JXL_COLOR_PROFILE_TARGET_DATA);
      }
      if (parsed_orig_icc.is_cmyk) {
        hdrbridge::detail::require_auto_cmyk(options);
        decoded.info.color_model = "CMYK";
        decoded.info.chroma = has_alpha_input ? "CMYK + alpha" : "CMYK";
        decoded.info.pixel_format = "CMYK" + std::to_string(basic.bits_per_sample) +
            (has_alpha_input ? "A" : "") + (is_float_input ? " float" : " integer");
      }
      if (has_black_channel) {
        if (parsed_orig_icc.valid && hdr_transfer(parsed_orig_icc.transfer)) {
          throw std::runtime_error("CMYK color model conflicts with PQ/HLG HDR transfer tag");
        }
      }
#endif
    } else if (status == JXL_DEC_BOX) {
      metadata.start_box();
    } else if (status == JXL_DEC_BOX_NEED_MORE_OUTPUT) {
      metadata.continue_box();
    } else if (status == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
      size_t size = 0;
      if (JxlDecoderImageOutBufferSize(decoder.get(), &format, &size) != JXL_DEC_SUCCESS) throw std::runtime_error("cannot size JPEG XL input pixels");
#if defined(_WIN32) || defined(__ANDROID__)
      if (is_float_input) {
        raw_f32.resize((size + sizeof(float) - 1u) / sizeof(float));
        if (JxlDecoderSetImageOutBuffer(decoder.get(), &format, raw_f32.data(), size) != JXL_DEC_SUCCESS) {
          throw std::runtime_error("cannot set JPEG XL float input buffer");
        }
      } else {
        raw_u16.resize((size + sizeof(uint16_t) - 1u) / sizeof(uint16_t));
        if (JxlDecoderSetImageOutBuffer(decoder.get(), &format, raw_u16.data(), size) != JXL_DEC_SUCCESS) {
          throw std::runtime_error("cannot set JPEG XL input buffer");
        }
      }
      if (has_black_channel) {
        JxlPixelFormat k_fmt{1, JXL_TYPE_FLOAT, JXL_NATIVE_ENDIAN, 0};
        size_t k_bytes = 0;
        if (JxlDecoderExtraChannelBufferSize(decoder.get(), &k_fmt, &k_bytes, black_channel_index) != JXL_DEC_SUCCESS ||
            k_bytes == 0) {
          throw std::runtime_error("cannot size JPEG XL CMYK black channel buffer");
        }
        black_f32.resize((k_bytes + sizeof(float) - 1u) / sizeof(float));
        if (JxlDecoderSetExtraChannelBuffer(decoder.get(), &k_fmt, black_f32.data(), k_bytes, black_channel_index) != JXL_DEC_SUCCESS) {
          throw std::runtime_error("cannot set JPEG XL CMYK black channel buffer");
        }
      }
#else
      decoded.rgb.resize((size + sizeof(uint16_t) - 1u) / sizeof(uint16_t));
      if (JxlDecoderSetImageOutBuffer(decoder.get(), &format, decoded.rgb.data(), size) != JXL_DEC_SUCCESS) throw std::runtime_error("cannot set JPEG XL input buffer");
#endif
    } else if (status == JXL_DEC_FULL_IMAGE) {
      // Keep the first displayed frame while still reading trailing metadata boxes.
      JxlDecoderSkipFrames(decoder.get(), UINT32_MAX);
    } else if (status == JXL_DEC_SUCCESS) {
      metadata.finish_box();
      break;
    }
  }
  decoder.reset();
  decoded.info.exif_present = metadata.exif_present;
  decoded.info.xmp_present = metadata.xmp_present;
  decoded.info.exif_status = metadata_status(metadata.exif_present);
  decoded.info.xmp_status = metadata_status(metadata.xmp_present);
#if defined(_WIN32) || defined(__ANDROID__)
  if (structured_available && (color.color_space == JXL_COLOR_SPACE_RGB || color.color_space == JXL_COLOR_SPACE_GRAY)) {
    decoded.info.native_color_present = true;
    decoded.info.native_primaries = color.color_space == JXL_COLOR_SPACE_GRAY ? 1 : jxl_primaries(color);
    decoded.info.native_transfer = static_cast<uint16_t>(color.transfer_function);
    decoded.info.native_matrix = 0;
    decoded.info.native_full_range = true;
    decoded.info.native_range_known = true;
    decoded.info.native_color_description = color.color_space == JXL_COLOR_SPACE_GRAY
        ? "JPEG XL structured grayscale encoding"
        : "JPEG XL structured color encoding (CICP equivalent)";
  }
#else
  if (structured_available && color.color_space == JXL_COLOR_SPACE_RGB) {
    decoded.info.native_color_present = true;
    decoded.info.native_primaries = jxl_primaries(color);
    decoded.info.native_transfer = static_cast<uint16_t>(color.transfer_function);
    decoded.info.native_matrix = 0;
    decoded.info.native_full_range = true;
    decoded.info.native_range_known = true;
    decoded.info.native_color_description = "JPEG XL structured color encoding (CICP equivalent)";
  }
#endif
  store_icc_signal(decoded.info, parsed_orig_icc);
  resolve_color_signaling(decoded.info, true);
  decoded.info.color_signal_kind = decoded.info.native_color_present
      ? "CICP equivalent (JPEG XL structured color encoding)"
      : decoded.info.resolved_signaling_source;
  if (!decoded.info.icc_description.empty()) decoded.info.profile = decoded.info.icc_description;
#if defined(_WIN32) || defined(__ANDROID__)
  const size_t pixel_count = static_cast<size_t>(decoded.info.width) * decoded.info.height;
  if (has_black_channel && !black_f32.empty() && pixel_count > 0 && !decoded.info.color_signaling_conflict) {
    if (decoded.info.icc_status != "present" || !parsed_orig_icc.is_cmyk) {
      throw std::runtime_error("CMYK profile required");
    }
    if (is_gray_input || black_f32.size() < pixel_count)
      throw std::runtime_error("invalid JPEG XL CMYK channel layout");
    const auto sample = [&](size_t p, size_t ch) -> float {
      return is_float_input ? raw_f32[p * raw_channels + ch]
                            : raw_u16[p * raw_channels + ch] / 65535.0f;
    };
    if (has_alpha_input) {
      decoded.alpha.resize(pixel_count);
      parallel_pixel_blocks(pixel_count, [&](size_t begin, size_t end) {
        for (size_t p = begin; p < end; ++p) {
          const float a = sample(p, raw_channels - 1u);
          decoded.alpha[p] = static_cast<uint16_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 65535.0f));
        }
      });
    }
    const FloatSamples cmyk_ink(pixel_count * 4u, [&](size_t i) {
      const size_t p = i / 4u, ch = i % 4u;
      float v = ch == 3 ? black_f32[p] : sample(p, ch);
      if (!std::isfinite(v)) return 0.0f;
      if (has_alpha_input && black_alpha_premultiplied) {
        const float a = sample(p, raw_channels - 1u);
        if (!(a > 0.0f)) return 0.0f;
        v = std::clamp(v / a, 0.0f, 1.0f);
      }
      // libjxl stores subtractive CMYK inverted (1.0 = no ink).
      return 1.0f - v;
    });
    convert_cmyk_input(decoded, cmyk_ink, original_icc, options);
    return decoded;
  }
  if (decoded.info.color_model == "CMYK") {
    if (decoded.info.color_signaling_conflict) {
      throw std::runtime_error("CMYK color model conflicts with PQ/HLG HDR transfer tag");
    }
    if (has_black_channel) {
      throw std::runtime_error("CMYK profile required");
    }
  }
  // Keep floating-point samples unclipped for both SDR and HDR paths.
  FloatSamples float_rgb;
  if (pixel_count > 0) {
    if (has_alpha_input) decoded.alpha.resize(pixel_count);
    if (is_float_input) {
      parallel_pixel_blocks(pixel_count, [&](size_t begin, size_t end) {
        for (size_t p = begin; p < end; ++p) {
          const float a = has_alpha_input ? raw_f32[p * raw_channels + (raw_channels - 1u)] : 1.0f;
          const float unp = (has_alpha_input && black_alpha_premultiplied) ? (a > 0.0f ? 1.0f / a : 0.0f) : 1.0f;
          if (has_alpha_input) decoded.alpha[p] = static_cast<uint16_t>(std::lround(std::clamp(a, 0.0f, 1.0f) * 65535.0f));
          for (size_t c = 0; c < (is_gray_input ? 1u : 3u); ++c) {
            auto& v = raw_f32[p * raw_channels + c];
            v = std::isfinite(v) ? v * unp : 0.0f;
          }
        }
      });
      float_rgb = raw_channels == 3u ? FloatSamples(raw_f32)
          : FloatSamples(pixel_count * 3u, [&](size_t i) {
              return raw_f32[(i / 3u) * raw_channels + (is_gray_input ? 0u : i % 3u)];
            });
    } else if (raw_channels == 3u) {
      decoded.rgb = std::move(raw_u16);
    } else {
      decoded.rgb.resize(pixel_count * 3u);
      parallel_pixel_blocks(pixel_count, [&](size_t begin, size_t end) {
        for (size_t p = begin; p < end; ++p) {
          const uint32_t a = has_alpha_input ? raw_u16[p * raw_channels + (raw_channels - 1u)] : 65535u;
          if (has_alpha_input) decoded.alpha[p] = static_cast<uint16_t>(a);
          for (size_t c = 0; c < 3; ++c) {
            uint32_t v = raw_u16[p * raw_channels + (is_gray_input ? 0u : c)];
            if (has_alpha_input && black_alpha_premultiplied) {
              v = a ? std::min(65535u, (v * 65535u + a / 2u) / a) : 0u;
            }
            decoded.rgb[p * 3u + c] = static_cast<uint16_t>(v);
          }
        }
      });
    }
  }
  std::vector<uint16_t>().swap(raw_u16);
  std::array<double, 8> custom_hdr_xy{};
  if (decoded.info.asset_kind != "direct-hdr") {
    const bool orig_icc_hdr = parsed_orig_icc.valid && !parsed_orig_icc.is_cmyk && hdr_transfer(parsed_orig_icc.transfer);
    const bool struct_hdr = structured_available &&
        (color.color_space == JXL_COLOR_SPACE_RGB || color.color_space == JXL_COLOR_SPACE_GRAY) &&
        hdr_transfer(static_cast<uint16_t>(color.transfer_function));
    if (orig_icc_hdr || struct_hdr) {
      std::array<double, 9> test_m{};
      std::array<double, 3> test_w{};
      const bool has_custom_xy = struct_hdr && color.color_space == JXL_COLOR_SPACE_RGB &&
          (jxl_primaries(color) == 0 || color.white_point != JXL_WHITE_POINT_D65);
      const bool has_icc_matrix = orig_icc_hdr && !parsed_orig_icc.is_gray &&
          icc_rgb_to_rec2020_and_luma(original_icc, test_m, test_w);
      if (has_custom_xy) {
        custom_hdr_xy = {color.white_point_xy[0], color.white_point_xy[1],
                         color.primaries_red_xy[0], color.primaries_red_xy[1],
                         color.primaries_green_xy[0], color.primaries_green_xy[1],
                         color.primaries_blue_xy[0], color.primaries_blue_xy[1]};
      }
      if (has_custom_xy || has_icc_matrix || (orig_icc_hdr && parsed_orig_icc.is_gray) || (struct_hdr && color.color_space == JXL_COLOR_SPACE_GRAY)) {
        decoded.info.asset_kind = "direct-hdr";
        decoded.info.transfer = struct_hdr ? static_cast<uint16_t>(color.transfer_function) : parsed_orig_icc.transfer;
        decoded.info.transfer_kind = public_transfer_kind(decoded.info.transfer);
        decoded.info.primaries = struct_hdr ? (color.color_space == JXL_COLOR_SPACE_GRAY ? 1 : jxl_primaries(color))
                                            : parsed_orig_icc.primaries;
        decoded.info.resolved_signaling_source = decoded.info.color_signal_kind = struct_hdr ? "Native" : "ICC";
      }
    }
  }
  if (decoded.info.asset_kind != "direct-hdr") {
    sdr_input_color(decoded.info, original_icc, true);
    if (structured_available && color.color_space == JXL_COLOR_SPACE_RGB &&
        (jxl_primaries(color) == 0 || color.white_point != JXL_WHITE_POINT_D65)) {
      decoded.info.primaries = 0;
      decoded.info.resolved_signaling_source = decoded.info.color_signal_kind = "JPEG XL custom chromaticities";
    }
    if (structured_available && color.transfer_function == JXL_TRANSFER_FUNCTION_GAMMA) {
      decoded.info.transfer = 0;
    }
    decoded.info.full_range = decoded.info.range_known = true;
    SdrColorEncoding input_color;
    if (!pixel_icc.empty()) {
      input_color.icc = pixel_icc;
    } else if (pixel_structured) {
      const auto cp = jxl_primaries(pixel_color);
      input_color.primaries = cp ? cp : 1;
      input_color.transfer = static_cast<uint16_t>(pixel_color.transfer_function);
      if (pixel_color.transfer_function == JXL_TRANSFER_FUNCTION_GAMMA) {
        if (!std::isfinite(pixel_color.gamma) || pixel_color.gamma <= 0.0) {
          throw std::runtime_error("invalid JPEG XL gamma value");
        }
        input_color.gamma = 1.0 / pixel_color.gamma;
        input_color.transfer = 0;
      } else if (!specified_cicp(input_color.transfer)) {
        input_color.transfer = 13;
      }
      if (pixel_color.color_space == JXL_COLOR_SPACE_RGB &&
          (cp == 0 || pixel_color.white_point != JXL_WHITE_POINT_D65)) {
        input_color.xy = {pixel_color.white_point_xy[0], pixel_color.white_point_xy[1],
                          pixel_color.primaries_red_xy[0], pixel_color.primaries_red_xy[1],
                          pixel_color.primaries_green_xy[0], pixel_color.primaries_green_xy[1],
                          pixel_color.primaries_blue_xy[0], pixel_color.primaries_blue_xy[1]};
      }
    } else {
      throw std::runtime_error("cannot determine JPEG XL decoded pixel color encoding");
    }
    decode_sdr_rgb(decoded, options, input_color, float_rgb);
    return decoded;
  }
  // Direct HDR path: interpret decoded pixels using DATA profile (pixel_color / pixel_icc).
  if (!is_float_input && (decoded.info.bit_depth > 16 || decoded.info.bit_depth == 0)) {
    throw std::runtime_error("JPEG XL direct HDR integer storage exceeds the supported 16-bit precision");
  }
  const uint16_t data_tc = pixel_structured ? static_cast<uint16_t>(pixel_color.transfer_function) : decoded.info.transfer;
  const uint16_t data_cp = pixel_structured ? (pixel_color.color_space == JXL_COLOR_SPACE_GRAY ? 1 : jxl_primaries(pixel_color))
                                            : decoded.info.primaries;
  if (options == DecodeOptions{} && !pixel_icc.empty() && !parsed_orig_icc.is_gray) {
    const uint16_t icc_tc = hdr_transfer(data_tc) ? data_tc : decoded.info.transfer;
    if (convert_hdr_with_icc_to_rec2020_pq(decoded, pixel_icc, icc_tc, float_rgb)) {
      return decoded;
    }
  }
  std::array<double, 8> data_xy = custom_hdr_xy;
  if (pixel_structured && pixel_color.color_space == JXL_COLOR_SPACE_RGB &&
      (jxl_primaries(pixel_color) == 0 || pixel_color.white_point != JXL_WHITE_POINT_D65)) {
    data_xy = {pixel_color.white_point_xy[0], pixel_color.white_point_xy[1],
               pixel_color.primaries_red_xy[0], pixel_color.primaries_red_xy[1],
               pixel_color.primaries_green_xy[0], pixel_color.primaries_green_xy[1],
               pixel_color.primaries_blue_xy[0], pixel_color.primaries_blue_xy[1]};
  }
  if (options != DecodeOptions{}) {
    SdrColorEncoding signal;
    signal.primaries = data_cp;
    signal.transfer = data_tc;
    signal.xy = data_xy;
    if (!pixel_structured && !parsed_orig_icc.is_gray) signal.icc = pixel_icc;
    if (data_tc == 8 && options.color.transfer == InputTransfer::automatic)
      signal.signal_scale = (basic.intensity_target > 0 ? basic.intensity_target : 255.0) / 80.0;
    interpret_rgb(decoded, options, signal, float_rgb);
    return decoded;
  }
  if (pixel_structured && data_tc == 8) {
    // Decoded pixels are linear light scaled to intensity_target nits (e.g. XYB fallback).
    const double nits_scale = basic.intensity_target > 0.0f ? static_cast<double>(basic.intensity_target) : 255.0;
    const bool use_custom = data_xy[1] > 1e-6;
    const auto matrix = use_custom ? rgb_to_rec2020_matrix(data_xy)
        : data_cp == 12 ? kP3ToRec2020
        : data_cp == 1 ? kRec709ToRec2020
        : data_cp == 9 ? std::array<double, 9>{1, 0, 0, 0, 1, 0, 0, 0, 1}
        : rgb_to_rec2020_matrix(chromaticities_for_primaries(data_cp));
    if (!float_rgb.empty()) decoded.rgb.resize(float_rgb.size());
    const size_t count = decoded.rgb.size() / 3u;
    parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
      for (size_t p = begin; p < end; ++p) {
        const double r = (float_rgb.empty() ? decoded.rgb[p * 3u + 0u] / 65535.0 : static_cast<double>(float_rgb[p * 3u + 0u])) * nits_scale;
        const double g = (float_rgb.empty() ? decoded.rgb[p * 3u + 1u] / 65535.0 : static_cast<double>(float_rgb[p * 3u + 1u])) * nits_scale;
        const double b = (float_rgb.empty() ? decoded.rgb[p * 3u + 2u] / 65535.0 : static_cast<double>(float_rgb[p * 3u + 2u])) * nits_scale;
        const auto rec2020 = apply_gamut_matrix(matrix, r, g, b);
        for (size_t c = 0; c < 3u; ++c) {
          decoded.rgb[p * 3u + c] = static_cast<uint16_t>(std::llround(
              transfer::nits_to_pq(std::clamp(rec2020[c], 0.0, 10000.0)) * 65535.0));
        }
      }
    });
    return decoded;
  }
  const bool is_hlg = data_tc == 18 || (!pixel_structured && decoded.info.transfer == 18);
  if (!float_rgb.empty()) {
    const bool use_custom = data_xy[1] > 1e-6;
    const auto xy = use_custom ? data_xy : chromaticities_for_primaries(data_cp);
    const bool need_matrix = use_custom ||
        (data_cp != 9 && data_cp != 0 && data_cp != 2 && xy[1] > 1e-6);
    const auto matrix = use_custom ? rgb_to_rec2020_matrix(data_xy)
        : data_cp == 12 ? kP3ToRec2020
        : data_cp == 1 ? kRec709ToRec2020
        : need_matrix ? rgb_to_rec2020_matrix(xy)
        : std::array<double, 9>{1, 0, 0, 0, 1, 0, 0, 0, 1};
    const auto luma_weights = use_custom ? luminance_weights_for_xy(data_xy)
                                         : luminance_weights_for_primaries(data_cp);
    decoded.rgb.resize(float_rgb.size());
    const size_t count = float_rgb.size() / 3u;
    parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
      for (size_t p = begin; p < end; ++p) {
        const size_t idx = p * 3u;
        std::array<double, 3> nits{};
        if (is_hlg) {
          const std::array<double, 3> sig{
              std::isfinite(float_rgb[idx + 0u]) ? static_cast<double>(float_rgb[idx + 0u]) : 0.0,
              std::isfinite(float_rgb[idx + 1u]) ? static_cast<double>(float_rgb[idx + 1u]) : 0.0,
              std::isfinite(float_rgb[idx + 2u]) ? static_cast<double>(float_rgb[idx + 2u]) : 0.0};
          nits = transfer::hlg_to_linear_nits(sig, luma_weights);
        } else {
          for (size_t c = 0; c < 3u; ++c) {
            const float s = float_rgb[idx + c];
            nits[c] = std::isfinite(s) ? transfer::pq_to_nits(static_cast<double>(s)) : 0.0;
          }
        }
        const auto rec2020 = need_matrix
            ? apply_gamut_matrix(matrix, nits[0], nits[1], nits[2])
            : nits;
        for (size_t c = 0; c < 3u; ++c) {
          decoded.rgb[idx + c] = static_cast<uint16_t>(std::llround(
              transfer::nits_to_pq(std::clamp(rec2020[c], 0.0, 10000.0)) * 65535.0));
        }
      }
    });
    return decoded;
  }
  if (is_hlg) {
    convert_hlg_to_rec2020_pq(decoded.rgb, data_cp, data_xy);
  } else {
    convert_pq_to_rec2020_pq(decoded.rgb, data_cp, data_xy);
  }
  return decoded;
#else
  if (decoded.info.asset_kind != "direct-hdr") {
    return decoded;
  }
  if (decoded.info.has_alpha && !decoded.rgb.empty()) {
    const size_t count = decoded.rgb.size() / 4;
    decoded.alpha.resize(count);
    for (size_t p = 0; p < count; ++p) {
      const uint32_t a = decoded.alpha[p] = decoded.rgb[p * 4 + 3];
      for (size_t c = 0; c < 3; ++c) {
        uint32_t value = decoded.rgb[p * 4 + c];
        if (basic.alpha_premultiplied)
          value = a ? (std::min(value, a) * 65535u + a / 2) / a : 0;
        decoded.rgb[p * 3 + c] = static_cast<uint16_t>(value);
      }
    }
    decoded.rgb.resize(count * 3);
  }
  if (decoded.info.bit_depth > 16 || decoded.info.bit_depth == 0) {
    throw std::runtime_error("JPEG XL direct HDR integer storage exceeds the supported 16-bit precision");
  }
  if (decoded.info.transfer == 18) {
    convert_hlg_to_rec2020_pq(decoded.rgb, decoded.info.primaries);
  } else if (decoded.info.primaries == 12) {
    convert_p3_pq_to_rec2020_pq(decoded.rgb);
  } else if (decoded.info.primaries == 1) {
    convert_rec709_pq_to_rec2020_pq(decoded.rgb);
  }
  return decoded;
#endif
}

Verification verify_gainmap_jxl(const std::filesystem::path& path, const DecodedImage& decoded,
                                const ConversionOptions& options,
                                std::atomic_bool* cancel) {
  const auto reconstructed = gainmap::reconstruct_iso_gainmap_jxl(path, cancel);
  return verify_rgb_gainmap(reconstructed, &decoded, options.gainmap_scale, false);

}

}  // namespace hdrbridge::detail
