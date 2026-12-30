#include "codecs/jxr.h"
#include "color/gamut.h"
#include "color/pq.h"
#include "color/half_float.h"
#include "color/sdr_input.h"
#include "color/signaling.h"
#include "infrastructure/files.h"
#include "infrastructure/pixel_workers.h"
#include "metadata/source_metadata.h"
#include "image/orientation.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

#ifdef _WIN32
#include "infrastructure/wic.h"
#else
extern "C" {
#include <JXRGlue.h>
}
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#endif

namespace hdrbridge::detail {

#if defined(_WIN32) || defined(__ANDROID__)
static void decode_jxr_packed_555_565(DecodedImage& image, DecodeOptions options, const std::vector<uint8_t>& bytes,
                                      bool is_565, std::span<const uint8_t> icc) {
  const size_t count = bytes.size() / 2u;
  image.rgb.resize(count * 3u);
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    for (size_t p = begin; p < end; ++p) {
      uint16_t v = 0;
      std::memcpy(&v, bytes.data() + p * 2u, sizeof(v));
      const uint32_t b5 = v & 0x1fu;
      const uint32_t g = is_565 ? ((v >> 5u) & 0x3fu) : ((v >> 5u) & 0x1fu);
      const uint32_t r5 = is_565 ? ((v >> 11u) & 0x1fu) : ((v >> 10u) & 0x1fu);
      const double gmax = is_565 ? 63.0 : 31.0;
      image.rgb[p * 3u + 0u] = static_cast<uint16_t>(std::lround((r5 / 31.0) * 65535.0));
      image.rgb[p * 3u + 1u] = static_cast<uint16_t>(std::lround((g / gmax) * 65535.0));
      image.rgb[p * 3u + 2u] = static_cast<uint16_t>(std::lround((b5 / 31.0) * 65535.0));
    }
  });
  if (!icc.empty()) store_icc_signal(image.info, parse_icc_signal(icc.data(), icc.size()));
  const auto color = sdr_input_color(image.info, icc);
  image.info.full_range = image.info.range_known = true;
  decode_sdr_rgb(image, options, color);
}

static void decode_jxr_bgr101010(DecodedImage& image, DecodeOptions options, const std::vector<uint8_t>& bytes,
                                 std::span<const uint8_t> icc) {
  const size_t count = bytes.size() / 4u;
  image.rgb.resize(count * 3u);
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    for (size_t p = begin; p < end; ++p) {
      uint32_t v = 0;
      std::memcpy(&v, bytes.data() + p * 4u, sizeof(v));
      const uint32_t r10 = (v >> 20u) & 0x3ffu;
      const uint32_t g10 = (v >> 10u) & 0x3ffu;
      const uint32_t b10 = v & 0x3ffu;
      image.rgb[p * 3u + 0u] = static_cast<uint16_t>(std::lround((r10 / 1023.0) * 65535.0));
      image.rgb[p * 3u + 1u] = static_cast<uint16_t>(std::lround((g10 / 1023.0) * 65535.0));
      image.rgb[p * 3u + 2u] = static_cast<uint16_t>(std::lround((b10 / 1023.0) * 65535.0));
    }
  });
  if (!icc.empty()) store_icc_signal(image.info, parse_icc_signal(icc.data(), icc.size()));
  const auto color = sdr_input_color(image.info, icc);
  image.info.full_range = image.info.range_known = true;
  decode_sdr_rgb(image, options, color);
}

static void decode_jxr_linear_float(DecodedImage& image, DecodeOptions options, const std::vector<uint8_t>& raw,
                                    size_t channels, bool is_half, bool has_alpha,
                                    std::span<const uint8_t> icc) {
  const size_t count = static_cast<size_t>(image.info.width) * image.info.height;
  if (options.working == WorkingFormat::pq16) image.rgb.resize(count * 3u);
  image.info.has_alpha = false;
  if (has_alpha) image.alpha.resize(count);
  const auto read_comp = [&](size_t i) -> double {
    if (is_half) {
      uint16_t h = 0;
      std::memcpy(&h, raw.data() + i * 2u, sizeof(h));
      return static_cast<double>(half_to_float_finite(h));
    }
    float f = 0.0f;
    std::memcpy(&f, raw.data() + i * 4u, sizeof(f));
    return std::isfinite(f) ? static_cast<double>(f) : 0.0;
  };
  if (has_alpha) {
    parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
      for (size_t p = begin; p < end; ++p) {
        image.alpha[p] = static_cast<uint16_t>(std::llround(
            std::clamp(read_comp(p * channels + 3u), 0.0, 1.0) * 65535.0));
      }
    });
    if (std::all_of(image.alpha.begin(), image.alpha.end(), [](uint16_t v) { return v == 65535u; })) {
      image.alpha.clear();
    } else {
      image.info.has_alpha = true;
    }
  }
  image.info.matrix = 0;
  image.info.full_range = image.info.range_known = true;
  image.info.is_float = true;

  std::array<double, 9> icc_matrix = kRec709ToRec2020;
  if (!icc.empty()) {
    const auto sig = parse_icc_signal(icc.data(), icc.size());
    store_icc_signal(image.info, sig);
    if (!sig.valid) {
      throw std::runtime_error("floating-point JXR embedded ICC profile is invalid");
    }
    if (sig.is_cmyk) {
      throw std::runtime_error("CMYK ICC profile conflicts with floating-point RGB JXR");
    }
    const FloatSamples samples(count * 3u, [&](size_t i) {
      return static_cast<float>(read_comp((i / 3u) * channels + i % 3u));
    });
    if (hdr_transfer(sig.transfer)) {
      image.info.asset_kind = "direct-hdr";
      image.info.primaries = sig.primaries;
      image.info.transfer = sig.transfer;
      image.info.transfer_kind = public_transfer_kind(sig.transfer);
      image.info.resolved_signaling_source = image.info.color_signal_kind = "ICC";
      if (!sig.description.empty()) image.info.profile = sig.description;
      if (options != DecodeOptions{}) {
        SdrColorEncoding signal;
        signal.icc = icc;
        signal.transfer = sig.transfer;
        return interpret_rgb(image, options, signal, samples);
      }
      if (!convert_hdr_with_icc_to_rec2020_pq(image, icc, sig.transfer, samples)) {
        throw std::runtime_error("floating-point JXR embedded PQ/HLG ICC profile is unsupported");
      }
      return;
    }
    if (sig.sdr_transfer != 8) {
      // Explicit non-linear ICC (e.g. sRGB, Display P3, Adobe RGB, Gamma 2.2):
      // apply the ICC profile's actual transfer curve and chromaticity instead of
      // assuming linear scRGB (1.0 = 80 cd/m2).
      if (sig.color_space != "RGB") {
        throw std::runtime_error("floating-point JXR embedded ICC color space conflicts with RGB pixels");
      }
      image.info.asset_kind = "non-HDR";
      image.info.transfer_kind = HdrTransfer::unknown;
      image.info.profile = !sig.description.empty()
          ? sig.description
          : (is_half ? "FP16 SDR (ICC)" : "FP32 SDR (ICC)");
      const auto color = sdr_input_color(image.info, icc);
      image.info.full_range = image.info.range_known = true;
      decode_sdr_rgb(image, options, color, samples);
      return;
    }
    std::array<double, 3> unused_w{};
    if (!icc_rgb_to_rec2020_and_luma(icc, icc_matrix, unused_w)) {
      throw std::runtime_error("floating-point JXR embedded linear ICC profile lacks supported RGB colorants");
    }
    image.info.primaries = sig.primaries;
    image.info.transfer = 8;
    image.info.resolved_signaling_source = image.info.color_signal_kind = "ICC";
    if (!sig.description.empty()) image.info.profile = sig.description;
  } else {
    image.info.primaries = 1;
    image.info.transfer = 8;
  }
  if (options != DecodeOptions{}) {
    SdrColorEncoding signal;
    signal.icc = icc;
    signal.transfer = 8;
    return interpret_rgb(image, options, signal, FloatSamples(count * 3, [&](size_t i) {
      return static_cast<float>(read_comp((i / 3) * channels + i % 3));
    }));
  }
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    for (size_t p = begin; p < end; ++p) {
      const double r = read_comp(p * channels + 0u) * 80.0;
      const double g = read_comp(p * channels + 1u) * 80.0;
      const double b = read_comp(p * channels + 2u) * 80.0;
      const auto rec2020 = apply_gamut_matrix(icc_matrix, r, g, b);
      for (size_t c = 0; c < 3; ++c) {
        image.rgb[p * 3u + c] = static_cast<uint16_t>(std::llround(
            forward_pq(std::clamp(rec2020[c], 0.0, 10000.0)) * 65535.0));
      }
    }
  });
}

