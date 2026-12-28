#include "codecs/verification_stats.h"
#include "codecs/ultrahdr.h"
#include "codecs/uhdr_helpers.h"
#include "metadata/exif_payload.h"
#include "metadata/source_metadata.h"
#include "color/gamut.h"
#include "color/pq.h"
#include "color/half_float.h"
#include "color/signaling.h"
#include "codecs/jpeg_probe.h"
#include "image/orientation.h"
#include "infrastructure/files.h"
#include "infrastructure/pixel_workers.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <ultrahdr/ultrahdrcommon.h>

#ifdef _WIN32
#include "infrastructure/wic.h"
#endif

namespace hdrbridge::detail {

static uhdr_color_gamut_t uhdr_gamut_from_name(const std::string& name) {
  return name == "rec709" ? UHDR_CG_BT_709 :
         name == "p3" ? UHDR_CG_DISPLAY_P3 : UHDR_CG_BT_2100;
}

static void configure_uhdr_encoder(uhdr_codec_private_t* encoder,
                                   const DecodedImage& metadata_source,
                                   const ConversionOptions& options,
                                   const HdrStats& stats) {
  require_uhdr(uhdr_enc_set_quality(encoder, std::clamp(options.base_quality, 0, 100), UHDR_BASE_IMG), "set Ultra HDR base quality");
  require_uhdr(uhdr_enc_set_quality(encoder, std::clamp(options.gainmap_quality, 0, 100), UHDR_GAIN_MAP_IMG), "set Ultra HDR gain-map quality");
  require_uhdr(uhdr_enc_set_gainmap_scale_factor(encoder, std::clamp(options.gainmap_scale, 1, 128)), "set Ultra HDR gain-map scale");
  require_uhdr(uhdr_enc_set_using_multi_channel_gainmap(encoder, options.multi_channel_gainmap ? 1 : 0), "set Ultra HDR gain-map channel mode");
  require_uhdr(uhdr_enc_set_target_display_peak_brightness(
                   encoder, static_cast<float>(stats.chosen_target_nits)),
               "set faithful Ultra HDR target peak brightness");
  require_uhdr(uhdr_enc_set_preset(encoder, UHDR_USAGE_BEST_QUALITY), "set Ultra HDR preset");
  require_uhdr(uhdr_enc_set_output_format(encoder, UHDR_CODEC_JPG), "set Ultra HDR JPEG output");
  auto jpeg_exif = options.copy_exif
      ? jpeg_exif_from_heif(metadata_source.exif, metadata_source.info.width, metadata_source.info.height)
      : std::vector<uint8_t>{};
  if (!jpeg_exif.empty()) {
    uhdr_mem_block_t exif{jpeg_exif.data(), jpeg_exif.size(), jpeg_exif.size()};
    require_uhdr(uhdr_enc_set_exif_data(encoder, &exif), "set Ultra HDR Exif");
  }
}

static std::vector<uint32_t> pack_pq16_to_rgba1010102(
    const std::vector<uint16_t>& rgb16, uint32_t width, uint32_t height) {
  const size_t count = static_cast<size_t>(width) * height;
  std::vector<uint32_t> packed(count);
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      const uint32_t r = (static_cast<uint32_t>(rgb16[i * 3u]) * 1023u + 32767u) / 65535u;
      const uint32_t g = (static_cast<uint32_t>(rgb16[i * 3u + 1u]) * 1023u + 32767u) / 65535u;
      const uint32_t b = (static_cast<uint32_t>(rgb16[i * 3u + 2u]) * 1023u + 32767u) / 65535u;
      packed[i] = r | (g << 10) | (b << 20) | (3u << 30);
    }
  });
  return packed;
}

