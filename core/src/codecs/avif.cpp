#include "codecs/heic_tmap.h"
#include "codecs/gainmap/heif.h"
#include "codecs/verification_stats.h"
#include "codecs/avif.h"
#include "codecs/heif_helpers.h"
#include "codecs/gainmap/avif.h"
#include "color/gamut.h"
#include "color/gainmap_base.h"
#include "color/icc_profile.h"
#include "color/pq.h"
#include "codecs/gainmap/verification.h"
#include "color/signaling.h"
#include "infrastructure/files.h"
#include "infrastructure/pixel_workers.h"
#include "metadata/exif_payload.h"
#include "hdrbridge_threads.h"
#include <avif/avif.h>
#include <libheif/heif_tiling.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace hdrbridge::detail {

struct AvifImageDeleter { void operator()(avifImage* p) const { avifImageDestroy(p); } };
struct AvifGainMapDeleter { void operator()(avifGainMap* p) const { avifGainMapDestroy(p); } };
struct AvifEncoderDeleter { void operator()(avifEncoder* p) const { avifEncoderDestroy(p); } };
using AvifImagePtr = std::unique_ptr<avifImage, AvifImageDeleter>;
using AvifGainMapPtr = std::unique_ptr<avifGainMap, AvifGainMapDeleter>;
using AvifEncoderPtr = std::unique_ptr<avifEncoder, AvifEncoderDeleter>;

static void write_heif(const std::filesystem::path& path, heif_context* context, heif_image_handle* handle,
                       const DecodedImage& decoded, const ConversionOptions& options,
                       uint32_t width, uint32_t height, const ToneMapItems* tone = nullptr) {
  if (options.copy_exif && !decoded.exif.empty()) {
    const auto exif = exif_tiff_payload(decoded.exif, width, height);
    if (!exif.empty()) {
      if (exif.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        throw std::runtime_error("Exif metadata too large for HEIF");
      }
      require_heif(heif_context_add_exif_metadata(context, handle,
                                                   exif.data(), static_cast<int>(exif.size())),
                   "copy Exif to HEIF");
    }
  }
  if (options.copy_xmp && !decoded.xmp.empty()) {
    if (decoded.xmp.size() > static_cast<size_t>(std::numeric_limits<int>::max())) throw std::runtime_error("XMP metadata too large for HEIF");
    require_heif(heif_context_add_XMP_metadata(context, handle, decoded.xmp.data(), static_cast<int>(decoded.xmp.size())),
                 "copy XMP to HEIF");
  }
  std::vector<uint8_t> encoded_file;
  heif_writer writer{};
  writer.writer_api_version = 1;
  writer.write = [](heif_context*, const void* data, size_t size,
                    void* userdata) noexcept -> heif_error {
    try {
      auto& output = *static_cast<std::vector<uint8_t>*>(userdata);
      const auto* begin = static_cast<const uint8_t*>(data);
      output.insert(output.end(), begin, begin + size);
      return {heif_error_Ok, heif_suberror_Unspecified, "Success"};
    } catch (...) {
      return {heif_error_Encoding_error, heif_suberror_Unspecified,
              "Cannot buffer encoded HEIF"};
    }
  };
  require_heif(heif_context_write(context, &writer, &encoded_file),
               "serialize HEIF");
  if (tone) finish_tone_map(encoded_file, *tone);
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) throw std::runtime_error("cannot open HEIF output");
  output.write(reinterpret_cast<const char*>(encoded_file.data()),
               static_cast<std::streamsize>(encoded_file.size()));
  if (!output) throw std::runtime_error("cannot write HEIF output");
}

static const char* sampling(const ConversionOptions& options) {
  if (!options.chroma.empty()) return options.chroma.c_str();
  return options.mode == "heif-pq10" && options.output_representation == "gainmap" ? "420" : "444";
}

static HeifEncoderPtr hevc_encoder(heif_context* context, int quality, const ConversionOptions& options) {
  heif_encoder* raw = nullptr;
  require_heif(heif_context_get_encoder_for_format(context, heif_compression_HEVC, &raw), "get HEVC encoder");
  HeifEncoderPtr encoder(raw);
  require_heif(heif_encoder_set_lossy_quality(raw, std::clamp(quality, 1, 100)), "set HEVC quality");
  require_heif(heif_encoder_set_parameter_string(raw, "chroma", sampling(options)), "set HEVC chroma");
  static constexpr const char* presets[]{"placebo", "veryslow", "slower", "slow", "medium",
                                         "fast", "faster", "veryfast", "superfast", "ultrafast"};
  require_heif(heif_encoder_set_parameter_string(raw, "preset", presets[std::clamp(options.heif_speed, 0, 9)]), "set HEVC preset");
  const auto threads = std::to_string(default_worker_count());
  require_heif(heif_encoder_set_parameter_string(raw, "x265:pools", threads.c_str()), "set HEVC threads");
  return encoder;
}