static void decode_sdr_jxr_samples(DecodedImage& image, DecodeOptions options, const std::vector<uint8_t>& bytes,
                                   size_t channels, bool wide, bool bgr, bool alpha,
                                   std::span<const uint8_t> icc) {
  const size_t count = bytes.size() / (channels * (wide ? 2u : 1u));
  image.rgb.resize(count * 3u);
  if (alpha) image.alpha.resize(count);
  const auto sample = [&](size_t i) -> uint16_t {
    if (!wide) return static_cast<uint16_t>(bytes[i] * 257u);
    uint16_t value;
    std::memcpy(&value, bytes.data() + i * 2u, sizeof(value));
    return value;
  };
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    for (size_t p = begin; p < end; ++p) {
      for (size_t c = 0; c < 3; ++c) {
        image.rgb[p * 3u + c] = sample(p * channels + (channels == 1 ? 0 : bgr ? 2 - c : c));
      }
      if (alpha) image.alpha[p] = sample(p * channels + 3u);
    }
  });
  if (alpha) {
    if (std::all_of(image.alpha.begin(), image.alpha.end(), [](uint16_t v) { return v == 65535u; })) {
      image.alpha.clear();
      image.info.has_alpha = false;
    } else {
      image.info.has_alpha = true;
    }
  } else {
    image.info.has_alpha = false;
  }
  if (!icc.empty()) store_icc_signal(image.info, parse_icc_signal(icc.data(), icc.size()));
  const auto color = sdr_input_color(image.info, icc);
  image.info.full_range = image.info.range_known = true;
  decode_sdr_rgb(image, options, color);
}
#endif

#ifdef _WIN32
static bool wic_metadata_query_present(IWICMetadataQueryReader* reader, const wchar_t* query,
                                PROPVARIANT* value_out = nullptr) {
  if (!reader) return false;
  PROPVARIANT value{};
  PropVariantInit(&value);
  const HRESULT result = reader->GetMetadataByName(query, &value);
  if (FAILED(result)) {
    PropVariantClear(&value);
    return false;
  }
  if (value_out) {
    *value_out = value;
  } else {
    PropVariantClear(&value);
  }
  return true;
}

void encode_jxr(const std::filesystem::path& path, uint32_t width, uint32_t height,
                const std::vector<uint16_t>& rgba_half, const ConversionOptions& options) {
  ComScope com;
  auto factory = wic_factory();
  ComPtr<IWICStream> stream;
  require_hr(factory->CreateStream(&stream), "create WIC stream");
  require_hr(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), "open JXR output");
  ComPtr<IWICBitmapEncoder> encoder;
  require_hr(factory->CreateEncoder(GUID_ContainerFormatWmp, nullptr, &encoder), "create JPEG XR encoder");
  require_hr(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "initialize JPEG XR encoder");
  ComPtr<IWICBitmapFrameEncode> frame;
  ComPtr<IPropertyBag2> properties;
  require_hr(encoder->CreateNewFrame(&frame, &properties), "create JPEG XR frame");
  if (properties) {
    std::array<PROPBAG2, 2> prop{};
    prop[0].pstrName = const_cast<wchar_t*>(L"Lossless");
    prop[1].pstrName = const_cast<wchar_t*>(L"ImageQuality");
    std::array<VARIANT, 2> values{};
    VariantInit(&values[0]); VariantInit(&values[1]);
    values[0].vt = VT_BOOL; values[0].boolVal = options.lossless ? VARIANT_TRUE : VARIANT_FALSE;
    values[1].vt = VT_R4; values[1].fltVal = std::clamp(options.image_quality, 0.0f, 1.0f);
    require_hr(properties->Write(static_cast<ULONG>(prop.size()), prop.data(), values.data()), "set JPEG XR properties");
  }
  require_hr(frame->Initialize(properties.Get()), "initialize JPEG XR frame");
  require_hr(frame->SetSize(width, height), "set JPEG XR dimensions");
  WICPixelFormatGUID format = GUID_WICPixelFormat64bppRGBAHalf;
  require_hr(frame->SetPixelFormat(&format), "set JPEG XR FP16 pixel format");
  if (format != GUID_WICPixelFormat64bppRGBAHalf) throw std::runtime_error("WIC JPEG XR encoder rejected FP16 RGBA");
  const UINT stride = width * 8u;
  const UINT bytes = static_cast<UINT>(rgba_half.size() * sizeof(uint16_t));
  require_hr(frame->WritePixels(height, stride, bytes, reinterpret_cast<BYTE*>(const_cast<uint16_t*>(rgba_half.data()))), "write JPEG XR FP16 pixels");
  require_hr(frame->Commit(), "commit JPEG XR frame");
  require_hr(encoder->Commit(), "commit JPEG XR file");
}

