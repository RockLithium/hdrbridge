#include "hdrbridge_core.h"
#include "infrastructure/files.h"

#include <atomic>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <exception>
#include <iostream>
#include <string>

namespace {
template<class T>
T option_value(const std::string& flag, T minimum, T maximum) {
  const auto offset = flag.find('=') + 1;
  const char* end = flag.data() + flag.size();
  T value = 0;
  const auto parsed = std::from_chars(flag.data() + offset, end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value) ||
      value < minimum || value > maximum) {
    throw std::runtime_error("invalid or out-of-range value for " + flag.substr(0, offset - 1));
  }
  return value;
}

void set_quality(hdrbridge::ConversionOptions& options, int quality = 0,
                 int base_quality = -1, int gainmap_quality = -1) {
  if (!quality) quality = options.mode == "jxl-pq16" ? 90 : 95;
  options.image_quality = quality / 100.0f;
  options.base_quality = base_quality < 0 ? quality : base_quality;
  options.gainmap_quality = gainmap_quality < 0 ? quality : gainmap_quality;
}

void usage() {
  std::cerr << "HDR Bridge CLI\n"
            << "  hdrbridge-cli inspect <input>\n"
            << "  hdrbridge-cli convert <input> <output> [--mode=jxl-pq16|jxr-scrgb-fp16|ultrahdr|png-pq16|tiff-pq16|avif-pq10|gainmap-extract]\n"
            << "      [--gamut=rec2020|p3] [--transfer=pq|hlg] [--quality=1..100]\n"
            << "      [--representation=direct|gainmap] [--effort=1..10 (JPEG XL)] [--avif-speed=0..9]\n"
            << "      [--base-quality=0..100] [--gainmap-quality=0..100] [--gainmap-scale=1|2|4]\n"
            << "      [--single-channel-gainmap|--rgb-gainmap] [--no-icc] [--png-icc-name=<description>] [--png-compression=1..9]\n"
            << "      [--tiff-compression=1..9|--tiff-uncompressed] [--diagnostic-icc-only] [--lossy] [--overwrite]\n"
            << "      [--photo-frame --frame-font=<path> --frame-caption1=<text> --frame-caption2=<text>]\n"
            << "      [--luma-mode=identity|nits|mult --luma-nits=<0..10000> --luma-mult=<0..50> --luma-midtone=<0.05..0.95> --luma-color-boost=<0..1>]\n"
            << "  hdrbridge-cli verify <output> <mode> [--representation=direct|gainmap] [--gainmap-scale=1|2|4] [--icc|--no-icc]\n"
            << "      --gainmap-scale checks Ultra HDR JPEG and gain-map AVIF/JXL. --icc and --no-icc apply to PNG only.\n"
            << "  hdrbridge-cli benchmark-cache <input> <output-a> <mode-a> <output-b> <mode-b>\n";
}
}

