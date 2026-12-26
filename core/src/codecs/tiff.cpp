#include "codecs/tiff.h"
#include "color/icc_profile.h"
#include "color/signaling.h"
#include "color/gamut.h"
#include "color/luminance_mapping.h"
#include "color/sdr_input.h"
#include "color/half_float.h"
#include "color/pq.h"
#include "codecs/gainmap/tiff.h"
#include "image/orientation.h"
#include "infrastructure/files.h"
#include "infrastructure/pixel_workers.h"
#include "metadata/exif_payload.h"
#include "metadata/source_metadata.h"
#include "metadata/tiff_input_exif.h"
#include "hdrbridge_version.h"
#include <lcms2.h>
#include <tiffio.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace hdrbridge::detail {

void encode_gainmap_tiff(const std::filesystem::path& path,
                         const gainmap::GainMapRaster& raster, uint32_t) {
  TIFF* raw = nullptr;
#ifdef _WIN32
  raw = TIFFOpenW(path.c_str(), "w");
#else
  raw = TIFFOpen(path.string().c_str(), "w");
#endif
  if (!raw) throw std::runtime_error("cannot create gain-map TIFF");
  std::unique_ptr<TIFF, void(*)(TIFF*)> tiff(raw, TIFFClose);
  TIFFSetField(tiff.get(), TIFFTAG_IMAGEWIDTH, raster.width);
  TIFFSetField(tiff.get(), TIFFTAG_IMAGELENGTH, raster.height);
  const bool rgb = raster.channels == 3;
  TIFFSetField(tiff.get(), TIFFTAG_SAMPLESPERPIXEL, rgb ? 3 : 1);
  TIFFSetField(tiff.get(), TIFFTAG_BITSPERSAMPLE, 16);
  TIFFSetField(tiff.get(), TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
  TIFFSetField(tiff.get(), TIFFTAG_PHOTOMETRIC,
               rgb ? PHOTOMETRIC_RGB : PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tiff.get(), TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff.get(), TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tiff.get(), TIFFTAG_COMPRESSION, COMPRESSION_ADOBE_DEFLATE);
  TIFFSetField(tiff.get(), TIFFTAG_ROWSPERSTRIP, raster.height);
  std::vector<uint16_t> plane;
  const uint16_t* samples = raster.rgb16.data();
  size_t sample_count = raster.rgb16.size();
  if (!rgb) {
    plane.resize(static_cast<size_t>(raster.width) * raster.height);
    for (size_t p = 0; p < plane.size(); ++p) plane[p] = raster.rgb16[p * 3u];
    samples = plane.data();
    sample_count = plane.size();
  }
  if (TIFFWriteEncodedStrip(tiff.get(), 0, const_cast<uint16_t*>(samples),
      static_cast<tmsize_t>(sample_count * sizeof(uint16_t))) < 0) {
    throw std::runtime_error("cannot write gain-map TIFF");
  }
}

struct TiffDeleter { void operator()(TIFF* value) const { if (value) TIFFClose(value); } };
using TiffPtr = std::unique_ptr<TIFF, TiffDeleter>;

static TiffPtr open_tiff(const std::filesystem::path& path, const char* mode) {
#ifdef _WIN32
  TIFF* value = TIFFOpenW(path.c_str(), mode);
#else
  TIFF* value = TIFFOpen(path.string().c_str(), mode);
#endif
  if (!value) throw std::runtime_error("cannot open TIFF: " + path.string());
  return TiffPtr(value);
}

void encode_tiff(const std::filesystem::path& path, const DecodedImage& decoded,
                 const ConversionOptions& options, const std::vector<uint16_t>& pixels) {
  auto tiff = open_tiff(path, "w");
  const bool p3 = options.output_gamut == "p3";
  auto icc = !options.diagnostic_icc_profile_path.empty()
      ? read_file(std::u8string(options.diagnostic_icc_profile_path.begin(), options.diagnostic_icc_profile_path.end()))
      : make_windows_compatible_pq_icc(p3);
  TIFFSetField(tiff.get(), TIFFTAG_IMAGEWIDTH, decoded.info.width);
  TIFFSetField(tiff.get(), TIFFTAG_IMAGELENGTH, decoded.info.height);
  TIFFSetField(tiff.get(), TIFFTAG_SAMPLESPERPIXEL, 3);
  TIFFSetField(tiff.get(), TIFFTAG_BITSPERSAMPLE, 16);
  TIFFSetField(tiff.get(), TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
  TIFFSetField(tiff.get(), TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
  TIFFSetField(tiff.get(), TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff.get(), TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tiff.get(), TIFFTAG_COMPRESSION,
               options.tiff_compressed ? COMPRESSION_ADOBE_DEFLATE : COMPRESSION_NONE);
#ifdef TIFFTAG_ZIPQUALITY
  if (options.tiff_compressed) {
    TIFFSetField(tiff.get(), TIFFTAG_ZIPQUALITY,
                 std::clamp(options.tiff_compression_level, 1, 9));
  }
#endif
  // Premiere interoperates reliably with ACR-style TIFFs that use one large
  // strip. Thousands of scanline-sized strips caused inserted black frames.
  TIFFSetField(tiff.get(), TIFFTAG_ROWSPERSTRIP, decoded.info.height);
  const std::string description = p3 ? "HDR Bridge direct RGB16 Display P3 PQ" :
                                       "HDR Bridge direct RGB16 Rec.2020 PQ";
  TIFFSetField(tiff.get(), TIFFTAG_IMAGEDESCRIPTION, description.c_str());
  TIFFSetField(tiff.get(), TIFFTAG_SOFTWARE, "HDR Bridge " HDRBRIDGE_VERSION_STRING);
  TIFFSetField(tiff.get(), TIFFTAG_ICCPROFILE, static_cast<uint32_t>(icc.size()), icc.data());
  std::vector<uint8_t> diagnostic_photoshop;
  std::vector<uint8_t> diagnostic_iptc;
  std::vector<uint8_t> diagnostic_xmp;
  if (!options.diagnostic_tiff_metadata_source.empty()) {
    auto source = open_tiff(std::u8string(options.diagnostic_tiff_metadata_source.begin(), options.diagnostic_tiff_metadata_source.end()), "r");
#ifdef TIFFTAG_PHOTOSHOP
    uint32_t photoshop_size = 0; void* photoshop_data = nullptr;
    if (TIFFGetField(source.get(), TIFFTAG_PHOTOSHOP, &photoshop_size, &photoshop_data) == 1 && photoshop_data && photoshop_size) {
      diagnostic_photoshop.assign(static_cast<uint8_t*>(photoshop_data), static_cast<uint8_t*>(photoshop_data) + photoshop_size);
      TIFFSetField(tiff.get(), TIFFTAG_PHOTOSHOP, photoshop_size, diagnostic_photoshop.data());
    }
#endif
#ifdef TIFFTAG_RICHTIFFIPTC
    uint32_t iptc_words = 0; void* iptc_data = nullptr;
    if (TIFFGetField(source.get(), TIFFTAG_RICHTIFFIPTC, &iptc_words, &iptc_data) == 1 && iptc_data && iptc_words) {
      const uint32_t iptc_bytes = iptc_words * 4u;
      diagnostic_iptc.assign(static_cast<uint8_t*>(iptc_data), static_cast<uint8_t*>(iptc_data) + iptc_bytes);
      TIFFSetField(tiff.get(), TIFFTAG_RICHTIFFIPTC, iptc_words, diagnostic_iptc.data());
    }
#endif
#ifdef TIFFTAG_XMLPACKET
    uint32_t xmp_size = 0; void* xmp_data = nullptr;
    if (TIFFGetField(source.get(), TIFFTAG_XMLPACKET, &xmp_size, &xmp_data) == 1 && xmp_data && xmp_size) {
      diagnostic_xmp.assign(static_cast<uint8_t*>(xmp_data), static_cast<uint8_t*>(xmp_data) + xmp_size);
      TIFFSetField(tiff.get(), TIFFTAG_XMLPACKET, xmp_size, diagnostic_xmp.data());
    }
#endif
    float xres = 0.0f, yres = 0.0f; uint16_t unit = RESUNIT_NONE;
    if (TIFFGetField(source.get(), TIFFTAG_XRESOLUTION, &xres) == 1) TIFFSetField(tiff.get(), TIFFTAG_XRESOLUTION, xres);
    if (TIFFGetField(source.get(), TIFFTAG_YRESOLUTION, &yres) == 1) TIFFSetField(tiff.get(), TIFFTAG_YRESOLUTION, yres);
    if (TIFFGetField(source.get(), TIFFTAG_RESOLUTIONUNIT, &unit) == 1) TIFFSetField(tiff.get(), TIFFTAG_RESOLUTIONUNIT, unit);
  }
#ifdef TIFFTAG_XMLPACKET
  if (options.diagnostic_tiff_metadata_source.empty() &&
      options.copy_xmp && !decoded.xmp.empty()) {
    TIFFSetField(tiff.get(), TIFFTAG_XMLPACKET, static_cast<uint32_t>(decoded.xmp.size()), decoded.xmp.data());
  }
#endif
  for (uint32_t y = 0; y < decoded.info.height; ++y) {
    auto* row = const_cast<uint16_t*>(pixels.data() + static_cast<size_t>(y) * decoded.info.width * 3u);
    if (TIFFWriteScanline(tiff.get(), row, y, 0) < 0) throw std::runtime_error("TIFF scanline encoding failed");
  }
  if (!TIFFWriteDirectory(tiff.get())) throw std::runtime_error("cannot commit TIFF directory");
}

static std::string icc_description(const void* data, uint32_t size) {
  if (!data || size == 0) return {};
  cmsHPROFILE profile = cmsOpenProfileFromMem(data, size);
  if (!profile) return {};
  std::array<char, 256> text{};
  cmsGetProfileInfoASCII(profile, cmsInfoDescription, "en", "US", text.data(), static_cast<cmsUInt32Number>(text.size()));
  cmsCloseProfile(profile);
  return text.data();
}

static std::optional<cmsVideoSignalType> icc_cicp(const void* data, uint32_t size) {
  if (!data || size == 0) return std::nullopt;
  cmsHPROFILE profile = cmsOpenProfileFromMem(data, size);
  if (!profile) return std::nullopt;
  const auto* value = static_cast<const cmsVideoSignalType*>(
      cmsReadTag(profile, cmsSigcicpTag));
  const std::optional<cmsVideoSignalType> result = value
      ? std::optional<cmsVideoSignalType>(*value) : std::nullopt;
  cmsCloseProfile(profile);
  return result;
}

Verification decode_tiff(const std::filesystem::path& path,
                         const std::vector<uint16_t>* expected) {
  auto tiff = open_tiff(path, "r");
  Verification v;
  uint16_t samples = 0, bits = 0, sample_format = SAMPLEFORMAT_UINT;
  uint16_t photometric = 0, planar = 0, compression = 0;
  TIFFGetField(tiff.get(), TIFFTAG_IMAGEWIDTH, &v.width);
  TIFFGetField(tiff.get(), TIFFTAG_IMAGELENGTH, &v.height);
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_SAMPLESPERPIXEL, &samples);
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_SAMPLEFORMAT, &sample_format);
  TIFFGetField(tiff.get(), TIFFTAG_PHOTOMETRIC, &photometric);
  TIFFGetField(tiff.get(), TIFFTAG_PLANARCONFIG, &planar);
  TIFFGetField(tiff.get(), TIFFTAG_COMPRESSION, &compression);
  v.bit_depth = bits;
  v.pixel_format = samples == 3 && bits == 16 && sample_format == SAMPLEFORMAT_UINT &&
                   photometric == PHOTOMETRIC_RGB && planar == PLANARCONFIG_CONTIG
      ? "TIFF RGB uint16 contiguous" : "unexpected TIFF pixel format";
  uint32_t icc_size = 0; void* icc_data = nullptr;
  const bool has_icc = TIFFGetField(tiff.get(), TIFFTAG_ICCPROFILE, &icc_size, &icc_data) == 1 && icc_size > 0;
  const std::string description = has_icc ? icc_description(icc_data, icc_size) : std::string{};
  const auto cicp = has_icc ? icc_cicp(icc_data, icc_size) : std::nullopt;
  const bool rec2020 = cicp && cicp->ColourPrimaries == 9 &&
                       cicp->TransferCharacteristics == 16 &&
                       cicp->MatrixCoefficients == 0 && cicp->VideoFullRangeFlag == 1;
  const bool p3 = cicp && cicp->ColourPrimaries == 12 &&
                  cicp->TransferCharacteristics == 16 &&
                  cicp->MatrixCoefficients == 0 && cicp->VideoFullRangeFlag == 1;
  const bool rec2020_hlg = cicp && cicp->ColourPrimaries == 9 &&
                           cicp->TransferCharacteristics == 18 &&
                           cicp->MatrixCoefficients == 0 && cicp->VideoFullRangeFlag == 1;
  const bool p3_hlg = cicp && cicp->ColourPrimaries == 12 &&
                      cicp->TransferCharacteristics == 18 &&
                      cicp->MatrixCoefficients == 0 && cicp->VideoFullRangeFlag == 1;
  v.color_encoding = rec2020 ? "direct RGB16 Rec.2020/PQ ICC" :
                     p3 ? "direct RGB16 Display P3/PQ ICC" :
                     rec2020_hlg ? "direct RGB16 Rec.2020/HLG ICC" :
                     p3_hlg ? "direct RGB16 Display P3/HLG ICC" :
                     "missing/unexpected direct-HDR ICC";
  std::vector<uint16_t> pixels(static_cast<size_t>(v.width) * v.height * 3u);
  for (uint32_t y = 0; y < v.height; ++y) {
    if (TIFFReadScanline(tiff.get(), pixels.data() + static_cast<size_t>(y) * v.width * 3u, y, 0) < 0) {
      throw std::runtime_error("TIFF verification scanline decode failed");
    }
  }
  v.exact_roundtrip = expected && expected->size() == pixels.size() &&
                      std::memcmp(expected->data(), pixels.data(), pixels.size() * sizeof(uint16_t)) == 0;
  auto [minimum, maximum] = std::minmax_element(pixels.begin(), pixels.end());
  if (minimum != pixels.end()) { v.range_measured = true; v.min_value = *minimum; v.max_value = *maximum; }
  v.checks.push_back(v.width && v.height ? "TIFF dimensions parse" : "TIFF dimensions missing");
  v.checks.push_back(v.pixel_format == "TIFF RGB uint16 contiguous" ? "direct unsigned RGB16 storage" : "TIFF is not direct RGB16");
  v.checks.push_back(compression == COMPRESSION_ADOBE_DEFLATE || compression == COMPRESSION_LZW || compression == COMPRESSION_NONE
      ? "lossless TIFF compression" : "unexpected TIFF compression");
  v.checks.push_back(rec2020 || p3 || rec2020_hlg || p3_hlg
      ? "HDR-aware ICC carries matching CICP signaling" : "direct-HDR CICP ICC missing");
  if (expected) v.checks.push_back(v.exact_roundtrip ? "exact RGB16 pixel roundtrip" : "RGB16 pixel roundtrip mismatch");
  v.passed = v.width > 0 && v.height > 0 && samples == 3 && bits == 16 &&
             sample_format == SAMPLEFORMAT_UINT && photometric == PHOTOMETRIC_RGB &&
             planar == PLANARCONFIG_CONTIG && (rec2020 || p3 || rec2020_hlg || p3_hlg) &&
             (!expected || v.exact_roundtrip);
  return v;
}

#if defined(_WIN32) || defined(__ANDROID__)
static SdrColorEncoding tiff_sdr_color(TIFF* tiff, SourceInfo& info, bool floating,
                                       const IccSignal* pre_parsed_icc = nullptr,
                                       bool allow_icc_reparse = true) {
  uint32_t icc_size = 0;
  void* icc = nullptr;
  TIFFGetField(tiff, TIFFTAG_ICCPROFILE, &icc_size, &icc);
  SdrColorEncoding color;
  if (pre_parsed_icc) {
    if (pre_parsed_icc->valid && icc && icc_size > 0) {
      color.icc = std::span(static_cast<const uint8_t*>(icc), icc_size);
      info.primaries = pre_parsed_icc->primaries;
      info.transfer = pre_parsed_icc->transfer ? pre_parsed_icc->transfer : pre_parsed_icc->sdr_transfer;
      info.resolved_signaling_source = info.color_signal_kind = "ICC";
      info.full_range = info.range_known = true;
      return color;
    }
    info.primaries = 1;
    info.transfer = 13;
    info.resolved_signaling_source = info.color_signal_kind = "Assumed sRGB";
  } else if (allow_icc_reparse) {
    color = sdr_input_color(info, icc ? std::span(static_cast<const uint8_t*>(icc), icc_size)
                                      : std::span<const uint8_t>{});
  } else {
    info.primaries = 1;
    info.transfer = 13;
    info.resolved_signaling_source = info.color_signal_kind = "Assumed sRGB";
  }
  info.full_range = info.range_known = true;
  if (!color.icc.empty()) return color;

  const float* white = nullptr;
  const float* primaries = nullptr;
  TIFFGetField(tiff, TIFFTAG_WHITEPOINT, &white);
  TIFFGetField(tiff, TIFFTAG_PRIMARYCHROMATICITIES, &primaries);
  const bool has_chromaticities = white || primaries;
  if (has_chromaticities) {
    color.xy = {.3127, .3290, .6400, .3300, .3000, .6000, .1500, .0600};
    if (white) std::copy_n(white, 2, color.xy.begin());
    if (primaries) std::copy_n(primaries, 6, color.xy.begin() + 2);
    info.primaries = 0;
    info.resolved_signaling_source = "TIFF chromaticities + SDR defaults";
  }
  const uint16_t *r = nullptr, *g = nullptr, *b = nullptr;
  if (!floating && info.bit_depth >= 1 && info.bit_depth <= 16 &&
      TIFFGetField(tiff, TIFFTAG_TRANSFERFUNCTION, &r, &g, &b) == 1 && r) {
    const size_t entries = size_t{1} << info.bit_depth;
    color.curves = {std::span(r, entries), std::span(g ? g : r, entries), std::span(b ? b : r, entries)};
    info.transfer = 0;
    info.resolved_signaling_source = has_chromaticities
        ? "TIFF chromaticities + TransferFunction"
        : "TIFF TransferFunction";
  } else if (floating) {
    color.transfer = info.transfer = 8;
    info.resolved_signaling_source = has_chromaticities
        ? "TIFF chromaticities + linear floating point" : "Assumed linear BT.709 RGB";
  }
  info.color_signal_kind = info.resolved_signaling_source;
  return color;
}

// A single strip can span the whole image. Read contiguous strips in row
// batches when the codec supports sequential scanlines. Separate planes must
// stay strip-based because alternating channels would restart decompression.
static bool batch_tiff_rows(TIFF* tiff, bool tiled, bool separate, size_t row_bytes,
                            uint32_t& rows, size_t& bytes) {
  constexpr size_t budget = 4u * 1024u * 1024u;
  if (tiled || separate || bytes <= budget) return false;
  uint16_t compression = COMPRESSION_NONE;
  TIFFGetFieldDefaulted(tiff, TIFFTAG_COMPRESSION, &compression);
  if (compression != COMPRESSION_NONE && compression != COMPRESSION_LZW &&
      compression != COMPRESSION_DEFLATE && compression != COMPRESSION_ADOBE_DEFLATE &&
      compression != COMPRESSION_PACKBITS) return false;
  rows = std::min(rows, static_cast<uint32_t>(std::max<size_t>(1, budget / row_bytes)));
  bytes = row_bytes * rows;
  return true;
}

static void read_tiff_block(TIFF* tiff, uint8_t* dst, bool tiled, bool scanlines,
                            uint32_t x, uint32_t y, uint16_t channel,
                            size_t row_bytes, uint32_t rows) {
  if (scanlines) {
    for (uint32_t i = 0; i < rows; ++i) {
      if (TIFFReadScanline(tiff, dst + i * row_bytes, y + i, channel) < 0)
        throw std::runtime_error("TIFF pixel decode failed");
    }
    return;
  }
  const auto read = tiled ? TIFFReadTile(tiff, dst, x, y, 0, channel)
      : TIFFReadEncodedStrip(tiff, TIFFComputeStrip(tiff, y, channel), dst, -1);
  if (read < 0 || static_cast<uint64_t>(read) < static_cast<uint64_t>(row_bytes) * rows)
    throw std::runtime_error("TIFF pixel decode failed");
}

static void read_cmyk_tiff(TIFF* tiff, DecodedImage& decoded, uint16_t samples, uint16_t bits,
                           uint16_t sample_format, uint16_t planar, DecodeOptions options) {
  hdrbridge::detail::require_auto_cmyk(options);
  if (decoded.info.color_signaling_conflict) {
    throw std::runtime_error("CMYK color model conflicts with PQ/HLG HDR transfer tag");
  }
  uint16_t ink_set = INKSET_CMYK;
  TIFFGetFieldDefaulted(tiff, TIFFTAG_INKSET, &ink_set);
  uint16_t num_inks = 4;
  TIFFGetFieldDefaulted(tiff, TIFFTAG_NUMBEROFINKS, &num_inks);
  if (ink_set != INKSET_CMYK || num_inks != 4) {
    throw std::runtime_error("CMYK TIFF with non-CMYK InkSet or extra spot inks is not supported");
  }
  uint16_t extra_count = 0;
  const uint16_t* extra_types = nullptr;
  TIFFGetField(tiff, TIFFTAG_EXTRASAMPLES, &extra_count, &extra_types);
  if (samples < 4) throw std::runtime_error("CMYK TIFF requires at least 4 samples per pixel");
  uint16_t alpha_channel = samples;
  bool associated = false;
  for (uint16_t extra = 0; extra < extra_count && 4u + extra < samples; ++extra) {
    const auto type = extra_types[extra];
    if (type == EXTRASAMPLE_ASSOCALPHA || type == EXTRASAMPLE_UNASSALPHA) {
      alpha_channel = static_cast<uint16_t>(4u + extra);
      associated = type == EXTRASAMPLE_ASSOCALPHA;
      break;
    }
  }
  const bool has_alpha = alpha_channel < samples;
  const uint16_t non_alpha_inks = static_cast<uint16_t>(samples - (has_alpha ? 1 : 0));
  if (non_alpha_inks > 4) {
    throw std::runtime_error("CMYK TIFF with extra spot channels is not supported");
  }
  uint32_t icc_size = 0;
  void* icc_ptr = nullptr;
  TIFFGetField(tiff, TIFFTAG_ICCPROFILE, &icc_size, &icc_ptr);
  const std::span<const uint8_t> icc = icc_ptr && icc_size
      ? std::span(static_cast<const uint8_t*>(icc_ptr), icc_size) : std::span<const uint8_t>{};
  if (icc.empty()) throw std::runtime_error("CMYK profile required");
  const bool floating = sample_format == SAMPLEFORMAT_IEEEFP;
  if ((floating ? (bits != 16 && bits != 32) : (sample_format != SAMPLEFORMAT_UINT || (bits != 8 && bits != 16))) ||
      (planar != PLANARCONFIG_CONTIG && planar != PLANARCONFIG_SEPARATE)) {
    throw std::runtime_error("unsupported CMYK TIFF pixel layout");
  }
  const uint32_t width = decoded.info.width, height = decoded.info.height;
  if (!width || !height ||
      static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / height) {
    throw std::runtime_error("invalid CMYK TIFF dimensions");
  }
  const size_t count = static_cast<size_t>(width) * height;
  if (count > std::numeric_limits<size_t>::max() / 4u) {
    throw std::runtime_error("CMYK TIFF dimensions are too large");
  }
  const bool separate = planar == PLANARCONFIG_SEPARATE;
  std::vector<float> cmyk_ink(count * 4u);
  if (has_alpha) decoded.alpha.resize(count);
  const bool tiled = TIFFIsTiled(tiff) != 0;
  uint32_t block_width = width, block_height = 1;
  if (tiled) {
    TIFFGetField(tiff, TIFFTAG_TILEWIDTH, &block_width);
    TIFFGetField(tiff, TIFFTAG_TILELENGTH, &block_height);
  } else {
    TIFFGetFieldDefaulted(tiff, TIFFTAG_ROWSPERSTRIP, &block_height);
    block_height = std::min(block_height, height);
  }
  const uint64_t row_bytes64 = tiled ? TIFFTileRowSize64(tiff) : TIFFScanlineSize64(tiff);
  const uint64_t storage_bytes64 = tiled ? TIFFTileSize64(tiff) : TIFFStripSize64(tiff);
  const size_t bpc = bits / 8u;
  const size_t stride = separate ? 1u : samples;
  constexpr uint64_t kMaxSize = std::numeric_limits<size_t>::max();
  if (!block_width || !block_height ||
      row_bytes64 == 0 || storage_bytes64 == 0 ||
      row_bytes64 > kMaxSize || storage_bytes64 > kMaxSize) {
    throw std::runtime_error("invalid CMYK TIFF scanline or tile layout");
  }
  const size_t row_bytes = static_cast<size_t>(row_bytes64);
  size_t storage_bytes = static_cast<size_t>(storage_bytes64);
  if (static_cast<uint64_t>(block_width) > row_bytes / (static_cast<uint64_t>(stride) * bpc) ||
      storage_bytes / block_height < row_bytes) {
    throw std::runtime_error("invalid CMYK TIFF scanline or tile layout");
  }
  const bool scanlines = batch_tiff_rows(tiff, tiled, separate, row_bytes, block_height, storage_bytes);
  const size_t planes = separate ? static_cast<size_t>(4u + (has_alpha ? 1u : 0u)) : 1u;
  std::vector<std::vector<uint8_t>> blocks(planes);
  for (auto& block : blocks) block.resize(storage_bytes);
  const auto read_val = [&](size_t plane_idx, uint32_t x, uint32_t y, size_t ch) -> double {
    const auto* ptr = blocks[plane_idx].data() +
        static_cast<size_t>(y) * row_bytes +
        (static_cast<size_t>(x) * stride + (separate ? 0u : ch)) * bpc;
    if (bits == 8) return ptr[0] / 255.0;
    if (bits == 16) {
      uint16_t v = 0; std::memcpy(&v, ptr, sizeof(v));
      return floating ? static_cast<double>(half_to_float_finite(v)) : (v / 65535.0);
    }
    float f = 0.0f; std::memcpy(&f, ptr, sizeof(f));
    return std::isfinite(f) ? f : 0.0;
  };
  for (uint32_t by = 0; by < height; by += block_height) {
    const uint32_t valid_h = std::min(block_height, height - by);
    for (uint32_t bx = 0; bx < width; bx += block_width) {
      const uint32_t valid_w = std::min(block_width, width - bx);
      for (size_t pl = 0; pl < planes; ++pl) {
        const uint16_t ch = static_cast<uint16_t>(separate && pl == 4u ? alpha_channel : pl);
        read_tiff_block(tiff, blocks[pl].data(), tiled, scanlines, bx, by, ch, row_bytes, valid_h);
      }
      parallel_row_blocks(valid_h, valid_w, [&](size_t y_begin, size_t y_end) {
        for (size_t y_sz = y_begin; y_sz < y_end; ++y_sz) {
          const uint32_t y = static_cast<uint32_t>(y_sz);
          for (uint32_t x = 0; x < valid_w; ++x) {
            const size_t p = static_cast<size_t>(by + y) * width + bx + x;
            const double a = has_alpha ? std::clamp(read_val(separate ? 4u : 0u, x, y, alpha_channel), 0.0, 1.0) : 1.0;
            if (has_alpha) decoded.alpha[p] = static_cast<uint16_t>(std::lround(a * 65535.0));
            for (size_t c = 0; c < 4u; ++c) {
              double v = read_val(separate ? c : 0u, x, y, c);
              if (associated) v = a > 0.0 ? v / a : 0.0;
              cmyk_ink[p * 4u + c] = static_cast<float>(std::clamp(v, 0.0, 1.0));
            }
          }
        }
      });
    }
  }
  blocks.clear();
  convert_cmyk_input(decoded, cmyk_ink, icc, options);
}

static void read_tiff_raster(TIFF* tiff, DecodedImage& decoded, uint16_t samples, uint16_t bits,
                             uint16_t sample_format, uint16_t photometric, uint16_t planar,
                             bool apply_sdr_color, DecodeOptions options, const IccSignal* pre_parsed_icc = nullptr,
                             std::vector<float>* out_float_rgb = nullptr) {
  if (photometric == PHOTOMETRIC_SEPARATED) {
    read_cmyk_tiff(tiff, decoded, samples, bits, sample_format, planar, options);
    return;
  }
  const bool floating = sample_format == SAMPLEFORMAT_IEEEFP;
  const bool gray = photometric == PHOTOMETRIC_MINISBLACK || photometric == PHOTOMETRIC_MINISWHITE;
  const uint16_t colors = gray ? 1 : 3;
  if ((!gray && photometric != PHOTOMETRIC_RGB) || samples < colors ||
      (floating ? (bits != 16 && bits != 32)
                : (sample_format != SAMPLEFORMAT_UINT || (bits != 8 && bits != 16))) ||
      (planar != PLANARCONFIG_CONTIG && planar != PLANARCONFIG_SEPARATE)) {
    throw std::runtime_error(apply_sdr_color ? "unsupported SDR TIFF pixel layout" : "unsupported HDR TIFF pixel layout");
  }
  uint16_t extra_count = 0;
  const uint16_t* extra_types = nullptr;
  TIFFGetField(tiff, TIFFTAG_EXTRASAMPLES, &extra_count, &extra_types);
  uint16_t alpha_channel = samples;
  bool associated = false;
  for (uint16_t extra = 0; extra < extra_count && colors + extra < samples; ++extra) {
    const auto type = extra_types[extra];
    if (type == EXTRASAMPLE_ASSOCALPHA || type == EXTRASAMPLE_UNASSALPHA) {
      alpha_channel = static_cast<uint16_t>(colors + extra);
      associated = type == EXTRASAMPLE_ASSOCALPHA;
      break;
    }
  }
  const bool has_alpha = alpha_channel < samples;
  const uint32_t width = decoded.info.width, height = decoded.info.height;
  if (!width || !height ||
      static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / height) {
    throw std::runtime_error("invalid TIFF dimensions");
  }
  const size_t count = static_cast<size_t>(width) * height;
  if (count > std::numeric_limits<size_t>::max() / 3u) {
    throw std::runtime_error("TIFF dimensions are too large");
  }
  const bool separate = planar == PLANARCONFIG_SEPARATE;
  SdrColorEncoding color;
  if (apply_sdr_color) color = tiff_sdr_color(tiff, decoded.info, floating, pre_parsed_icc);
  std::vector<float> floating_rgb;
  if (floating) floating_rgb.resize(count * 3u);
  else decoded.rgb.resize(count * 3u);
  if (has_alpha) decoded.alpha.resize(count);

  const bool tiled = TIFFIsTiled(tiff) != 0;
  const size_t bytes_per_sample = bits / 8u;
  constexpr uint64_t kMaxSize = std::numeric_limits<size_t>::max();
  // Fast scanline path for contiguous unsigned RGB/Gray without MinIsWhite or associated alpha:
  // avoids allocating a full-image strip buffer and per-sample double/lround conversions.
  const bool fast_scanline = !tiled && !floating && !separate && !associated &&
      (photometric == PHOTOMETRIC_RGB || photometric == PHOTOMETRIC_MINISBLACK) &&
      samples == colors;
  if (fast_scanline) {
    const uint64_t scanline64 = TIFFScanlineSize64(tiff);
    if (scanline64 == 0 || scanline64 > kMaxSize) {
      throw std::runtime_error("invalid TIFF scanline or tile layout");
    }
    const size_t scanline_bytes = static_cast<size_t>(scanline64);
    if (static_cast<uint64_t>(width) > scanline_bytes / (static_cast<uint64_t>(samples) * bytes_per_sample)) {
      throw std::runtime_error("invalid TIFF scanline or tile layout");
    }
    if (!gray && bits == 16 && samples == 3) {
      for (uint32_t y = 0; y < height; ++y) {
        if (TIFFReadScanline(tiff, decoded.rgb.data() + static_cast<size_t>(y) * width * 3u, y, 0) < 0) {
          throw std::runtime_error("TIFF pixel decode failed");
        }
      }
    } else if (!gray && bits == 8 && samples == 3) {
      std::vector<uint8_t> row(scanline_bytes);
      const size_t row_samples = static_cast<size_t>(width) * 3u;
      for (uint32_t y = 0; y < height; ++y) {
        if (TIFFReadScanline(tiff, row.data(), y, 0) < 0) {
          throw std::runtime_error("TIFF pixel decode failed");
        }
        uint16_t* dst = decoded.rgb.data() + static_cast<size_t>(y) * row_samples;
        for (size_t i = 0; i < row_samples; ++i) {
          dst[i] = static_cast<uint16_t>(row[i]) * 257u;
        }
      }
    } else if (gray && bits == 16 && samples == 1) {
      std::vector<uint8_t> row(scanline_bytes);
      for (uint32_t y = 0; y < height; ++y) {
        if (TIFFReadScanline(tiff, row.data(), y, 0) < 0) {
          throw std::runtime_error("TIFF pixel decode failed");
        }
        uint16_t* dst = decoded.rgb.data() + static_cast<size_t>(y) * width * 3u;
        for (uint32_t x = 0; x < width; ++x) {
          uint16_t v = 0;
          std::memcpy(&v, row.data() + static_cast<size_t>(x) * 2u, sizeof(v));
          dst[static_cast<size_t>(x) * 3u + 0u] = v;
          dst[static_cast<size_t>(x) * 3u + 1u] = v;
          dst[static_cast<size_t>(x) * 3u + 2u] = v;
        }
      }
    } else {
      std::vector<uint8_t> row(scanline_bytes);
      for (uint32_t y = 0; y < height; ++y) {
        if (TIFFReadScanline(tiff, row.data(), y, 0) < 0) {
          throw std::runtime_error("TIFF pixel decode failed");
        }
        uint16_t* dst = decoded.rgb.data() + static_cast<size_t>(y) * width * 3u;
        for (uint32_t x = 0; x < width; ++x) {
          const uint16_t v = static_cast<uint16_t>(row[x]) * 257u;
          dst[static_cast<size_t>(x) * 3u + 0u] = v;
          dst[static_cast<size_t>(x) * 3u + 1u] = v;
          dst[static_cast<size_t>(x) * 3u + 2u] = v;
        }
      }
    }
    if (apply_sdr_color) decode_sdr_rgb(decoded, options, color, floating_rgb);
    return;
  }

  // The same reader handles strips and tiles without reducing 16-bit or float input to 8-bit.
  uint32_t block_width = width, block_height = 1;
  if (tiled) {
    TIFFGetField(tiff, TIFFTAG_TILEWIDTH, &block_width);
    TIFFGetField(tiff, TIFFTAG_TILELENGTH, &block_height);
  } else {
    TIFFGetFieldDefaulted(tiff, TIFFTAG_ROWSPERSTRIP, &block_height);
    block_height = std::min(block_height, height);
  }
  const uint64_t row_bytes64 = tiled ? TIFFTileRowSize64(tiff) : TIFFScanlineSize64(tiff);
  const uint64_t storage_bytes64 = tiled ? TIFFTileSize64(tiff) : TIFFStripSize64(tiff);
  const size_t stride = separate ? 1u : samples;
  if (!block_width || !block_height ||
      row_bytes64 == 0 || storage_bytes64 == 0 ||
      row_bytes64 > kMaxSize || storage_bytes64 > kMaxSize) {
    throw std::runtime_error("invalid TIFF scanline or tile layout");
  }
  const size_t row_bytes = static_cast<size_t>(row_bytes64);
  size_t storage_bytes = static_cast<size_t>(storage_bytes64);
  if (static_cast<uint64_t>(block_width) > row_bytes / (static_cast<uint64_t>(stride) * bytes_per_sample) ||
      storage_bytes / block_height < row_bytes) {
    throw std::runtime_error("invalid TIFF scanline or tile layout");
  }
  const bool scanlines = batch_tiff_rows(tiff, tiled, separate, row_bytes, block_height, storage_bytes);
  std::array<std::vector<uint8_t>, 4> blocks;
  const uint16_t planes = separate ? static_cast<uint16_t>(colors + (has_alpha ? 1 : 0)) : 1;
  for (uint16_t i = 0; i < planes; ++i) blocks[i].resize(storage_bytes);
  const auto sample = [&](uint16_t channel, uint32_t x, uint32_t y) -> double {
    const size_t plane_index = separate ? (channel == alpha_channel ? colors : channel) : 0;
    const size_t i = static_cast<size_t>(x) * stride + (separate ? 0 : channel);
    const auto* bytes = blocks[plane_index].data() + static_cast<size_t>(y) * row_bytes + i * bytes_per_sample;
    if (bits == 8) return bytes[0] / 255.0;
    if (bits == 32) {
      float value;
      std::memcpy(&value, bytes, sizeof(value));
      return std::isfinite(value) ? value : 0.0;
    }
    uint16_t value;
    std::memcpy(&value, bytes, sizeof(value));
    if (!floating) return value / 65535.0;
    return static_cast<double>(half_to_float_finite(value));
  };
  for (uint32_t by = 0; by < height; by += block_height) {
    const uint32_t valid_h = std::min(block_height, height - by);
    for (uint32_t bx = 0; bx < width; bx += block_width) {
      const uint32_t valid_w = std::min(block_width, width - bx);
      for (uint16_t plane = 0; plane < planes; ++plane) {
        const uint16_t channel = separate && plane == colors ? alpha_channel : plane;
        read_tiff_block(tiff, blocks[plane].data(), tiled, scanlines, bx, by, channel, row_bytes, valid_h);
      }
      parallel_row_blocks(valid_h, valid_w, [&](size_t y_begin, size_t y_end) {
        for (size_t y_sz = y_begin; y_sz < y_end; ++y_sz) {
          const uint32_t y = static_cast<uint32_t>(y_sz);
          for (uint32_t x = 0; x < valid_w; ++x) {
            const size_t p = static_cast<size_t>(by + y) * width + bx + x;
            const double alpha = has_alpha ? std::clamp(sample(alpha_channel, x, y), 0.0, 1.0) : 1.0;
            if (has_alpha) decoded.alpha[p] = static_cast<uint16_t>(std::lround(alpha * 65535.0));
            for (size_t c = 0; c < 3; ++c) {
              double value = sample(gray ? 0 : static_cast<uint16_t>(c), x, y);
              if (associated) {
                if (alpha > 0.0) {
                  value /= alpha;
                  if (photometric == PHOTOMETRIC_MINISWHITE) {
                    value = floating ? (1.0 - std::clamp(value, 0.0, 1.0)) : (1.0 - value);
                  }
                } else {
                  value = 0.0;
                }
              } else if (photometric == PHOTOMETRIC_MINISWHITE) {
                value = floating ? (1.0 - std::clamp(value, 0.0, 1.0)) : (1.0 - value);
              }
              if (floating) floating_rgb[p * 3u + c] = static_cast<float>(value);
              else decoded.rgb[p * 3u + c] = static_cast<uint16_t>(std::lround(std::clamp(value, 0.0, 1.0) * 65535.0));
            }
          }
        }
      });
    }
  }
  for (auto& block : blocks) std::vector<uint8_t>().swap(block);
  if (apply_sdr_color) {
    decode_sdr_rgb(decoded, options, color, floating_rgb);
  } else if (out_float_rgb && !floating_rgb.empty()) {
    *out_float_rgb = std::move(floating_rgb);
  }
}
#endif

static SourceInfo inspect_opened_tiff(TIFF* tiff, const std::filesystem::path& path,
                                      std::vector<uint8_t>* exif,
                                      IccSignal* out_parsed_icc) {
  SourceInfo info;
  info.path = path; info.format = "TIFF"; info.container_brand = "TIFF"; info.codec = "TIFF";
  TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &info.width);
  TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &info.height);
  uint16_t bits = 0, samples = 0, sample_format = SAMPLEFORMAT_UINT;
  uint16_t tiff_orientation = ORIENTATION_TOPLEFT;
  TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &sample_format);
  const bool has_orientation = TIFFGetField(tiff, TIFFTAG_ORIENTATION,
                                            &tiff_orientation) == 1;
  info.original_orientation = static_cast<uint8_t>(std::clamp<uint16_t>(tiff_orientation, 1, 8));
  info.orientation_normalized = true;
  info.orientation_status = has_orientation ? "present" : "absent";
  info.bit_depth = bits; info.chroma = samples == 3 ? "4:4:4 RGB" : "unknown";
  info.pixel_format = samples == 3
      ? "RGB" + std::to_string(bits) + (sample_format == SAMPLEFORMAT_IEEEFP ? " float" : " integer")
      : "unknown";
  uint32_t icc_size = 0; void* icc_data = nullptr;
  const bool has_icc = TIFFGetField(tiff, TIFFTAG_ICCPROFILE, &icc_size, &icc_data) == 1 &&
                       icc_data && icc_size > 0;
  const auto parsed_icc = parse_icc_signal(has_icc ? icc_data : nullptr,
                                           has_icc ? icc_size : 0);
  store_icc_signal(info, parsed_icc);
  info.profile = info.icc_description.empty() ? "unprofiled" : info.icc_description;
  uint16_t photometric = 0;
  TIFFGetFieldDefaulted(tiff, TIFFTAG_PHOTOMETRIC, &photometric);
  uint16_t extra_count = 0;
  const uint16_t* extra_types = nullptr;
  TIFFGetField(tiff, TIFFTAG_EXTRASAMPLES, &extra_count, &extra_types);
  const bool gray = photometric == PHOTOMETRIC_MINISBLACK || photometric == PHOTOMETRIC_MINISWHITE;
  const bool separated = photometric == PHOTOMETRIC_SEPARATED;
  info.is_float = sample_format == SAMPLEFORMAT_IEEEFP;
  info.color_model = separated ? "CMYK" : gray ? "Gray" :
      photometric == PHOTOMETRIC_PALETTE ? "Indexed" :
      photometric == PHOTOMETRIC_YCBCR ? "YCbCr" :
      photometric == PHOTOMETRIC_RGB ? "RGB" : "Unknown";
  info.has_alpha = false;
  for (uint16_t e = 0; e < extra_count; ++e) {
    if (extra_types[e] == EXTRASAMPLE_ASSOCALPHA || extra_types[e] == EXTRASAMPLE_UNASSALPHA) {
      info.has_alpha = true;
      break;
    }
  }
  resolve_color_signaling(info, false);
  info.color_signal_kind = info.resolved_signaling_source;