std::vector<uint16_t> build_ultrahdr_sdr_base_srgb16(
    const std::vector<uint16_t>& hdr_target_pq16,
    uint32_t width, uint32_t height,
    const std::string& hdr_gamut) {
  if (!width || !height ||
      static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / height) {
    throw std::runtime_error("invalid HDR source for Ultra HDR SDR base generation");
  }
  const size_t pixel_count = static_cast<size_t>(width) * height;
  if (pixel_count > std::numeric_limits<size_t>::max() / 3u ||
      hdr_target_pq16.size() != pixel_count * 3u) {
    throw std::runtime_error("invalid HDR source for Ultra HDR SDR base generation");
  }
  auto packed = pack_pq16_to_rgba1010102(hdr_target_pq16, width, height);
  uhdr_raw_image_t hdr{};
  hdr.fmt = UHDR_IMG_FMT_32bppRGBA1010102;
  hdr.cg = uhdr_gamut_from_name(hdr_gamut);
  hdr.ct = UHDR_CT_PQ;
  hdr.range = UHDR_CR_FULL_RANGE;
  hdr.w = width;
  hdr.h = height;
  hdr.planes[UHDR_PLANE_PACKED] = packed.data();
  hdr.stride[UHDR_PLANE_PACKED] = width;

  std::vector<uint32_t> sdr_rgba8(pixel_count);
  uhdr_raw_image_t sdr{};
  sdr.fmt = UHDR_IMG_FMT_32bppRGBA8888;
  sdr.cg = UHDR_CG_UNSPECIFIED;
  sdr.ct = UHDR_CT_UNSPECIFIED;
  sdr.range = UHDR_CR_UNSPECIFIED;
  sdr.w = width;
  sdr.h = height;
  sdr.planes[UHDR_PLANE_PACKED] = sdr_rgba8.data();
  sdr.stride[UHDR_PLANE_PACKED] = width;

  ultrahdr::UltraHdr helper;
  require_uhdr(helper.toneMap(&hdr, &sdr), "tone map unframed Ultra HDR SDR base");

  std::vector<uint16_t> out(pixel_count * 3u);
  const auto* bytes = reinterpret_cast<const uint8_t*>(sdr_rgba8.data());
  parallel_pixel_blocks(pixel_count, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      out[i * 3u + 0u] = static_cast<uint16_t>(bytes[i * 4u + 0u]) * 257u;
      out[i * 3u + 1u] = static_cast<uint16_t>(bytes[i * 4u + 1u]) * 257u;
      out[i * 3u + 2u] = static_cast<uint16_t>(bytes[i * 4u + 2u]) * 257u;
    }
  });
  return out;
}

// libultrahdr accepts EXIF but has no source XMP setter. Insert APP1 before
// MPF so the relative offset to the gain map stays unchanged. Only the primary
// image size in the two-picture MP index grows.
static std::vector<uint8_t> copy_uhdr_xmp(const uint8_t* data, size_t size,
                                          const std::vector<uint8_t>& packet) {
  constexpr char id[] = "http://ns.adobe.com/xap/1.0/";
  const auto unchanged = [&] { return std::vector<uint8_t>(data, data + size); };
  if (packet.size() > 65533 - sizeof(id) || !jpeg::ordinary_xmp(packet) || size > UINT32_MAX) return unchanged();
  const size_t length = 2 + sizeof(id) + packet.size();
  size_t insert = 2;
  for (size_t pos = 2; pos + 4 <= size && data[pos] == 0xff;) {
    const auto marker = data[pos + 1];
    const size_t len = data[pos + 2] * 256u + data[pos + 3];
    if (marker == 0xda || len < 2 || len > size - pos - 2) break;
    const auto* payload = data + pos + 4;
    if (marker == 0xe1 && len >= sizeof(id)+2 && !std::memcmp(payload,id,sizeof(id)))
      return unchanged();
    if (marker == 0xe0 || marker == 0xe1) insert = pos + 2 + len;
    // Match the MP index emitted by the bundled encoder (big endian, 3 tags).
    if (marker == 0xe2 && len == 88 && !std::memcmp(payload,"MPF\0MM\0*\0\0\0\x08\0\x03",14) &&
        !std::memcmp(payload+38,"\xb0\x02\0\x07\0\0\0\x20\0\0\0\x32",12)) {
      const size_t field = pos + 4 + 54 + 4;
      uint64_t primary = 0;
      for (int i=0;i<4;++i) primary = primary * 256 + data[field+i];
      if (primary < pos + 2 + len || primary + 2 > size || primary + length + 2 > UINT32_MAX ||
          data[primary] != 0xff || data[primary+1] != 0xd8) break;
      std::vector<uint8_t> result;
      result.reserve(size + length + 2);
      result.insert(result.end(), data, data + insert);
      result.insert(result.end(), {0xff,0xe1,uint8_t(length>>8),uint8_t(length)});
      result.insert(result.end(), id, id + sizeof(id));
      result.insert(result.end(), packet.begin(), packet.end());
      result.insert(result.end(), data + insert, data + size);
      primary += length + 2;
      for (int i=0;i<4;++i) result[field+length+2+i] = uint8_t(primary >> (24-8*i));
      return result;
    }
    pos += 2 + len;
  }
  return unchanged();
}

