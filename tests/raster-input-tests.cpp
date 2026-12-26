#include "test-directory.h"
#include "hdrbridge_core.h"
#include "hdr_preview_tiles.h"

#include <lcms2.h>
#include <png.h>
#include <tiffio.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

enum class Signal { untagged, gamma, icc, gray_icc, cicp_over_icc, narrow_cicp, limited_hlg, invalid_cicp_matrix };

void write_sdr_png(const std::filesystem::path& path, Signal signal) {
  std::vector<uint8_t> icc;
  const bool gray = signal == Signal::gray_icc;
  if (gray || signal == Signal::icc || signal == Signal::cicp_over_icc) {
    const cmsCIExyY white{.3127, .3290, 1.0};
    const cmsCIExyYTRIPLE primaries{{.6400, .3300, 1.0}, {.3000, .6000, 1.0}, {.1500, .0600, 1.0}};
    cmsToneCurve* linear = cmsBuildGamma(nullptr, 1.0);
    cmsToneCurve* curves[]{linear, linear, linear};
    cmsHPROFILE profile = gray ? cmsCreateGrayProfile(cmsD50_xyY(), linear) : cmsCreateRGBProfile(&white, &primaries, curves);
    cmsFreeToneCurve(linear);
    cmsUInt32Number size = 0;
    cmsSaveProfileToMem(profile, nullptr, &size);
    icc.resize(size);
    cmsSaveProfileToMem(profile, icc.data(), &size);
    cmsCloseProfile(profile);
  }
  FILE* file = nullptr;
  if (_wfopen_s(&file, path.c_str(), L"wb") != 0 || !file) {
    throw std::runtime_error("cannot create temporary SDR PNG");
  }
  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  png_infop info = png ? png_create_info_struct(png) : nullptr;
  if (!png || !info) {
    if (png) png_destroy_write_struct(&png, nullptr);
    std::fclose(file);
    throw std::runtime_error("cannot create PNG writer");
  }
#pragma warning(push)
#pragma warning(disable : 4611)
  if (setjmp(png_jmpbuf(png))) {
    png_destroy_write_struct(&png, &info);
    std::fclose(file);
    throw std::runtime_error("cannot write temporary SDR PNG");
  }
#pragma warning(pop)
  png_init_io(png, file);
  png_set_IHDR(png, info, 3, 1, 8, gray ? PNG_COLOR_TYPE_GRAY_ALPHA : PNG_COLOR_TYPE_RGBA,
               PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
               PNG_FILTER_TYPE_DEFAULT);
  if (signal == Signal::gamma) {
    png_set_gAMA(png, info, 1.0);
    png_set_cHRM(png, info, .3127, .3290, .68, .32, .265, .69, .15, .06);
  }
  if (!icc.empty()) png_set_iCCP(png, info, "Linear", PNG_COMPRESSION_TYPE_BASE,
                                icc.data(), static_cast<png_uint_32>(icc.size()));
  png_write_info(png, info);
  if (signal == Signal::limited_hlg) {
    const png_byte cicp[]{9, 18, 0, 0};
    png_write_chunk(png, reinterpret_cast<png_const_bytep>("cICP"), cicp, sizeof(cicp));
  }
  if (signal == Signal::cicp_over_icc || signal == Signal::narrow_cicp ||
      signal == Signal::invalid_cicp_matrix) {
    const png_byte cicp[]{1, 13,
                          static_cast<png_byte>(signal == Signal::invalid_cicp_matrix ? 1 : 0),
                          static_cast<png_byte>(signal == Signal::narrow_cicp ? 0 : 1)};
    png_write_chunk(png, reinterpret_cast<png_const_bytep>("cICP"), cicp, sizeof(cicp));
  }
  const png_byte white = signal == Signal::narrow_cicp ? 235 : 255;
  png_byte pixels[]{128, 128, 128, 128, white, white, white, 255, 128, 0, 0, 255};
  png_bytep rows[]{pixels};
  png_write_image(png, rows);
  png_write_end(png, info);
  png_destroy_write_struct(&png, &info);
  std::fclose(file);
}