Verification decode_jxr(const std::filesystem::path& path, const std::vector<uint16_t>* expected) {
  ComScope com;
  auto factory = wic_factory();
  ComPtr<IWICBitmapDecoder> decoder;
  require_hr(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
      WICDecodeMetadataCacheOnDemand, &decoder), "open JPEG XR decoder");
  ComPtr<IWICBitmapFrameDecode> frame;
  require_hr(decoder->GetFrame(0, &frame), "read JPEG XR frame");
  Verification v;
  require_hr(frame->GetSize(&v.width, &v.height), "read JPEG XR dimensions");
  WICPixelFormatGUID format{};
  require_hr(frame->GetPixelFormat(&format), "read JPEG XR pixel format");
  if (format != GUID_WICPixelFormat64bppRGBAHalf) {
    v.pixel_format = "unexpected WIC pixel format";
    v.checks.push_back("decoder did not preserve GUID_WICPixelFormat64bppRGBAHalf");
    return v;
  }
  v.pixel_format = "GUID_WICPixelFormat64bppRGBAHalf";
  v.bit_depth = 16;
  if (v.width == 0 || v.height == 0 ||
      uint64_t(v.width) * v.height > std::numeric_limits<UINT>::max() / 8u) {
    v.checks.push_back("invalid dimensions for WIC RGBAHalf readback");
    return v;
  }
  const size_t count = static_cast<size_t>(v.width) * v.height * 4u;
  std::vector<uint16_t> pixels(count);
  const UINT stride = v.width * 8u;
  require_hr(frame->CopyPixels(nullptr, stride, static_cast<UINT>(pixels.size() * 2u), reinterpret_cast<BYTE*>(pixels.data())), "decode JPEG XR FP16 pixels");
  v.range_measured = true;
  v.min_value = std::numeric_limits<double>::infinity();
  v.max_value = -std::numeric_limits<double>::infinity();
  for (size_t i = 0; i < pixels.size(); i += 4u) {
    for (size_t c = 0; c < 3; ++c) {
      const float value = half_to_float(pixels[i + c]);
      if (!std::isfinite(value)) v.finite = false;
      v.min_value = std::min(v.min_value, static_cast<double>(value));
      v.max_value = std::max(v.max_value, static_cast<double>(value));
    }
  }
  if (expected && expected->size() == pixels.size()) {
    // The Windows JPEG XR codec canonicalizes IEEE-754 negative zero to
    // positive zero. They are numerically identical; every non-zero FP16 code
    // must remain bit-exact for the lossless claim.
    v.exact_roundtrip = std::equal(expected->begin(), expected->end(), pixels.begin(),
        [](uint16_t a, uint16_t b) {
          return a == b || ((a & 0x7fffu) == 0 && (b & 0x7fffu) == 0);
        });
  }
  v.color_encoding = "linear scRGB; 1.0 = 80 cd/m2; sRGB/BT.709 primaries";
  v.checks.push_back("WIC JPEG XR decoder opened output");
  v.checks.push_back("FP16 RGBA WIC pixel format preserved");
  v.checks.push_back(v.finite ? "all decoded RGB values finite" : "non-finite decoded value");
  // scRGB 1.0 is a reference level, not a minimum required signal.
  // A lossless export checks every channel against its actual FP16 source.
  v.checks.push_back(v.max_value > 1.0 ? "RGB values exceed scRGB 1.0"
                                       : "RGB values at or below scRGB 1.0");
  if (expected) v.checks.push_back(v.exact_roundtrip
      ? "FP16 lossless roundtrip (allowing IEEE-754 signed-zero canonicalization)"
      : "FP16 lossless roundtrip mismatch");
  v.passed = v.finite && (!expected || v.exact_roundtrip);
  return v;
}