std::vector<uint8_t> encode_ultrahdr(const DecodedImage& decoded, const ConversionOptions& options,
                                     const HdrStats& stats) {
  DecodedImage gamut_source = decoded;
  if (options.output_gamut == "p3") {
    gamut_source.rgb = convert_rec2020_pq_to_p3_pq(decoded);
  } else if (options.output_gamut == "rec709") {
    gamut_source.rgb = convert_rec2020_pq_to_rec709_pq(decoded);
  }
  auto packed = pq16_to_rgba1010102(gamut_source);
  uhdr_raw_image_t hdr{};
  hdr.fmt = UHDR_IMG_FMT_32bppRGBA1010102;
  hdr.cg = uhdr_gamut_from_name(options.output_gamut);
  hdr.ct = UHDR_CT_PQ;
  hdr.range = UHDR_CR_FULL_RANGE;
  hdr.w = decoded.info.width;
  hdr.h = decoded.info.height;
  hdr.planes[UHDR_PLANE_PACKED] = packed.data();
  hdr.stride[UHDR_PLANE_PACKED] = decoded.info.width;

  UhdrEncoderPtr encoder(uhdr_create_encoder());
  if (!encoder) throw std::runtime_error("cannot create Ultra HDR encoder");
  require_uhdr(uhdr_enc_set_raw_image(encoder.get(), &hdr, UHDR_HDR_IMG), "set Ultra HDR PQ input");
  configure_uhdr_encoder(encoder.get(), decoded, options, stats);
  require_uhdr(uhdr_encode(encoder.get()), "encode Ultra HDR");
  uhdr_compressed_image_t* output = uhdr_get_encoded_stream(encoder.get());
  if (!output || !output->data || output->data_sz == 0) throw std::runtime_error("Ultra HDR encoder returned empty output");
  const auto* first = static_cast<const uint8_t*>(output->data);
  if (options.copy_xmp && !decoded.xmp.empty()) return copy_uhdr_xmp(first, output->data_sz, decoded.xmp);
  return {first, first + output->data_sz};
}

