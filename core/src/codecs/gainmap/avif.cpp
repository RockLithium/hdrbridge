#include "codecs/gainmap/avif.h"
#include "codecs/gainmap/bmff_items.h"
#include "codecs/gainmap/decode_support.h"
#include "codecs/gainmap/extract_support.h"
#include "codecs/gainmap/reconstruction_math.h"
#include "image/orientation.h"
#include "infrastructure/pixel_workers.h"
#include "image/aperture.h"
#include <avif/avif.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <stdexcept>

namespace hdrbridge::gainmap {

using namespace detail;

namespace {

struct AvifDecoderDeleter {
  void operator()(avifDecoder* value) const { avifDecoderDestroy(value); }
};
using AvifDecoderPtr = std::unique_ptr<avifDecoder, AvifDecoderDeleter>;

struct RgbPixels : avifRGBImage {
  explicit RgbPixels(const avifImage* image) : avifRGBImage{} {
    avifRGBImageSetDefaults(this, image);
    format = AVIF_RGB_FORMAT_RGB;
  }
  RgbPixels(const RgbPixels&) = delete;
  RgbPixels& operator=(const RgbPixels&) = delete;
  ~RgbPixels() { avifRGBImageFreePixels(this); }
};

void require_avif(avifResult result, const avifDiagnostics& diagnostics,
                  const char* operation) {
  if (result == AVIF_RESULT_OK) return;
  std::string message(operation);
  message += ": ";
  message += avifResultToString(result);
  if (diagnostics.error[0] != '\0') {
    message += " (";
    message += diagnostics.error;
    message += ')';
  }
  throw std::runtime_error(message);
}

double fraction(avifUnsignedFraction value) {
  return value.d == 0 ? 0.0 : static_cast<double>(value.n) / value.d;
}

double fraction(avifSignedFraction value) {
  return value.d == 0 ? 0.0 : static_cast<double>(value.n) / value.d;
}

hdrbridge::detail::Aperture aperture(const avifImage* image) {
  if (!(image->transformFlags & AVIF_TRANSFORM_CLAP)) return {0, 0, image->width, image->height};
  avifCropRect rect{};
  avifDiagnostics diag{};
  if (!avifCropRectFromCleanApertureBox(&rect, &image->clap, image->width, image->height, &diag))
    throw std::runtime_error("invalid AVIF clean aperture");
  return {rect.x, rect.y, rect.width, rect.height};
}

uint8_t orientation_from_avif(const avifImage* image) {
  if ((image->transformFlags & AVIF_TRANSFORM_IROT) && image->irot.angle == 1) {
    if (image->transformFlags & AVIF_TRANSFORM_IMIR) return image->imir.axis ? 7 : 5;
    return 8;
  }
  if ((image->transformFlags & AVIF_TRANSFORM_IROT) && image->irot.angle == 2) {
    if (image->transformFlags & AVIF_TRANSFORM_IMIR) return image->imir.axis ? 4 : 2;
    return 3;
  }
  if ((image->transformFlags & AVIF_TRANSFORM_IROT) && image->irot.angle == 3) {
    if (image->transformFlags & AVIF_TRANSFORM_IMIR) return image->imir.axis ? 5 : 7;
    return 6;
  }
  if (image->transformFlags & AVIF_TRANSFORM_IMIR) return image->imir.axis ? 2 : 4;
  return 1;
}

AvifDecoderPtr parse_avif(const std::vector<uint8_t>& bytes,
                          bool decode_pixels,
                          avifImageContentTypeFlags content = AVIF_IMAGE_CONTENT_ALL) {
  AvifDecoderPtr decoder(avifDecoderCreate());
  if (!decoder) throw std::bad_alloc();
  decoder->maxThreads = static_cast<int>(codec_worker_count());
  decoder->imageContentToDecode = content;
  require_avif(avifDecoderSetIOMemory(decoder.get(), bytes.data(), bytes.size()),
               decoder->diag, "set AVIF input memory");
  require_avif(avifDecoderParse(decoder.get()), decoder->diag,
               "parse AVIF item graph and gain-map metadata");
  if (!decoder->image || !decoder->image->gainMap) {
    throw std::runtime_error("AVIF does not contain a standards-parsed tmap gain map");
  }
  if (decode_pixels) {
    require_avif(avifDecoderNextImage(decoder.get()), decoder->diag,
                 "decode AVIF base and gain-map items");
    if (!decoder->image->gainMap->image ||
        !decoder->image->gainMap->image->yuvPlanes[AVIF_CHAN_Y]) {
      throw std::runtime_error("AVIF gain-map item was parsed but not decoded");
    }
  }
  return decoder;
}

SourceInfo source_info(const std::filesystem::path& path,
                       const avifImage* image,
                       const ItemGraph& graph) {
  const avifGainMap* gain = image->gainMap;
  SourceInfo info;
  info.path = path;
  info.format = "AVIF";
  info.container_brand = "avif/tmap";
  info.asset_kind = "gain-map-hdr";
  info.gain_map_present = true;
  info.gain_map_default_export_extension = ".png";
  info.gain_map_family = "adobe-iso-tmap";
  info.base_item_id = graph.base;
  info.gain_map_item_id = graph.gain;
  info.tone_map_item_id = graph.tone_map;
  const auto crop = aperture(image);
  info.width = info.base_width = crop.width;
  info.height = info.base_height = crop.height;
  info.base_bit_depth = image->depth;
  info.base_channels = image->yuvFormat == AVIF_PIXEL_FORMAT_YUV400 ? 1u : 3u;
  info.base_codec = "AV1";
  switch (image->colorPrimaries) {
    case AVIF_COLOR_PRIMARIES_BT709: info.base_color_space = "BT.709 / sRGB primaries"; break;
    case AVIF_COLOR_PRIMARIES_BT2020: info.base_color_space = "BT.2020"; break;
    case AVIF_COLOR_PRIMARIES_SMPTE432: info.base_color_space = "Display P3"; break;
    default: info.base_color_space = "Unspecified / other primaries"; break;
  }
  switch (image->transferCharacteristics) {
    case AVIF_TRANSFER_CHARACTERISTICS_BT709: info.base_transfer = "BT.709"; break;
    case AVIF_TRANSFER_CHARACTERISTICS_SRGB: info.base_transfer = "sRGB"; break;
    case AVIF_TRANSFER_CHARACTERISTICS_LINEAR: info.base_transfer = "Linear"; break;
    case AVIF_TRANSFER_CHARACTERISTICS_SMPTE2084: info.base_transfer = "PQ / ST 2084"; break;
    case AVIF_TRANSFER_CHARACTERISTICS_HLG: info.base_transfer = "HLG"; break;
    default: info.base_transfer = "Unspecified / other transfer"; break;
  }
  if (gain->image) {
    const auto map = crop.scaled(image->width, image->height, gain->image->width, gain->image->height);
    info.gain_map_width = map.width;
    info.gain_map_height = map.height;
  }
  info.gain_map_channels = gain->image &&
      gain->image->yuvFormat == AVIF_PIXEL_FORMAT_YUV400 ? 1u : 3u;
  if (info.gain_map_width) info.gain_map_scale_x =
      info.base_width / static_cast<double>(info.gain_map_width);
  if (info.gain_map_height) info.gain_map_scale_y =
      info.base_height / static_cast<double>(info.gain_map_height);
  info.codec = "AV1 base + AV1 gain map + tmap derived item";
  info.profile = "ISO 21496-1 gain-map HDR reconstruction";
  info.bit_depth = image->depth;
  info.chroma = avifPixelFormatToString(image->yuvFormat);
  info.pixel_format = info.chroma;
  info.primaries = static_cast<uint16_t>(image->colorPrimaries);
  info.transfer = static_cast<uint16_t>(image->transferCharacteristics);
  info.matrix = static_cast<uint16_t>(image->matrixCoefficients);
  info.full_range = image->yuvRange == AVIF_RANGE_FULL;
  info.range_known = true;
  info.native_color_present = image->colorPrimaries != AVIF_COLOR_PRIMARIES_UNSPECIFIED ||
      image->transferCharacteristics != AVIF_TRANSFER_CHARACTERISTICS_UNSPECIFIED ||
      image->matrixCoefficients != AVIF_MATRIX_COEFFICIENTS_UNSPECIFIED;
  info.color_signal_kind = "AVIF base color signal / tmap metadata";
  if (info.native_color_present) {
    info.native_color_description = "AVIF nclx / AV1 color signal";
    info.native_primaries = info.primaries;
    info.native_transfer = info.transfer;
    info.native_matrix = info.matrix;
    info.native_full_range = info.full_range;
    info.native_range_known = true;
    info.resolved_signaling_source = "Native";
  }
  info.exif_present = image->exif.size > 0;
  info.xmp_present = image->xmp.size > 0;
  info.icc_present = image->icc.size > 0;
  info.base_hdr_headroom = fraction(gain->baseHdrHeadroom);
  info.alternate_hdr_headroom = fraction(gain->alternateHdrHeadroom);
  info.hdr_capacity_min = std::exp2(info.base_hdr_headroom);
  info.hdr_capacity_max = std::exp2(info.alternate_hdr_headroom);
  info.gain_map_uses_base_color_space = gain->useBaseColorSpace != AVIF_FALSE;
  for (size_t channel = 0; channel < 3; ++channel) {
    info.gain_map_min[channel] = fraction(gain->gainMapMin[channel]);
    info.gain_map_max[channel] = fraction(gain->gainMapMax[channel]);
    info.gain_map_gamma[channel] = fraction(gain->gainMapGamma[channel]);
    info.base_offset[channel] = fraction(gain->baseOffset[channel]);
    info.alternate_offset[channel] = fraction(gain->alternateOffset[channel]);
  }
  info.original_orientation = orientation_from_avif(image);
  if (info.original_orientation >= 5) {
    std::swap(info.width, info.height);
    std::swap(info.base_width, info.base_height);
    std::swap(info.gain_map_width, info.gain_map_height);
    std::swap(info.gain_map_scale_x, info.gain_map_scale_y);
  }
  info.orientation_normalized = true;
  return info;
}

// Match libavif's continuous sRGB curve for the base only. The rounded
// IEC constants amplify near-black differences after P3 red/blue cancellation.
static double avif_base_linear(double value) {
  constexpr double a = 0.0550107189475866;
  return value < 12.92 * 0.0030412825601275209 ? value / 12.92
      : std::pow((value + a) / (1.0 + a), 2.4);
}

// Full-width views preserve the horizontal chroma filter. Vertical chroma
// interpolation and gain-map resizing need neighbouring rows.
static bool independent_rows(const avifImage& base, const avifImage& map) {
  return base.width == map.width && base.height == map.height &&
         base.yuvFormat != AVIF_PIXEL_FORMAT_YUV420 && map.yuvFormat != AVIF_PIXEL_FORMAT_YUV420;
}

static avifImage row_view(const avifImage& image, uint32_t y, uint32_t height) {
  const avifCropRect rect{0, y, image.width, height};
  avifImage view{};
  require_avif(avifImageSetViewRect(&view, &image, &rect), {}, "view AVIF rows");
  return view;
}

std::optional<double> independent_formula_check(const avifImage* base_image,
                                 const avifGainMap* gain,
                                 const std::vector<uint16_t>& official) {
  if (!gain->image || gain->image->width != base_image->width ||
      gain->image->height != base_image->height ||
      base_image->colorPrimaries != AVIF_COLOR_PRIMARIES_SMPTE432 ||
      base_image->transferCharacteristics != AVIF_TRANSFER_CHARACTERISTICS_SRGB ||
      !gain->useBaseColorSpace) {
    return std::nullopt;
  }

  RgbPixels base(base_image), map(gain->image);
  const double base_headroom = fraction(gain->baseHdrHeadroom);
  const double alternate_headroom = fraction(gain->alternateHdrHeadroom);
  if (alternate_headroom == base_headroom || base.depth <= 8 || map.depth <= 8)
    return std::nullopt;
  const bool sparse = independent_rows(*base_image, *gain->image);
  if (sparse) base.height = map.height = 1;
  if (avifRGBImageAllocatePixels(&base) != AVIF_RESULT_OK ||
      avifRGBImageAllocatePixels(&map) != AVIF_RESULT_OK) throw std::bad_alloc();
  if (!sparse && (avifImageYUVToRGB(base_image, &base) != AVIF_RESULT_OK ||
                  avifImageYUVToRGB(gain->image, &map) != AVIF_RESULT_OK)) return std::nullopt;
  const double selected_headroom = std::max(base_headroom, alternate_headroom);
  const double f = std::clamp((selected_headroom - base_headroom) /
                              (alternate_headroom - base_headroom), 0.0, 1.0);
  const double weight = alternate_headroom < base_headroom ? -f : f;
  const uint32_t step_x = std::max(base_image->width / 31u, 1u);
  const uint32_t step_y = std::max(base_image->height / 31u, 1u);
  const double base_max = static_cast<double>((1u << base.depth) - 1u);
  const double map_max = static_cast<double>((1u << map.depth) - 1u);
  double maximum_error = 0.0;
  for (uint32_t y = 0; y < base_image->height; y += step_y) {
    if (sparse) {
      const auto b = row_view(*base_image, y, 1);
      const auto m = row_view(*gain->image, y, 1);
      if (avifImageYUVToRGB(&b, &base) != AVIF_RESULT_OK ||
          avifImageYUVToRGB(&m, &map) != AVIF_RESULT_OK) return std::nullopt;
    }
    const size_t row = sparse ? 0 : y;
    const auto* base_row = reinterpret_cast<const uint16_t*>(base.pixels + row * base.rowBytes);
    const auto* map_row = reinterpret_cast<const uint16_t*>(map.pixels + row * map.rowBytes);
    const auto* official_row = official.data() + size_t(y) * base_image->width * 3;
    for (uint32_t x = 0; x < base_image->width; x += step_x) {
      std::array<double, 3> p3_linear{};
      for (size_t channel = 0; channel < 3; ++channel) {
        const double base_encoded = base_row[static_cast<size_t>(x) * 3u + channel] / base_max;
        const double map_encoded = map_row[static_cast<size_t>(x) * 3u + channel] / map_max;
        const double gamma = fraction(gain->gainMapGamma[channel]);
        const double encoded_log2 = fraction(gain->gainMapMin[channel]) +
            (fraction(gain->gainMapMax[channel]) - fraction(gain->gainMapMin[channel])) *
            std::pow(map_encoded, gamma > 0.0 ? 1.0 / gamma : 1.0);
        p3_linear[channel] =
            (avif_base_linear(base_encoded) + fraction(gain->baseOffset[channel])) *
                std::exp2(encoded_log2 * weight) -
            fraction(gain->alternateOffset[channel]);
      }
      const auto rec2020 = hdrbridge::detail::apply_gamut_matrix(
          hdrbridge::detail::kP3ToRec2020,
          p3_linear[0], p3_linear[1], p3_linear[2]);
      for (size_t channel = 0; channel < 3; ++channel) {
        const double expected = forward_pq(std::max(rec2020[channel], 0.0) * 203.0);
        const double actual = official_row[static_cast<size_t>(x) * 3u + channel] / 65535.0;
        maximum_error = std::max(maximum_error, std::abs(expected - actual));
      }
    }
  }
  return maximum_error;
}

}  // namespace

bool is_adobe_tmap_avif(const std::filesystem::path& path) {
  try {
    const auto bytes = read_file(path);
    auto decoder = parse_avif(bytes, false);
    return decoder->image && decoder->image->gainMap;
  } catch (...) {
    return false;
  }
}

SourceInfo inspect_adobe_tmap_avif(const std::filesystem::path& path) {
  const auto bytes = read_file(path);
  auto decoder = parse_avif(bytes, false);
  return source_info(path, decoder->image, read_item_graph(path));
}

ReconstructedHdr reconstruct_adobe_tmap_avif(const std::filesystem::path& path,
                                              std::atomic_bool* cancel, bool base_only,
                                              hdrbridge::detail::ThumbnailTarget thumbnail) {
  if (cancel && cancel->load()) throw std::runtime_error("conversion cancelled");
  const auto decode_start = Clock::now();
  const auto bytes = read_file(path);
  auto decoder = parse_avif(bytes, true);
  const ItemGraph graph = read_item_graph(path);
  ReconstructedHdr output;
  output.info = source_info(path, decoder->image, graph);
  output.decode_ms = elapsed_ms(decode_start);
  if (cancel && cancel->load()) throw std::runtime_error("conversion cancelled");

  const auto reconstruction_start = Clock::now();
  auto crop = aperture(decoder->image);
#ifdef __ANDROID__
  auto& base = *decoder->image;
  const auto grid = thumbnail.grid(base.width, base.height);
  // libyuv scales decoded planes, before libavif allocates the HDR RGB raster.
  if ((grid.width < base.width || grid.height < base.height) && std::max(base.width, base.height) <= 16384) {
    crop = crop.scaled(base.width, base.height, grid.width, grid.height);
    auto& map = *base.gainMap->image;
    if (map.width > grid.width && map.height > grid.height) {
      require_avif(avifImageScale(&map, grid.width, grid.height, &decoder->diag), decoder->diag,
                   "scale AVIF preview gain map");
    }
    require_avif(avifImageScale(&base, grid.width, grid.height, &decoder->diag), decoder->diag,
                 "scale AVIF preview");
  }
#else
  (void)thumbnail;
#endif
  const avifImage& image = *decoder->image;
  const avifGainMap& gain = *image.gainMap;
  const float full_headroom = base_only ? 0.0f : static_cast<float>(std::max(
      output.info.base_hdr_headroom, output.info.alternate_hdr_headroom));
  const size_t samples = checked_gainmap_samples(image.width, image.height, 3u);
  // Views omit ICC metadata. Keep libavif's original profile checks for those inputs.
  const bool striped = !image.icc.size && !gain.altICC.size && independent_rows(image, *gain.image) &&
                       samples / 3 >= 524288;
  auto apply = [&](const avifImage& base, const avifGainMap& map, uint32_t y,
                   avifContentLightLevelInformationBox* clli) {
    RgbPixels rgb(&base);
    rgb.depth = 16;
    rgb.isFloat = AVIF_FALSE;
    avifDiagnostics diag{};
    require_avif(avifImageApplyGainMap(&base, &map, full_headroom,
                     AVIF_COLOR_PRIMARIES_BT2020, AVIF_TRANSFER_CHARACTERISTICS_SMPTE2084,
                     &rgb, clli, &diag), diag, "reconstruct full-capacity AVIF gain-map HDR");
    if (!striped) output.rec2020_pq_rgb.resize(samples);
    for (uint32_t row = 0; row < base.height; ++row) {
      std::memcpy(output.rec2020_pq_rgb.data() + size_t(y + row) * image.width * 3,
                  rgb.pixels + size_t(row) * rgb.rowBytes, size_t(image.width) * 6);
    }
  };

  if (striped) {
    output.rec2020_pq_rgb.resize(samples);
    // Bound libavif's temporary RGB rasters to about 256K pixels per worker.
    const uint32_t rows = std::max(1u, 262144u / image.width);
    hdrbridge::detail::parallel_row_blocks(image.height, image.width, [&](size_t begin, size_t end) {
      for (size_t y = begin; y < end; y += rows) {
        check_gainmap_cancel(cancel);
        const auto height = static_cast<uint32_t>(std::min<size_t>(rows, end - y));
        auto base = row_view(image, static_cast<uint32_t>(y), height);
        auto map = row_view(*gain.image, static_cast<uint32_t>(y), height);
        auto local = gain;
        local.image = &map;
        // Per-strip CLLI is not a whole-image measurement.
        apply(base, local, static_cast<uint32_t>(y), nullptr);
      }
    });
  } else {
    avifContentLightLevelInformationBox clli{};
    apply(image, gain, 0, &clli);
    output.max_cll = clli.maxCLL;
    output.max_pall = clli.maxPALL;
  }

  if (auto error = base_only ? std::nullopt : independent_formula_check(&image, &gain, output.rec2020_pq_rgb)) {
    output.independent_formula_max_error = *error;
    output.independent_formula_checked = true;
  }
  output.reconstruction_ms = elapsed_ms(reconstruction_start);

  if (decoder->image->exif.size > 0) {
    output.exif.assign(decoder->image->exif.data,
                       decoder->image->exif.data + decoder->image->exif.size);
  }
  if (decoder->image->xmp.size > 0) {
    output.xmp.assign(decoder->image->xmp.data,
                      decoder->image->xmp.data + decoder->image->xmp.size);
  }
  const auto orientation_start = Clock::now();
  crop.apply(output.rec2020_pq_rgb, decoder->image->width, 3);
  const auto transformed = orientation::normalize_rgb16(
      output.rec2020_pq_rgb, crop.width, crop.height,
      output.info.original_orientation);
  output.info.width = transformed.width;
  output.info.height = transformed.height;
  output.info.orientation_normalized = true;
  orientation::set_exif_orientation_to_one(output.exif);
  orientation::set_xmp_orientation_to_one(output.xmp);
  output.orientation_ms = elapsed_ms(orientation_start);
  if (cancel && cancel->load()) throw std::runtime_error("conversion cancelled");
  return output;
}

GainMapRaster extract_avif_gainmap(const std::filesystem::path& path,
                                   std::atomic_bool* cancel) {
  const auto begin = Clock::now();
  const auto bytes = read_file(path);
  auto decoder = parse_avif(bytes, true, AVIF_IMAGE_CONTENT_GAIN_MAP);
  const ItemGraph graph = read_item_graph(path);
  SourceInfo info = source_info(path, decoder->image, graph);
  const avifImage* image = decoder->image->gainMap->image;
  if (!image) throw std::runtime_error("AVIF gain-map item was not decoded");
  avifRGBImage rgb{};
  avifRGBImageSetDefaults(&rgb, image);
  rgb.format = AVIF_RGB_FORMAT_RGB;
  rgb.depth = 16;
  rgb.isFloat = AVIF_FALSE;
  require_avif(avifRGBImageAllocatePixels(&rgb), decoder->diag,
                "allocate AVIF gain-map RGB raster");
  struct RgbFree { avifRGBImage* value; ~RgbFree() { avifRGBImageFreePixels(value); } } free{&rgb};
  require_avif(avifImageYUVToRGB(image, &rgb), decoder->diag,
               "decode AVIF gain-map RGB raster");
  const bool mono = image->yuvFormat == AVIF_PIXEL_FORMAT_YUV400;
  const uint32_t channels = mono ? 1u : 3u;
  std::vector<uint16_t> samples(checked_gainmap_samples(image->width, image->height, channels));
  for (uint32_t y = 0; y < image->height; ++y) {
    check_gainmap_cancel(cancel);
    const auto* row = reinterpret_cast<const uint16_t*>(
        rgb.pixels + static_cast<size_t>(y) * rgb.rowBytes);
    if (mono) {
      uint16_t* dst = samples.data() + static_cast<size_t>(y) * image->width;
      for (uint32_t x = 0; x < image->width; ++x) {
        dst[x] = row[static_cast<size_t>(x) * 3u];
      }
    } else {
      std::copy_n(row, static_cast<size_t>(image->width) * 3u,
                  samples.data() + static_cast<size_t>(y) * image->width * 3u);
    }
  }
  const auto crop = aperture(decoder->image).scaled(decoder->image->width, decoder->image->height,
                                                    image->width, image->height);
  crop.apply(samples, image->width, channels);
  auto result = make_raster(std::move(info), crop.width, crop.height, channels,
                            std::move(samples), "AVIF gain-map image", cancel);
  normalize_gainmap_orientation(result, result.info.original_orientation);
  result.decode_ms = elapsed_ms(begin);
  return result;
}

}  // namespace hdrbridge::gainmap