DecodedImage decode_jxr_input(const std::filesystem::path& path, hdrbridge::DecodeOptions options) {
  ComScope com;
  auto factory = wic_factory();
  ComPtr<IWICBitmapDecoder> decoder;
  require_hr(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
      WICDecodeMetadataCacheOnDemand, &decoder), "open JPEG XR input");
  ComPtr<IWICBitmapFrameDecode> frame;
  require_hr(decoder->GetFrame(0, &frame), "read JPEG XR input frame");
  DecodedImage decoded;
  decoded.info.path = path; decoded.info.format = "JPEG XR"; decoded.info.container_brand = "JXR ";
  decoded.info.asset_kind = "non-HDR"; decoded.info.codec = "JPEG XR";
  require_hr(frame->GetSize(&decoded.info.width, &decoded.info.height), "read JPEG XR input dimensions");
  WICPixelFormatGUID format{};
  require_hr(frame->GetPixelFormat(&format), "read JPEG XR input pixel format");
  UINT color_context_count = 0;
  const HRESULT color_context_result = frame->GetColorContexts(0, nullptr, &color_context_count);
  decoded.info.icc_present = SUCCEEDED(color_context_result) && color_context_count > 0;
  decoded.info.icc_status = FAILED(color_context_result)
      ? "unsupported" : metadata_status(decoded.info.icc_present);
  ComPtr<IWICMetadataQueryReader> metadata_reader;
  const HRESULT metadata_result = frame->GetMetadataQueryReader(&metadata_reader);
  if (metadata_result == WINCODEC_ERR_UNSUPPORTEDOPERATION || metadata_result == E_NOINTERFACE) {
    decoded.info.exif_status = "unsupported";
    decoded.info.xmp_status = "unsupported";
    decoded.info.orientation_status = "unsupported";
  } else if (FAILED(metadata_result)) {
    decoded.info.exif_status = "read-error";
    decoded.info.xmp_status = "read-error";
    decoded.info.orientation_status = "read-error";
  } else {
    decoded.info.exif_present =
        wic_metadata_query_present(metadata_reader.Get(), L"/ifd/{ushort=34665}") ||
        wic_metadata_query_present(metadata_reader.Get(), L"/ifd/exif/{ushort=36867}");
    decoded.info.xmp_present =
        wic_metadata_query_present(metadata_reader.Get(), L"/ifd/{ushort=700}");
    decoded.info.exif_status = metadata_status(decoded.info.exif_present);
    decoded.info.xmp_status = metadata_status(decoded.info.xmp_present);
    PROPVARIANT orientation_value{};
    if (wic_metadata_query_present(metadata_reader.Get(), L"/ifd/{ushort=274}",
                                   &orientation_value)) {
      if (orientation_value.vt == VT_UI2) decoded.info.original_orientation =
          static_cast<uint8_t>(std::clamp<unsigned>(orientation_value.uiVal, 1, 8));
      else if (orientation_value.vt == VT_UI4) decoded.info.original_orientation =
          static_cast<uint8_t>(std::clamp<unsigned long>(orientation_value.ulVal, 1, 8));
      decoded.info.orientation_status = "present";
      PropVariantClear(&orientation_value);
    } else {
      decoded.info.orientation_status = "absent";
    }
  }
  const auto read_wic_icc = [&]() -> std::vector<uint8_t> {
    std::vector<uint8_t> icc;
    if (!decoded.info.icc_present) return icc;
    std::vector<ComPtr<IWICColorContext>> contexts(color_context_count);
    std::vector<IWICColorContext*> raw_contexts;
    for (auto& context : contexts) {
      require_hr(factory->CreateColorContext(&context), "create JPEG XR color context");
      raw_contexts.push_back(context.Get());
    }
    if (SUCCEEDED(frame->GetColorContexts(color_context_count, raw_contexts.data(), &color_context_count))) {
      for (UINT i = 0; i < color_context_count; ++i) {
        UINT size = 0;
        if (SUCCEEDED(contexts[i]->GetProfileBytes(0, nullptr, &size)) && size) {
          icc.resize(size);
          if (SUCCEEDED(contexts[i]->GetProfileBytes(size, icc.data(), &size))) break;
          icc.clear();
        }
      }
    }
    return icc;
  };
  const bool wic_half = format == GUID_WICPixelFormat64bppRGBAHalf ||
                        format == GUID_WICPixelFormat64bppRGBHalf ||
                        format == GUID_WICPixelFormat48bppRGBHalf;
  const bool wic_float = format == GUID_WICPixelFormat128bppRGBAFloat ||
                         format == GUID_WICPixelFormat128bppRGBFloat ||
                         format == GUID_WICPixelFormat96bppRGBFloat;
  if (wic_half || wic_float) {
    const bool has_alpha = format == GUID_WICPixelFormat64bppRGBAHalf ||
                           format == GUID_WICPixelFormat128bppRGBAFloat;
    const bool is_4ch = has_alpha || format == GUID_WICPixelFormat64bppRGBHalf ||
                        format == GUID_WICPixelFormat128bppRGBFloat;
    const size_t channels = is_4ch ? 4u : 3u;
    const size_t bpc = wic_half ? 2u : 4u;
    const size_t stride = static_cast<size_t>(decoded.info.width) * channels * bpc;
    if (!stride || decoded.info.height > std::numeric_limits<UINT>::max() / stride) {
      throw std::runtime_error("float JPEG XR exceeds the WIC pixel buffer limit");
    }
    std::vector<uint8_t> raw(stride * decoded.info.height);
    require_hr(frame->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(raw.size()),
                                 raw.data()), "decode JPEG XR float input");
    const auto icc = read_wic_icc();
    decoded.info.asset_kind = "direct-hdr";
    decoded.info.bit_depth = wic_half ? 16u : 32u;
    decoded.info.is_float = true;
    decoded.info.chroma = has_alpha ? (wic_half ? "4:4:4 RGBA FP16" : "4:4:4 RGBA FP32")
                                    : (wic_half ? "4:4:4 RGB FP16" : "4:4:4 RGB FP32");
    decoded.info.pixel_format = wic_half
        ? (is_4ch ? (has_alpha ? "64bpp RGBA FP16" : "64bpp RGB FP16") : "48bpp RGB FP16")
        : (is_4ch ? (has_alpha ? "128bpp RGBA FP32" : "128bpp RGB FP32") : "96bpp RGB FP32");
    decoded.info.profile = wic_half ? "FP16 linear scRGB (1.0 = 80 cd/m2)"
                                    : "FP32 linear scRGB (1.0 = 80 cd/m2)";
    decoded.info.color_model = "RGB";
    decoded.info.color_signal_kind = "WIC pixel format / scRGB convention";
    decode_jxr_linear_float(decoded, options, raw, channels, wic_half, has_alpha, icc);
  } else if (format == GUID_WICPixelFormat16bppBGR555 ||
             format == GUID_WICPixelFormat16bppBGR565) {
    const bool is_565 = format == GUID_WICPixelFormat16bppBGR565;
    decoded.info.profile = "SDR JPEG XR";
    decoded.info.color_model = "RGB";
    decoded.info.bit_depth = is_565 ? 6u : 5u;
    decoded.info.chroma = is_565 ? "RGB 5/6/5" : "RGB 5/5/5";
    decoded.info.pixel_format = is_565 ? "16bpp BGR565" : "16bpp BGR555";
    const size_t stride = static_cast<size_t>(decoded.info.width) * 2u;
    if (!stride || decoded.info.height > std::numeric_limits<UINT>::max() / stride) {
      throw std::runtime_error("SDR JPEG XR exceeds the WIC pixel buffer limit");
    }
    std::vector<uint8_t> pixels(stride * decoded.info.height);
    require_hr(frame->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(pixels.size()),
                                 pixels.data()), "decode packed SDR JPEG XR");
    decode_jxr_packed_555_565(decoded, options, pixels, is_565, read_wic_icc());
  } else if (format == GUID_WICPixelFormat32bppBGR101010) {
    decoded.info.profile = "SDR JPEG XR";
    decoded.info.color_model = "RGB";
    decoded.info.bit_depth = 10u;
    decoded.info.chroma = "RGB 10/10/10";
    decoded.info.pixel_format = "32bpp BGR101010";
    const size_t stride = static_cast<size_t>(decoded.info.width) * 4u;
    if (!stride || decoded.info.height > std::numeric_limits<UINT>::max() / stride) {
      throw std::runtime_error("SDR JPEG XR exceeds the WIC pixel buffer limit");
    }
    std::vector<uint8_t> pixels(stride * decoded.info.height);
    require_hr(frame->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(pixels.size()),
                                 pixels.data()), "decode BGR101010 JPEG XR");
    decode_jxr_bgr101010(decoded, options, pixels, read_wic_icc());
  } else if (format == GUID_WICPixelFormat8bppGray ||
             format == GUID_WICPixelFormat16bppGray ||
             format == GUID_WICPixelFormat24bppRGB ||
             format == GUID_WICPixelFormat24bppBGR ||
             format == GUID_WICPixelFormat32bppBGR ||
             format == GUID_WICPixelFormat32bppBGRA ||
             format == GUID_WICPixelFormat32bppRGB ||
             format == GUID_WICPixelFormat32bppRGBA ||
             format == GUID_WICPixelFormat48bppRGB ||
             format == GUID_WICPixelFormat64bppRGBA) {
    decoded.info.profile = "SDR JPEG XR";
    decoded.info.bit_depth = format == GUID_WICPixelFormat16bppGray ||
                             format == GUID_WICPixelFormat48bppRGB ||
                             format == GUID_WICPixelFormat64bppRGBA ? 16u : 8u;
    decoded.info.chroma = format == GUID_WICPixelFormat8bppGray ||
                          format == GUID_WICPixelFormat16bppGray
        ? "grayscale" : "RGB/RGBA";
    decoded.info.color_model = decoded.info.chroma == "grayscale" ? "Gray" : "RGB";
    decoded.info.pixel_format = "SDR integer JPEG XR";
    const bool bgr = format == GUID_WICPixelFormat24bppBGR ||
                     format == GUID_WICPixelFormat32bppBGR ||
                     format == GUID_WICPixelFormat32bppBGRA;
    const bool alpha = format == GUID_WICPixelFormat32bppBGRA ||
                       format == GUID_WICPixelFormat32bppRGBA ||
                       format == GUID_WICPixelFormat64bppRGBA;
    decoded.info.has_alpha = alpha;
    const size_t channels = decoded.info.chroma == "grayscale" ? 1u
        : alpha || format == GUID_WICPixelFormat32bppBGR || format == GUID_WICPixelFormat32bppRGB ? 4u : 3u;
    const bool wide = decoded.info.bit_depth == 16;
    const size_t stride = decoded.info.width * channels * (wide ? 2u : 1u);
    if (!stride || decoded.info.height > std::numeric_limits<UINT>::max() / stride) {
      throw std::runtime_error("SDR JPEG XR exceeds the WIC pixel buffer limit");
    }
    std::vector<uint8_t> pixels(stride * decoded.info.height);
    require_hr(frame->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(pixels.size()),
                                 pixels.data()), "decode SDR JPEG XR");
    decode_sdr_jxr_samples(decoded, options, pixels, channels, wide, bgr, alpha, read_wic_icc());
  } else {
    throw std::runtime_error("JPEG XR pixel layout is outside the supported RGB/Gray/FP16/FP32 formats");
  }
  return decoded;
}
#else
static void require_jxr(ERR error, const char* operation) {
  if (error != WMP_errSuccess) {
    throw std::runtime_error(std::string(operation) + " failed (JPEG XR error " +
                             std::to_string(error) + ")");
  }
}