void write_linear_tiff(const std::filesystem::path& path) {
  TIFF* tiff = TIFFOpenW(path.c_str(), "w");
  if (!tiff) throw std::runtime_error("cannot write linear TIFF fixture");
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, 2);
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, 1);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 3);
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 16);
  TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_IEEEFP);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  uint16_t samples[]{0x3800, 0x3800, 0x3800, 0x3c00, 0x3c00, 0x3c00};
  const auto written = TIFFWriteScanline(tiff, samples, 0, 0);
  TIFFClose(tiff);
  if (written < 0) throw std::runtime_error("cannot write linear TIFF samples");
}

void write_miniswhite_assoc_alpha_tiff(const std::filesystem::path& path) {
  TIFF* tiff = TIFFOpenW(path.c_str(), "w");
  if (!tiff) throw std::runtime_error("cannot write MinIsWhite TIFF fixture");
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, 2);
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, 1);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISWHITE);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 2);
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  uint16_t extra[]{EXTRASAMPLE_ASSOCALPHA};
  TIFFSetField(tiff, TIFFTAG_EXTRASAMPLES, 1, extra);
  // Pixel 0: fully transparent (alpha=0). Pixel 1: opaque white (MinIsWhite value=0, alpha=255).
  uint8_t samples[]{0, 0, 0, 255};
  const auto written = TIFFWriteScanline(tiff, samples, 0, 0);
  TIFFClose(tiff);
  if (written < 0) throw std::runtime_error("cannot write MinIsWhite TIFF samples");
}

void write_tiled_cmyk_tiff(const std::filesystem::path& path) {
  cmsHPROFILE profile = cmsCreateProfilePlaceholder(nullptr);
  if (!profile) throw std::runtime_error("cannot create CMYK ICC profile");
  cmsSetProfileVersion(profile, 4.3);
  cmsSetDeviceClass(profile, cmsSigOutputClass);
  cmsSetColorSpace(profile, cmsSigCmykData);
  cmsSetPCS(profile, cmsSigXYZData);
  const cmsCIEXYZ d50{0.9642, 1.0, 0.8249};
  cmsWriteTag(profile, cmsSigMediaWhitePointTag, &d50);
  cmsPipeline* lut = cmsPipelineAlloc(nullptr, 4, 3);
  const cmsUInt32Number grid[]{2, 2, 2, 2};
  std::vector<cmsUInt16Number> table(16u * 3u, 0u);
  for (size_t idx = 0; idx < 16u; ++idx) {
    const double c = (idx & 8u) ? 1.0 : 0.0;
    const double m = (idx & 4u) ? 1.0 : 0.0;
    const double y = (idx & 2u) ? 1.0 : 0.0;
    const double k = (idx & 1u) ? 1.0 : 0.0;
    const double v = std::max(0.0, (1.0 - (c + m + y) / 3.0) * (1.0 - k));
    // ICC PCS XYZ encoding: 0x8000 = 1.0 (u1Fixed15).
    table[idx * 3u + 0u] = static_cast<cmsUInt16Number>(std::lround(d50.X * v * 32768.0));
    table[idx * 3u + 1u] = static_cast<cmsUInt16Number>(std::lround(d50.Y * v * 32768.0));
    table[idx * 3u + 2u] = static_cast<cmsUInt16Number>(std::lround(d50.Z * v * 32768.0));
  }
  cmsStage* clut = cmsStageAllocCLut16bitGranular(nullptr, grid, 4, 3, table.data());
  cmsPipelineInsertStage(lut, cmsAT_END, cmsStageAllocToneCurves(nullptr, 4, nullptr));
  cmsPipelineInsertStage(lut, cmsAT_END, clut);
  cmsPipelineInsertStage(lut, cmsAT_END, cmsStageAllocToneCurves(nullptr, 3, nullptr));
  cmsWriteTag(profile, cmsSigAToB0Tag, lut);
  cmsPipelineFree(lut);
  cmsUInt32Number icc_size = 0;
  if (!cmsSaveProfileToMem(profile, nullptr, &icc_size) || icc_size == 0) {
    cmsCloseProfile(profile);
    throw std::runtime_error("cannot size CMYK ICC profile");
  }
  std::vector<uint8_t> icc(icc_size);
  if (!cmsSaveProfileToMem(profile, icc.data(), &icc_size)) {
    cmsCloseProfile(profile);
    throw std::runtime_error("cannot serialize CMYK ICC profile");
  }
  cmsCloseProfile(profile);

  TIFF* tiff = TIFFOpenW(path.c_str(), "w");
  if (!tiff) throw std::runtime_error("cannot write tiled CMYK TIFF fixture");
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, 16);
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, 16);
  TIFFSetField(tiff, TIFFTAG_TILEWIDTH, 16);
  TIFFSetField(tiff, TIFFTAG_TILELENGTH, 16);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_SEPARATED);
  TIFFSetField(tiff, TIFFTAG_INKSET, INKSET_CMYK);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 4);
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff, TIFFTAG_ICCPROFILE, static_cast<uint32_t>(icc.size()), icc.data());
  std::vector<uint8_t> tile(16u * 16u * 4u, 0u);  // 0% ink = paper white
  const auto written = TIFFWriteEncodedTile(tiff, 0, tile.data(), static_cast<tmsize_t>(tile.size()));
  TIFFClose(tiff);
  if (written < 0) throw std::runtime_error("cannot write tiled CMYK TIFF data");
}

