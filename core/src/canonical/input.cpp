#include "canonical/input.h"
#include "color/pq.h"
#include "infrastructure/pixel_workers.h"
#include "canonical/cache.h"
#include "codecs/heif.h"
#include "codecs/hsp.h"
#include "codecs/gainmap/avif.h"
#include "codecs/gainmap/tiff.h"
#include "codecs/gainmap/heif.h"
#include "codecs/gainmap/jpeg.h"
#include "codecs/gainmap/jxl.h"
#include "codecs/jxl.h"
#include "codecs/jxr.h"
#include "codecs/png.h"
#if defined(_WIN32) || defined(__ANDROID__)
#include "codecs/raster_input.h"
#include "codecs/exr.h"
#include <cstring>
#endif
#include "codecs/tiff.h"
#include "codecs/ultrahdr.h"
#include "image/orientation.h"
#include "infrastructure/files.h"
#include "infrastructure/timing.h"
#include "infrastructure/progress.h"
#include <tiffio.h>
#include <algorithm>
#include <fstream>
#include <memory>
#include <stdexcept>

namespace hdrbridge::detail {
namespace {

struct FtypBrands {
  bool valid = false;
  bool has_heif = false;
  bool has_avif = false;
  bool has_generic = false;
  bool major_is_heif = false;
  bool major_is_avif = false;
};

FtypBrands parse_ftyp_brands(const uint8_t* sig, size_t n) {
  FtypBrands out;
  if (n < 12 || sig[4] != 'f' || sig[5] != 't' || sig[6] != 'y' || sig[7] != 'p') {
    return out;
  }
  const uint32_t box_size = (static_cast<uint32_t>(sig[0]) << 24) |
                            (static_cast<uint32_t>(sig[1]) << 16) |
                            (static_cast<uint32_t>(sig[2]) << 8) |
                            static_cast<uint32_t>(sig[3]);
  size_t limit = n;
  size_t major_off = 8;
  size_t compat_start = 16;
  if (box_size == 0) {
    // Box extends to EOF (bounded by our probe buffer).
    limit = n;
  } else if (box_size == 1) {
    // ISO BMFF 64-bit largesize header: size(4) + 'ftyp'(4) + largesize(8) + major(4) + minor(4) + compat[]
    if (n < 20) return out;
    uint64_t ext_size = 0;
    for (int i = 8; i < 16; ++i) ext_size = (ext_size << 8) | sig[i];
    if (ext_size < 20) return out;
    limit = static_cast<size_t>(std::min<uint64_t>(ext_size, n));
    major_off = 16;
    compat_start = 24;
  } else if (box_size >= 16) {
    limit = std::min<size_t>(box_size, n);
  } else {
    return out;
  }
  if (major_off + 4 > limit) return out;
  out.valid = true;
  auto is_heif_brand = [](const std::string& b) {
    return b == "heic" || b == "heix" || b == "hevc" || b == "hevx" ||
           b == "heim" || b == "heis" || b == "hevm" || b == "hevs";
  };
  auto is_avif_brand = [](const std::string& b) {
    return b == "avif" || b == "avis";
  };
  auto is_generic_heif_brand = [](const std::string& b) {
    return b == "mif1" || b == "msf1" || b == "miaf";
  };
  const std::string major(reinterpret_cast<const char*>(sig + major_off), 4);
  out.major_is_heif = is_heif_brand(major);
  out.major_is_avif = is_avif_brand(major);
  out.has_heif = out.major_is_heif;
  out.has_avif = out.major_is_avif;
  out.has_generic = is_generic_heif_brand(major);
  for (size_t off = compat_start; off + 4 <= limit; off += 4) {
    const std::string compat(reinterpret_cast<const char*>(sig + off), 4);
    if (is_heif_brand(compat)) out.has_heif = true;
    if (is_avif_brand(compat)) out.has_avif = true;
    if (is_generic_heif_brand(compat)) out.has_generic = true;
  }
  return out;
}

bool ftyp_has_avif_brand(const std::filesystem::path& path) {
  std::ifstream probe(path, std::ios::binary);
  uint8_t sig[256]{};
  const size_t n = probe ? static_cast<size_t>(probe.read(reinterpret_cast<char*>(sig), sizeof(sig)).gcount()) : 0;
  const auto brands = parse_ftyp_brands(sig, n);
  return brands.valid && brands.has_avif;
}

bool tiff_has_gain_map_subifd(const std::filesystem::path& path) {
#ifdef _WIN32
  TIFF* raw = TIFFOpenW(path.c_str(), "r");
#else
  TIFF* raw = TIFFOpen(path.string().c_str(), "r");
#endif
  if (!raw) return false;
  std::unique_ptr<TIFF, void(*)(TIFF*)> tiff(raw, TIFFClose);
  return gainmap::has_tiff_gain_map_subifd(tiff.get());
}

}  // namespace

bool has_avif_tmap(const std::filesystem::path& path, const std::string& fmt) {
  return (fmt == "avif" || (fmt == "heif" && ftyp_has_avif_brand(path))) &&
         gainmap::is_adobe_tmap_avif(path);
}

std::string sniff_input_header(const uint8_t* sig, size_t n) {
  if (n >= 3 && sig[0] == 0xFF && sig[1] == 0xD8 && sig[2] == 0xFF) return "jpeg";
#if defined(_WIN32) || defined(__ANDROID__)
  if (n >= 4 && sig[0] == 0x76 && sig[1] == 0x2f && sig[2] == 0x31 && sig[3] == 1) return "exr";
  if (n >= 12 && !std::memcmp(sig, "RIFF", 4) && !std::memcmp(sig + 8, "WEBP", 4)) return "webp";
  if (n >= 6 && (!std::memcmp(sig, "GIF87a", 6) || !std::memcmp(sig, "GIF89a", 6))) return "gif";
  if (n >= 2 && sig[0] == 'B' && sig[1] == 'M') return "bmp";
#endif
  if (n >= 8 && sig[0] == 0x89 && sig[1] == 0x50 && sig[2] == 0x4E && sig[3] == 0x47 &&
      sig[4] == 0x0D && sig[5] == 0x0A && sig[6] == 0x1A && sig[7] == 0x0A) return "png";
  if (n >= 4) {
    const bool classic_tiff =
        (sig[0] == 0x49 && sig[1] == 0x49 && sig[2] == 0x2A && sig[3] == 0x00) ||
        (sig[0] == 0x4D && sig[1] == 0x4D && sig[2] == 0x00 && sig[3] == 0x2A);
    const bool big_tiff =
        (sig[0] == 0x49 && sig[1] == 0x49 && sig[2] == 0x2B && sig[3] == 0x00) ||
        (sig[0] == 0x4D && sig[1] == 0x4D && sig[2] == 0x00 && sig[3] == 0x2B);
    if (classic_tiff || big_tiff) return "tiff";
  }
  if (n >= 4 && sig[0] == 0x49 && sig[1] == 0x49 && sig[2] == 0xBC && sig[3] == 0x01) return "jxr";
  if ((n >= 2 && sig[0] == 0xFF && sig[1] == 0x0A) ||
      (n >= 12 && sig[0] == 0x00 && sig[1] == 0x00 && sig[2] == 0x00 && sig[3] == 0x0C &&
       sig[4] == 0x4A && sig[5] == 0x58 && sig[6] == 0x4C && sig[7] == 0x20)) return "jxl";
  if (const auto brands = parse_ftyp_brands(sig, n); brands.valid) {
    if (brands.has_heif && !brands.has_avif) return "heif";
    if (brands.has_avif && !brands.has_heif) return "avif";
    if (brands.has_heif && brands.has_avif) {
      if (brands.major_is_avif) return "avif";
      return "heif";
    }
    if (brands.has_generic) return "heif";
    // Unknown ftyp brand (e.g. MP4/MOV/CR3): fall back to extension instead of forcing HEIF.
  }
  return {};
}

std::string sniff_input_format(const std::filesystem::path& path) {
  std::ifstream probe(path, std::ios::binary);
  uint8_t sig[256]{};
  const size_t n = probe ? static_cast<size_t>(probe.read(reinterpret_cast<char*>(sig), sizeof(sig)).gcount()) : 0;
  auto fmt = sniff_input_header(sig, n);
  // Panasonic HSP uses a classic TIFF header with Compression=51176.
  if (fmt == "tiff" && is_panasonic_hsp_file(path)) return "hsp";
  if (!fmt.empty()) return fmt;
  const std::string ext = extension_lower(path);
  if (ext == ".hsp") return "hsp";
  if (ext == ".avif") return "avif";
  if (ext == ".hif" || ext == ".heic" || ext == ".heif") return "heif";
  if (ext == ".jxl") return "jxl";
  if (ext == ".jxr" || ext == ".wdp" || ext == ".hdp") return "jxr";
  if (ext == ".png") return "png";
  if (ext == ".tif" || ext == ".tiff") return "tiff";
  if (ext == ".jpg" || ext == ".jpeg" || ext == ".jpe" || ext == ".jfif") return "jpeg";
  return ext;
}

DecodedImage decode_input_uncached(const std::filesystem::path& path,
                                   const ProgressCallback& progress,
                                   std::atomic_bool* cancel, DecodeOptions options, bool base_only,
                                   ThumbnailTarget thumbnail) {
  const auto decode_start = Clock::now();
  const std::string fmt = sniff_input_format(path);
  const bool fp32 = options.working == WorkingFormat::linear_fp32;
  const auto require_auto_color = [&] {
    if (options.color != InputColor{}) throw hdrbridge::UnsupportedInterpretation("Custom decoding is unavailable for this input");
  };
  if (has_avif_tmap(path, fmt)) {
    require_auto_color();
    report(progress, 6, "Parsing AVIF base/gain-map/tmap item graph and ISO metadata");
    auto reconstructed = gainmap::reconstruct_adobe_tmap_avif(path, cancel, base_only, thumbnail);
    DecodedImage decoded;
    decoded.info = std::move(reconstructed.info);
    decoded.rgb = std::move(reconstructed.rec2020_pq_rgb);
    if (fp32) {
      const auto& lut = pq_nits_lut();
      decoded.linear.resize(decoded.rgb.size());
      parallel_pixel_blocks(decoded.rgb.size(), [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i) decoded.linear[i] = static_cast<float>(lut[decoded.rgb[i]]);
      });
      std::vector<uint16_t>().swap(decoded.rgb);
    }
    decoded.exif = std::move(reconstructed.exif);
    decoded.xmp = std::move(reconstructed.xmp);
    decoded.timings.decode_ms = reconstructed.decode_ms;
    decoded.timings.gain_map_ms = reconstructed.reconstruction_ms;
    decoded.timings.orientation_ms = reconstructed.orientation_ms;
    decoded.gain_map_formula_checked = reconstructed.independent_formula_checked;
    decoded.gain_map_formula_max_error = reconstructed.independent_formula_max_error;
    report(progress, 42, "Adobe tmap gain-map reconstructed to canonical high-precision HDR master");
    return decoded;
  }
  if (fmt == "tiff" && tiff_has_gain_map_subifd(path)) {
    require_auto_color();
    report(progress, 6, "Parsing TIFF base/gain-map SubIFD and ISO metadata");
    auto reconstructed = gainmap::reconstruct_adobe_gainmap_tiff(path, cancel, fp32, base_only);
    DecodedImage decoded;
    decoded.info = std::move(reconstructed.info);
    decoded.rgb = std::move(reconstructed.rec2020_pq_rgb);
    decoded.linear = std::move(reconstructed.linear);
    decoded.exif = std::move(reconstructed.exif);
    decoded.xmp = std::move(reconstructed.xmp);
    decoded.timings.decode_ms = reconstructed.decode_ms;
    decoded.timings.gain_map_ms = reconstructed.reconstruction_ms;
    decoded.timings.orientation_ms = reconstructed.orientation_ms;
    report(progress, 42, "Adobe TIFF gain map reconstructed to canonical high-precision HDR master");
    return decoded;
  }
  if (fmt == "heif" || fmt == "avif") {
    const auto gainmap = gainmap::probe_heif_gainmap(path);
    if (gainmap.detected) {
      require_auto_color();
      report(progress, 6, gainmap.is_apple
          ? "Parsing Apple HEIC base/auxiliary/tmap item graph and metadata"
          : "Parsing HEIF/HEIC base/gain-map/tmap item graph and ISO metadata");
      auto reconstructed = gainmap::reconstruct_heif_gainmap(path, cancel, fp32, false, base_only, thumbnail);
      DecodedImage decoded;
      decoded.info = std::move(reconstructed.info);
      decoded.rgb = std::move(reconstructed.rec2020_pq_rgb);
      decoded.linear = std::move(reconstructed.linear);
      decoded.exif = std::move(reconstructed.exif);
      decoded.xmp = std::move(reconstructed.xmp);
      decoded.timings.decode_ms = reconstructed.decode_ms;
      decoded.timings.base_decode_ms = reconstructed.base_decode_ms;
      decoded.timings.gain_map_decode_ms = reconstructed.gain_map_decode_ms;
      decoded.timings.gain_map_upsample_ms = reconstructed.gain_map_upsample_ms;
      decoded.timings.gain_apply_ms = reconstructed.gain_apply_ms;
      decoded.timings.gain_map_color_conversion_ms = reconstructed.color_conversion_ms;
      decoded.timings.color_conversion_ms = reconstructed.color_conversion_ms;
      decoded.timings.gain_map_ms = reconstructed.reconstruction_ms;
      decoded.timings.orientation_ms = reconstructed.orientation_ms;
      report(progress, 42, gainmap.is_apple
          ? "Apple HEIC gain map reconstructed to canonical high-precision HDR master"
          : "ISO tmap HEIF/HEIC gain map reconstructed to canonical high-precision HDR master");
      return decoded;
    }
    return decode_direct_hdr(path, progress, cancel, options, thumbnail);
  }
  if (fmt == "hsp") {
    return decode_hsp_input(path, progress, cancel, options);
  }
  report(progress, 8, "Inspecting input image");
  check_cancel(cancel);
  DecodedImage decoded;
  if (fmt == "jxl" && gainmap::is_iso_gainmap_jxl(path)) {
    require_auto_color();
    report(progress, 6, "Parsing JPEG XL jhgm base, gain-map codestream, and ISO metadata");
    auto reconstructed = gainmap::reconstruct_iso_gainmap_jxl(path, cancel, fp32, base_only);
    decoded.info = std::move(reconstructed.info);
    decoded.rgb = std::move(reconstructed.rec2020_pq_rgb);
    decoded.linear = std::move(reconstructed.linear);
    decoded.exif = std::move(reconstructed.exif);
    decoded.xmp = std::move(reconstructed.xmp);
    decoded.timings.decode_ms = reconstructed.decode_ms;
    decoded.timings.gain_map_ms = reconstructed.reconstruction_ms;
    report(progress, 42, "JPEG XL jhgm reconstructed to canonical high-precision HDR master");
    return decoded;
  }
  if (fmt == "jxl") decoded = decode_jxl_input(path, options);
#if defined(_WIN32) || defined(__ANDROID__)
  else if (fmt == "exr") decoded = read_exr(path, options, cancel);
  else if (is_raster_input(fmt)) decoded = decode_raster_input(path, fmt, options);
#endif
  else if (fmt == "jxr") decoded = decode_jxr_input(path, options);
  else if (fmt == "png") decoded = decode_png_input(path, options, thumbnail);
  else if (fmt == "tiff") decoded = decode_tiff_input(path, options);
  else if (fmt == "jpeg") decoded = gainmap::decode_jpeg_asset(path, progress, cancel, options, base_only);
  else throw std::runtime_error("unsupported input format: " + fmt);
  check_cancel(cancel);
  if (decoded.timings.decode_ms == 0.0) decoded.timings.decode_ms = elapsed_ms(decode_start);
  const auto orientation_start = Clock::now();
  if (decoded.has_pixels() && decoded.info.original_orientation != 1 &&
      !decoded.info.orientation_normalized) {
    const uint32_t source_width = decoded.info.width;
    const uint32_t source_height = decoded.info.height;
    const auto transformed = !decoded.linear.empty()
        ? orientation::normalize_rgb_float(decoded.linear, source_width, source_height, decoded.info.original_orientation)
        : orientation::normalize_rgb16(
        decoded.rgb, decoded.info.width, decoded.info.height,
        decoded.info.original_orientation);
    if (!decoded.alpha.empty()) {
      orientation::normalize_plane16(decoded.alpha, source_width, source_height,
                                     decoded.info.original_orientation);
    }
    decoded.info.width = transformed.width;
    decoded.info.height = transformed.height;
  }
  orientation::set_exif_orientation_to_one(decoded.exif);
  orientation::set_xmp_orientation_to_one(decoded.xmp);
  decoded.info.orientation_normalized = true;
  decoded.timings.orientation_ms += elapsed_ms(orientation_start);
  report(progress, 42, decoded.info.asset_kind == "direct-hdr" ||
                       decoded.info.asset_kind == "gain-map-hdr"
      ? "Canonical high-precision HDR master ready"
#if defined(_WIN32) || defined(__ANDROID__)
      : !decoded.rgb.empty() ? "SDR decoded to canonical Rec.2020/PQ (203-nit reference white)"
#endif
      : "Source decoded; no HDR representation found");
  return decoded;
}