#ifdef _WIN32
int wmain(int argc, wchar_t** args) {
#else
int main(int argc, char** args) {
#endif
  try {
    if (argc < 3) { usage(); return 2; }
    const auto arg = [&](int i) {
#ifdef _WIN32
      const auto utf8 = std::filesystem::path(args[i]).u8string();
      return std::string(utf8.begin(), utf8.end());
#else
      return std::string(args[i]);
#endif
    };
    const std::string command = arg(1);
    const std::filesystem::path input(args[2]);
    if (command == "inspect") {
      std::cout << hdrbridge::to_json(hdrbridge::inspect(input)) << '\n';
      return 0;
    }
    if (command == "verify" && argc >= 4) {
      hdrbridge::VerificationRequirements requirements;
      for (int i = 4; i < argc; ++i) {
        const auto flag = arg(i);
        if (flag == "--representation=direct" || flag == "--representation=gainmap")
          requirements.representation = flag.substr(17);
        else if (flag == "--icc" || flag == "--no-icc")
          requirements.png_icc = flag == "--icc" ? hdrbridge::VerificationRequirements::PngIcc::required
                                                 : hdrbridge::VerificationRequirements::PngIcc::absent;
        else if (flag == "--gainmap-scale=1" || flag == "--gainmap-scale=2" || flag == "--gainmap-scale=4")
          requirements.gainmap_scale = flag.back() - '0';
        else throw std::runtime_error("invalid verification option: " + flag);
      }
      const auto result = hdrbridge::verify(input, arg(3), requirements);
      std::cout << hdrbridge::to_json(result) << '\n';
      return result.passed ? 0 : 1;
    }
    if (command == "benchmark-cache" && argc >= 7) {
      hdrbridge::detail::require_distinct_output(input, args[3]);
      hdrbridge::detail::require_distinct_output(input, args[5]);
      hdrbridge::ConversionOptions first_options;
      first_options.mode = arg(4);
      set_quality(first_options);
      if (first_options.mode == "ultrahdr") first_options.output_gamut = "p3";
      first_options.overwrite = true;
      const auto first = hdrbridge::convert(input, args[3], first_options);
      hdrbridge::ConversionOptions second_options;
      second_options.mode = arg(6);
      set_quality(second_options);
      if (second_options.mode == "ultrahdr") second_options.output_gamut = "p3";
      second_options.overwrite = true;
      const auto second = hdrbridge::convert(input, args[5], second_options);
      std::cout << "[" << hdrbridge::to_json(first) << ",\n"
                << hdrbridge::to_json(second) << "]\n";
      return first.success && second.success ? 0 : 1;
    }
    if (command == "convert" && argc >= 4) {
      hdrbridge::ConversionOptions options;
      bool gamut_explicit = false;
      int quality = 0, base_quality = -1, gainmap_quality = -1;
      for (int i = 4; i < argc; ++i) {
        const std::string flag = arg(i);
        if (flag == "--lossy") options.lossless = false;
        else if (flag == "--overwrite") options.overwrite = true;
        else if (flag == "--single-channel-gainmap") options.multi_channel_gainmap = false;
        else if (flag == "--rgb-gainmap") options.multi_channel_gainmap = true;
        else if (flag == "--no-icc") options.embed_hdr_icc = false;
        else if (flag.rfind("--mode=", 0) == 0) options.mode = flag.substr(7);
        else if (flag == "--photo-frame") options.photo_frame = true;
        else if (flag.rfind("--frame-font=", 0) == 0) options.frame_font_path = flag.substr(13);
        else if (flag.rfind("--frame-caption1=", 0) == 0) options.frame_caption1 = flag.substr(17);
        else if (flag.rfind("--frame-caption2=", 0) == 0) options.frame_caption2 = flag.substr(17);
        else if (flag.rfind("--luma-mode=", 0) == 0) {
          options.luma_mode = flag.substr(12);
          if (options.luma_mode != "identity" && options.luma_mode != "nits" &&
              options.luma_mode != "mult")
            throw std::runtime_error("--luma-mode expects identity, nits or mult");
        }
        else if (flag.rfind("--luma-nits=", 0) == 0) options.luma_target_nits = option_value<double>(flag, 0, 10000);
        else if (flag.rfind("--luma-mult=", 0) == 0) options.luma_multiplier = option_value<double>(flag, 0, 50);
        else if (flag.rfind("--luma-midtone=", 0) == 0) options.luma_midtone_follow = option_value<double>(flag, 0.05, 0.95);
        else if (flag.rfind("--luma-color-boost=", 0) == 0) options.luma_color_boost = option_value<double>(flag, 0, 1);
        else if (flag.rfind("--gainmap-format=", 0) == 0) options.gainmap_export_format = flag.substr(17);
        else if (flag.rfind("--gamut=", 0) == 0) {
          options.output_gamut = flag.substr(8);
          gamut_explicit = true;
          if (options.output_gamut != "rec2020" && options.output_gamut != "p3") {
            throw std::runtime_error("--gamut expects rec2020 or p3");
          }
        }
        else if (flag.rfind("--transfer=", 0) == 0) options.output_transfer = flag.substr(11);
        else if (flag.rfind("--representation=", 0) == 0) options.output_representation = flag.substr(17);
        else if (flag.rfind("--quality=", 0) == 0) quality = option_value(flag, 1, 100);
        else if (flag.rfind("--effort=", 0) == 0) options.effort = option_value(flag, 1, 10);
        else if (flag.rfind("--avif-speed=", 0) == 0) options.avif_speed = option_value(flag, 0, 9);
        else if (flag.rfind("--base-quality=", 0) == 0) base_quality = option_value(flag, 0, 100);
        else if (flag.rfind("--gainmap-quality=", 0) == 0) gainmap_quality = option_value(flag, 0, 100);
        else if (flag.rfind("--gainmap-scale=", 0) == 0) {
          options.gainmap_scale = option_value(flag, 1, 4);
          if (options.gainmap_scale == 3) throw std::runtime_error("--gainmap-scale expects 1, 2 or 4");
        }
        else if (flag.rfind("--png-icc-name=", 0) == 0) options.png_icc_name_override = flag.substr(15);
        else if (flag.rfind("--png-compression=", 0) == 0) options.png_compression_level = option_value(flag, 1, 9);
        else if (flag.rfind("--tiff-compression=", 0) == 0) options.tiff_compression_level = option_value(flag, 1, 9);
        else if (flag == "--tiff-uncompressed") options.tiff_compressed = false;
        else if (flag == "--diagnostic-icc-only") options.diagnostic_icc_only = true;
        else if (flag.rfind("--diagnostic-icc-profile=", 0) == 0)
          options.diagnostic_icc_profile_path = flag.substr(25);
        else if (flag.rfind("--diagnostic-tiff-metadata=", 0) == 0)
          options.diagnostic_tiff_metadata_source = flag.substr(27);
        else if (flag == "--diagnostic-windows-compatible-icc")
          options.diagnostic_windows_compatible_icc = true;
        else throw std::runtime_error("unknown option: " + flag);
      }
      set_quality(options, quality, base_quality, gainmap_quality);
      const bool p3_default = options.mode == "ultrahdr" ||
          options.output_representation == "gainmap";
      if (!gamut_explicit) {
        options.output_gamut = p3_default ? "p3" : "rec2020";
      }
      std::atomic_bool cancel{false};
      const auto result = hdrbridge::convert(input, args[3], options,
          [](int value, const std::string& stage) { std::cerr << value << "% " << stage << '\n'; }, &cancel);
      std::cout << hdrbridge::to_json(result) << '\n';
      return result.success ? 0 : 1;
    }
    usage();
    return 2;
  } catch (const std::exception& e) {
    std::cerr << "ERROR: " << e.what() << '\n';
    return 1;
  }
}
