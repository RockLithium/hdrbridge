#include "test-directory.h"
#include "hdrbridge_core.h"
#include "codecs/exr.h"
#include "color/gainmap_base.h"
#include "color/pq.h"
#include "canonical/input.h"
#include <OpenEXR/ImfOutputFile.h>
#include <OpenEXR/ImfFrameBuffer.h>
#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfHeader.h>
#include "../core/src/codecs/gainmap/raster.h"
#include "png-fixture.h"
#include <tiffio.h>
#include <jpeglib.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#define NOMINMAX
#include <windows.h>

namespace {
constexpr unsigned width = 64, height = 48;
void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}
void fixture(const std::filesystem::path& path, bool rotated = false, bool with_xmp = false, bool saturated = false) {
  PngFixture options;
  if (rotated) options.exif = rotated_exif;
  options.xmp = with_xmp;
  // Rec.2020 PQ16 patches spanning P3 red, gamut boundaries and neutrals.
  static constexpr unsigned patches[25][3] = {
      {45949, 30897, 22284}, {47255, 28302, 0}, {48337, 33071, 24175}, {48698, 31782, 0}, {49271, 0, 0},
      {41403, 48672, 32461}, {37905, 48843, 22679}, {31635, 48451, 27926}, {29910, 48102, 27150}, {0, 49271, 0},
      {27965, 20307, 48484}, {28544, 20803, 49153}, {28224, 20529, 48784}, {22799, 31135, 49011}, {0, 0, 49271},
      {49271, 49271, 49271}, {49271, 49271, 49271}, {49271, 49271, 49271}, {49271, 49271, 49271}, {49271, 49271, 49271},
      {37234, 37234, 37234}, {37234, 37234, 37234}, {37234, 37234, 37234}, {37234, 37234, 37234}, {37234, 37234, 37234}};
  write_png16(path, width, height, [=](unsigned x, unsigned y, unsigned c) {
    return saturated ? patches[(y * 5 / height) * 5 + x * 5 / width][c]
                     : 36000u + x * 50u + y * 30u + c * 1800u;
  }, options);
}

double half(uint16_t bits) {
  const int sign = (bits & 0x8000) ? -1 : 1;
  const int exponent = (bits >> 10) & 31;
  const int fraction = bits & 1023;
  if (exponent == 31) return fraction ? NAN : sign * INFINITY;
  if (!exponent) return sign * std::ldexp(static_cast<double>(fraction), -24);
  return sign * std::ldexp(1.0 + fraction / 1024.0, exponent - 15);
}
void exr_alpha_roundtrip(const std::filesystem::path& dir) {
  using namespace hdrbridge;
  detail::DecodedImage image;
  image.info.width = 3;
  image.info.height = 1;
  image.linear = {203, -10, 1, 203, -10, 1, 203, -10, 1};
  image.alpha = {0, 0, 32768};
  image.additive_alpha = {false, true, false};
  ConversionOptions o;
  o.mode = "exr";
  o.exr_float = true;
  o.decode.working = WorkingFormat::linear_fp32;
  const auto src = dir / "associated.exr", dst = dir / "roundtrip.exr";
  detail::write_exr(src, image, o, nullptr);
  require(convert(src, dst, o).success, "EXR conversion");
  const auto result = detail::read_exr(dst, o.decode, nullptr);
  require(result.alpha == image.alpha && result.additive_alpha == image.additive_alpha,
          "EXR zero-alpha emission");
  for (size_t i = 0; i < image.linear.size(); ++i)
    require(std::abs(result.linear.at(i) - (i < 3 ? 0.f : image.linear[i])) < .0001f,
            "EXR signed associated color");

  namespace ex = OPENEXR_IMF_NAMESPACE;
  const auto edges = dir / "alpha-edges.exr";
  {
    float a[] = {-0.5f, 1e-7f, 8e-6f, 2.f};
    float rgb[] = {.25f, .25f, .25f, .25f};
    ex::Header header(4, 1);
    ex::FrameBuffer buffer;
    for (auto name : {"R", "G", "B", "A"}) {
      header.channels().insert(name, ex::Channel(ex::FLOAT));
      buffer.insert(name, ex::Slice::Make(ex::FLOAT, *name == 'A' ? a : rgb, header.dataWindow()));
    }
    auto utf = edges.u8string();
    ex::OutputFile file(reinterpret_cast<const char*>(utf.c_str()), header);
    file.setFrameBuffer(buffer);
    file.writePixels(1);
  }
  const auto edge = detail::read_exr(edges, o.decode, nullptr);
  require(edge.alpha == std::vector<uint16_t>{0, 0, 1, 65535} &&
          edge.additive_alpha == std::vector<bool>{true, true, false, false}, "EXR effective coverage");
  for (size_t i = 0; i < edge.alpha.size(); ++i) {
    double scale = edge.alpha[i] ? edge.alpha[i] / 65535. : 1.;
    require(std::abs(edge.linear.at(3 * i) * scale - 203 * .25) < .001, "EXR associated color at alpha limits");
  }
}