void encode_jxr(const std::filesystem::path& path, uint32_t width, uint32_t height,
                const std::vector<uint16_t>& rgba_half,
                const ConversionOptions& options) {
  PKFactory* factory = nullptr;
  PKCodecFactory* codecs = nullptr;
  PKImageEncode* encoder = nullptr;
  WMPStream* stream = nullptr;
  auto cleanup = [&] {
    if (encoder) encoder->Release(&encoder);
    if (codecs) codecs->Release(&codecs);
    if (factory) factory->Release(&factory);
  };
  try {
    require_jxr(PKCreateFactory(&factory, PK_SDK_VERSION), "create JPEG XR stream factory");
    require_jxr(factory->CreateStreamFromFilename(&stream, path.string().c_str(), "wb"),
                "open JPEG XR output");
    require_jxr(PKCreateCodecFactory(&codecs, WMP_SDK_VERSION),
                "create JPEG XR codec factory");
    require_jxr(codecs->CreateCodec(&IID_PKImageWmpEncode,
                                    reinterpret_cast<void**>(&encoder)),
                "create JPEG XR encoder");

    CWMIStrCodecParam parameters{};
    parameters.cfColorFormat = YUV_444;
    parameters.bdBitDepth = BD_LONG;
    parameters.bfBitstreamFormat = FREQUENCY;
    parameters.bProgressiveMode = TRUE;
    parameters.olOverlap = options.lossless ? OL_NONE : OL_ONE;
    parameters.sbSubband = SB_ALL;
    parameters.uAlphaMode = 2;
    parameters.uiDefaultQPIndexAlpha = 1;
    if (options.lossless) {
      parameters.uiDefaultQPIndex = 1;
      parameters.uiDefaultQPIndexU = 1;
      parameters.uiDefaultQPIndexV = 1;
      parameters.uiDefaultQPIndexYHP = 1;
      parameters.uiDefaultQPIndexUHP = 1;
      parameters.uiDefaultQPIndexVHP = 1;
    } else {
      static constexpr int kQp16f[11][6] = {
        {148,177,171,165,187,191}, {133,155,153,147,172,181},
        {114,133,138,130,157,167}, {97,118,120,109,137,144},
        {76,98,103,85,115,121}, {63,86,91,62,96,99},
        {46,68,71,43,73,75}, {29,48,52,27,48,51},
        {16,30,35,14,29,34}, {8,14,17,7,13,17}, {3,5,7,3,5,6}};
      const float quality = std::clamp(options.image_quality, 0.0f, 1.0f) * 10.0f;
      const int lower = std::clamp(static_cast<int>(quality), 0, 10);
      const int upper = std::min(lower + 1, 10);
      const float fraction = quality - lower;
      std::array<U8*, 6> targets{
          &parameters.uiDefaultQPIndex, &parameters.uiDefaultQPIndexU,
          &parameters.uiDefaultQPIndexV, &parameters.uiDefaultQPIndexYHP,
          &parameters.uiDefaultQPIndexUHP, &parameters.uiDefaultQPIndexVHP};
      for (size_t index = 0; index < targets.size(); ++index) {
        *targets[index] = static_cast<U8>(std::lround(
            kQp16f[lower][index] * (1.0f - fraction) +
            kQp16f[upper][index] * fraction));
      }
    }
    require_jxr(encoder->Initialize(encoder, stream, &parameters,
                                    sizeof(parameters)),
                "initialize JPEG XR encoder");
    require_jxr(encoder->SetPixelFormat(encoder, GUID_PKPixelFormat64bppRGBAHalf),
                "set JPEG XR FP16 RGBA format");
    require_jxr(encoder->SetSize(encoder, static_cast<I32>(width),
                                static_cast<I32>(height)),
                "set JPEG XR dimensions");
    require_jxr(encoder->SetResolution(encoder, 96.0f, 96.0f),
                "set JPEG XR resolution");
    require_jxr(encoder->WritePixels(encoder, height,
                reinterpret_cast<U8*>(const_cast<uint16_t*>(rgba_half.data())),
                width * 8u), "write JPEG XR FP16 pixels");
    cleanup();
  } catch (...) {
    cleanup();
    throw;
  }
}

