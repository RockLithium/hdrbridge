#include "codecs/png.h"
#include "color/icc_profile.h"
#include "color/limited_hdr.h"
#include "color/sdr_input.h"
#include "color/signaling.h"
#include "color/gamut.h"
#include "color/luminance_mapping.h"
#include "color/pq.h"
#include "image/orientation.h"
#include "infrastructure/files.h"
#include "infrastructure/big_endian.h"
#include "infrastructure/pixel_workers.h"
#include "metadata/exif_payload.h"
#include "metadata/source_metadata.h"
#include "hdrbridge_version.h"
#include <png.h>
#include <zlib.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace hdrbridge::detail {

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4611)  // libpng's documented C error boundary uses setjmp.
#endif

struct PngMemoryWriter { std::vector<uint8_t> bytes; };

static void png_write_memory(png_structp png, png_bytep data, png_size_t length) {
  auto* writer = static_cast<PngMemoryWriter*>(png_get_io_ptr(png));
  writer->bytes.insert(writer->bytes.end(), data, data + length);
}

static void png_flush_memory(png_structp) {}

static void insert_png_cicp_after_ihdr(std::vector<uint8_t>& bytes, const std::array<png_byte, 4>& cicp) {
  if (bytes.size() < 33 || std::memcmp(bytes.data(), "\x89PNG\r\n\x1a\n", 8) != 0 ||
      std::memcmp(bytes.data() + 12, "IHDR", 4) != 0) {
    throw std::runtime_error("cannot locate PNG IHDR for cICP insertion");
  }
  std::array<uint8_t, 16> chunk{};
  chunk[3] = 4;
  std::memcpy(chunk.data() + 4, "cICP", 4);
  std::copy(cicp.begin(), cicp.end(), chunk.begin() + 8);
  uLong crc = crc32(0L, Z_NULL, 0);
  crc = crc32(crc, chunk.data() + 4, 8);
  chunk[12] = static_cast<uint8_t>((crc >> 24) & 0xffu);
  chunk[13] = static_cast<uint8_t>((crc >> 16) & 0xffu);
  chunk[14] = static_cast<uint8_t>((crc >> 8) & 0xffu);
  chunk[15] = static_cast<uint8_t>(crc & 0xffu);
  bytes.insert(bytes.begin() + 33, chunk.begin(), chunk.end());
}