double nits(const hdrbridge::PreviewImage& preview, size_t pixel) {
  return hdrbridge::preview::detail::half_to_float_lut()[preview.rgba_fp16[pixel * 4u]] * 80.0;
}

}  // namespace

int main() {
  try {
    const UniqueTempDir temp("hdrbridge-raster");
    unsigned index = 0;
    const auto path_for = [&](const std::string& extension) {
      return temp.path / (std::to_string(++index) + extension);
    };
    const auto write = [&](const char* ext, const std::vector<uint8_t>& bytes) {
      const auto path = path_for(ext);
      std::ofstream file(path, std::ios::binary);
      file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
      file.close();
      if (!file) throw std::runtime_error("Cannot write raster fixture");
      return path;
    };
    const auto reject = [](const std::filesystem::path& path) {
      try {
        (void)hdrbridge::decode_preview(path);
      } catch (const std::runtime_error&) {
        return;
      }
      throw std::runtime_error("Accepted malformed " + path.filename().string());
    };
    const auto check_pair = [&](const char* ext, const std::vector<uint8_t>& bytes,
                                const std::string& format, bool alpha) {
      const auto path = write(ext, bytes);
      const auto info = hdrbridge::inspect(path);
      const auto preview = hdrbridge::decode_preview(path);
      const auto& rgba = preview.rgba_fp16;
      if (info.format != format || info.width != 2 || info.height != 1 || info.has_alpha != alpha ||
          !preview.is_sdr || preview.width != 2 || preview.height != 1 || rgba.size() != 8 ||
          rgba[3] != 0x3c00 || rgba[7] != (alpha ? 0 : 0x3c00))
        throw std::runtime_error(format + " canvas or alpha mismatch");
      const auto& lut = hdrbridge::preview::detail::half_to_float_lut();
      for (size_t c = 0; c < 3; ++c) {
        if (!(std::abs(lut[rgba[c]] * 80.0 - 203.0) < .2) ||
            (!alpha && !(std::abs(lut[rgba[4 + c]] * 80.0) < .01)))
          throw std::runtime_error(format + " first frame RGB mismatch");
      }
    };

    // JXL swaps white and black. GIF and WebP replace white and transparency with red.
    const std::vector<uint8_t> jxl{
        255, 10, 0, 112, 65, 19, 0, 136, 9, 8, 0, 1, 0, 52, 0, 75,
        24, 139, 21, 194, 73, 97, 94, 32, 0, 128, 120, 238, 8, 0, 5, 0,
        52, 0, 75, 24, 139, 21, 194, 65, 224, 5, 2, 0, 0, 224, 1,
    };
    const std::vector<uint8_t> gif{
        71, 73, 70, 56, 57, 97, 2, 0, 1, 0, 129, 0, 0, 0, 0, 0,
        255, 255, 255, 0, 0, 0, 0, 0, 0, 33, 249, 4, 1, 10, 0, 0,
        0, 44, 0, 0, 0, 0, 2, 0, 1, 0, 0, 8, 5, 0, 3, 0,
        8, 8, 0, 33, 249, 4, 1, 10, 0, 1, 0, 44, 0, 0, 0, 0,
        2, 0, 1, 0, 129, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 8, 5, 0, 1, 0, 8, 8, 0, 59,
    };
    const std::vector<uint8_t> webp{
        82, 73, 70, 70, 134, 0, 0, 0, 87, 69, 66, 80, 86, 80, 56, 88,
        10, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 0, 0, 65, 78,
        73, 77, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 65, 78, 77, 70,
        42, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        100, 0, 0, 2, 86, 80, 56, 76, 17, 0, 0, 0, 47, 0, 0, 0,
        0, 7, 208, 255, 254, 247, 191, 255, 129, 136, 232, 127, 0, 0, 65, 78,
        77, 70, 40, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0,
        0, 0, 100, 0, 0, 0, 86, 80, 56, 76, 15, 0, 0, 0, 47, 1,
        0, 0, 0, 7, 16, 253, 143, 254, 7, 34, 162, 255, 1, 0,
    };
    const std::vector<uint8_t> bmp{
        66, 77, 62, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0,
        0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 1, 0, 32, 0, 0, 0,
        0, 0, 8, 0, 0, 0, 196, 14, 0, 0, 196, 14, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 255, 255, 255, 255, 0, 0, 0, 0,
    };
    check_pair(".jxl", jxl, "JPEG XL", false);
    check_pair(".gif", gif, "GIF", true);
    check_pair(".webp", webp, "WebP", true);
    check_pair(".bmp", bmp, "BMP", false);
    reject(write(".gif", {gif.begin(), gif.begin() + 43}));
    reject(write(".webp", {webp.begin(), webp.begin() + 76}));
    reject(write(".bmp", {bmp.begin(), bmp.end() - 1}));

    // The fourth byte is reserved in BI_RGB and alpha with an explicit mask.
    auto masked = bmp;
    masked.insert(masked.begin() + 54, {0,0,255,0, 0,255,0,0, 255,0,0,0, 0,0,0,255});
    masked[2] = 78;
    masked[10] = 70;
    masked[14] = 56;
    masked[30] = 3;
    check_pair(".bmp", masked, "BMP", true);
    masked[69] = 0;
    masked[68] = 255;
    reject(write(".bmp", masked));

    auto indexed = bmp;
    indexed[2] = 66;
    indexed[10] = 62;
    indexed[34] = 4;
    indexed[46] = 2;
    indexed[57] = 0;
    std::swap_ranges(indexed.begin() + 54, indexed.begin() + 58, indexed.begin() + 58);
    indexed.resize(66);
    for (uint8_t bits : std::array<uint8_t, 3>{1, 4, 8}) {
      indexed[28] = bits;
      indexed[62] = static_cast<uint8_t>(1u << (8 - bits));
      check_pair(".bmp", indexed, "BMP", false);
      indexed[46] = 1;
      reject(write(".bmp", indexed));
      indexed[46] = 2;
    }

    constexpr std::array signals{Signal::untagged, Signal::gamma, Signal::icc,
                                 Signal::cicp_over_icc, Signal::narrow_cicp};
    for (const auto signal : signals) {
      const auto path = path_for(".png");
      write_sdr_png(path, signal);
      const auto preview = hdrbridge::decode_preview(path, 3);
      const auto& info = preview.info;
      if (!preview.is_sdr || info.asset_kind != "non-HDR" || info.bit_depth != 8 ||
          info.pixel_format != "8-bit RGBA" || info.width != 3 || info.height != 1) {
        throw std::runtime_error("SDR PNG was not classified as non-HDR RGBA8");
      }
      const double encoded = signal == Signal::narrow_cicp ? (128.0 - 16.0) / 219.0 : 128.0 / 255.0;
      const bool linear = signal == Signal::gamma || signal == Signal::icc;
      const double expected = 203.0 * (linear ? encoded : std::pow((encoded + .055) / 1.055, 2.4));
      const double alpha = hdrbridge::preview::detail::half_to_float_lut()[preview.rgba_fp16[3]];
      if (std::abs(nits(preview, 0) - expected) > .2 || std::abs(nits(preview, 1) - 203.0) > .2 ||
          std::abs(alpha - 128.0 / 255.0) > .001) {
        throw std::runtime_error("SDR PNG transfer, narrow range or alpha mismatch");
      }
      if (signal == Signal::gamma && std::abs(nits(preview, 2) - 1.22494 * expected) > .2) {
        throw std::runtime_error("PNG cHRM primaries must be applied independently of gAMA");
      }
      if (signal == Signal::cicp_over_icc &&
          (!info.color_signaling_conflict || info.transfer != 13 || info.signal_warning.empty())) {
        throw std::runtime_error("PNG cICP must override linear ICC without suppressing the conflict");
      }
      if (signal == Signal::icc && info.transfer != 8) {
        throw std::runtime_error("linear matrix/TRC ICC profile must be identified as transfer 8 (Linear)");
      }
    }
    {
      const auto alpha_png = path_for(".png");
      write_sdr_png(alpha_png, Signal::untagged);
      const auto resized = hdrbridge::decode_preview(alpha_png, 2);
      const double a0 = hdrbridge::preview::detail::half_to_float_lut()[resized.rgba_fp16[3]];
      if (resized.width != 2 || a0 >= 0.99 || a0 <= 0.1) {
        throw std::runtime_error("resized preview must preserve straight alpha instead of flattening to 1.0");
      }
    }
    {
      const auto mw_tiff = path_for(".tif");
      write_miniswhite_assoc_alpha_tiff(mw_tiff);
      const auto mw_preview = hdrbridge::decode_preview(mw_tiff, 2);
      const double a0 = hdrbridge::preview::detail::half_to_float_lut()[mw_preview.rgba_fp16[3]];
      if (nits(mw_preview, 0) > 0.1 || a0 > 0.001 || std::abs(nits(mw_preview, 1) - 203.0) > 1.0) {
        throw std::runtime_error("MinIsWhite + AssocAlpha transparent pixel must not invert to white");
      }
    }
    {
      const auto path = path_for(".png");
      write_sdr_png(path, Signal::gray_icc);
      using namespace hdrbridge;
      const auto cg = decode_preview(path, 3, {}, nullptr, {{InputGamut::dci_p3, InputTransfer::automatic}});
      const auto tc = decode_preview(path, 3, {}, nullptr, {{InputGamut::automatic, InputTransfer::linear80}});
      if (std::abs(nits(cg, 1) - 203 * 128.0 / 255) > .2 || std::abs(nits(tc, 1) - 80 * 128.0 / 255) > .2)
        throw std::runtime_error("Gray ICC partial override changed the wrong transfer");
    }
    {
      const auto cmyk_tiff = path_for(".tif");
      write_tiled_cmyk_tiff(cmyk_tiff);
      try {
        hdrbridge::inspect(cmyk_tiff, {{hdrbridge::InputGamut::rec2020}});
        throw std::runtime_error("CMYK accepted manual interpretation");
      } catch (const hdrbridge::UnsupportedInterpretation&) {}
      const auto cmyk_preview = hdrbridge::decode_preview(cmyk_tiff, 16);
      if (!cmyk_preview.is_sdr || cmyk_preview.info.color_model != "CMYK" ||
          cmyk_preview.width != 16 || cmyk_preview.height != 16) {
        throw std::runtime_error("tiled CMYK TIFF failed to decode cleanly");
      }
    }
    {
      const auto path = path_for(".png");
      write_sdr_png(path, Signal::limited_hlg);
      const auto p = hdrbridge::decode_preview(path, 3);
      if (p.is_sdr || p.info.transfer != 18 || nits(p, 1) <= 1500.0)
        throw std::runtime_error("limited-range HLG superwhite clipped before conversion");
    }
    const auto bad_cicp = path_for(".png");
    write_sdr_png(bad_cicp, Signal::invalid_cicp_matrix);
    reject(bad_cicp);
    const auto tiff = path_for(".tif");
    write_linear_tiff(tiff);
    const auto preview = hdrbridge::decode_preview(tiff, 2);
    if (!preview.is_sdr || preview.info.transfer != 8 ||
        std::abs(nits(preview, 0) - 101.5) > .2 || std::abs(nits(preview, 1) - 203.0) > .2) {
      throw std::runtime_error("untagged FP16 TIFF must be interpreted as linear light");
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