Verification decode_jxr(const std::filesystem::path& path,
                        const std::vector<uint16_t>* expected) {
  PKCodecFactory* codecs = nullptr;
  PKImageDecode* decoder = nullptr;
  PKFormatConverter* converter = nullptr;
  auto cleanup = [&] {
    if (converter) converter->Release(&converter);
    if (decoder) decoder->Release(&decoder);
    if (codecs) codecs->Release(&codecs);
  };
  try {
    require_jxr(PKCreateCodecFactory(&codecs, WMP_SDK_VERSION),
                "create JPEG XR decoder factory");
    require_jxr(codecs->CreateDecoderFromFile(path.string().c_str(), &decoder),
                "open JPEG XR input");
    require_jxr(codecs->CreateFormatConverter(&converter),
                "create JPEG XR format converter");
    char extension[] = ".jxr";
    require_jxr(converter->Initialize(converter, decoder, extension,
                                      GUID_PKPixelFormat64bppRGBAHalf),
                "configure JPEG XR FP16 decode");
    I32 width = 0, height = 0;
    require_jxr(converter->GetSize(converter, &width, &height),
                "read JPEG XR dimensions");
    if (width <= 0 || height <= 0) throw std::runtime_error("invalid JPEG XR dimensions");
    std::vector<uint16_t> pixels(static_cast<size_t>(width) * height * 4u);
    const PKRect rect{0, 0, width, height};
    require_jxr(converter->Copy(converter, &rect,
                reinterpret_cast<U8*>(pixels.data()), static_cast<U32>(width) * 8u),
                "decode JPEG XR FP16 pixels");

    Verification result;
    result.width = static_cast<uint32_t>(width);
    result.height = static_cast<uint32_t>(height);
    result.bit_depth = 16;
    result.pixel_format = "64bpp RGBA half-float";
    result.color_encoding = "linear scRGB; 1.0 = 80 cd/m2; sRGB/BT.709 primaries";
    result.range_measured = true;
    result.min_value = std::numeric_limits<double>::infinity();
    result.max_value = -std::numeric_limits<double>::infinity();
    for (size_t index = 0; index < pixels.size(); index += 4u) {
      for (size_t channel = 0; channel < 3; ++channel) {
        const float value = half_to_float(pixels[index + channel]);
        result.finite = result.finite && std::isfinite(value);
        result.min_value = std::min(result.min_value, static_cast<double>(value));
        result.max_value = std::max(result.max_value, static_cast<double>(value));
      }
    }
    if (expected && expected->size() == pixels.size()) {
      result.exact_roundtrip = std::equal(expected->begin(), expected->end(), pixels.begin(),
          [](uint16_t left, uint16_t right) {
            return left == right || ((left & 0x7fffu) == 0 && (right & 0x7fffu) == 0);
          });
    }
    result.checks.push_back("portable JPEG XR decoder opened FP16 output");
    result.checks.push_back(result.finite ? "all decoded RGB values finite" :
                                           "non-finite decoded value");
    result.checks.push_back(result.max_value > 1.0 ? "HDR values exceed SDR white" :
                                                   "HDR range clipped to SDR white");
    result.passed = result.finite && result.max_value > 1.0 &&
        (!expected || result.exact_roundtrip);
    cleanup();
    return result;
  } catch (...) {
    cleanup();
    throw;
  }
}