std::vector<uint8_t> encode_png(const DecodedImage& decoded, const ConversionOptions& options,
                                const std::vector<uint16_t>& pixels) {
  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (!png) throw std::runtime_error("cannot create PNG writer");
  png_infop info = png_create_info_struct(png);
  if (!info) { png_destroy_write_struct(&png, nullptr); throw std::runtime_error("cannot create PNG info"); }
  if (setjmp(png_jmpbuf(png))) {
    png_destroy_write_struct(&png, &info);
    throw std::runtime_error("libpng encoding failed");
  }
  PngMemoryWriter writer;
  png_set_write_fn(png, &writer, png_write_memory, png_flush_memory);
  const bool rgba = decoded.alpha.size() ==
      static_cast<size_t>(decoded.info.width) * decoded.info.height;
  png_set_IHDR(png, info, decoded.info.width, decoded.info.height, 16,
               rgba ? PNG_COLOR_TYPE_RGB_ALPHA : PNG_COLOR_TYPE_RGB,
               PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
  png_set_compression_level(png, std::clamp(options.png_compression_level, 1, 9));
  const bool p3 = options.output_gamut == "p3";
  const bool hlg = options.output_transfer == "hlg";
  const bool rec709 = options.output_gamut == "rec709";
  std::array<png_byte, 4> cicp{static_cast<png_byte>(rec709 ? 1 : p3 ? 12 : 9),
                               static_cast<png_byte>(hlg ? 18 : 16), 0, 1};
  if (!options.diagnostic_icc_only) {
    png_unknown_chunk chunk{};
    std::memcpy(chunk.name, "cICP", 4);
    chunk.data = cicp.data();
    chunk.size = cicp.size();
    chunk.location = PNG_HAVE_IHDR;
    png_set_unknown_chunks(png, info, &chunk, 1);
    png_set_unknown_chunk_location(png, info, 0, PNG_HAVE_IHDR);
  }
  std::vector<uint8_t> icc;
  if ((options.embed_hdr_icc && !hlg) || options.diagnostic_icc_only) {
    const std::string png_profile_name = options.png_icc_name_override.empty()
        ? (p3 ? "Display P3 PQ" : "Rec.2100 PQ")
        : options.png_icc_name_override;
    if (png_profile_name.size() > 79u) throw std::runtime_error("PNG ICC name exceeds 79 bytes");
    // The ordinary PQ profile uses CICP for HDR-aware consumers and a bounded
    // perceptual TRC for legacy ICC fallback (notably Windows Photos).
    icc = options.diagnostic_icc_only
        ? make_windows_compatible_pq_icc(p3)
        : make_windows_compatible_pq_icc(p3);
    png_set_iCCP(png, info, png_profile_name.c_str(),
                 PNG_COMPRESSION_TYPE_BASE, icc.data(), static_cast<png_uint_32>(icc.size()));
  }
  std::vector<uint8_t> exif;
#ifdef PNG_eXIf_SUPPORTED
  if (options.copy_exif && !decoded.exif.empty()) {
    exif = exif_tiff_payload(decoded.exif, decoded.info.width, decoded.info.height);
    if (!exif.empty()) {
      png_set_eXIf_1(png, info, static_cast<png_uint_32>(exif.size()), exif.data());
    }
  }
#endif
  std::string xmp;
  png_text text{};
  if (options.copy_xmp && !decoded.xmp.empty()) {
    xmp.assign(decoded.xmp.begin(), decoded.xmp.end());
    text.compression = PNG_ITXT_COMPRESSION_NONE;
    text.key = const_cast<png_charp>("XML:com.adobe.xmp");
    text.text = xmp.data();
    text.text_length = xmp.size();
    text.itxt_length = xmp.size();
    png_set_text(png, info, &text, 1);
  }
  png_write_info(png, info);
  if constexpr (std::endian::native == std::endian::little) png_set_swap(png);
  if (rgba) {
    std::vector<uint16_t> row(static_cast<size_t>(decoded.info.width) * 4u);
    for (uint32_t y = 0; y < decoded.info.height; ++y) {
      const size_t pixel_offset = static_cast<size_t>(y) * decoded.info.width;
      for (uint32_t x = 0; x < decoded.info.width; ++x) {
        const size_t source = (pixel_offset + x) * 3u;
        const size_t target = static_cast<size_t>(x) * 4u;
        row[target] = pixels[source];
        row[target + 1u] = pixels[source + 1u];
        row[target + 2u] = pixels[source + 2u];
        row[target + 3u] = decoded.alpha[pixel_offset + x];
      }
      png_write_row(png, reinterpret_cast<png_bytep>(row.data()));
    }
  } else {
    std::vector<png_bytep> rows(decoded.info.height);
    for (uint32_t y = 0; y < decoded.info.height; ++y) {
      rows[y] = reinterpret_cast<png_bytep>(const_cast<uint16_t*>(
          pixels.data() + static_cast<size_t>(y) * decoded.info.width * 3u));
    }
    png_write_image(png, rows.data());
  }
  png_write_end(png, info);
  png_destroy_write_struct(&png, &info);
  if (!options.diagnostic_icc_only) insert_png_cicp_after_ihdr(writer.bytes, cicp);
  return std::move(writer.bytes);
}

std::vector<uint8_t> encode_gainmap_png(const gainmap::GainMapRaster& raster,
                                        uint32_t) {
  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (!png) throw std::runtime_error("cannot create gain-map PNG writer");
  png_infop info = png_create_info_struct(png);
  if (!info) { png_destroy_write_struct(&png, nullptr); throw std::runtime_error("cannot create gain-map PNG info"); }
  if (setjmp(png_jmpbuf(png))) {
    png_destroy_write_struct(&png, &info);
    throw std::runtime_error("libpng gain-map encoding failed");
  }
  PngMemoryWriter writer;
  png_set_write_fn(png, &writer, png_write_memory, png_flush_memory);
  const bool rgb = raster.channels == 3;
  png_set_IHDR(png, info, raster.width, raster.height, 16,
               rgb ? PNG_COLOR_TYPE_RGB : PNG_COLOR_TYPE_GRAY,
               PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
  png_set_compression_level(png, 4);
  png_write_info(png, info);
  if constexpr (std::endian::native == std::endian::little) png_set_swap(png);
  std::vector<uint16_t> plane;
  if (!rgb) {
    plane.resize(static_cast<size_t>(raster.width) * raster.height);
    for (size_t p = 0; p < plane.size(); ++p) plane[p] = raster.rgb16[p * 3u];
  }
  std::vector<png_bytep> rows(raster.height);
  for (uint32_t y = 0; y < raster.height; ++y) {
    rows[y] = reinterpret_cast<png_bytep>(rgb
        ? const_cast<uint16_t*>(raster.rgb16.data() + static_cast<size_t>(y) * raster.width * 3u)
        : plane.data() + static_cast<size_t>(y) * raster.width);
  }
  png_write_image(png, rows.data());
  png_write_end(png, info);
  png_destroy_write_struct(&png, &info);
  return std::move(writer.bytes);
}

struct PngMemoryReader { const uint8_t* data; size_t size; size_t offset = 0; };

static void png_read_memory(png_structp png, png_bytep output, png_size_t length) {
  auto* reader = static_cast<PngMemoryReader*>(png_get_io_ptr(png));
  if (length > reader->size - reader->offset) png_error(png, "truncated PNG memory input");
  std::memcpy(output, reader->data + reader->offset, length);
  reader->offset += length;
}

enum class PngCicpStatus { absent, invalid_syntax, invalid_values, valid };

static PngCicpStatus parse_png_cicp(const std::vector<uint8_t>& bytes,
                                    std::array<uint8_t, 4>& cicp,
                                    std::string* reason = nullptr) {
  if (bytes.size() < 8 || std::memcmp(bytes.data(), "\x89PNG\r\n\x1a\n", 8) != 0) {
    return PngCicpStatus::absent;
  }
  size_t offset = 8;
  bool seen_plte = false;
  bool seen_idat = false;
  bool seen_cicp = false;
  PngCicpStatus status = PngCicpStatus::absent;
  while (offset + 12 <= bytes.size()) {
    const uint32_t length = be32(bytes.data() + offset);
    if (length > bytes.size() - offset - 12) return status;
    const uint8_t* type = bytes.data() + offset + 4;
    if (std::memcmp(type, "PLTE", 4) == 0) seen_plte = true;
    else if (std::memcmp(type, "IDAT", 4) == 0) seen_idat = true;
    else if (std::memcmp(type, "IEND", 4) == 0) break;
    else if (std::memcmp(type, "cICP", 4) == 0) {
      if (seen_cicp) {
        if (reason) *reason = "duplicate PNG cICP chunk";
        return PngCicpStatus::invalid_syntax;
      }
      seen_cicp = true;
      // PNG 3rd ed. §11.3.3.1: cICP must precede PLTE and IDAT.
      if (seen_plte || seen_idat) {
        if (reason) *reason = "PNG cICP chunk must precede PLTE and IDAT";
        return PngCicpStatus::invalid_syntax;
      }
      if (length != 4) {
        if (reason) *reason = "invalid PNG cICP chunk length";
        return PngCicpStatus::invalid_syntax;
      }
      const uint32_t stored_crc = be32(bytes.data() + offset + 8 + length);
      uLong calc_crc = crc32(0L, Z_NULL, 0);
      calc_crc = crc32(calc_crc, bytes.data() + offset + 4, 4u + length);
      if (static_cast<uint32_t>(calc_crc) != stored_crc) {
        if (reason) *reason = "PNG cICP chunk CRC mismatch";
        return PngCicpStatus::invalid_syntax;
      }
      std::copy_n(bytes.data() + offset + 8, 4, cicp.begin());
      if (cicp[2] != 0 || cicp[3] > 1) {
        if (reason) *reason = cicp[2] != 0
            ? "PNG cICP matrix must be 0 (RGB)"
            : "PNG cICP video full-range flag must be 0 or 1";
        status = PngCicpStatus::invalid_values;
      } else {
        status = PngCicpStatus::valid;
      }
    }
    offset += static_cast<size_t>(length) + 12u;
  }
  return status;
}

bool find_png_cicp(const std::vector<uint8_t>& bytes, std::array<uint8_t, 4>& cicp) {
  return parse_png_cicp(bytes, cicp) == PngCicpStatus::valid;
}

Verification decode_png(const std::vector<uint8_t>& bytes,
                        const std::vector<uint16_t>* expected,
                        std::optional<bool> expect_icc,
                        bool expect_icc_only,
                        const std::vector<uint16_t>* expected_alpha) {
  Verification v;
  png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (!png) throw std::runtime_error("cannot create PNG reader");
  png_infop info = png_create_info_struct(png);
  if (!info) { png_destroy_read_struct(&png, nullptr, nullptr); throw std::runtime_error("cannot create PNG read info"); }
  if (setjmp(png_jmpbuf(png))) {
    png_destroy_read_struct(&png, &info, nullptr);
    throw std::runtime_error("libpng verification decode failed");
  }
  PngMemoryReader reader{bytes.data(), bytes.size()};
  png_set_read_fn(png, &reader, png_read_memory);
  png_read_info(png, info);
  int bit_depth = 0, color_type = 0, interlace = 0, compression = 0, filter = 0;
  png_uint_32 width = 0, height = 0;
  png_get_IHDR(png, info, &width, &height, &bit_depth, &color_type, &interlace, &compression, &filter);
  v.width = width; v.height = height; v.bit_depth = static_cast<uint32_t>(bit_depth);
  const bool rgba = color_type == PNG_COLOR_TYPE_RGB_ALPHA;
  v.pixel_format = rgba ? "PNG RGBA16" :
                   color_type == PNG_COLOR_TYPE_RGB ? "PNG RGB16" :
                                                      "unexpected PNG color type";
  if constexpr (std::endian::native == std::endian::little) png_set_swap(png);
  png_read_update_info(png, info);
  const size_t pixel_count = static_cast<size_t>(width) * height;
  std::vector<uint16_t> pixels(pixel_count * 3u);
  std::vector<uint16_t> alpha;
  if (rgba) {
    alpha.resize(pixel_count);
    std::vector<uint16_t> row(static_cast<size_t>(width) * 4u);
    for (uint32_t y = 0; y < height; ++y) {
      png_read_row(png, reinterpret_cast<png_bytep>(row.data()), nullptr);
      const size_t offset = static_cast<size_t>(y) * width;
      for (uint32_t x = 0; x < width; ++x) {
        const size_t source = static_cast<size_t>(x) * 4u;
        const size_t target = (offset + x) * 3u;
        pixels[target] = row[source];
        pixels[target + 1u] = row[source + 1u];
        pixels[target + 2u] = row[source + 2u];
        alpha[offset + x] = row[source + 3u];
      }
    }
  } else {
    std::vector<png_bytep> rows(height);
    for (uint32_t y = 0; y < height; ++y) rows[y] = reinterpret_cast<png_bytep>(pixels.data() + static_cast<size_t>(y) * width * 3u);
    png_read_image(png, rows.data());
  }
  png_read_end(png, info);
  png_charp profile_name = nullptr; int profile_compression = 0; png_bytep profile = nullptr; png_uint_32 profile_size = 0;
  const bool has_icc = png_get_iCCP(png, info, &profile_name, &profile_compression, &profile, &profile_size) != 0 && profile_size > 0;
  const auto icc = has_icc ? parse_icc_signal(profile, profile_size) : IccSignal{};
  png_destroy_read_struct(&png, &info, nullptr);
  std::array<uint8_t, 4> cicp{};
  std::string cicp_error;
  const PngCicpStatus cicp_status = parse_png_cicp(bytes, cicp, &cicp_error);
  const bool has_cicp = cicp_status == PngCicpStatus::valid;
  const bool rec2020 = has_cicp && cicp == std::array<uint8_t, 4>{9, 16, 0, 1};
  const bool p3 = has_cicp && cicp == std::array<uint8_t, 4>{12, 16, 0, 1};
  const bool hlg = has_cicp && (cicp == std::array<uint8_t, 4>{9, 18, 0, 1} ||
                                cicp == std::array<uint8_t, 4>{12, 18, 0, 1});
  v.color_encoding = rec2020 ? "Rec.2020/PQ full-range cICP 9/16/0/1" :
                     p3 ? "Display P3/PQ full-range cICP 12/16/0/1" :
                     hlg ? (cicp[0] == 12 ? "Display P3/HLG full-range cICP 12/18/0/1" :
                                             "Rec.2020/HLG full-range cICP 9/18/0/1") :
                     expect_icc_only && has_icc ? "direct HDR from ICC; cICP absent" :
                     "unexpected/missing PNG cICP";
  v.exact_roundtrip = expected && expected->size() == pixels.size() &&
                      std::memcmp(expected->data(), pixels.data(), pixels.size() * sizeof(uint16_t)) == 0 &&
                      (!expected_alpha || (expected_alpha->size() == alpha.size() &&
                       std::memcmp(expected_alpha->data(), alpha.data(),
                                   alpha.size() * sizeof(uint16_t)) == 0));
  auto [minimum, maximum] = std::minmax_element(pixels.begin(), pixels.end());
  if (minimum != pixels.end()) { v.range_measured = true; v.min_value = *minimum; v.max_value = *maximum; }
  v.checks.push_back(width && height ? "PNG dimensions parse" : "PNG dimensions missing");
  v.checks.push_back(bit_depth == 16 &&
      (color_type == PNG_COLOR_TYPE_RGB || rgba)
      ? (rgba ? "lossless RGBA 16-bit storage" : "lossless RGB 16-bit storage")
      : "PNG is not RGB16/RGBA16");
  v.checks.push_back(rec2020 || p3 || hlg
      ? (hlg ? "HLG cICP present with RGB matrix=0 and full range"
             : "PQ cICP present with RGB matrix=0 and full range")
      : expect_icc_only && !has_cicp ? "PNG cICP absent as required for ICC-only regression"
                                    : "PNG cICP mismatch");
  const bool compatible = has_icc && icc.valid && icc.color_space == "RGB" && icc.cicp_present && icc.matrix == 0 &&
      icc.full_range && icc.transfer == 16 && (icc.primaries == 9 || icc.primaries == 12) &&
      (expect_icc_only || (has_cicp && icc.primaries == cicp[0] && icc.transfer == cicp[1]));
  const bool icc_ok = (!expect_icc || has_icc == *expect_icc) && (!has_icc || compatible);
  v.checks.push_back(has_icc ? (!compatible ? "incompatible HDR PNG ICC profile" :
                                icc_ok ? "compatible HDR PQ ICC profile embedded" : "unexpected ICC profile")
                             : icc_ok ? "cICP only, no ICC profile" : "HDR ICC profile missing");
  if (expected) v.checks.push_back(v.exact_roundtrip
      ? (rgba ? "exact RGBA16 pixel and alpha roundtrip" : "exact RGB16 pixel roundtrip")
      : (rgba ? "RGBA16 pixel or alpha roundtrip mismatch" : "RGB16 pixel roundtrip mismatch"));
  v.passed = width > 0 && height > 0 && bit_depth == 16 &&
             (color_type == PNG_COLOR_TYPE_RGB || rgba) &&
             (expect_icc_only ? (!has_cicp && has_icc) : (rec2020 || p3 || hlg)) &&
             icc_ok && (!expected || v.exact_roundtrip);
  return v;
}

struct PngInputWarnings {
  bool icc_illuminant = false;
};

static void png_input_warning(png_structp png, png_const_charp message) {
  if (std::string_view(message).ends_with(": PCS illuminant is not D50")) {
    static_cast<PngInputWarnings*>(png_get_error_ptr(png))->icc_illuminant = true;
  } else {
    std::fprintf(stderr, "libpng warning: %s\n", message);
  }
}

// Keep libpng's jump target inside each call. Buffers and decoded image
// objects live in the caller and unwind normally on a truncated IDAT.
template<class Fn>
static auto png_checked(png_structp png, Fn fn) {
  if (setjmp(png_jmpbuf(png))) throw std::runtime_error("PNG input decode failed");
  return fn();
}

static void read_png_rgb_alpha16(png_structp png, DecodedImage& decoded,
                                 png_uint_32 width, png_uint_32 height,
                                 int passes, png_size_t row_bytes, png_byte out_channels, ThumbnailTarget thumbnail) {
  const auto grid = thumbnail.grid(width, height);
  if (passes == 1 && (grid.width < width || grid.height < height) &&
      row_bytes == size_t(width) * out_channels * sizeof(uint16_t)) {
    decoded.info.width = grid.width;
    decoded.info.height = grid.height;
    const size_t count = size_t(grid.width) * grid.height;
    decoded.rgb.resize(count * 3);
    if (out_channels == 4) decoded.alpha.resize(count);
    std::vector<uint16_t> row(size_t(width) * out_channels);
    uint32_t next = 0;
    for (uint32_t y = 0; y < height; ++y) {
      png_checked(png, [&] { png_read_row(png, reinterpret_cast<png_bytep>(row.data()), nullptr); });
      if (next >= grid.height || grid.center(next, height, grid.height) != y) continue;
      for (uint32_t x = 0; x < grid.width; ++x) {
        const size_t src = size_t(grid.center(x, width, grid.width)) * out_channels;
        const size_t dst = size_t(next) * grid.width + x;
        std::copy_n(&row[src], 3, &decoded.rgb[dst * 3]);
        if (out_channels == 4) decoded.alpha[dst] = row[src + 3];
      }
      ++next;
    }
    return;
  }
  const size_t pixel_count = static_cast<size_t>(width) * height;
  decoded.rgb.resize(pixel_count * 3u);
  if (out_channels == 4) decoded.alpha.resize(pixel_count);
  if (passes == 1 && out_channels == 3) {
    std::vector<png_bytep> rows(height);
    for (uint32_t y = 0; y < height; ++y) {
      rows[y] = reinterpret_cast<png_bytep>(decoded.rgb.data() + static_cast<size_t>(y) * width * 3u);
    }
    png_checked(png, [&] { png_read_image(png, rows.data()); });
  } else if (passes == 1 && out_channels == 4) {
    std::vector<uint16_t> row(static_cast<size_t>(width) * 4u);
    for (uint32_t y = 0; y < height; ++y) {
      png_checked(png, [&] { png_read_row(png, reinterpret_cast<png_bytep>(row.data()), nullptr); });
      const size_t offset = static_cast<size_t>(y) * width;
      for (uint32_t x = 0; x < width; ++x) {
        const size_t s = static_cast<size_t>(x) * 4u;
        const size_t d = (offset + x) * 3u;
        decoded.rgb[d + 0u] = row[s + 0u];
        decoded.rgb[d + 1u] = row[s + 1u];
        decoded.rgb[d + 2u] = row[s + 2u];
        decoded.alpha[offset + x] = row[s + 3u];
      }
    }
  } else if (out_channels == 3 && row_bytes == static_cast<size_t>(width) * 3u * sizeof(uint16_t)) {
    for (int pass = 0; pass < passes; ++pass) {
      for (png_uint_32 y = 0; y < height; ++y) {
        png_checked(png, [&] { png_read_row(png,
                     reinterpret_cast<png_bytep>(decoded.rgb.data() + static_cast<size_t>(y) * width * 3u),
                     nullptr); });
      }
    }
  } else {
    std::vector<png_byte> raster(static_cast<size_t>(row_bytes) * height);
    for (int pass = 0; pass < passes; ++pass) {
      for (png_uint_32 y = 0; y < height; ++y) {
        png_checked(png, [&] { png_read_row(png, raster.data() + static_cast<size_t>(y) * row_bytes, nullptr); });
      }
    }
    parallel_row_blocks(height, width, [&](size_t y_begin, size_t y_end) {
      for (size_t y = y_begin; y < y_end; ++y) {
        const auto* src = reinterpret_cast<const uint16_t*>(raster.data() + y * row_bytes);
        const size_t offset = y * width;
        for (uint32_t x = 0; x < width; ++x) {
          const size_t s = static_cast<size_t>(x) * out_channels;
          const size_t d = (offset + x) * 3u;
          decoded.rgb[d + 0u] = src[s + 0u];
          decoded.rgb[d + 1u] = src[s + 1u];
          decoded.rgb[d + 2u] = src[s + 2u];
          if (out_channels == 4) decoded.alpha[offset + x] = src[s + 3u];
        }
      }
    });
  }
}

DecodedImage decode_png_input(const std::filesystem::path& path, hdrbridge::DecodeOptions options,
                              ThumbnailTarget thumbnail) {
  const auto bytes = read_file(path);
  std::array<uint8_t, 4> cicp{};
  std::string cicp_error;
  const PngCicpStatus cicp_status = parse_png_cicp(bytes, cicp, &cicp_error);
  const bool has_cicp = cicp_status == PngCicpStatus::valid;
  PngInputWarnings warnings;
  png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, &warnings, nullptr, png_input_warning);
  png_infop info = png ? png_create_info_struct(png) : nullptr;
  if (!png || !info) {
    if (png) png_destroy_read_struct(&png, nullptr, nullptr);
    throw std::runtime_error("cannot create PNG input decoder");
  }
  struct InputGuard {
    png_structp& png;
    png_infop& info;
    ~InputGuard() { if (png) png_destroy_read_struct(&png, &info, nullptr); }
  } guard{png, info};
  PngMemoryReader reader{bytes.data(), bytes.size()};
  png_checked(png, [&] { png_set_read_fn(png, &reader, png_read_memory); });
  png_checked(png, [&] { png_read_info(png, info); });
  png_uint_32 width = 0, height = 0; int bit_depth = 0, color_type = 0, interlace = 0, compression = 0, filter = 0;
  png_get_IHDR(png, info, &width, &height, &bit_depth, &color_type, &interlace, &compression, &filter);
  DecodedImage decoded;
  decoded.info.path = path;
  decoded.info.format = "PNG";
  decoded.info.container_brand = "PNG";
  decoded.info.asset_kind = "non-HDR";
  decoded.info.width = width; decoded.info.height = height;
  decoded.info.codec = "PNG/DEFLATE";
  const char* color_layout = "Unknown";
  switch (color_type) {
    case PNG_COLOR_TYPE_GRAY: color_layout = "Grayscale"; break;
    case PNG_COLOR_TYPE_PALETTE: color_layout = "Indexed"; break;
    case PNG_COLOR_TYPE_RGB: color_layout = "RGB"; break;
    case PNG_COLOR_TYPE_GRAY_ALPHA: color_layout = "Grayscale + alpha"; break;
    case PNG_COLOR_TYPE_RGB_ALPHA: color_layout = "RGBA"; break;
    default: break;
  }
  decoded.info.profile = std::string(color_layout) + std::to_string(bit_depth);
  decoded.info.pixel_format = std::to_string(bit_depth) + "-bit " + color_layout;
  decoded.info.color_signal_kind = "Unknown";
  decoded.info.bit_depth = static_cast<uint32_t>(bit_depth);
  const bool has_trns_chunk = png_get_valid(png, info, PNG_INFO_tRNS) != 0;
  decoded.info.chroma = color_type == PNG_COLOR_TYPE_RGB
                            ? (has_trns_chunk ? "4:4:4 RGBA" : "4:4:4 RGB")
                        : color_type == PNG_COLOR_TYPE_RGB_ALPHA ? "4:4:4 RGBA"
                        : color_type == PNG_COLOR_TYPE_GRAY
                            ? (has_trns_chunk ? "Gray+Alpha" : color_layout)
                        : color_layout;
  decoded.info.color_model = (color_type == PNG_COLOR_TYPE_GRAY ||
                              color_type == PNG_COLOR_TYPE_GRAY_ALPHA) ? "Gray" : "RGB";
  decoded.info.has_alpha = (color_type == PNG_COLOR_TYPE_RGB_ALPHA ||
                            color_type == PNG_COLOR_TYPE_GRAY_ALPHA ||
                            has_trns_chunk);
  if (cicp_status == PngCicpStatus::invalid_syntax || cicp_status == PngCicpStatus::invalid_values) {
    decoded.info.signal_warning = cicp_error;
  }
  if (has_cicp) {
    decoded.info.native_color_present = true;
    decoded.info.native_primaries = cicp[0];
    decoded.info.native_transfer = cicp[1];
    decoded.info.native_matrix = cicp[2];
    decoded.info.native_full_range = cicp[3] != 0;
    decoded.info.native_range_known = true;
    decoded.info.native_color_description = "PNG cICP chunk";
  }
  png_charp profile_name = nullptr;
  int profile_compression = 0;
  png_bytep profile_data = nullptr;
  png_uint_32 profile_size = 0;
  const bool has_icc = png_get_iCCP(png, info, &profile_name, &profile_compression,
                                    &profile_data, &profile_size) != 0 && profile_size > 0;
  const auto parsed_icc = parse_icc_signal(has_icc ? profile_data : nullptr,
                                           has_icc ? profile_size : 0);
  store_icc_signal(decoded.info, parsed_icc);
  if (warnings.icc_illuminant) {
    // Some exported profiles round the D50 Z coordinate down by one s15Fixed16
    // unit. Keep the original profile and report larger deviations.
    const bool rounded_d50 = has_icc && profile_size >= 128 &&
        be32(profile_data + 68) == 63190 && be32(profile_data + 72) == 65536 &&
        be32(profile_data + 76) == 54060 && decoded.info.icc_status == "present";
    if (!rounded_d50) std::fprintf(stderr, "libpng warning: iCCP: PCS illuminant is not D50\n");
  }
  if (!decoded.info.icc_description.empty()) decoded.info.profile = decoded.info.icc_description;
  else if (has_icc && profile_name) decoded.info.profile = profile_name;
  resolve_color_signaling(decoded.info, true);
  decoded.info.color_signal_kind = decoded.info.resolved_signaling_source;
  if (cicp_status == PngCicpStatus::invalid_values) {
    if (decoded.info.icc_status == "present") {
      decoded.info.signal_warning = cicp_error + "; fell back to ICC profile";
    } else {
      throw std::runtime_error("Invalid PNG cICP: " + cicp_error);
    }
  } else if (cicp_status == PngCicpStatus::invalid_syntax && decoded.info.icc_status == "present") {
    decoded.info.signal_warning = cicp_error + "; fell back to ICC profile";
  }
  // An understood cICP has precedence over iCCP, even for an SDR source.
  const bool sdr_cicp = has_cicp &&
      specified_cicp(cicp[0]) && specified_cicp(cicp[1]) &&
      supported_sdr_cicp(cicp[0], cicp[1]) && !hdr_transfer(cicp[1]);
  if (sdr_cicp) {
    decoded.info.asset_kind = "non-HDR";
    decoded.info.transfer_kind = HdrTransfer::unknown;
    decoded.info.primaries = cicp[0];
    decoded.info.transfer = cicp[1];
    decoded.info.matrix = cicp[2];
    decoded.info.full_range = cicp[3] != 0;
    decoded.info.range_known = true;
    decoded.info.resolved_signaling_source = decoded.info.color_signal_kind = "Native";
  }
  if (decoded.info.color_signaling_conflict && (sdr_cicp || (has_cicp && hdr_color(cicp[0], cicp[1])))) {
    decoded.info.signal_warning = "PNG cICP and ICC disagree; using cICP";
    decoded.info.resolved_signaling_source = decoded.info.color_signal_kind = "Native";
  }
#if defined(_WIN32) || defined(__ANDROID__)
  std::array<double, 8> custom_hdr_xy{};
  std::vector<uint8_t> hdr_icc_bytes;
  if (decoded.info.asset_kind != "direct-hdr" && !sdr_cicp) {
    const uint16_t candidate_tc = has_cicp && hdr_transfer(cicp[1]) ? cicp[1]
        : (parsed_icc.valid && hdr_transfer(parsed_icc.transfer) ? parsed_icc.transfer : 0);
    if (candidate_tc != 0) {
      std::array<double, 9> test_m{};
      std::array<double, 3> test_w{};
      const bool is_gray_hdr = (decoded.info.color_model == "Gray") &&
          (has_cicp || parsed_icc.is_gray);
      const bool icc_rgb_hdr = has_icc && parsed_icc.valid && !parsed_icc.is_cmyk &&
          !parsed_icc.is_gray && (!has_cicp || !specified_cicp(cicp[0])) &&
          icc_rgb_to_rec2020_and_luma({profile_data, profile_size}, test_m, test_w);
      const bool chrm_hdr = has_cicp && !specified_cicp(cicp[0]) &&
          png_get_cHRM(png, info, &custom_hdr_xy[0], &custom_hdr_xy[1],
                       &custom_hdr_xy[2], &custom_hdr_xy[3],
                       &custom_hdr_xy[4], &custom_hdr_xy[5],
                       &custom_hdr_xy[6], &custom_hdr_xy[7]) != 0;
      if (is_gray_hdr || icc_rgb_hdr || chrm_hdr) {
        decoded.info.asset_kind = "direct-hdr";
        decoded.info.transfer = candidate_tc;
        decoded.info.transfer_kind = public_transfer_kind(candidate_tc);
        decoded.info.primaries = has_cicp ? cicp[0] : (parsed_icc.primaries ? parsed_icc.primaries : 0);
        decoded.info.full_range = has_cicp ? (cicp[3] != 0)
            : (parsed_icc.cicp_present ? parsed_icc.full_range : true);
        decoded.info.range_known = true;
        decoded.info.resolved_signaling_source = icc_rgb_hdr ? "ICC"
            : chrm_hdr ? "PNG cICP + cHRM" : (has_cicp ? "Native" : "ICC");
        decoded.info.color_signal_kind = decoded.info.resolved_signaling_source;
        if (icc_rgb_hdr) hdr_icc_bytes.assign(profile_data, profile_data + profile_size);
      }
    }
  }
#endif
  decoded.info.exif_status = "absent";
  decoded.info.xmp_status = "absent";
#ifdef PNG_eXIf_SUPPORTED
  png_uint_32 exif_size = 0;
  png_bytep exif_data = nullptr;
  if (png_get_eXIf_1(png, info, &exif_size, &exif_data) != 0 && exif_data && exif_size > 0) {
    decoded.exif.assign(exif_data, exif_data + exif_size);
    decoded.info.exif_present = true;
    decoded.info.exif_status = "present";
    decoded.info.original_orientation = orientation::read_exif_orientation(decoded.exif);
    decoded.info.orientation_status = orientation::has_exif_orientation(decoded.exif)
        ? "present" : "absent";
  } else {
    decoded.info.orientation_status = "absent";
  }
#endif
  const auto read_xmp = [&] {
    if (!decoded.xmp.empty()) return;
    png_textp texts = nullptr; int text_count = 0;
    if (png_get_text(png, info, &texts, &text_count) <= 0) return;
    for (int i = 0; i < text_count; ++i) {
      if (texts[i].key && std::strcmp(texts[i].key, "XML:com.adobe.xmp") == 0 && texts[i].text) {
        const size_t size = texts[i].itxt_length ? texts[i].itxt_length : texts[i].text_length;
        decoded.xmp.assign(texts[i].text, texts[i].text + size);
        decoded.info.xmp_present = !decoded.xmp.empty();
        decoded.info.xmp_status = metadata_status(decoded.info.xmp_present);
        break;
      }
    }
  };
  read_xmp();
  if (decoded.info.asset_kind != "direct-hdr") {
#if defined(_WIN32) || defined(__ANDROID__)
    std::vector<uint8_t> input_icc;
    if (has_icc && !sdr_cicp) input_icc.assign(profile_data, profile_data + profile_size);
    const bool use_cicp = sdr_cicp || (has_cicp &&
        decoded.info.icc_status != "present" &&
        (specified_cicp(cicp[0]) || specified_cicp(cicp[1])));
    decoded.info.native_color_present = use_cicp;
    auto input_color = sdr_input_color(decoded.info, input_icc, use_cicp);
    decoded.info.native_color_present = has_cicp;
    if (use_cicp && cicp[3] == 0 && (bit_depth >= 8 || color_type == PNG_COLOR_TYPE_PALETTE)) {
      // Indexed PNG palette entries are always 8-bit values expanded by 257 to 16-bit (even for 1/2/4-bit indices).
      const uint32_t effective_bits = color_type == PNG_COLOR_TYPE_PALETTE ? 8u : static_cast<uint32_t>(bit_depth);
      const double levels = static_cast<double>((1u << effective_bits) - 1u);
      const double scale = static_cast<double>(1u << (effective_bits - 8u));
      input_color.signal_offset = 16.0 * scale / levels;
      input_color.signal_scale = levels / (219.0 * scale);
    }
    if (!use_cicp && input_color.icc.empty()) {
      int intent = 0;
      if (png_get_sRGB(png, info, &intent)) {
        decoded.info.resolved_signaling_source = "PNG sRGB";
      } else {
        auto& xy = input_color.xy;
        const bool chromaticities = png_get_cHRM(png, info, &xy[0], &xy[1], &xy[2], &xy[3],
                                                 &xy[4], &xy[5], &xy[6], &xy[7]) != 0;
        double gamma = 0.0;
        const bool transfer_gamma = png_get_gAMA(png, info, &gamma) && gamma > 0.0;
        if (transfer_gamma) {
          input_color.gamma = 1.0 / gamma;
          decoded.info.transfer = gamma == 1.0 ? 8 : 0;
        }
        if (chromaticities) decoded.info.primaries = 0;
        if (chromaticities || transfer_gamma) {
          decoded.info.resolved_signaling_source = chromaticities && transfer_gamma
              ? "PNG cHRM + gAMA" : chromaticities ? "PNG cHRM" : "PNG gAMA";
        }
      }
    }
    decoded.info.matrix = 0;
    decoded.info.full_range = !use_cicp || cicp[3] != 0;
    decoded.info.range_known = true;
    decoded.info.color_signal_kind = decoded.info.resolved_signaling_source;
    if (color_type == PNG_COLOR_TYPE_PALETTE) png_checked(png, [&] { png_set_palette_to_rgb(png); });
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) png_checked(png, [&] { png_set_expand_gray_1_2_4_to_8(png); });
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_checked(png, [&] { png_set_tRNS_to_alpha(png); });
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
      png_checked(png, [&] { png_set_gray_to_rgb(png); });
    }
    if (bit_depth == 16) {
      if constexpr (std::endian::native == std::endian::little) png_checked(png, [&] { png_set_swap(png); });
    } else {
      png_checked(png, [&] { png_set_expand_16(png); });
      if constexpr (std::endian::native == std::endian::little) png_checked(png, [&] { png_set_swap(png); });
    }
    const int passes = png_checked(png, [&] { return png_set_interlace_handling(png); });
    png_checked(png, [&] { png_read_update_info(png, info); });
    const png_size_t row_bytes = png_get_rowbytes(png, info);
    const png_byte out_channels = png_get_channels(png, info);
    if (height != 0 && row_bytes > std::numeric_limits<size_t>::max() / height) {
      throw std::runtime_error("PNG input dimensions are too large");
    }
    if ((out_channels == 3 || out_channels == 4) && width > 0 && height > 0) {
      if (static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / height ||
          static_cast<size_t>(width) * height > std::numeric_limits<size_t>::max() / 3u) {
        throw std::runtime_error("PNG input dimensions are too large");
      }
      read_png_rgb_alpha16(png, decoded, width, height, passes, row_bytes, out_channels, thumbnail);
    } else if (passes == 1) {
      std::vector<png_byte> row(row_bytes);
      for (png_uint_32 y = 0; y < height; ++y) png_checked(png, [&] { png_read_row(png, row.data(), nullptr); });
    } else {
      std::vector<png_byte> raster(static_cast<size_t>(row_bytes) * height);
      for (int pass = 0; pass < passes; ++pass) {
        for (png_uint_32 y = 0; y < height; ++y) {
          png_checked(png, [&] { png_read_row(png, raster.data() + static_cast<size_t>(y) * row_bytes, nullptr); });
        }
      }
    }
    png_checked(png, [&] { png_read_end(png, info); });
    read_xmp();
    png_destroy_read_struct(&png, &info, nullptr);
    decode_sdr_rgb(decoded, options, input_color);
    return decoded;
#else
    // Match release behavior on non-Win/Android (Web/WASM): validate the complete
    // SDR IDAT stream without allocating a canonical raster or running color math.
    const int passes = png_checked(png, [&] { return png_set_interlace_handling(png); });
    png_checked(png, [&] { png_read_update_info(png, info); });
    const png_size_t row_bytes = png_get_rowbytes(png, info);
    if (height != 0 && row_bytes > std::numeric_limits<size_t>::max() / height) {
      throw std::runtime_error("PNG input dimensions are too large");
    }
    if (passes == 1) {
      std::vector<png_byte> row(row_bytes);
      for (png_uint_32 y = 0; y < height; ++y) png_checked(png, [&] { png_read_row(png, row.data(), nullptr); });
    } else {
      // Adam7 rows must retain earlier-pass data for libpng's combine step.
      std::vector<png_byte> raster(static_cast<size_t>(row_bytes) * height);
      for (int pass = 0; pass < passes; ++pass) {
        for (png_uint_32 y = 0; y < height; ++y) {
          png_checked(png, [&] { png_read_row(png, raster.data() + static_cast<size_t>(y) * row_bytes, nullptr); });
        }
      }
    }
    png_checked(png, [&] { png_read_end(png, info); });
    read_xmp();
    png_destroy_read_struct(&png, &info, nullptr);
    return decoded;
#endif
  }
  const bool hdr_gray = color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA;
  if ((bit_depth != 8 && bit_depth != 16) ||
      (color_type != PNG_COLOR_TYPE_RGB &&
       color_type != PNG_COLOR_TYPE_RGB_ALPHA &&
       !hdr_gray)) {
    throw std::runtime_error("direct HDR PNG input must be 8-bit or 16-bit RGB, RGBA, Gray, or Gray+Alpha");
  }
  const bool has_trns = png_get_valid(png, info, PNG_INFO_tRNS) != 0;
  const bool rgba = color_type == PNG_COLOR_TYPE_RGB_ALPHA ||
                    color_type == PNG_COLOR_TYPE_GRAY_ALPHA || has_trns;
  const std::string bits_label = std::to_string(bit_depth);
  decoded.info.pixel_format = hdr_gray
      ? (rgba ? ("Gray" + bits_label + "+Alpha integer (straight alpha)")
              : ("Gray" + bits_label + " integer"))
      : (rgba ? ("RGBA" + bits_label + " integer (straight alpha)")
              : ("RGB" + bits_label + " integer"));
  if (has_trns) png_checked(png, [&] { png_set_tRNS_to_alpha(png); });
  if (hdr_gray) png_checked(png, [&] { png_set_gray_to_rgb(png); });
  if (bit_depth == 16) {
    if constexpr (std::endian::native == std::endian::little) png_checked(png, [&] { png_set_swap(png); });
  } else {
    png_checked(png, [&] { png_set_expand_16(png); });
    if constexpr (std::endian::native == std::endian::little) png_checked(png, [&] { png_set_swap(png); });
  }
  const int passes = png_checked(png, [&] { return png_set_interlace_handling(png); });
  png_checked(png, [&] { png_read_update_info(png, info); });
  const png_size_t row_bytes = png_get_rowbytes(png, info);
  const png_byte out_channels = png_get_channels(png, info);
  if (height != 0 && row_bytes > std::numeric_limits<size_t>::max() / height) {
    throw std::runtime_error("PNG input dimensions are too large");
  }
  if ((out_channels == 3 || out_channels == 4) && width > 0 && height > 0) {
    if (static_cast<size_t>(width) > std::numeric_limits<size_t>::max() / height ||
        static_cast<size_t>(width) * height > std::numeric_limits<size_t>::max() / 3u) {
      throw std::runtime_error("PNG input dimensions are too large");
    }
    read_png_rgb_alpha16(png, decoded, width, height, passes, row_bytes, out_channels, thumbnail);
  }
  png_checked(png, [&] { png_read_end(png, info); });
  read_xmp();
  png_destroy_read_struct(&png, &info, nullptr);
  const bool narrow_range = (has_cicp && cicp[3] == 0) || (!has_cicp && !decoded.info.full_range);