static bool use_heif_grid(const ConversionOptions& options, uint32_t width, uint32_t height) {
  if (options.mode != "heif-pq10") return false;
  // libheif's x265 plugin rounds each dimension up to an even size of at least 64.
  constexpr auto padded = [](uint64_t n) { return std::max<uint64_t>(64, n + (n & 1)); };
  if (padded(width) * padded(height) > 142606336ULL) {
    if (options.heif_grid == false)
      throw std::runtime_error("HEIF layer exceeds the x265 single-image limit of 142606336 pixels. Remove --no-heif-grid.");
    return true;
  }
  return options.heif_grid.value_or(std::string_view(sampling(options)) != "444") &&
         std::max(width, height) > 4096;
}

// Keep the grid's exact display size. Tile edges align to full chroma samples
// and coding units, so only the right and bottom of the last tiles need padding.
template<class MakeTile>
static HandlePtr encode_layer(heif_context* context, heif_encoder* encoder, heif_color_profile_nclx* profile,
                              uint32_t width, uint32_t height, const ConversionOptions& options, MakeTile make_tile) {
  HeifEncodingOptionsPtr encoding(heif_encoding_options_alloc());
  if (!encoding) throw std::bad_alloc();
  encoding->output_nclx_profile = profile;
  heif_image_handle* raw = nullptr;
  if (!use_heif_grid(options, width, height)) {
    auto image = make_tile(0, 0, width, height);
    require_heif(heif_context_encode_image(context, image.get(), encoder, encoding.get(), &raw), "encode HEIF layer");
    return HandlePtr(raw);
  }
  auto extent = [](uint32_t n) {
    const uint32_t count = (n - 1) / 2048 + 1;
    return ((n - 1) / count / 64 + 1) * 64;
  };
  const uint32_t w = extent(width), h = extent(height);
  const uint32_t cols = (width - 1) / w + 1, rows = (height - 1) / h + 1;
  if (cols > 256 || rows > 256 || cols * rows > 65535)
    throw std::runtime_error("HEIF grid exceeds item limits");
  require_heif(heif_context_add_grid_image(context, width, height, cols, rows, encoding.get(), &raw),
               "create HEIF grid");
  HandlePtr grid(raw);
  for (uint32_t y = 0; y < rows; ++y) {
    for (uint32_t x = 0; x < cols; ++x) {
      auto tile = make_tile(x * w, y * h, w, h);
      require_heif(heif_context_add_image_tile(context, raw, x, y, tile.get(), encoder), "encode HEIF tile");
    }
  }
  return grid;
}

static HandlePtr encode_hevc_plane(heif_context* context, const avifImage& yuv, int quality,
                                   bool gain, const ConversionOptions& options) {
  NclxPtr profile(heif_nclx_color_profile_alloc());
  if (!profile) throw std::bad_alloc();
  profile->color_primaries = static_cast<heif_color_primaries>(gain ? 2 : yuv.colorPrimaries);
  profile->transfer_characteristics = static_cast<heif_transfer_characteristics>(gain ? 2 : 13);
  profile->matrix_coefficients = static_cast<heif_matrix_coefficients>(6);
  profile->full_range_flag = 1;
  auto encoder = hevc_encoder(context, quality, options);
  const auto chroma = yuv.yuvFormat == AVIF_PIXEL_FORMAT_YUV420 ? heif_chroma_420 :
                      yuv.yuvFormat == AVIF_PIXEL_FORMAT_YUV422 ? heif_chroma_422 : heif_chroma_444;
  return encode_layer(context, encoder.get(), profile.get(), yuv.width, yuv.height, options,
      [&](uint32_t left, uint32_t top, uint32_t width, uint32_t height) {
    heif_image* raw = nullptr;
    require_heif(heif_image_create(width, height, heif_colorspace_YCbCr, chroma, &raw), "create HEVC tile");
    ImagePtr image(raw);
    require_heif(heif_image_set_nclx_color_profile(raw, profile.get()), "set HEVC NCLX");
    const uint32_t bytes = yuv.depth > 8 ? 2 : 1;
    for (int c = 0; c < 3; ++c) {
      const auto channel = c == 0 ? heif_channel_Y : c == 1 ? heif_channel_Cb : heif_channel_Cr;
      const uint32_t sx = c && chroma != heif_chroma_444 ? 2 : 1;
      const uint32_t sy = c && chroma == heif_chroma_420 ? 2 : 1;
      const uint32_t w = (width + sx - 1) / sx, h = (height + sy - 1) / sy;
      const uint32_t valid = std::min(w, (yuv.width - left + sx - 1) / sx);
      require_heif(heif_image_add_plane(raw, channel, w, h, yuv.depth), "allocate HEVC plane");
      int stride = 0;
      auto* dst = heif_image_get_plane(raw, channel, &stride);
      if (!dst || stride < 0 || uint32_t(stride) < w * bytes || !yuv.yuvPlanes[c] ||
          yuv.yuvRowBytes[c] < (left / sx + valid) * bytes) throw std::runtime_error("Invalid HEVC plane");
      for (uint32_t y = 0; y < h; ++y) {
        const auto row = std::min(top / sy + y, (yuv.height - 1) / sy);
        const auto* src = yuv.yuvPlanes[c] + size_t(row) * yuv.yuvRowBytes[c] + left / sx * bytes;
        auto* out = dst + size_t(y) * stride;
        std::memcpy(out, src, valid * bytes);
        for (uint32_t x = valid; x < w; ++x) std::memcpy(out + x * bytes, src + (valid - 1) * bytes, bytes);
      }
    }
    return image;
  });
}