static DecodedImage decode_portable_jxr(const std::filesystem::path& path, DecodeOptions options,
                                        [[maybe_unused]] uint32_t edge, [[maybe_unused]] bool tile) {
  PKCodecFactory* codecs = nullptr;
  PKImageDecode* decoder = nullptr;
  PKFormatConverter* converter = nullptr;
  auto cleanup = [&] {
    if (converter) converter->Release(&converter);
    if (decoder) decoder->Release(&decoder);
    if (codecs) codecs->Release(&codecs);
  };
  try {
    require_jxr(PKCreateCodecFactory(&codecs, WMP_SDK_VERSION),
                "create JPEG XR decoder factory");
    require_jxr(codecs->CreateDecoderFromFile(path.string().c_str(), &decoder),
                "open JPEG XR input");
    PKPixelFormatGUID source_format{};
    require_jxr(decoder->GetPixelFormat(decoder, &source_format),
                "read JPEG XR pixel format");
    const bool fp16 = IsEqualGUID(source_format, GUID_PKPixelFormat64bppRGBAHalf) ||
                      IsEqualGUID(source_format, GUID_PKPixelFormat64bppRGBHalf) ||
                      IsEqualGUID(source_format, GUID_PKPixelFormat48bppRGBHalf);
#ifdef __ANDROID__
    const bool fp32 = IsEqualGUID(source_format, GUID_PKPixelFormat128bppRGBAFloat) ||
                      IsEqualGUID(source_format, GUID_PKPixelFormat128bppRGBFloat) ||
                      IsEqualGUID(source_format, GUID_PKPixelFormat96bppRGBFloat);
#else
    const bool fp32 = false;
#endif
    const bool common_sdr =
        IsEqualGUID(source_format, GUID_PKPixelFormat8bppGray) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat16bppGray) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat16bppRGB555) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat16bppRGB565) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat32bppRGB101010) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat24bppBGR) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat24bppRGB) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat32bppBGR) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat32bppBGRA) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat32bppRGB) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat32bppRGBA) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat48bppRGB) ||
        IsEqualGUID(source_format, GUID_PKPixelFormat64bppRGBA);
    if (!fp16 && !fp32 && !common_sdr) {
      throw std::runtime_error("JPEG XR pixel layout is outside the supported RGB/Gray/FP16/FP32 formats");
    }
    if (common_sdr) {
      I32 width = 0, height = 0;
      require_jxr(decoder->GetSize(decoder, &width, &height),
                  "read SDR JPEG XR dimensions");
      if (width <= 0 || height <= 0) throw std::runtime_error("invalid JPEG XR dimensions");
      DecodedImage decoded;
      decoded.info.path = path;
      decoded.info.format = "JPEG XR";
      decoded.info.container_brand = "JXR ";
      decoded.info.asset_kind = "non-HDR";
      decoded.info.codec = "JPEG XR";
      decoded.info.width = static_cast<uint32_t>(width);
      decoded.info.height = static_cast<uint32_t>(height);
      decoded.info.profile = "SDR JPEG XR";
      const bool is_555 = IsEqualGUID(source_format, GUID_PKPixelFormat16bppRGB555);
      const bool is_565 = IsEqualGUID(source_format, GUID_PKPixelFormat16bppRGB565);
      const bool is_101010 = IsEqualGUID(source_format, GUID_PKPixelFormat32bppRGB101010);
      decoded.info.bit_depth = is_101010 ? 10u : is_565 ? 6u : is_555 ? 5u
          : (IsEqualGUID(source_format, GUID_PKPixelFormat16bppGray) ||
             IsEqualGUID(source_format, GUID_PKPixelFormat48bppRGB) ||
             IsEqualGUID(source_format, GUID_PKPixelFormat64bppRGBA) ? 16u : 8u);
      decoded.info.chroma = IsEqualGUID(source_format, GUID_PKPixelFormat8bppGray) ||
                            IsEqualGUID(source_format, GUID_PKPixelFormat16bppGray)
          ? "grayscale" : is_101010 ? "RGB 10/10/10" : is_565 ? "RGB 5/6/5" : is_555 ? "RGB 5/5/5" : "RGB/RGBA";
      decoded.info.color_model = decoded.info.chroma == "grayscale" ? "Gray" : "RGB";
      decoded.info.pixel_format = is_101010 ? "32bpp RGB101010" : is_565 ? "16bpp RGB565"
          : is_555 ? "16bpp RGB555" : "SDR integer JPEG XR";
      decoded.info.color_signal_kind = "No validated HDR representation";
      decoded.info.exif_status = "unsupported";
      decoded.info.xmp_status = "unsupported";
      decoded.info.icc_status = "unsupported";
      decoded.info.orientation_status = "unsupported";
#ifdef __ANDROID__
      const bool bgr = IsEqualGUID(source_format, GUID_PKPixelFormat24bppBGR) ||
                       IsEqualGUID(source_format, GUID_PKPixelFormat32bppBGR) ||
                       IsEqualGUID(source_format, GUID_PKPixelFormat32bppBGRA);
      const bool alpha = IsEqualGUID(source_format, GUID_PKPixelFormat32bppBGRA) ||
                         IsEqualGUID(source_format, GUID_PKPixelFormat32bppRGBA) ||
                         IsEqualGUID(source_format, GUID_PKPixelFormat64bppRGBA);
      decoded.info.has_alpha = alpha;
      const bool wide = decoded.info.bit_depth == 16;
      const size_t stride = is_101010 ? static_cast<size_t>(width) * 4u
          : (is_555 || is_565) ? static_cast<size_t>(width) * 2u
          : static_cast<size_t>(width) * (decoded.info.chroma == "grayscale" ? 1u
              : alpha || IsEqualGUID(source_format, GUID_PKPixelFormat32bppBGR) ||
                        IsEqualGUID(source_format, GUID_PKPixelFormat32bppRGB) ? 4u : 3u) * (wide ? 2u : 1u);
      const size_t channels = decoded.info.chroma == "grayscale" ? 1u
          : alpha || IsEqualGUID(source_format, GUID_PKPixelFormat32bppBGR) ||
                    IsEqualGUID(source_format, GUID_PKPixelFormat32bppRGB) ? 4u : 3u;
      if (stride > std::numeric_limits<U32>::max() ||
          static_cast<size_t>(height) > std::numeric_limits<size_t>::max() / stride) {
        throw std::runtime_error("invalid SDR JPEG XR stride or dimensions");
      }
      std::vector<uint8_t> pixels(stride * static_cast<size_t>(height));
      const PKRect rect{0, 0, width, height};
      decoder->WMP.wmiSCP.uAlphaMode = alpha ? 2 : 0;
      require_jxr(decoder->Copy(decoder, &rect, pixels.data(), static_cast<U32>(stride)),
                  "decode SDR JPEG XR");
      U32 icc_size = 0;
      std::vector<uint8_t> icc;
      if (decoder->GetColorContext(decoder, nullptr, &icc_size) == WMP_errSuccess && icc_size) {
        icc.resize(icc_size);
        if (decoder->GetColorContext(decoder, icc.data(), &icc_size) != WMP_errSuccess) icc.clear();
      }
      decoded.info.icc_status = icc_size ? "read-error" : "absent";
      if (is_555 || is_565) {
        decode_jxr_packed_555_565(decoded, options, pixels, is_565, icc);
      } else if (is_101010) {
        decode_jxr_bgr101010(decoded, options, pixels, icc);
      } else {
        decode_sdr_jxr_samples(decoded, options, pixels, channels, wide, bgr, alpha, icc);
      }
#endif
      cleanup();
      return decoded;
    }