#if defined(_WIN32) || defined(__ANDROID__)
  if (options != DecodeOptions{}) {
    SdrColorEncoding signal;
    signal.primaries = decoded.info.primaries;
    signal.transfer = decoded.info.transfer;
    signal.xy = custom_hdr_xy;
    signal.icc = hdr_icc_bytes;
    std::array<int, 3> depths{};
    if (narrow_range) depths.fill(bit_depth);
    interpret_rgb(decoded, options, signal, {}, depths);
    return decoded;
  }
#endif
  if (narrow_range) {
    const auto cp = decoded.info.primaries;
    auto weights = luminance_weights_for_primaries(cp);
    auto matrix = cp == 1 ? kRec709ToRec2020 : cp == 12 ? kP3ToRec2020 :
        rgb_to_rec2020_matrix(chromaticities_for_primaries(cp));
#if defined(_WIN32) || defined(__ANDROID__)
    if (!hdr_icc_bytes.empty()) {
      if (!icc_rgb_to_rec2020_and_luma(hdr_icc_bytes, matrix, weights))
        throw std::runtime_error("cannot resolve limited-range HDR PNG ICC primaries");
    } else if (custom_hdr_xy != std::array<double, 8>{}) {
      matrix = rgb_to_rec2020_matrix(custom_hdr_xy);
      weights = luminance_weights_for_xy(custom_hdr_xy);
    }
#endif
    decode_limited_hdr(decoded, {bit_depth, bit_depth, bit_depth}, matrix, weights);
    return decoded;
  }