void encode_avif(const std::filesystem::path& path, const DecodedImage& decoded,
                 const ConversionOptions& options, const std::vector<uint16_t>& pixels) {
  NclxPtr profile(heif_nclx_color_profile_alloc());
  if (!profile) throw std::bad_alloc();
  profile->color_primaries = static_cast<heif_color_primaries>(
      options.output_gamut == "rec709" ? 1 : options.output_gamut == "p3" ? 12 : 9);
  profile->transfer_characteristics = static_cast<heif_transfer_characteristics>(
      options.output_transfer == "hlg" ? 18 : 16);
  profile->matrix_coefficients = static_cast<heif_matrix_coefficients>(9);
  profile->full_range_flag = 1;
  ContextPtr context(heif_context_alloc());
  if (!context) throw std::bad_alloc();
  const int quality = std::clamp(static_cast<int>(std::lround(options.image_quality * 100.0f)), 1, 100);
  HeifEncoderPtr encoder;
  if (options.mode == "heif-pq10") {
    encoder = hevc_encoder(context.get(), quality, options);
  } else {
    heif_encoder* raw_encoder = nullptr;
    require_heif(heif_context_get_encoder_for_format(context.get(), heif_compression_AV1, &raw_encoder),
                 "get AV1 encoder for direct PQ AVIF");
    encoder.reset(raw_encoder);
    require_heif(heif_encoder_set_lossy_quality(encoder.get(), quality), "set direct PQ AVIF quality");
    require_heif(heif_encoder_set_parameter_integer(encoder.get(), "speed",
        std::clamp(options.avif_speed, 0, 9)), "set direct AVIF encoder speed");
    require_heif(heif_encoder_set_parameter_string(encoder.get(), "chroma", sampling(options)), "set direct AVIF chroma");
    require_heif(heif_encoder_set_parameter_string(encoder.get(), "aom:enable-global-motion", "0"),
                 "disable AVIF global motion search");
    for (auto parameter = heif_encoder_list_parameters(encoder.get()); *parameter; ++parameter) {
      if (std::strcmp(heif_encoder_parameter_get_name(*parameter), "threads") != 0) continue;
      int has_min = 0, has_max = 0, minimum = 1, maximum = std::numeric_limits<int>::max();
      int value_count = 0;
      const int* values = nullptr;
      require_heif(heif_encoder_parameter_get_valid_integer_values(*parameter,
          &has_min, &has_max, &minimum, &maximum, &value_count, &values),
          "query AVIF encoder thread range");
      int threads = static_cast<int>(default_worker_count());
      if (has_min) threads = std::max(threads, minimum);
      if (has_max) threads = std::min(threads, maximum);
      if (value_count > 0) {
        int nearest = values[0];
        for (int index = 1; index < value_count; ++index) {
          if (std::abs(values[index] - threads) < std::abs(nearest - threads)) nearest = values[index];
        }
        threads = nearest;
      }
      require_heif(heif_encoder_set_parameter_integer(encoder.get(), "threads", threads),
                   "set direct HDR AVIF worker budget");
      break;
    }
  }
  const uint32_t depth = options.bit_depth;
  const uint32_t maximum = (1u << depth) - 1u;
  auto handle = encode_layer(context.get(), encoder.get(), profile.get(), decoded.info.width, decoded.info.height,
                             options,
                             [&](uint32_t left, uint32_t top, uint32_t w, uint32_t h) {
    heif_image* raw = nullptr;
    require_heif(heif_image_create(w, h, heif_colorspace_RGB, heif_chroma_interleaved_RRGGBB_LE, &raw),
                 "create direct HEIF tile");
    ImagePtr image(raw);
    require_heif(heif_image_set_nclx_color_profile(raw, profile.get()), "set direct HEIF NCLX");
    if (options.diagnostic_icc_only) {
      const auto icc = make_windows_compatible_pq_icc(options.output_gamut == "p3");
      require_heif(heif_image_set_raw_color_profile(raw, "rICC", icc.data(), icc.size()), "set ICC-only HEIF profile");
    }
    require_heif(heif_image_add_plane(raw, heif_channel_interleaved, w, h, depth), "allocate direct HEIF plane");
    int stride = 0;
    auto* plane = heif_image_get_plane(raw, heif_channel_interleaved, &stride);
    if (!plane || stride < 0 || uint32_t(stride) < w * 6u) throw std::runtime_error("Invalid direct HEIF plane");
    const size_t valid = size_t(std::min(w, decoded.info.width - left)) * 3;
    parallel_row_blocks(h, w, [&](size_t begin, size_t end) {
      for (size_t y = begin; y < end; ++y) {
        auto* row = reinterpret_cast<uint16_t*>(plane + y * stride);
        const auto sy = std::min<size_t>(top + y, decoded.info.height - 1);
        const auto* src = pixels.data() + (sy * decoded.info.width + left) * 3;
        for (size_t i = 0; i < valid; ++i) row[i] = static_cast<uint16_t>((src[i] * maximum + 32767u) / 65535u);
        for (size_t i = valid; i < size_t(w) * 3; ++i) row[i] = row[i - 3];
      }
    });
    return image;
  });
  write_heif(path, context.get(), handle.get(), decoded, options, decoded.info.width, decoded.info.height);
}