#ifdef __ANDROID__
    {
      // Read native FP16/FP32 layout directly so jxrlib does not fail on missing
      // RGBHalf -> RGBAHalf converters, while preserving alpha and reading ICC.
      I32 width = 0, height = 0;
      require_jxr(decoder->GetSize(decoder, &width, &height),
                  "read JPEG XR input dimensions");
      if (width <= 0 || height <= 0) throw std::runtime_error("invalid JPEG XR dimensions");
      if (edge) {
        // jxrlib can skip entire frequency bands at 1/4 and 1/16 resolution.
        unsigned scale = 1;
        const auto dimension = static_cast<unsigned>(tile ? std::min(width, height) : std::max(width, height));
        // jxrlib stops reducing both axes as soon as either dimension reaches
        // the requested thumbnail size. A smaller ROI would crop the long axis.
        const auto short_side = static_cast<unsigned>(std::min(width, height));
        while (scale < 16 && short_side > scale && dimension / (scale * 2) >= edge)
          scale *= 2;
        if (scale > 1) {
          width = (width - 1) / scale + 1;
          height = (height - 1) / scale + 1;
          auto& view = decoder->WMP.wmiI;
          view.cThumbnailWidth = view.cROIWidth = width;
          view.cThumbnailHeight = view.cROIHeight = height;
          view.cROILeftX = view.cROITopY = 0;
        }
      }
      const bool has_alpha = IsEqualGUID(source_format, GUID_PKPixelFormat64bppRGBAHalf) ||
                             IsEqualGUID(source_format, GUID_PKPixelFormat128bppRGBAFloat);
      const bool is_4ch = has_alpha ||
                          IsEqualGUID(source_format, GUID_PKPixelFormat64bppRGBHalf) ||
                          IsEqualGUID(source_format, GUID_PKPixelFormat128bppRGBFloat);
      const size_t channels = is_4ch ? 4u : 3u;
      const size_t bpc = fp16 ? 2u : 4u;
      const size_t stride = static_cast<size_t>(width) * channels * bpc;
      if (stride > std::numeric_limits<U32>::max() ||
          static_cast<size_t>(height) > std::numeric_limits<size_t>::max() / stride) {
        throw std::runtime_error("invalid float JPEG XR stride or dimensions");
      }
      std::vector<uint8_t> raw(stride * static_cast<size_t>(height));
      const PKRect rect{0, 0, width, height};
      decoder->WMP.wmiSCP.uAlphaMode = has_alpha ? 2 : 0;
      require_jxr(decoder->Copy(decoder, &rect, raw.data(), static_cast<U32>(stride)),
                  "decode float JPEG XR input pixels");
      U32 icc_size = 0;
      std::vector<uint8_t> icc;
      if (decoder->GetColorContext(decoder, nullptr, &icc_size) == WMP_errSuccess && icc_size) {
        icc.resize(icc_size);
        if (decoder->GetColorContext(decoder, icc.data(), &icc_size) != WMP_errSuccess) icc.clear();
      }
      DecodedImage decoded;
      decoded.info.path = path;
      decoded.info.format = "JPEG XR";
      decoded.info.container_brand = "JXR ";
      decoded.info.asset_kind = "direct-hdr";
      decoded.info.codec = "JPEG XR";
      decoded.info.width = static_cast<uint32_t>(width);
      decoded.info.height = static_cast<uint32_t>(height);
      decoded.info.profile = fp16 ? "FP16 linear scRGB (1.0 = 80 cd/m2)"
                                  : "FP32 linear scRGB (1.0 = 80 cd/m2)";
      decoded.info.bit_depth = fp16 ? 16u : 32u;
      decoded.info.is_float = true;
      decoded.info.color_model = "RGB";
      decoded.info.chroma = has_alpha ? (fp16 ? "4:4:4 RGBA FP16" : "4:4:4 RGBA FP32")
                                      : (fp16 ? "4:4:4 RGB FP16" : "4:4:4 RGB FP32");
      decoded.info.pixel_format = fp16
          ? (is_4ch ? (has_alpha ? "64bpp RGBA FP16" : "64bpp RGB FP16") : "48bpp RGB FP16")
          : (is_4ch ? (has_alpha ? "128bpp RGBA FP32" : "128bpp RGB FP32") : "96bpp RGB FP32");
      decoded.info.color_signal_kind = "JPEG XR FP16/FP32 pixel format / scRGB convention";
      decoded.info.exif_status = "unsupported";
      decoded.info.xmp_status = "unsupported";
      decoded.info.icc_status = icc_size ? "read-error" : "absent";
      decoded.info.orientation_status = "unsupported";
      decode_jxr_linear_float(decoded, options, raw, channels, fp16, has_alpha, icc);
      cleanup();
      return decoded;
    }
#endif
    require_jxr(codecs->CreateFormatConverter(&converter),
                "create JPEG XR input converter");
    char extension[] = ".jxr";
    require_jxr(converter->Initialize(converter, decoder, extension,
                                      GUID_PKPixelFormat64bppRGBAHalf),
                "configure JPEG XR input conversion");
    I32 width = 0, height = 0;
    require_jxr(converter->GetSize(converter, &width, &height),
                "read JPEG XR input dimensions");
    if (width <= 0 || height <= 0) throw std::runtime_error("invalid JPEG XR dimensions");
    std::vector<uint16_t> rgba(static_cast<size_t>(width) * height * 4u);
    const PKRect rect{0, 0, width, height};
    require_jxr(converter->Copy(converter, &rect,
                reinterpret_cast<U8*>(rgba.data()), static_cast<U32>(width) * 8u),
                "decode JPEG XR input pixels");

    DecodedImage decoded;
    decoded.info.path = path;
    decoded.info.format = "JPEG XR";
    decoded.info.container_brand = "JXR ";
    decoded.info.asset_kind = "direct-hdr";
    decoded.info.codec = "JPEG XR";
    decoded.info.width = static_cast<uint32_t>(width);
    decoded.info.height = static_cast<uint32_t>(height);
    decoded.info.profile = "FP16 linear scRGB (1.0 = 80 cd/m2)";
    decoded.info.bit_depth = 16;
    decoded.info.chroma = "4:4:4 RGBA FP16";
    decoded.info.pixel_format = "64bpp RGBA half-float";
    decoded.info.color_signal_kind = "JPEG XR FP16 pixel format / scRGB convention";
    decoded.info.primaries = 1;
    decoded.info.transfer = 8;
    decoded.info.matrix = 0;
    decoded.info.full_range = true;
    decoded.info.range_known = true;
    decoded.info.exif_status = "unsupported";
    decoded.info.xmp_status = "unsupported";
    decoded.info.icc_status = "unsupported";
    decoded.info.orientation_status = "unsupported";
    const size_t pixel_count = static_cast<size_t>(width) * height;
#ifdef __ANDROID__
    if (options != DecodeOptions{}) {
      SdrColorEncoding signal;
      signal.transfer = 8;
      interpret_rgb(decoded, options, signal, FloatSamples(pixel_count * 3, [&](size_t i) {
        return half_to_float_finite(rgba[(i / 3) * 4 + i % 3]);
      }));
      cleanup();
      return decoded;
    }
#endif
    decoded.rgb.resize(pixel_count * 3u);
    parallel_pixel_blocks(pixel_count, [&](size_t begin, size_t end) {
      for (size_t pixel = begin; pixel < end; ++pixel) {
        const double red = static_cast<double>(half_to_float_finite(rgba[pixel * 4u])) * 80.0;
        const double green = static_cast<double>(half_to_float_finite(rgba[pixel * 4u + 1u])) * 80.0;
        const double blue = static_cast<double>(half_to_float_finite(rgba[pixel * 4u + 2u])) * 80.0;
        const auto rec2020 = apply_gamut_matrix(kRec709ToRec2020, red, green, blue);
        for (size_t channel = 0; channel < 3; ++channel) {
          decoded.rgb[pixel * 3u + channel] = static_cast<uint16_t>(std::llround(
              forward_pq(std::clamp(rec2020[channel], 0.0, 10000.0)) * 65535.0));
        }
      }
    });
    cleanup();
    return decoded;
  } catch (...) {
    cleanup();
    throw;
  }
}

DecodedImage decode_jxr_input(const std::filesystem::path& path, DecodeOptions options) {
  return decode_portable_jxr(path, options, 0, false);
}
#ifdef __ANDROID__
DecodedImage decode_jxr_thumbnail(const std::filesystem::path& path, uint32_t edge, bool tile) {
  return decode_portable_jxr(path, {}, edge, tile);
}
#endif
#endif

}  // namespace hdrbridge::detail