#if defined(_WIN32) || defined(__ANDROID__)
  if (separated) {
    info.chroma = info.has_alpha ? "CMYK + alpha" : (samples > 4 ? "CMYK + spot/extra" : "CMYK");
    info.pixel_format = std::to_string(bits) + "-bit " + info.chroma +
                        (info.is_float ? " float" : " integer");
  } else {
    if (!gray && photometric != PHOTOMETRIC_RGB) {
      info.chroma = info.color_model;
      info.pixel_format = std::to_string(bits) + "-bit " + info.chroma;
    } else if (gray || samples != 3) {
      info.chroma = gray
          ? (info.has_alpha ? "grayscale + alpha"
                            : (samples > 1 ? "grayscale + extra sample" : "grayscale"))
          : samples == 4 ? (info.has_alpha ? "RGBA" : "RGB + extra sample") : info.chroma;
      info.pixel_format = std::to_string(bits) + "-bit " + info.chroma +
                          (info.is_float ? " float" : " integer");
    }
    if (info.asset_kind == "non-HDR") {
      // Extended HDR primaries from valid RGB/Gray ICC with PQ/HLG transfer.
      std::array<double, 9> test_m{};
      std::array<double, 3> test_w{};
      if (has_icc && parsed_icc.valid && !parsed_icc.is_cmyk && hdr_transfer(parsed_icc.transfer) &&
          (parsed_icc.is_gray || icc_rgb_to_rec2020_and_luma({static_cast<const uint8_t*>(icc_data), icc_size}, test_m, test_w))) {
        info.asset_kind = "direct-hdr";
        info.transfer = parsed_icc.transfer;
        info.transfer_kind = public_transfer_kind(parsed_icc.transfer);
        info.primaries = parsed_icc.primaries;
        info.resolved_signaling_source = info.color_signal_kind = "ICC";
        info.full_range = parsed_icc.cicp_present ? parsed_icc.full_range : true;
        info.range_known = true;
      } else {
        tiff_sdr_color(tiff, info, info.is_float, &parsed_icc, /*allow_icc_reparse=*/false);
      }
    }
  }