SourceInfo inspect_any(const std::filesystem::path& path, WorkingFormat working) {
  const std::string fmt = sniff_input_format(path);
  if (has_avif_tmap(path, fmt)) {
    return gainmap::inspect_adobe_tmap_avif(path);
  }
  if (fmt == "heif" || fmt == "avif") {
    return inspect_heif_input(path);
  }
  if (fmt == "hsp") {
    return inspect_hsp_input(path);
  }
  if (fmt == "tiff") {
    auto info = inspect_tiff_metadata(path);
    if (info.gain_map_present) return gainmap::inspect_adobe_gainmap_tiff(path);
    if (info.original_orientation >= 5) std::swap(info.width, info.height);
    return info;
  }
  if (fmt == "jxl" && gainmap::is_iso_gainmap_jxl(path)) {
    return gainmap::inspect_iso_gainmap_jxl(path);
  }
#if defined(_WIN32) || defined(__ANDROID__)
  if (fmt == "exr") return read_exr(path, {}, nullptr, true).info;
#endif
  if (fmt == "jxl" || fmt == "jxr" || fmt == "png"
#if defined(_WIN32) || defined(__ANDROID__)
      || is_raster_input(fmt)
#endif
  ) {
    TimingDiagnostics timings;
    return decode_input(path, {}, nullptr, timings, {{}, working})->info;
  }
  if (fmt == "jpeg") {
    return gainmap::inspect_jpeg_asset(path);
  }
  throw std::runtime_error("unsupported input format: " + fmt);
}

}  // namespace hdrbridge::detail