// Exercise every PQ code through the public decoder and the production FP16 path.
void precision_regression(const std::filesystem::path& path) {
  constexpr unsigned side = 256;
  auto code = [](unsigned i, unsigned c) { return (i * (c == 0 ? 1u : c == 1 ? 251u : 997u) + c * 12345u) & 65535u; };
  write_png16(path, side, side, [=](unsigned x, unsigned y, unsigned c) {
    return code(y * side + x, c);
  });
  const auto preview = hdrbridge::decode_preview(path, side);
  require(preview.width == side && preview.height == side && preview.rgba_fp16.size() == side * side * 4u,
          "precision preview dimensions");
  auto direct = [](unsigned value) {
    constexpr double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 32.0;
    constexpr double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 128.0, c3 = 2392.0 / 128.0;
    const double p = std::pow(value / 65535.0, 1.0 / m2);
    return std::pow(std::max(p - c1, 0.0) / std::max(c2 - c3 * p, 1e-12), 1.0 / m1) * 10000.0 / 80.0;
  };
  // Find the nearest representable half by numerical value, independently of
  // the production bit conversion. Ties round away from zero as it does.
  auto expected_half = [](float value) {
    const bool negative = std::signbit(value);
    const double magnitude = std::abs(static_cast<double>(value));
    unsigned lo = 0, hi = 0x7bff;
    while (lo < hi) {
      const unsigned mid = (lo + hi) / 2;
      if (half(static_cast<uint16_t>(mid)) < magnitude) lo = mid + 1;
      else hi = mid;
    }
    unsigned result = lo;
    if (lo && magnitude - half(static_cast<uint16_t>(lo - 1)) <
                  half(static_cast<uint16_t>(lo)) - magnitude) result = lo - 1;
    return static_cast<uint16_t>(result | (negative ? 0x8000u : 0u));
  };
  for (unsigned i = 0; i < side * side; ++i) {
    const double r = direct(code(i, 0)), g = direct(code(i, 1)), b = direct(code(i, 2));
    const double values[] = {
        1.660491002108434 * r - 0.5876411387885494 * g - 0.072849863319884786 * b,
        -0.12455047452159049 * r + 1.1328998971259601 * g - 0.0083494226043695097 * b,
        -0.018150763354905234 * r - 0.1005788980080074 * g + 1.1187296613629125 * b};
    for (unsigned c = 0; c < 3; ++c) {
      const auto expected = expected_half(static_cast<float>(std::clamp(values[c], -65504.0, 65504.0)));
      require(preview.rgba_fp16[i * 4u + c] == expected,
              "precision mismatch pixel " + std::to_string(i) + " channel " + std::to_string(c));
    }
    require(preview.rgba_fp16[i * 4u + 3u] == 0x3c00u, "precision alpha");
  }

  // Fully transparent highlights must remain black when the preview is resized.
  write_png16(path, 2, 2, [](unsigned, unsigned, unsigned c) {
    return c == 3 ? 0 : 65535;
  }, {.alpha = true});
  const auto transparent = hdrbridge::decode_preview(path, 1);
  require(transparent.width == 1 && transparent.height == 1 &&
          transparent.rgba_fp16.size() == 4 &&
          half(transparent.rgba_fp16[0]) == 0 && half(transparent.rgba_fp16[1]) == 0 &&
          half(transparent.rgba_fp16[2]) == 0 && transparent.rgba_fp16[3] == 0x0000u,
          "transparent resized preview must be black with zero straight alpha");
}
void compare_export(const std::filesystem::path& path, const std::string& format,
                    const hdrbridge::gainmap::GainMapRaster& expected) {
  if (format == "original") {
    std::ifstream input(path, std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
    require(bytes == expected.original_bytes, "original payload differs");
    return;
  }
  const size_t channels = expected.channels == 3 ? 3u : 1u;
  auto compare = [&](const uint16_t* row, uint32_t y) {
    for (uint32_t x = 0; x < expected.width; ++x)
      for (size_t c = 0; c < channels; ++c)
        require(row[x * channels + c] == expected.rgb16[(static_cast<size_t>(y) * expected.width + x) * 3u + c],
                format + " pixel mismatch");
  };
  if (format == "png") {
    FILE* file = nullptr; require(!_wfopen_s(&file, path.c_str(), L"rb") && file, "PNG open");
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    require(info != nullptr, "PNG reader allocation failed");
    std::vector<uint16_t> row(expected.width * channels);
    if (setjmp(png_jmpbuf(png))) {
      png_destroy_read_struct(&png, &info, nullptr);
      std::fclose(file);
      throw std::runtime_error("PNG read failed");
    }
    png_init_io(png, file); png_read_info(png, info);
    require(png_get_image_width(png, info) == expected.width && png_get_image_height(png, info) == expected.height &&
            png_get_bit_depth(png, info) == 16 && png_get_channels(png, info) == channels, "PNG header mismatch");
    png_set_swap(png); png_read_update_info(png, info);
    for (uint32_t y = 0; y < expected.height; ++y) {
      png_read_row(png, reinterpret_cast<png_bytep>(row.data()), nullptr); compare(row.data(), y);
    }
    png_read_end(png, info); png_destroy_read_struct(&png, &info, nullptr); std::fclose(file);
  } else if (format == "tiff") {
    TIFF* tif = TIFFOpenW(path.c_str(), "r"); require(tif != nullptr, "TIFF open");
    uint32_t tiff_width = 0, tiff_height = 0; uint16_t count = 0, bits = 0;
    TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &tiff_width); TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &tiff_height);
    TIFFGetField(tif, TIFFTAG_SAMPLESPERPIXEL, &count); TIFFGetField(tif, TIFFTAG_BITSPERSAMPLE, &bits);
    require(tiff_width == expected.width && tiff_height == expected.height && count == channels && bits == 16, "TIFF header mismatch");
    std::vector<uint16_t> row(tiff_width * channels);
    for (uint32_t y = 0; y < tiff_height; ++y) { require(TIFFReadScanline(tif, row.data(), y, 0) >= 0, "TIFF row failed"); compare(row.data(), y); }
    TIFFClose(tif);
  } else {
    FILE* file = nullptr; require(!_wfopen_s(&file, path.c_str(), L"rb") && file, "JPEG open");
    jpeg_decompress_struct jpeg{}; jpeg_error_mgr error{}; jpeg.err = jpeg_std_error(&error); jpeg_create_decompress(&jpeg);
    jpeg_stdio_src(&jpeg, file); require(jpeg_read_header(&jpeg, TRUE) == JPEG_HEADER_OK, "JPEG header failed");
    require(jpeg.image_width == expected.width && jpeg.image_height == expected.height && jpeg.num_components == channels && jpeg.data_precision == 8, "JPEG header mismatch");
    jpeg.out_color_space = channels == 3 ? JCS_RGB : JCS_GRAYSCALE; jpeg_start_decompress(&jpeg);
    std::vector<uint8_t> row(expected.width * channels); double squared = 0; size_t samples = 0;
    while (jpeg.output_scanline < jpeg.output_height) {
      const size_t y = jpeg.output_scanline; JSAMPROW pointer = row.data(); jpeg_read_scanlines(&jpeg, &pointer, 1);
      for (uint32_t x = 0; x < expected.width; ++x) for (size_t c = 0; c < channels; ++c) {
        const double delta = row[x * channels + c] / 255.0 - expected.rgb16[(y * expected.width + x) * 3u + c] / 65535.0;
        squared += delta * delta; ++samples;
      }
    }
    jpeg_finish_decompress(&jpeg); jpeg_destroy_decompress(&jpeg); std::fclose(file);
    const double rmse = std::sqrt(squared / samples); std::cout << "extracted JPEG RMSE " << rmse << '\n';
    require(rmse < .03, "JPEG pixel mismatch");
  }
}
void compare_preview(const hdrbridge::PreviewImage& a, const hdrbridge::PreviewImage& b,
                     double limit, const std::string& label) {
  require(a.width == b.width && a.height == b.height && a.rgba_fp16.size() == b.rgba_fp16.size(), label + " dimensions");
  double sum = 0; size_t n = 0;
  for (size_t i = 0; i < a.rgba_fp16.size(); ++i) if (i % 4 != 3) {
    const double v = half(b.rgba_fp16[i]);
    require(std::isfinite(v), label + " nonfinite");
    const double d = half(a.rgba_fp16[i]) - v; sum += d*d; ++n;
  }
  const double rmse = std::sqrt(sum / n);
  std::cout << label << " preview RMSE " << rmse << '\n';
  if (rmse > limit) throw std::runtime_error(label + " preview RMSE " + std::to_string(rmse));
}
}
int main() {
  try {
    {
      using namespace hdrbridge::detail;
      const GainMapCurve low(109), mid(406);
      require(low.scale({100, 50, 0}) == 1 && low.scale({0, 0, 0}) == 1,
              "preserve SDR when the robust peak is below white");
      require(std::abs(mid.scale({203, 100, 0}) - 0.53125) < 1e-12,
              "adaptive SDR midtone scale");
      require(std::abs(mid.scale({406, 0, 0}) - 0.5) < 1e-12 &&
              mid.scale({812, 203, 10}) == 0.25, "map peak and brighter pixels to SDR white");
      uint16_t base[3]{};
      const std::array<double, 3> rgb{812, 406, 203};
      write_gainmap_base(rgb, mid.scale(rgb), base);
      require(base[0] == 65535 && base[1] > base[2] && base[1] < 49000,
              "super-white RGB shares a common scale");

      DecodedImage image;
      image.rgb = {65535, 0, 0};
      image.alpha = {0};
      require(GainMapSource(image, "rec2020").curve(1).scale({100, 0, 0}) == 1,
              "transparent highlights do not raise the SDR base peak");
      image.alpha[0] = 32768;
      const GainMapSource source(image, "rec2020");
      require(std::abs(source.curve(1, true).scale({203, 0, 0}) -
                       (1.0 + 0.0203 * 0.0203) / 2) < 1e-12, "fixed Reinhard white point");
      require(source.curve(1).scale(rgb) == GainMapCurve(5000).scale(rgb) &&
              source.rgb(0)[0] > 9999, "opacity affects the peak but leaves frame RGB straight");
    }
    const UniqueTempDir temp("hdrbridge-roundtrip");
    const auto& dir = temp.path;
    {
      const auto wide = dir / "wide.png";
      write_png16(wide, 4097, 129, [](unsigned x, unsigned y, unsigned c) {
        return 25000u + x * 5 + y * 10 + c * 2000;
      }, PngFixture{});
      hdrbridge::ConversionOptions grid;
      grid.mode = "heif-pq10";
      grid.output_representation = "gainmap";
      grid.heif_speed = 9;
      for (int scale : {1, 2}) {
        grid.gainmap_scale = scale;
        const auto out = dir / (scale == 1 ? "both-grids.heic" : "base-grid.heic");
        const auto result = hdrbridge::convert(wide, out, grid);
        const auto info = hdrbridge::inspect(out);
        require(result.verification.passed && info.is_grid && info.grid_columns > 1 &&
                info.width == 4097 && info.height == 129 && info.gain_map_width == 4096u / scale + 1 &&
                info.gain_map_height == 128u / scale + 1, "HEIC grid and gain map dimensions");
      }
      grid.output_representation = "direct";
      for (const auto* chroma : {"444", "422"}) {
        grid.chroma = chroma;
        const auto out = dir / (grid.chroma + ".hif");
        const auto result = hdrbridge::convert(wide, out, grid);
        require(result.verification.passed && hdrbridge::inspect(out).is_grid == (grid.chroma == "422"),
                "HEIF tiling follows chroma sampling");
      }
      const auto panorama = dir / "panorama.png";
      write_png16(panorama, 16385, 129, [](unsigned x, unsigned y, unsigned c) {
        return 25000u + x + y * 10 + c * 2000;
      }, PngFixture{});
      grid.output_representation = "gainmap";
      grid.chroma = "420";
      grid.gainmap_scale = 4;
      grid.bit_depth = grid.gainmap_bit_depth = 8;
      const auto reduced = hdrbridge::convert(panorama, dir / "panorama.heic", grid);
      require(reduced.verification.passed && reduced.verification.gain_map_width == 4097 &&
              reduced.verification.gain_map_height == 33, "reduced HEIC gain map beyond libavif scale limit");
      grid.bit_depth = grid.gainmap_bit_depth = 10;
      grid.chroma.clear();
      grid.heif_grid = false;
      for (const bool gain : {false, true}) {
        grid.output_representation = gain ? "gainmap" : "direct";
        const auto out = dir / (gain ? "single.heic" : "single.hif");
        const auto result = hdrbridge::convert(wide, out, grid);
        const auto info = hdrbridge::inspect(out);
        require(result.verification.passed && !info.is_grid && info.width == 4097 && info.height == 129,
                "HEIF without automatic tiling");
      }
    }
    exr_alpha_roundtrip(dir);
    precision_regression(dir / "precision.png");
    {
      const auto black = dir / "black.png";
      write_png16(black, width, height, [](unsigned, unsigned, unsigned) { return 0u; });
      hdrbridge::ConversionOptions o;
      o.mode = "jxl-pq16";
      o.lossless = false;
      o.image_quality = .95f;
      for (const char* gamut : {"rec2020", "p3"}) {
        o.output_gamut = gamut;
        const auto out = dir / ("black-" + o.output_gamut + ".jxl");
        hdrbridge::convert(black, out, o);
        const auto image = hdrbridge::detail::decode_input_uncached(out, {}, nullptr, {});
        const auto peak = std::max_element(image.rgb.begin(), image.rgb.end());
        require(peak != image.rgb.end() && hdrbridge::detail::inverse_pq(*peak / 65535.0) < 0.0001,
                "lossy PQ JPEG XL lifted black above 0.0001 nit");
      }
    }
    const auto src = dir / "source.png";
    fixture(src);
    require(hdrbridge::inspect(src).asset_kind == "direct-hdr", "HDR classification");
    const auto reference = hdrbridge::decode_preview(src, width);
    struct Case { const char* mode; const char* name; const char* transfer; const char* gamut; bool gain; int scale; double rmse; bool lossy = false; };
    const Case cases[]{
      {"png-pq16", "direct.png", "pq", "rec2020", false, 2, 0},
      {"png-pq16", "hlg.png", "hlg", "rec2020", false, 2, .01},
      {"jxl-pq16", "direct.jxl", "pq", "rec2020", false, 2, 0},
      {"jxl-pq16", "hlg.jxl", "hlg", "rec2020", false, 2, .01},
      {"jxl-pq16", "lossy-pq.jxl", "pq", "rec2020", false, 2, .06, true},
      {"jxl-pq16", "lossy-hlg.jxl", "hlg", "p3", false, 2, .06, true},
      {"jxl-pq16", "lossy-gain.jxl", "pq", "p3", true, 1, .08, true},
      {"tiff-pq16", "direct.tiff", "pq", "rec2020", false, 2, 0},
      {"avif-pq10", "direct.avif", "pq", "rec2020", false, 2, .06},
      {"jxr-scrgb-fp16", "direct.jxr", "pq", "rec2020", false, 2, 0},
      {"exr", "linear.exr", "pq", "acescg", false, 2, .002},
      {"ultrahdr", "gain.jpg", "pq", "rec2020", false, 2, .12},
      {"jxl-pq16", "gain-full.jxl", "pq", "rec2020", true, 1, .08},
      {"jxl-pq16", "gain-half.jxl", "pq", "p3", true, 2, .08},
      {"avif-pq10", "gain-full.avif", "pq", "rec2020", true, 1, .08},
      {"avif-pq10", "gain-half.avif", "pq", "p3", true, 2, .08},
    };
    for (const auto& c : cases) {
      hdrbridge::ConversionOptions options;
      options.mode = c.mode; options.output_transfer = c.transfer; options.output_gamut = c.gamut;
      if (c.lossy) options.lossless = false;
      options.output_representation = c.gain ? "gainmap" : "direct";
      options.multi_channel_gainmap = c.gain; options.gainmap_scale = c.scale; options.effort = 3;
      const auto path = dir / c.name;
      const auto result = hdrbridge::convert(src, path, options);
      require(result.success && result.verification.passed, std::string(c.name) + " verification");
      require(result.verification.width == width && result.verification.height == height, std::string(c.name) + " metadata dimensions");
      if (!c.gain && !c.lossy && (std::string(c.mode) == "png-pq16" ||
                      std::string(c.mode) == "jxl-pq16" ||
                      std::string(c.mode) == "tiff-pq16" ||
                      std::string(c.mode) == "jxr-scrgb-fp16"))
        require(result.verification.exact_roundtrip, std::string(c.name) + " full pixel roundtrip");
      if (c.gain) {
        if (path.extension() == ".jxl") {
          std::ifstream input(path, std::ios::binary);
          const std::string bytes((std::istreambuf_iterator<char>(input)), {});
          const auto box = bytes.rfind("jhgm");
          // RGB: version and flags, then two headrooms and five rationals per channel.
          constexpr size_t metadata_size = 5 + (2 + 3 * 5) * 8;
          require(box != std::string::npos && bytes.size() - box >= 14 + metadata_size &&
                  bytes[box + 5] == 0 && static_cast<uint8_t>(bytes[box + 6]) == metadata_size &&
                  (bytes[box + 11] & 0x08) == 0 &&
                  bytes.compare(box + 7 + metadata_size + 5, 2, "\xff\x0a") == 0,
                  "jhgm needs explicit denominators and a naked gain-map codestream");
        }
        const auto standalone = hdrbridge::verify(path, c.mode);
        require(standalone.passed && standalone.reconstruction_space.empty(),
                "standalone gain-map verification cannot measure source error");
        require(standalone.range_measured && result.verification.range_measured && standalone.max_value > 0 &&
                standalone.min_value == result.verification.min_value &&
                standalone.max_value == result.verification.max_value, "gain-map ranges differ");
        require(!result.verification.reconstruction_space.empty(), "missing reconstruction measurement");
        require(!hdrbridge::verify(path, c.mode, {"gainmap", 4}).passed, "wrong map scale accepted");
        require(result.verification.gain_map_width == (width + c.scale - 1) / c.scale &&
                result.verification.gain_map_height == (height + c.scale - 1) / c.scale &&
                result.verification.gain_map_channels == 3, std::string(c.name) + " gain map metadata");
      }
      if (c.gain && std::string(c.mode) == "avif-pq10") {
        const auto info = hdrbridge::inspect(path);
        const bool p3 = std::string(c.gamut) == "p3";
        require(info.base_color_space == (p3 ? "Display P3" : "BT.2020") &&
                info.base_transfer == "sRGB" && info.native_color_present &&
                info.native_primaries == (p3 ? 12 : 9) && info.native_transfer == 13 &&
                info.native_range_known && info.native_full_range,
                std::string(c.name) + " native AVIF base signal");
      }
      if (std::string(c.mode) == "ultrahdr") {
        require(hdrbridge::verify(path, c.mode, {"gainmap", 2}).passed &&
                !hdrbridge::verify(path, c.mode, {"gainmap", 4}).passed, "Ultra HDR gain-map scale");
        const auto info = hdrbridge::inspect(path);
        require(info.icc_present && info.icc_primaries == 12 && info.primaries == 12 &&
                info.resolved_signaling_source == "ICC" && !info.base_color_space.empty() &&
                info.base_color_space != "SDR / unspecified primaries",
                std::string(c.name) + " Ultra HDR JPEG base ICC signal");
      }
      hdrbridge::clear_input_cache();
      compare_preview(reference, hdrbridge::decode_preview(path, width), c.rmse, c.name);
    }
    {
      using namespace hdrbridge;
      ConversionOptions o;
      o.mode = "jxl-pq16";
      o.output_gamut = "rec2020";
      o.output_representation = "gainmap";
      o.luma_mode = "mult";
      o.luma_multiplier = 0.2;
      o.preserve_sdr_base = true;
      const auto original = dir / "gain-full.jxl";
      const auto kept = dir / "retained.jxl";
      require(convert(original, kept, o).verification.passed, "preserved SDR base");
      const auto before = detail::decode_input_uncached(original, {}, nullptr, {}, true);
      const auto after = detail::decode_input_uncached(kept, {}, nullptr, {}, true);
      require(before.rgb == after.rgb && !after.rgb.empty(), "dimming changed the retained base");
      o.preserve_sdr_base = false;
      const auto generated = dir / "generated.jxl";
      convert(original, generated, o);
      compare_preview(decode_preview(generated, width), decode_preview(kept, width), .002, "signed gain");
      const auto retained_info = inspect(kept);
      require(retained_info.gain_map_min[0] < 0 && retained_info.alternate_hdr_headroom == 1.0 / 128 &&
              inspect(generated).alternate_hdr_headroom == retained_info.alternate_hdr_headroom,
              "dimmed JPEG XL must apply the full gain even on a low-headroom display");
    }
    {
      using namespace hdrbridge;
      const auto gray = dir / "gray.png";
      write_png16(gray, width, height, [](unsigned, unsigned, unsigned) { return 34000u; }, PngFixture{});
      ConversionOptions o;
      o.output_representation = "gainmap";
      o.reinhard_base = true;
      for (const auto mode : {"avif-pq10", "heif-pq10"}) {
        o.mode = mode;
        const auto out = dir / (o.mode == "avif-pq10" ? "gray.avif" : "gray.heic");
        convert(gray, out, o);
        const auto decoded = detail::decode_input_uncached(out, {}, nullptr, {});
        require(!decoded.rgb.empty() && std::abs(int(decoded.rgb.front()) - 34000) < 300,
                o.mode + " lost Reinhard gain below SDR white");
      }
    }
    // Saturated P3 red leaves very little blue after conversion to Rec.2020.
    fixture(dir / "red.png", false, false, true);
    hdrbridge::ConversionOptions red;
    red.mode = "avif-pq10"; red.output_gamut = "p3"; red.output_representation = "gainmap";
    red.multi_channel_gainmap = true; red.gainmap_scale = 1;
    hdrbridge::convert(dir / "red.png", dir / "red.avif", red);
    hdrbridge::ConversionOptions png_out;
    png_out.mode = "png-pq16";
    const auto check = hdrbridge::convert(dir / "red.avif", dir / "red-out.png", png_out);
    require(check.verification.input_gain_map_formula_checked && check.verification.passed,
            "P3 full-resolution AVIF independent gain-map check");
    fixture(dir / "oriented.png", true, true);
    const auto oriented = hdrbridge::inspect(dir / "oriented.png");
    require(oriented.width == height && oriented.height == width, "EXIF orientation dimensions");
    require(oriented.exif_present && oriented.xmp_present, "source EXIF/XMP fixture present");
    hdrbridge::ConversionOptions oriented_options; oriented_options.mode = "png-pq16";
    const auto oriented_result = hdrbridge::convert(dir / "oriented.png", dir / "oriented-out.png", oriented_options);
    require(oriented_result.verification.passed && oriented_result.verification.exact_roundtrip &&
            oriented_result.verification.width == height && oriented_result.verification.height == width,
            "EXIF orientation roundtrip");
    {
      const auto path = dir / "exif-only.avif";
      oriented_options.mode = "avif-pq10";
      hdrbridge::convert(dir / "oriented.png", path, oriented_options);
      std::ifstream input(path, std::ios::binary);
      std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(input)), {});
      input.close();
      // Change only the little-endian EXIF orientation, leaving the AVIF plane unchanged.
      constexpr uint8_t normal[]{0x12, 1, 3, 0, 1, 0, 0, 0, 1, 0, 0, 0};
      auto entry = std::search(bytes.begin(), bytes.end(), std::begin(normal), std::end(normal));
      require(entry != bytes.end(), "missing AVIF EXIF orientation");
      entry[8] = 6;
      std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
      const auto verified = hdrbridge::verify(path, "avif-pq10");
      require(verified.passed && verified.width == width && verified.height == height,
              "EXIF-only AVIF verification dimensions");
    }
    for (int mask = 0; mask < 4; ++mask) {
      const bool copy_exif = (mask & 1) != 0;
      const bool copy_xmp = (mask & 2) != 0;
      hdrbridge::ConversionOptions gm_options;
      gm_options.mode = "jxl-pq16";
      gm_options.output_representation = "gainmap";
      gm_options.multi_channel_gainmap = true;
      gm_options.gainmap_scale = 2;
      gm_options.effort = 3;
      gm_options.copy_exif = copy_exif;
      gm_options.copy_xmp = copy_xmp;
      auto jpeg_options = gm_options;
      jpeg_options.mode = "ultrahdr";
      const auto jpeg_out = dir / ("gain-meta-" + std::to_string(mask) + ".jpg");
      const auto jpeg_result = hdrbridge::convert(dir / "oriented.png", jpeg_out, jpeg_options);
      require(jpeg_result.success && jpeg_result.verification.passed, "Ultra HDR metadata verification");
      const auto jpeg_info = hdrbridge::inspect(jpeg_out);
      require(jpeg_info.gain_map_present && jpeg_info.exif_present == copy_exif &&
              jpeg_info.xmp_present == copy_xmp, "Ultra HDR metadata mask=" + std::to_string(mask));
      if (copy_xmp) {
        const auto expected = hdrbridge::decode_preview(jpeg_out, 64).xmp;
        require(!expected.empty(), "Ultra HDR descriptive XMP reimport");
        if (mask == 2) {
          // Prepend a relationship packet before the descriptive APP1, keeping MPF offsets relative.
          std::ifstream input(jpeg_out, std::ios::binary);
          std::string bytes((std::istreambuf_iterator<char>(input)), {});
          constexpr char packet[] = "http://ns.adobe.com/xap/1.0/\0"
              "<x:xmpmeta xmlns:x='adobe:ns:meta/' xmlns:Container='http://ns.google.com/photos/1.0/container/'/>";
          std::string app1{"\xff\xe1\0",3};
          app1.push_back(char(sizeof(packet)+1));
          app1.append(packet,sizeof(packet)-1);
          const auto mpf = bytes.find("MPF\0MM",2,6);
          require(mpf!=std::string::npos && mpf+62<=bytes.size(), "fixture MP index");
          uint32_t primary=0;
          for(int i=0;i<4;++i) primary=primary*256+uint8_t(bytes[mpf+58+i]);
          primary+=uint32_t(app1.size());
          for(int i=0;i<4;++i) bytes[mpf+58+i]=char(primary>>(24-8*i));
          bytes.insert(2,app1);
          const auto multi=dir/"two-xmp.jpg";
          std::ofstream(multi,std::ios::binary)<<bytes;
          require(hdrbridge::inspect(multi).gain_map_present &&
                  hdrbridge::decode_preview(multi,64).xmp==expected,"descriptive XMP after relationship XMP");
        }
      }
      const auto gm_out = dir / ("gain-meta-" + std::to_string(mask) + ".jxl");
      const auto gm_result = hdrbridge::convert(dir / "oriented.png", gm_out, gm_options);
      require(gm_result.success && gm_result.verification.passed,
              "gain-map JXL metadata verification mask=" + std::to_string(mask));
      const auto gm_info = hdrbridge::inspect(gm_out);
      require(gm_info.exif_present == copy_exif && gm_info.xmp_present == copy_xmp,
              "gain-map JXL metadata presence mask=" + std::to_string(mask));
      require(gm_info.gain_map_present && gm_info.original_orientation == 1,
              "gain-map JXL metadata preserves jhgm and normalized orientation mask=" + std::to_string(mask));
      hdrbridge::clear_input_cache();
      if (mask == 3) {
        require(hdrbridge::gainmap::extract_gain_map(gm_out, nullptr, true).channels == 3,
                "gain-map JXL with EXIF/XMP extracts cleanly");
      }
    }
    hdrbridge::ConversionOptions icc_options; icc_options.mode = "png-pq16"; icc_options.diagnostic_icc_only = true;
    require(hdrbridge::convert(src, dir / "icc.png", icc_options).verification.passed, "ICC-only output");
    require(hdrbridge::inspect(dir / "icc.png").asset_kind == "direct-hdr", "ICC-only classification");
    hdrbridge::ConversionOptions direct;
    direct.mode = "png-pq16";
    direct.embed_hdr_icc = false;
    const auto no_icc = dir / "no-icc.png";
    const auto plain = hdrbridge::convert(src, no_icc, direct);
    require(plain.verification.chosen_target_peak_nits == 0 && hdrbridge::verify(no_icc, direct.mode).passed,
            "cICP-only PNG verification or direct-output diagnostics");
    hdrbridge::VerificationRequirements strict;
    strict.png_icc = hdrbridge::VerificationRequirements::PngIcc::required;
    require(!hdrbridge::verify(no_icc, direct.mode, strict).passed, "required PNG ICC missing");
    direct.overwrite = true;
    for (const auto& source : {src, dir / "gain-half.jxl"}) {
      direct.mode = source == src ? "png-pq16" : "gainmap-extract";
      auto check_protected = [&](const std::filesystem::path& target) {
        bool rejected = false;
        try { hdrbridge::convert(source, target, direct); }
        catch (const std::exception& e) {
          rejected = std::string(e.what()).find("overwrite the source") != std::string::npos;
        }
        require(rejected, "input protection failed");
      };
      check_protected(source);
      const auto alias = dir / ("alias-" + source.filename().string());
      std::error_code ec;
      std::filesystem::create_hard_link(source, alias, ec);
      if (!ec) check_protected(alias);
    }
    const auto map = hdrbridge::gainmap::extract_gain_map(dir / "gain-half.jxl", nullptr, true);
    for (const char* format : {"original", "png", "tiff", "jpeg"}) {
      hdrbridge::ConversionOptions options; options.mode = "gainmap-extract"; options.gainmap_export_format = format;
      const auto output = dir / (std::string("extracted-") + format + (std::string(format) == "original" ? ".jxl" : "." + std::string(format)));
      require(hdrbridge::convert(dir / "gain-half.jxl", output, options).verification.passed, std::string("extract ") + format);
      compare_export(output, format, map);
    }
    const auto preservation = [&](bool extraction, bool locked) {
      const auto target = dir / (extraction ? "preserve-extract.png" : "preserve-convert.png");
      { std::ofstream out(target, std::ios::binary); out << "original sentinel"; }
      HANDLE lock = INVALID_HANDLE_VALUE;
      if (locked) {
        lock = CreateFileW(target.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(lock != INVALID_HANDLE_VALUE, "lock target");
      }
      hdrbridge::ConversionOptions options;
      options.mode = extraction ? "gainmap-extract" : "png-pq16";
      options.gainmap_export_format = "png"; options.overwrite = true;
      std::atomic_bool cancel{false};
      bool failed = false;
      std::string error;
      try {
        hdrbridge::convert(extraction ? dir / "gain-half.jxl" : src, target, options,
            [&](int percent, const std::string&) {
              if (!locked && percent >= (extraction ? 70 : 88)) cancel.store(true);
            }, &cancel);
      } catch (const std::exception& e) { failed = true; error = e.what(); }
      if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
      require(failed, "expected failed conversion");
      require(locked ? error.find("commit") != std::string::npos || error.find("replace") != std::string::npos || error.find("output") != std::string::npos
                     : error.find("cancelled") != std::string::npos,
              "unexpected conversion failure: " + error);
      std::ifstream in(target, std::ios::binary);
      const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      require(content == "original sentinel", "failed conversion changed target");
      for (const auto& entry : std::filesystem::directory_iterator(dir))
        require(entry.path().filename().wstring().find(L".hdrbridge-") != 0,
                "failed conversion left staging file");
    };
    preservation(false, false); preservation(true, false);
    preservation(false, true); preservation(true, true);
    hdrbridge::ConversionOptions completed_options;
    completed_options.mode = "png-pq16";
    const auto completed = hdrbridge::convert(src, dir / "completed.png", completed_options,
        [](int percent, const std::string&) {
          if (percent == 100) throw std::runtime_error("completion notification failed");
        });
    require(completed.success && completed.verification.passed &&
            std::filesystem::exists(completed.output_path), "committed result reported failure");
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