std::vector<uint8_t> encode_ultrahdr_with_base(
    const DecodedImage& hdr_canonical,
    std::vector<uint16_t> converted_hdr,
    std::vector<uint16_t> sdr_base_srgb16,
    const std::string& sdr_gamut,
    const ConversionOptions& options,
    const HdrStats& stats) {
  const auto& hdr_target_pq16 = options.output_gamut == "rec2020" ? hdr_canonical.rgb : converted_hdr;
  const uint32_t w = hdr_canonical.info.width;
  const uint32_t h = hdr_canonical.info.height;
  if (!w || !h ||
      static_cast<size_t>(w) > std::numeric_limits<size_t>::max() / h) {
    throw std::runtime_error("invalid paired SDR/HDR buffers for Ultra HDR encoding");
  }
  const size_t pixel_count = static_cast<size_t>(w) * h;
  if (pixel_count > std::numeric_limits<size_t>::max() / 3u ||
      hdr_target_pq16.size() != pixel_count * 3u ||
      sdr_base_srgb16.size() != pixel_count * 3u) {
    throw std::runtime_error("invalid paired SDR/HDR buffers for Ultra HDR encoding");
  }
  UhdrEncoderPtr encoder(uhdr_create_encoder());
  if (!encoder) throw std::runtime_error("cannot create Ultra HDR encoder");
  // libultrahdr copies each input. Release each plane before packing the next.
  auto packed = pack_pq16_to_rgba1010102(hdr_target_pq16, w, h);
  std::vector<uint16_t>().swap(converted_hdr);
  uhdr_raw_image_t hdr{};
  hdr.fmt = UHDR_IMG_FMT_32bppRGBA1010102;
  hdr.cg = uhdr_gamut_from_name(options.output_gamut);
  hdr.ct = UHDR_CT_PQ;
  hdr.range = UHDR_CR_FULL_RANGE;
  hdr.w = w;
  hdr.h = h;
  hdr.planes[UHDR_PLANE_PACKED] = packed.data();
  hdr.stride[UHDR_PLANE_PACKED] = w;

  require_uhdr(uhdr_enc_set_raw_image(encoder.get(), &hdr, UHDR_HDR_IMG), "set Ultra HDR PQ input");
  std::vector<uint32_t>().swap(packed);

  std::vector<uint32_t> sdr_rgba8(pixel_count);
  auto* out_bytes = reinterpret_cast<uint8_t*>(sdr_rgba8.data());
  parallel_pixel_blocks(pixel_count, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      out_bytes[i * 4u + 0u] = static_cast<uint8_t>((sdr_base_srgb16[i * 3u + 0u] + 128u) / 257u);
      out_bytes[i * 4u + 1u] = static_cast<uint8_t>((sdr_base_srgb16[i * 3u + 1u] + 128u) / 257u);
      out_bytes[i * 4u + 2u] = static_cast<uint8_t>((sdr_base_srgb16[i * 3u + 2u] + 128u) / 257u);
      out_bytes[i * 4u + 3u] = 255u;
    }
  });

  std::vector<uint16_t>().swap(sdr_base_srgb16);
  uhdr_raw_image_t sdr{};
  sdr.fmt = UHDR_IMG_FMT_32bppRGBA8888;
  sdr.cg = uhdr_gamut_from_name(sdr_gamut);
  sdr.ct = UHDR_CT_SRGB;
  sdr.range = UHDR_CR_FULL_RANGE;
  sdr.w = w;
  sdr.h = h;
  sdr.planes[UHDR_PLANE_PACKED] = sdr_rgba8.data();
  sdr.stride[UHDR_PLANE_PACKED] = w;

  require_uhdr(uhdr_enc_set_raw_image(encoder.get(), &sdr, UHDR_SDR_IMG), "set Ultra HDR SDR base input");
  std::vector<uint32_t>().swap(sdr_rgba8);
  configure_uhdr_encoder(encoder.get(), hdr_canonical, options, stats);
  require_uhdr(uhdr_encode(encoder.get()), "encode paired Ultra HDR");
  uhdr_compressed_image_t* output = uhdr_get_encoded_stream(encoder.get());
  if (!output || !output->data || output->data_sz == 0) throw std::runtime_error("Ultra HDR encoder returned empty output");
  const auto* first = static_cast<const uint8_t*>(output->data);
  return {first, first + output->data_sz};
}

void check_ultrahdr_scale(Verification& v, int scale) {
  // libultrahdr rounds map dimensions down, unlike the JXL and AVIF encoders.
  const bool matches = (scale == 1 || scale == 2 || scale == 4) &&
                       v.gain_map_width == v.width / static_cast<uint32_t>(scale) &&
                       v.gain_map_height == v.height / static_cast<uint32_t>(scale);
  v.checks.push_back(matches ? "gain-map dimensions match requested scale"
                             : "gain-map dimensions do not match requested scale");
  v.passed = v.passed && matches;
}