static void require_avif_result(avifResult result, const avifDiagnostics& diagnostics,
                         const char* operation) {
  if (result == AVIF_RESULT_OK) return;
  std::string message = std::string(operation) + ": " + avifResultToString(result);
  if (diagnostics.error[0]) message += " (" + std::string(diagnostics.error) + ")";
  throw std::runtime_error(message);
}

static void assign_rgb16(avifRGBImage& rgb, const std::vector<uint16_t>& pixels,
                  uint32_t width, uint32_t height) {
  rgb.width = width;
  rgb.height = height;
  rgb.depth = 16;
  rgb.format = AVIF_RGB_FORMAT_RGB;
  rgb.pixels = reinterpret_cast<uint8_t*>(const_cast<uint16_t*>(pixels.data()));
  rgb.rowBytes = width * 3u * sizeof(uint16_t);
  rgb.avoidLibYUV = AVIF_TRUE;
  rgb.chromaDownsampling = AVIF_CHROMA_DOWNSAMPLING_BEST_QUALITY;
}

void build_simple_gainmap_pair(const DecodedImage& decoded,
                               const std::string& output_gamut,
                               std::vector<uint16_t>& out_sdr_srgb16,
                               std::vector<uint16_t>* out_hdr_pq16, bool reinhard) {
  const GainMapSource source(decoded, output_gamut);
  const bool needs_gamut = output_gamut != "rec2020";
  const size_t pixel_count = static_cast<size_t>(decoded.info.width) * decoded.info.height;
  const bool supplied = !out_sdr_srgb16.empty();
  if (supplied && !out_hdr_pq16) return;
  const auto curve = source.curve(pixel_count, supplied || reinhard);
  out_sdr_srgb16.resize(pixel_count * 3u);
  if (out_hdr_pq16) out_hdr_pq16->resize(pixel_count * 3u);

  parallel_pixel_blocks(pixel_count, [&](size_t begin, size_t end) {
    for (size_t p = begin; p < end; ++p) {
      const size_t idx = p * 3u;
      const auto nits = source.rgb(idx);
      if (out_hdr_pq16) {
        for (size_t c = 0; c < 3; ++c) {
          (*out_hdr_pq16)[idx + c] = needs_gamut
              ? static_cast<uint16_t>(std::llround(forward_pq(nits[c]) * 65535.0))
              : decoded.rgb[idx + c];
        }
      }
      if (!supplied) write_gainmap_base(nits, curve.scale(nits), out_sdr_srgb16.data() + idx);
    }
  });
}