#endif
  if (gainmap::has_tiff_gain_map_subifd(tiff)) {
    info.gain_map_present = true; info.asset_kind = "gain-map-hdr";
  }
#ifdef TIFFTAG_XMLPACKET
  uint32_t xmp_size = 0; void* xmp = nullptr;
  info.xmp_present = TIFFGetField(tiff, TIFFTAG_XMLPACKET, &xmp_size, &xmp) == 1 && xmp_size > 0;
  info.xmp_status = metadata_status(info.xmp_present);
#else
  info.xmp_status = "unsupported";
#endif
  auto metadata = read_tiff_input_exif(tiff, info);
  if (exif) *exif = std::move(metadata);
  if (out_parsed_icc) *out_parsed_icc = parsed_icc;
  return info;
}

SourceInfo inspect_tiff_metadata(const std::filesystem::path& path,
                                 std::vector<uint8_t>* exif) {
  auto tiff = open_tiff(path, "r");
  return inspect_opened_tiff(tiff.get(), path, exif, nullptr);
}

DecodedImage decode_tiff_input(const std::filesystem::path& path, DecodeOptions options) {
  auto tiff = open_tiff(path, "r");
  DecodedImage decoded;
  IccSignal parsed_icc;
  decoded.info = inspect_opened_tiff(tiff.get(), path, &decoded.exif, &parsed_icc);
  if (decoded.info.gain_map_present) {
    throw std::runtime_error("gain-map TIFF detected; Adobe SubIFD reconstruction is not yet a validated direct-HDR input path");
  }
  const bool is_sdr = decoded.info.asset_kind != "direct-hdr";
#if !defined(_WIN32) && !defined(__ANDROID__)
  if (is_sdr) {
    return decoded;
  }
#endif
  uint16_t samples = 0, bits = 0, sample_format = SAMPLEFORMAT_UINT, photometric = 0, planar = 0;
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_SAMPLESPERPIXEL, &samples);
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_SAMPLEFORMAT, &sample_format);
  TIFFGetField(tiff.get(), TIFFTAG_PHOTOMETRIC, &photometric);