Verification decode_ultrahdr(const std::vector<uint8_t>& bytes,
                             const DecodedImage* expected,
                             const HdrStats* expected_stats,
                             const ConversionOptions* expected_options) {
  Verification v;
  if (bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max()) ||
      !is_uhdr_image(const_cast<uint8_t*>(bytes.data()), static_cast<int>(bytes.size()))) {
    v.checks.push_back("libultrahdr did not detect a gain map");
    return v;
  }
  uhdr_compressed_image_t input{};
  input.data = const_cast<uint8_t*>(bytes.data());
  input.data_sz = input.capacity = bytes.size();
  input.cg = UHDR_CG_UNSPECIFIED;
  input.ct = UHDR_CT_UNSPECIFIED;
  input.range = UHDR_CR_UNSPECIFIED;
  UhdrDecoderPtr decoder(uhdr_create_decoder());
  if (!decoder) throw std::runtime_error("cannot create Ultra HDR decoder");
  require_uhdr(uhdr_dec_set_image(decoder.get(), &input), "set Ultra HDR input");
  require_uhdr(uhdr_dec_set_out_img_format(decoder.get(), UHDR_IMG_FMT_64bppRGBAHalfFloat), "set Ultra HDR verification format");
  require_uhdr(uhdr_dec_set_out_color_transfer(decoder.get(), UHDR_CT_LINEAR), "set Ultra HDR verification transfer");
  const float full_boost = expected_stats
      ? static_cast<float>(expected_stats->chosen_target_nits / 203.0)
      : static_cast<float>(10000.0 / 203.0);
  require_uhdr(uhdr_dec_set_out_max_display_boost(decoder.get(), std::max(1.0f, full_boost)), "set Ultra HDR verification boost");
  require_uhdr(uhdr_dec_probe(decoder.get()), "probe Ultra HDR");
  v.width = static_cast<uint32_t>(uhdr_dec_get_image_width(decoder.get()));
  v.height = static_cast<uint32_t>(uhdr_dec_get_image_height(decoder.get()));
  const int gain_width = uhdr_dec_get_gainmap_width(decoder.get());
  const int gain_height = uhdr_dec_get_gainmap_height(decoder.get());
  uhdr_mem_block_t* base = uhdr_dec_get_base_image(decoder.get());
  uhdr_mem_block_t* gain_map = uhdr_dec_get_gainmap_image(decoder.get());
  uhdr_gainmap_metadata_t* metadata = uhdr_dec_get_gainmap_metadata(decoder.get());
  if (metadata) v.hdr_capacity_max = metadata->hdr_capacity_max;
  v.gain_map_width = static_cast<uint32_t>(std::max(gain_width, 0));
  v.gain_map_height = static_cast<uint32_t>(std::max(gain_height, 0));
  if (gain_map && gain_map->data && gain_map->data_sz) {
    const auto probe = jpeg::inspect(gain_map->data, gain_map->data_sz);
    v.gain_map_channels = probe.channels;
    if (probe.channels == 3) {
#ifdef _WIN32
      if (gain_map->data_sz <= std::numeric_limits<DWORD>::max()) {
      ComScope com;
      auto factory = wic_factory();
      ComPtr<IWICStream> stream;
      require_hr(factory->CreateStream(&stream), "create gain-map JPEG memory stream");
      require_hr(stream->InitializeFromMemory(static_cast<BYTE*>(gain_map->data),
                 static_cast<DWORD>(gain_map->data_sz)), "initialize gain-map JPEG memory stream");
      ComPtr<IWICBitmapDecoder> jpeg_decoder;
      require_hr(factory->CreateDecoderFromStream(stream.Get(), nullptr,
                 WICDecodeMetadataCacheOnDemand, &jpeg_decoder), "open gain-map JPEG decoder");
      ComPtr<IWICBitmapFrameDecode> frame;
      require_hr(jpeg_decoder->GetFrame(0, &frame), "read gain-map JPEG frame");
      ComPtr<IWICFormatConverter> converter;
      require_hr(factory->CreateFormatConverter(&converter), "create gain-map RGB converter");
      require_hr(converter->Initialize(frame.Get(), GUID_WICPixelFormat24bppRGB,
                 WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom),
                 "convert gain-map JPEG to RGB");
      std::vector<uint8_t> rgb(static_cast<size_t>(probe.width) * probe.height * 3u);
      require_hr(converter->CopyPixels(nullptr, probe.width * 3u,
                 static_cast<UINT>(rgb.size()), rgb.data()), "decode gain-map RGB samples");
      uint8_t maximum = 0;
      for (size_t index = 0; index + 2u < rgb.size(); index += 3u) {
        maximum = std::max<uint8_t>(maximum, static_cast<uint8_t>(std::max({
            std::abs(static_cast<int>(rgb[index]) - rgb[index + 1u]),
            std::abs(static_cast<int>(rgb[index]) - rgb[index + 2u]),
            std::abs(static_cast<int>(rgb[index + 1u]) - rgb[index + 2u])})));
      }
      v.channel_difference_measured = true;
      v.gain_map_channel_difference_max = maximum / 255.0;
      }
#endif
    }
  }

  uint32_t base_width = 0, base_height = 0;
  if (base && base->data && base->data_sz > 0) {
#ifdef _WIN32
    if (base->data_sz <= std::numeric_limits<DWORD>::max()) {
    ComScope com;
    auto factory = wic_factory();
    ComPtr<IWICStream> stream;
    require_hr(factory->CreateStream(&stream), "create base JPEG memory stream");
    require_hr(stream->InitializeFromMemory(static_cast<BYTE*>(base->data), static_cast<DWORD>(base->data_sz)), "initialize base JPEG memory stream");
    ComPtr<IWICBitmapDecoder> base_decoder;
    require_hr(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &base_decoder), "ordinary JPEG decode of Ultra HDR base");
    ComPtr<IWICBitmapFrameDecode> frame;
    require_hr(base_decoder->GetFrame(0, &frame), "read Ultra HDR base frame");
    require_hr(frame->GetSize(&base_width, &base_height), "read Ultra HDR base dimensions");
    }