#ifdef AVIF_GAIN_MAP_ROWS
static avifResult dispatch_gain_rows(uint32_t width, uint32_t height, avifGainMapRows rows, void* context) noexcept {
  try {
    parallel_row_blocks(height, width, [&](size_t begin, size_t end) {
      rows(context, static_cast<uint32_t>(begin), static_cast<uint32_t>(end));
    });
    return AVIF_RESULT_OK;
  } catch (...) {
    // Do not unwind through libavif. Each row is independent and safe to retry.
    rows(context, 0, height);
    return AVIF_RESULT_OK;
  }
}
#endif

// libavif declines to scale source planes wider or taller than 16384.
// Average the encoded YUV samples in complete or partial 2x2 / 4x4 boxes.
static void reduce_large_gain_map(avifGainMap& gain, uint32_t scale) {
  const auto* src = gain.image;
  AvifImagePtr dst(avifImageCreateEmpty());
  if (!dst) throw std::bad_alloc();
  require_avif_result(avifImageCopy(dst.get(), src, 0), {}, "copy gain map properties");
  dst->width = (src->width - 1) / scale + 1;
  dst->height = (src->height - 1) / scale + 1;
  require_avif_result(avifImageAllocatePlanes(dst.get(), AVIF_PLANES_YUV), {}, "allocate reduced gain map");
  for (int c = 0; c < 3; ++c) {
    if (!src->yuvPlanes[c]) continue;
    const auto w = avifImagePlaneWidth(src, c), h = avifImagePlaneHeight(src, c);
    const auto out_w = avifImagePlaneWidth(dst.get(), c), out_h = avifImagePlaneHeight(dst.get(), c);
    auto reduce = [&]<class Sample>() {
      parallel_row_blocks(out_h, w, [&](size_t begin, size_t end) {
        for (size_t y = begin; y < end; ++y) {
          auto* out = reinterpret_cast<Sample*>(dst->yuvPlanes[c] + y * dst->yuvRowBytes[c]);
          const size_t rows = std::min<size_t>(scale, h - y * scale);
          for (uint32_t x = 0; x < out_w; ++x) {
            const uint32_t cols = std::min(scale, w - x * scale);
            uint32_t sum = 0;
            for (size_t j = 0; j < rows; ++j) {
              const auto* row = reinterpret_cast<const Sample*>(src->yuvPlanes[c] + (y * scale + j) * src->yuvRowBytes[c]);
              for (uint32_t i = 0; i < cols; ++i) sum += row[x * scale + i];
            }
            const auto count = rows * cols;
            out[x] = static_cast<Sample>((sum + count / 2) / count);
          }
        }
      });
    };
    if (src->depth == 8) reduce.operator()<uint8_t>();
    else reduce.operator()<uint16_t>();
  }
  avifImageDestroy(gain.image);
  gain.image = dst.release();
}