#if defined(_WIN32) || defined(__ANDROID__)
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_PLANARCONFIG, &planar);
#else
  TIFFGetField(tiff.get(), TIFFTAG_PLANARCONFIG, &planar);
#endif
#if defined(_WIN32) || defined(__ANDROID__)
  std::vector<float> hdr_float_rgb;
  read_tiff_raster(tiff.get(), decoded, samples, bits, sample_format, photometric, planar,
                   is_sdr, options, &parsed_icc, is_sdr ? nullptr : &hdr_float_rgb);
#else
  if (samples != 3 || bits != 16 || sample_format != SAMPLEFORMAT_UINT ||
      photometric != PHOTOMETRIC_RGB || planar != PLANARCONFIG_CONTIG) {
    throw std::runtime_error("direct HDR TIFF input must be contiguous unsigned RGB16");
  }
  decoded.rgb.resize(static_cast<size_t>(decoded.info.width) * decoded.info.height * 3u);
  for (uint32_t y = 0; y < decoded.info.height; ++y) {
    if (TIFFReadScanline(tiff.get(), decoded.rgb.data() + static_cast<size_t>(y) * decoded.info.width * 3u, y, 0) < 0) {
      throw std::runtime_error("direct HDR TIFF input scanline decode failed");
    }
  }