#else
    const auto base_probe = jpeg::inspect(base->data, base->data_sz);
    base_width = base_probe.width;
    base_height = base_probe.height;
#endif
  }

  require_uhdr(uhdr_decode(decoder.get()), "decode Ultra HDR reconstruction");
  uhdr_raw_image_t* image = uhdr_get_decoded_image(decoder.get());
  if (!image || !image->planes[UHDR_PLANE_PACKED]) throw std::runtime_error("Ultra HDR decoded image is empty");
  v.bit_depth = 16;
  v.pixel_format = "RGBA half-float linear";
  v.color_encoding = "Ultra HDR SDR base + ISO 21496-1 gain map";
  const auto* pixels = static_cast<const uint16_t*>(image->planes[UHDR_PLANE_PACKED]);
  const bool measure = measure_reconstruction && expected && expected->info.width == image->w &&
      expected->info.height == image->h && expected->rgb.size() == uint64_t(image->w) * image->h * 3 &&
      (image->cg == UHDR_CG_BT_2100 || image->cg == UHDR_CG_DISPLAY_P3 || image->cg == UHDR_CG_BT_709);
  const auto* lut = measure ? &pq_nits_lut() : nullptr;
  const auto stats = scan_verification_rows(image->h, image->w, [&](VerificationStats& local, size_t y) {
    const auto* row = pixels + y * image->stride[UHDR_PLANE_PACKED] * 4u;
    for (size_t x = 0; x < image->w; ++x) {
      std::array<double, 3> rgb;
      for (size_t c = 0; c < 3; ++c) {
        rgb[c] = half_to_float(row[x * 4 + c]);
        local.finite &= std::isfinite(rgb[c]);
        local.minimum = std::min(local.minimum, rgb[c]);
        local.maximum = std::max(local.maximum, rgb[c]);
      }
      if (!measure) continue;
      if (image->cg != UHDR_CG_BT_2100)
        rgb = apply_gamut_matrix(image->cg == UHDR_CG_DISPLAY_P3 ? kP3ToRec2020 : kRec709ToRec2020,
                                 rgb[0], rgb[1], rgb[2]);
      for (size_t c = 0; c < 3; ++c)
        local.compare(rgb[c] - (*lut)[expected->rgb[(y * image->w + x) * 3 + c]] / 203.0);
    }
  });
  v.range_measured = true;
  v.min_value = stats.minimum;
  v.max_value = stats.maximum;
  v.finite = stats.finite;
  if (measure && !expected->rgb.empty()) {
    v.reconstruction_space = "linear Rec.2020 RGB (1 = 203 nits)";
    v.reconstruction_rmse = std::sqrt(double(stats.squared / expected->rgb.size()));
    v.reconstruction_max_abs_error = stats.max_error;
  }
  if (expected_stats) attach_hdr_stats(v, *expected_stats, true);
  v.checks.push_back("libultrahdr detected gain-map JPEG");