#if defined(_WIN32) || defined(__ANDROID__)
  if (!hdr_icc_bytes.empty()) {
    convert_hdr_with_icc_to_rec2020_pq(decoded, hdr_icc_bytes, decoded.info.transfer);
  } else if (decoded.info.transfer == 18) {
    convert_hlg_to_rec2020_pq(decoded.rgb, decoded.info.primaries, custom_hdr_xy);
  } else {
    convert_pq_to_rec2020_pq(decoded.rgb, decoded.info.primaries, custom_hdr_xy);
  }
#else
  if (decoded.info.transfer == 18) {
    convert_hlg_to_rec2020_pq(decoded.rgb, decoded.info.primaries);
  } else if (decoded.info.primaries == 12) {
    convert_p3_pq_to_rec2020_pq(decoded.rgb);
  } else if (decoded.info.primaries == 1) {
    convert_rec709_pq_to_rec2020_pq(decoded.rgb);
  }
#endif
  return decoded;
}


void verify_gainmap_png(const std::vector<uint8_t>& actual,
                        const gainmap::GainMapRaster& raster, size_t channels) {
  png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (!png) throw std::runtime_error("cannot create gain-map PNG reader");
  png_infop info = png_create_info_struct(png);
  if (!info) { png_destroy_read_struct(&png, nullptr, nullptr); throw std::runtime_error("cannot create PNG info"); }
  if (setjmp(png_jmpbuf(png))) {
    png_destroy_read_struct(&png, &info, nullptr);
    throw std::runtime_error("gain-map PNG readback failed");
  }
  PngMemoryReader reader{actual.data(), actual.size()};
  png_set_read_fn(png, &reader, png_read_memory);
  png_read_info(png, info);
  if (png_get_image_width(png, info) != raster.width ||
      png_get_image_height(png, info) != raster.height ||
      png_get_bit_depth(png, info) != 16 ||
      png_get_color_type(png, info) != (channels == 3 ? PNG_COLOR_TYPE_RGB : PNG_COLOR_TYPE_GRAY)) {
    png_destroy_read_struct(&png, &info, nullptr);
    throw std::runtime_error("gain-map PNG metadata readback mismatch");
  }
  png_destroy_read_struct(&png, &info, nullptr);
}

#ifdef _MSC_VER
#pragma warning(pop)
#endif

}  // namespace hdrbridge::detail