#endif
#ifdef TIFFTAG_XMLPACKET
  uint32_t xmp_size = 0; void* xmp = nullptr;
  if (TIFFGetField(tiff.get(), TIFFTAG_XMLPACKET, &xmp_size, &xmp) == 1 && xmp && xmp_size > 0) {
    const auto* first = static_cast<const uint8_t*>(xmp);
    decoded.xmp.assign(first, first + xmp_size);
  }
#endif
  bool converted = false;
  if (!is_sdr && (decoded.info.transfer == 18 || decoded.info.transfer == 16)) {
    // Floating samples have no integer bit-depth code range to expand.
    if (decoded.info.range_known && !decoded.info.full_range && sample_format == SAMPLEFORMAT_IEEEFP)
      throw std::runtime_error("narrow-range floating-point HDR TIFF is unsupported");
    if (options == DecodeOptions{} && decoded.info.range_known && !decoded.info.full_range &&
        sample_format == SAMPLEFORMAT_UINT && (bits == 8 || bits == 16)) {
      parallel_pixel_blocks(decoded.rgb.size(), [&](size_t begin, size_t end) {
        if (bits == 8) {
          for (size_t i = begin; i < end; ++i) {
            const double v = static_cast<double>(decoded.rgb[i] / 257u);
            const double expanded = std::clamp((v - 16.0) / 219.0, 0.0, 1.0);
            decoded.rgb[i] = static_cast<uint16_t>(std::llround(expanded * 65535.0));
          }
        } else {
          for (size_t i = begin; i < end; ++i) {
            const double expanded = std::clamp(
                (static_cast<double>(decoded.rgb[i]) - 4096.0) / 56064.0, 0.0, 1.0);
            decoded.rgb[i] = static_cast<uint16_t>(std::llround(expanded * 65535.0));
          }
        }
      });
    }
#if defined(_WIN32) || defined(__ANDROID__)
    uint32_t icc_size = 0;
    void* icc_ptr = nullptr;
    TIFFGetField(tiff.get(), TIFFTAG_ICCPROFILE, &icc_size, &icc_ptr);
    if (options != DecodeOptions{}) {
      SdrColorEncoding signal;
      signal.primaries = decoded.info.primaries;
      signal.transfer = decoded.info.transfer;
      if (icc_ptr && icc_size && decoded.info.resolved_signaling_source == "ICC" &&
          !hdr_color(signal.primaries, signal.transfer))
        signal.icc = {static_cast<const uint8_t*>(icc_ptr), icc_size};
      std::array<int, 3> depths{};
      if (decoded.info.range_known && !decoded.info.full_range) depths.fill(bits);
      interpret_rgb(decoded, options, signal, hdr_float_rgb, depths);
      converted = true;
    } else if (icc_ptr && icc_size && decoded.info.resolved_signaling_source == "ICC" &&
        !hdr_color(decoded.info.primaries, decoded.info.transfer) &&
        convert_hdr_with_icc_to_rec2020_pq(decoded, {static_cast<const uint8_t*>(icc_ptr), icc_size},
                                           decoded.info.transfer, hdr_float_rgb)) {
      converted = true;
    } else if (!hdr_float_rgb.empty()) {
      decoded.rgb.resize(hdr_float_rgb.size());
      parallel_pixel_blocks(hdr_float_rgb.size(), [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i) {
          decoded.rgb[i] = static_cast<uint16_t>(std::lround(std::clamp(hdr_float_rgb[i], 0.0f, 1.0f) * 65535.0f));
        }
      });
    }
    std::vector<float>().swap(hdr_float_rgb);