void encode_gainmap_avif_from_pair(const std::filesystem::path& path,
                                   uint32_t width, uint32_t height,
                                   const std::vector<uint16_t>& base_pixels,
                                   const std::vector<uint16_t>& alternate_pixels,
                                   const DecodedImage& metadata_source,
                                   const ConversionOptions& options) {
  if (!width || !height ||
      static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / height) {
    throw std::runtime_error("invalid gain-map AVIF dimensions");
  }
  const size_t pixel_count = static_cast<size_t>(width) * height;
  if (pixel_count > std::numeric_limits<size_t>::max() / 3u) {
    throw std::runtime_error("gain-map AVIF dimensions are too large");
  }
  const size_t expected_samples = pixel_count * 3u;
  if (base_pixels.size() != expected_samples || alternate_pixels.size() != expected_samples) {
    throw std::runtime_error("gain-map AVIF input pixel buffer size mismatch");
  }
  const avifColorPrimaries primaries = static_cast<avifColorPrimaries>(options.output_gamut == "rec709"
      ? AVIF_COLOR_PRIMARIES_BT709
      : options.output_gamut == "p3" ? AVIF_COLOR_PRIMARIES_SMPTE432
                                      : AVIF_COLOR_PRIMARIES_BT2020);

  const bool hevc = options.mode == "heif-pq10";
  const std::string chroma = sampling(options);
  const auto format = chroma == "420" ? AVIF_PIXEL_FORMAT_YUV420 :
                      chroma == "422" ? AVIF_PIXEL_FORMAT_YUV422 : AVIF_PIXEL_FORMAT_YUV444;
  AvifImagePtr base(avifImageCreate(width, height, options.bit_depth, format));
  if (!base) throw std::bad_alloc();
  base->colorPrimaries = primaries;
  base->transferCharacteristics = AVIF_TRANSFER_CHARACTERISTICS_SRGB;
  base->matrixCoefficients = AVIF_MATRIX_COEFFICIENTS_BT601;
  base->yuvRange = AVIF_RANGE_FULL;
  avifRGBImage base_rgb{};
  avifRGBImageSetDefaults(&base_rgb, base.get());
  assign_rgb16(base_rgb, base_pixels, width, height);
  require_avif_result(avifImageRGBToYUV(base.get(), &base_rgb), {},
                      "convert gain-map SDR base to YUV");

  avifRGBImage alternate_rgb = base_rgb;
  assign_rgb16(alternate_rgb, alternate_pixels, width, height);

  AvifGainMapPtr gain(avifGainMapCreate());
  if (!gain) throw std::bad_alloc();
  const uint32_t scale = static_cast<uint32_t>(std::clamp(options.gainmap_scale, 1, 4));
  const bool reduce_large = scale > 1 && std::max(width, height) > 16384;
  const uint32_t map_width = reduce_large ? width : (width - 1) / scale + 1;
  const uint32_t map_height = reduce_large ? height : (height - 1) / scale + 1;
  gain->image = avifImageCreate(map_width, map_height, options.gainmap_bit_depth,
      options.multi_channel_gainmap ? format : AVIF_PIXEL_FORMAT_YUV400);
  if (!gain->image) throw std::bad_alloc();
  gain->image->matrixCoefficients = static_cast<avifMatrixCoefficients>(options.multi_channel_gainmap
      ? AVIF_MATRIX_COEFFICIENTS_BT601 : AVIF_MATRIX_COEFFICIENTS_CHROMA_DERIVED_NCL);
  gain->image->yuvRange = AVIF_RANGE_FULL;
  avifDiagnostics gain_diagnostics{};
#ifdef AVIF_GAIN_MAP_ROWS
  const auto result = avifRGBImageComputeGainMapRows(dispatch_gain_rows,
#else
  const auto result = avifRGBImageComputeGainMap(
#endif
      &base_rgb, primaries, AVIF_TRANSFER_CHARACTERISTICS_SRGB,
      &alternate_rgb, primaries, AVIF_TRANSFER_CHARACTERISTICS_SMPTE2084, gain.get(), &gain_diagnostics);
  require_avif_result(result, gain_diagnostics, "compute ISO gain map");
  // Equal headrooms disable gain even when the SDR base was tone mapped.
  if (!gain->alternateHdrHeadroom.n)
    gain->alternateHdrHeadroom = {1, 128};
  if (reduce_large) reduce_large_gain_map(*gain, scale);
  if (hevc) {
    ContextPtr context(heif_context_alloc());
    if (!context) throw std::bad_alloc();
    const auto primary = encode_hevc_plane(context.get(), *base, int(std::lround(options.image_quality * 100)), false, options);
    const auto auxiliary = encode_hevc_plane(context.get(), *gain->image, options.gainmap_quality, true, options);
    require_heif(heif_context_set_primary_image(context.get(), primary.get()), "set HEIC SDR primary");
    const auto tone = add_tone_map(context.get(), heif_image_handle_get_item_id(primary.get()),
                                   heif_image_handle_get_item_id(auxiliary.get()), *gain, width, height,
                                   static_cast<uint8_t>(primaries));
    write_heif(path, context.get(), primary.get(), metadata_source, options, width, height, &tone);
    return;
  }
  base->gainMap = gain.release();

  if (options.copy_exif && !metadata_source.exif.empty()) {
    const auto exif = exif_tiff_payload(metadata_source.exif, width, height);
    if (!exif.empty()) {
      require_avif_result(avifImageSetMetadataExif(base.get(), exif.data(), exif.size()), {},
                          "set AVIF EXIF metadata");
    }
  }
  if (options.copy_xmp && !metadata_source.xmp.empty()) {
    require_avif_result(avifImageSetMetadataXMP(base.get(), metadata_source.xmp.data(),
                                                metadata_source.xmp.size()), {},
                        "set AVIF XMP metadata");
  }
  AvifEncoderPtr encoder(avifEncoderCreate());
  if (!encoder) throw std::bad_alloc();
  encoder->codecChoice = AVIF_CODEC_CHOICE_AOM;
  require_avif_result(avifEncoderSetCodecSpecificOption(encoder.get(), "enable-global-motion", "0"),
                      encoder->diag, "disable gain-map AVIF global motion search");
  encoder->speed = std::clamp(options.avif_speed, 0, 9);
  encoder->maxThreads = static_cast<int>(default_worker_count());
  encoder->quality = std::clamp(static_cast<int>(std::lround(options.image_quality * 100.0f)), 1, 100);
  encoder->qualityGainMap = std::clamp(options.gainmap_quality, 1, 100);
  encoder->autoTiling = AVIF_TRUE;
  avifRWData encoded = AVIF_DATA_EMPTY;
  require_avif_result(avifEncoderWrite(encoder.get(), base.get(), &encoded), encoder->diag,
                      "encode ISO gain-map AVIF");
  std::vector<uint8_t> bytes(encoded.data, encoded.data + encoded.size);
  avifRWDataFree(&encoded);
  write_file(path, bytes);
}

void encode_gainmap_avif(const std::filesystem::path& path,
                         const DecodedImage& decoded,
                         const ConversionOptions& options) {
  std::vector<uint16_t> base_pixels;
  const bool needs_gamut = options.output_gamut == "p3" || options.output_gamut == "rec709";
  if (!needs_gamut) {
    build_simple_gainmap_pair(decoded, options.output_gamut, base_pixels, nullptr, options.reinhard_base);
    encode_gainmap_avif_from_pair(path, decoded.info.width, decoded.info.height,
                                  base_pixels, decoded.rgb, decoded, options);
    return;
  }
  std::vector<uint16_t> alternate_pixels;
  build_simple_gainmap_pair(decoded, options.output_gamut, base_pixels, &alternate_pixels, options.reinhard_base);
  encode_gainmap_avif_from_pair(path, decoded.info.width, decoded.info.height,
                                base_pixels, alternate_pixels, decoded, options);
}

Verification decode_avif(const std::filesystem::path& path,
                         const std::vector<uint16_t>* expected,
                         bool expect_icc_only, bool hevc, const ConversionOptions* requested) {
  auto opened = open_heif(path);
  SourceInfo info = inspect_opened(path, opened);
  if (info.original_orientation >= 5) std::swap(info.width, info.height);
  Verification v;
  v.width = info.width; v.height = info.height; v.bit_depth = info.bit_depth;
  const std::string codec = hevc ? "HEVC" : "AV1";
  const bool depth_ok = requested ? info.bit_depth == uint32_t(requested->bit_depth)
                                  : info.bit_depth == 10 || info.bit_depth == 12;
  const auto chroma = info.chroma == "4:2:0" ? "420" : info.chroma == "4:2:2" ? "422" :
                      info.chroma == "4:4:4" ? "444" : "";
  const bool chroma_ok = *chroma && (!requested || !std::strcmp(chroma, sampling(*requested)));
  v.pixel_format = codec + " " + std::to_string(info.bit_depth) + "-bit " + info.chroma;
  const bool rec2020 = info.primaries == 9 && info.transfer == 16 && info.matrix == 9 && info.full_range;
  const bool p3 = info.primaries == 12 && info.transfer == 16 && info.matrix == 9 && info.full_range;
  const bool hlg = (info.primaries == 9 || info.primaries == 12) &&
                   info.transfer == 18 && info.matrix == 9 && info.full_range;
  // The bitstream VUI can still signal PQ when the container has only an ICC profile.
  bool icc_hdr = false;
  if (expect_icc_only) {
    heif_color_profile_nclx* raw = nullptr;
    const auto status = heif_image_handle_get_nclx_color_profile(opened.handle.get(), &raw);
    NclxPtr container(raw);
    icc_hdr = status.code == heif_error_Color_profile_does_not_exist && !container &&
              info.icc_present && !info.color_signaling_conflict && info.icc_transfer == 16 &&
              info.icc_primaries == info.primaries && (rec2020 || p3);
  }
  const bool color_ok = expect_icc_only ? icc_hdr : (rec2020 || p3 || hlg);
  v.color_encoding = icc_hdr ? "direct PQ with ICC and matching VUI; container NCLX absent" :
                     rec2020 ? "direct Rec.2020/PQ full-range CICP 9/16/9" :
                     p3 ? "direct Display P3/PQ full-range CICP 12/16/9" :
                     hlg ? (info.primaries == 12 ? "direct Display P3/HLG full-range CICP 12/18/9" :
                                                  "direct Rec.2020/HLG full-range CICP 9/18/9") :
                     "unexpected HEIF color signaling";
  OptionsPtr options(heif_decoding_options_alloc());
  if (!options) throw std::bad_alloc();
  options->convert_hdr_to_8bit = 0; options->ignore_transformations = 0; options->output_image_nclx_profile_passthrough = 1;
  if (!info.is_grid) options->num_codec_threads = static_cast<int>(default_worker_count());
  heif_image* raw = nullptr;
  require_heif(heif_decode_image(opened.handle.get(), &raw, heif_colorspace_RGB,
                                 heif_chroma_interleaved_RRGGBB_LE, options.get()), "decode direct HEIF verification pixels");
  ImagePtr image(raw);
  int stride = 0; const uint8_t* plane = heif_image_get_plane_readonly(image.get(), heif_channel_interleaved, &stride);
  const int bits = heif_image_get_bits_per_pixel_range(image.get(), heif_channel_interleaved);
  // libheif applies container transforms but leaves an EXIF-only orientation to the caller.
  const int width = heif_image_handle_get_width(opened.handle.get());
  const int height = heif_image_handle_get_height(opened.handle.get());
  if (!plane || bits <= 0 || bits > 16 || width <= 0 || height <= 0 ||
      stride < 0 || uint64_t(stride) < uint64_t(width) * 6 ||
      heif_image_get_width(image.get(), heif_channel_interleaved) != width ||
      heif_image_get_height(image.get(), heif_channel_interleaved) != height ||
      !((width == int(info.width) && height == int(info.height)) ||
        (info.original_orientation >= 5 && width == int(info.height) && height == int(info.width))))
    throw std::runtime_error("invalid HEIF verification plane");
  const uint32_t maximum_code = (1u << bits) - 1u;
  const bool extent_ok = !expected || expected->size() == uint64_t(width) * height * 3u;
  const bool measure = measure_reconstruction && expected && extent_ok && !expected->empty();
  const auto stats = scan_verification_rows(height, width, [&](VerificationStats& local, size_t y) {
    const auto* row = reinterpret_cast<const uint16_t*>(plane + y * stride);
    for (size_t i = 0; i < size_t(width) * 3u; ++i) {
      const double expanded = (std::min<uint32_t>(row[i], maximum_code) * 65535u + maximum_code / 2) / maximum_code;
      local.minimum = std::min(local.minimum, expanded);
      local.maximum = std::max(local.maximum, expanded);
      if (measure) local.compare((expanded - (*expected)[y * size_t(width) * 3u + i]) / 65535.0);
    }
  });
  v.range_measured = true;
  v.min_value = stats.minimum;
  v.max_value = stats.maximum;
  if (measure) {
    v.reconstruction_space = info.transfer == 18 ? "normalized HLG RGB" : "normalized PQ RGB";
    v.reconstruction_rmse = std::sqrt(double(stats.squared / expected->size()));
    v.reconstruction_max_abs_error = stats.max_error;
  }
  v.checks.push_back(info.width && info.height ? "HEIF dimensions parse" : "HEIF dimensions missing");
  v.checks.push_back(info.codec == codec ? codec + " codec confirmed" : "Unexpected codec: " + info.codec);
  v.checks.push_back(depth_ok ? std::to_string(info.bit_depth) + "-bit samples" : "Unexpected bit depth");
  v.checks.push_back(chroma_ok ? "Chroma is " + info.chroma : "Unexpected chroma: " + info.chroma);
  v.checks.push_back(v.color_encoding);
  if (measure) v.checks.push_back("normalized RGB code-value reconstruction error recorded");
  v.passed = info.width > 0 && info.height > 0 && depth_ok && chroma_ok && info.codec == codec && color_ok && extent_ok;
  return v;
}

Verification verify_gainmap_avif(const std::filesystem::path& path, const DecodedImage& decoded,
                                 const ConversionOptions& options,
                                std::atomic_bool* cancel) {
  if (options.mode == "heif-pq10")
    return verify_rgb_gainmap(gainmap::reconstruct_heif_gainmap(path, cancel, false, true), &decoded, options.gainmap_scale, false, true);
  const auto reconstructed = gainmap::reconstruct_adobe_tmap_avif(path, cancel);
  return verify_rgb_gainmap(reconstructed, &decoded, options.gainmap_scale, true);

}

}  // namespace hdrbridge::detail