#ifdef __ANDROID__
  v.checks.push_back(base_width == v.width && base_height == v.height
      ? "SDR base JPEG header has full-size dimensions" : "SDR base dimensions failed");
  v.checks.push_back(v.gain_map_channels == 3
      ? "RGB gain map confirmed by JPEG SOF; channel difference is not measured by this adapter"
      : v.gain_map_channels == 1 ? "monochrome gain map confirmed by JPEG SOF"
                                 : "gain-map JPEG channel count unavailable");
#else
  v.checks.push_back(base_width == v.width && base_height == v.height ? "ordinary WIC JPEG decoder opened full-size SDR base" : "SDR base decode/dimensions failed");
  v.checks.push_back(v.gain_map_channels == 3
      ? (v.gain_map_channel_difference_max > 0.0
          ? "RGB gain map contains distinct per-channel samples"
          : "RGB gain map channels decode identically")
      : v.gain_map_channels == 1 ? "monochrome gain map confirmed by JPEG SOF"
                                 : "gain-map JPEG channel count unavailable");
#endif
  v.checks.push_back(gain_width > 0 && gain_height > 0 ? "gain-map dimensions present" : "gain map missing");
  v.checks.push_back(metadata ? "ISO gain-map metadata parsed" : "gain-map metadata missing");
  if (expected_stats && metadata) {
    const double expected_capacity = expected_stats->chosen_target_nits / 203.0;
    const bool capacity_matches = std::abs(metadata->hdr_capacity_max - expected_capacity) <=
                                  std::max(0.02, expected_capacity * 0.02);
    v.checks.push_back(capacity_matches
        ? "gain-map capacity matches measured target peak"
        : "gain-map capacity does not match chosen target peak");
    if (!v.reconstruction_space.empty()) v.checks.push_back("linear Rec.2020 source reconstruction RMSE recorded");
  }
  // Black is a valid image. Only reject a black reconstruction when the
  // encoder was actually given non-black pixels.
  const bool dimensions_match = !expected ||
      (expected->info.width == v.width && expected->info.height == v.height);
  const bool signal_ok = v.max_value > 0.0 || (v.max_value == 0.0 &&
      (!expected || (!expected->rgb.empty() && std::all_of(expected->rgb.begin(), expected->rgb.end(),
          [](uint16_t code) { return code == 0; }))));
  v.checks.push_back(v.finite && signal_ok && dimensions_match
      ? "finite HDR reconstruction consistent with source dimensions and signal"
      : "invalid HDR reconstruction or unexpected loss of signal");
  v.passed = v.width > 0 && v.height > 0 && base_width == v.width && base_height == v.height &&
             gain_width > 0 && gain_height > 0 && metadata && v.finite && dimensions_match && signal_ok;
  if (expected_stats && metadata) {
    const double expected_capacity = expected_stats->chosen_target_nits / 203.0;
    v.passed = v.passed && std::abs(metadata->hdr_capacity_max - expected_capacity) <=
               std::max(0.02, expected_capacity * 0.02);
  }
  if (expected && expected_options) {
    check_ultrahdr_scale(v, expected_options->gainmap_scale);
    const bool channels_match = v.gain_map_channels == (expected_options->multi_channel_gainmap ? 3u : 1u);
    v.checks.push_back(channels_match ? "gain-map channel mode matches requested options"
                                     : "gain-map channel mode does not match requested options");
    v.passed = v.passed && channels_match;
  }
  return v;
}

}  // namespace hdrbridge::detail