#endif
    if (!converted && decoded.info.transfer == 18) {
      convert_hlg_to_rec2020_pq(decoded.rgb, decoded.info.primaries);
    } else if (!converted) {
      convert_pq_to_rec2020_pq(decoded.rgb, decoded.info.primaries);
    }
  }
  if (decoded.info.original_orientation != 1) {
    const auto transformed = !decoded.linear.empty()
        ? orientation::normalize_rgb_float(decoded.linear, decoded.info.width, decoded.info.height, decoded.info.original_orientation)
        : orientation::normalize_rgb16(
        decoded.rgb, decoded.info.width, decoded.info.height,
        decoded.info.original_orientation);
    if (!decoded.alpha.empty()) {
      orientation::normalize_plane16(decoded.alpha, decoded.info.width, decoded.info.height,
                                     decoded.info.original_orientation);
    }
    decoded.info.width = transformed.width;
    decoded.info.height = transformed.height;
  }
  orientation::set_xmp_orientation_to_one(decoded.xmp);
  return decoded;
}


void verify_gainmap_tiff(const std::filesystem::path& path,
                        const gainmap::GainMapRaster& raster, size_t channels) {
  auto tiff = open_tiff(path, "r");
  uint32_t width = 0, height = 0;
  uint16_t depth = 0, count = 0, planar = 0;
  TIFFGetField(tiff.get(), TIFFTAG_IMAGEWIDTH, &width);
  TIFFGetField(tiff.get(), TIFFTAG_IMAGELENGTH, &height);
  TIFFGetField(tiff.get(), TIFFTAG_BITSPERSAMPLE, &depth);
  TIFFGetField(tiff.get(), TIFFTAG_SAMPLESPERPIXEL, &count);
  TIFFGetFieldDefaulted(tiff.get(), TIFFTAG_PLANARCONFIG, &planar);
  if (width != raster.width || height != raster.height || depth != 16 ||
      count != channels || planar != PLANARCONFIG_CONTIG)
    throw std::runtime_error("gain-map TIFF metadata readback mismatch");
}

}  // namespace hdrbridge::detail
