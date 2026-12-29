#include "hdrbridge_core.h"
#include "infrastructure/files.h"

#include <nlohmann/json.hpp>
#ifdef _WIN32
#include <windows.h>
#endif

#include <atomic>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <exception>
#include <iostream>
#include <string>
#include <set>

namespace {
struct UsageError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

std::string output_mode(std::string_view name, bool extension = false) {
  if (name == "jpeg" || name == "jpg") return "ultrahdr";
  if (name == "png") return "png-pq16";
  if (name == "heif" || name == "hif" || name == "heic") return "heif-pq10";
  if (name == "avif") return "avif-pq10";
  if (name == "jxl") return "jxl-pq16";
  if (name == "tiff" || name == "tif") return "tiff-pq16";
  if (name == "exr") return "exr";
  if (name == "jxr") return "jxr-scrgb-fp16";
  if (!extension) {
    for (const auto mode : {"ultrahdr", "png-pq16", "avif-pq10", "heif-pq10", "jxl-pq16",
                            "tiff-pq16", "jxr-scrgb-fp16", "gainmap-extract"})
      if (name == mode) return mode;
  }
  throw UsageError("Unknown output format: " + std::string(name));
}

std::string inferred_mode(const std::filesystem::path& path) {
  const auto ext = path.extension().u8string();
  std::string name(ext.begin(), ext.end());
  if (name.empty()) throw UsageError("Missing output extension, specify --format");
  name.erase(0, 1);
  for (auto& c : name) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 'a' - 'A');
  return output_mode(name, true);
}

std::string default_font() {
#ifdef _WIN32
  std::wstring exe(32768, L'\0');
  const auto size = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
  if (!size || size >= exe.size()) throw std::runtime_error("Cannot locate CLI assets");
  exe.resize(size);
  const auto path = (std::filesystem::path(exe).parent_path().parent_path() / "assets/fonts/Roboto-Bold.ttf").u8string();
  return {path.begin(), path.end()};
#else
  throw std::runtime_error("Specify --frame-font");
#endif
}

int report_error(int code, const char* message) {
  const nlohmann::json result = {{"success", false}, {"error", message},
                                 {"category", code == 2 ? "usage" : "operation"}};
  std::cout << result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
  std::cerr << "ERROR: " << message << '\n';
  return code;
}

template<class T, size_t N>
T parse_choice(std::string_view value, const std::string_view (&choices)[N]) {
  for (size_t i = 0; i < N; ++i)
    if (choices[i] == value) return static_cast<T>(i);
  throw UsageError("Unknown input option: " + std::string(value));
}

bool decode_option(std::string_view flag, hdrbridge::DecodeOptions& options) {
  using namespace hdrbridge;
  static constexpr std::string_view gamuts[]{"auto", "rec2020", "aces", "acescg", "adobe", "dwg", "dci-p3", "p3-d65", "prophoto", "rec709"};
  static constexpr std::string_view curves[]{"auto", "st2084", "hlg", "acescc", "acescct", "adobe",
      "intermediate", "gamma18", "gamma22", "gamma24", "gamma26", "linear80", "linear203", "prophoto", "rec709", "rec2020", "srgb"};
  static constexpr std::string_view formats[]{"pq16", "fp32"};
  if (flag.starts_with("--input-gamut=")) options.color.gamut = parse_choice<InputGamut>(flag.substr(14), gamuts);
  else if (flag.starts_with("--input-transfer=")) options.color.transfer = parse_choice<InputTransfer>(flag.substr(17), curves);
  else if (flag.starts_with("--working=")) options.working = parse_choice<WorkingFormat>(flag.substr(10), formats);
  else if (flag.starts_with("--input-space=")) {
    for (const auto& preset : input_presets) {
      if (preset.name == flag.substr(14)) {
        options.color = preset.color;
        return true;
      }
    }
    throw UsageError("Unknown input space: " + std::string(flag.substr(14)));
  } else return false;
  return true;
}

template<class T>
T option_value(const std::string& flag, T minimum, T maximum) {
  const auto offset = flag.find('=') + 1;
  const char* end = flag.data() + flag.size();
  T value = 0;
  const auto parsed = std::from_chars(flag.data() + offset, end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value) ||
      value < minimum || value > maximum) {
    throw UsageError("invalid or out-of-range value for " + flag.substr(0, offset - 1));
  }
  return value;
}

void set_quality(hdrbridge::ConversionOptions& options, int quality = 0,
                 int base_quality = -1, int gainmap_quality = -1) {
  if (!quality) quality = options.mode == "heif-pq10" ? 90 : 95;
  options.image_quality = quality / 100.0f;
  options.base_quality = base_quality < 0 ? quality : base_quality;
  options.gainmap_quality = gainmap_quality < 0 ? quality : gainmap_quality;
}

struct Flags {
  std::set<std::string, std::less<>> keys;

  void record(const std::string& flag) {
    const auto key = flag.substr(0, flag.find('='));
    if (!keys.insert(key).second) throw UsageError("Duplicate option: " + key);
  }

  bool has(std::string_view key) const { return keys.contains(key); }

  void require(std::string_view key, bool valid, const char* reason) const {
    if (!valid && has(key)) throw UsageError(std::string(key) + " " + reason);
  }
};

void check_representation(const std::string& mode, const std::string& representation, bool scale) {
  const bool jpeg = mode == "ultrahdr";
  const bool flexible = mode == "avif-pq10" || mode == "heif-pq10" || mode == "jxl-pq16";
  if (jpeg && representation == "direct") throw UsageError("JPEG requires a gain map");
  if (!jpeg && !flexible && representation == "gainmap")
    throw UsageError("Gain-map output requires JPEG, AVIF, HEIF or JPEG XL");
  if (scale && (representation == "direct" || (!jpeg && !flexible)))
    throw UsageError("--gainmap-scale requires gain-map output");
}

void resolve_luma(hdrbridge::ConversionOptions& o, const Flags& flags) {
  const bool nits = flags.has("--luma-nits"), mult = flags.has("--luma-mult");
  if (!flags.has("--luma-mode")) {
    if (nits && mult) throw UsageError("Choose one brightness target or specify --luma-mode");
    if (nits || mult) o.luma_mode = nits ? "nits" : "mult";
  }
  // Older scripts supply both targets and select the active one explicitly.
  if (nits != mult && o.luma_mode != (nits ? "nits" : "mult"))
    throw UsageError("Brightness target conflicts with --luma-mode");
  if (o.luma_mode == "identity" && !nits && !mult &&
      (flags.has("--luma-midtone") || flags.has("--luma-color-boost")))
    throw UsageError("Specify a brightness target or --luma-mode");
}

void validate_conversion(hdrbridge::ConversionOptions& o, const Flags& flags) {
  if (o.mode == "gainmap-extract") {
    const auto& format = o.gainmap_export_format;
    if (format != "original" && format != "png" && format != "tiff" && format != "jpeg")
      throw UsageError("--gainmap-format expects original, png, tiff or jpeg");
    for (const auto& key : flags.keys) {
      if (key == "--format" || key == "--mode" || key == "--gainmap-format" || key == "--overwrite") continue;
      if (format == "jpeg" && (key == "--quality" || key == "--base-quality")) continue;
      throw UsageError(key + " does not apply to this gain-map extraction");
    }
    flags.require("--quality", !flags.has("--base-quality"), "conflicts with --base-quality for extraction");
    return;
  }

  flags.require("--gainmap-format", false, "requires --format=gainmap-extract");
  resolve_luma(o, flags);
  const bool jpeg = o.mode == "ultrahdr", png = o.mode == "png-pq16", tiff = o.mode == "tiff-pq16";
  const bool avif = o.mode == "avif-pq10", jxl = o.mode == "jxl-pq16", jxr = o.mode == "jxr-scrgb-fp16";
  if (o.output_representation != "direct" && o.output_representation != "gainmap")
    throw UsageError("--representation expects direct or gainmap");
  if (jpeg && !flags.has("--representation")) o.output_representation = "gainmap";
  check_representation(o.mode, o.output_representation, flags.has("--gainmap-scale"));
  const bool map = o.output_representation == "gainmap";
  flags.require("--single-channel-gainmap", jpeg, "requires Ultra HDR JPEG");
  flags.require("--rgb-gainmap", map, "requires gain-map output");
  flags.require("--rgb-gainmap", !flags.has("--single-channel-gainmap"),
                "conflicts with --single-channel-gainmap");
  if (o.output_transfer != "pq" && o.output_transfer != "hlg")
    throw UsageError("--transfer expects pq or hlg");
  const bool exr = o.mode == "exr";
  flags.require("--exr-precision", exr, "requires OpenEXR");
  flags.require("--exr-uncompressed", exr, "requires OpenEXR");
  flags.require("--exr-compression", exr && o.exr_compressed, "requires compressed OpenEXR");
  if (o.output_gamut != "rec2020" && o.output_gamut != "p3" &&
      !(exr && (o.output_gamut == "aces" || o.output_gamut == "acescg" ||
                o.output_gamut == "srgb" || o.output_gamut == "prophoto")))
    throw UsageError("Unsupported gamut for this format");
  flags.require("--transfer", !map && !jxr && !exr, "requires direct PNG, AVIF, HEIF, JPEG XL or TIFF");
  if (tiff && o.output_transfer == "hlg") throw UsageError("TIFF requires PQ");
  flags.require("--gamut", !jxr, "does not apply to scRGB JPEG XR");
  if (!flags.has("--gamut")) o.output_gamut = map ? "p3" : "rec2020";

  flags.require("--lossy", jxl || jxr, "requires JPEG XL or JPEG XR");
  flags.require("--quality", jpeg || avif || o.mode == "heif-pq10" || ((jxl || jxr) && !o.lossless),
                "requires JPEG, AVIF, HEIF, lossy JPEG XL or lossy JPEG XR");
  flags.require("--base-quality", jpeg, "requires Ultra HDR JPEG");
  flags.require("--sdr-base", map || o.mode == "ultrahdr", "requires gain-map output");
  flags.require("--preserve-sdr-base", map || o.mode == "ultrahdr", "requires gain-map output");
  flags.require("--gainmap-quality", map && (!jxl || !o.lossless), "requires a lossy gain map");
  flags.require("--avif-speed", avif, "requires AVIF");
  const bool heif = o.mode == "heif-pq10";
  flags.require("--heif-speed", heif, "requires HEIF");
  flags.require("--heif-grid", heif, "requires HEIF");
  if (flags.has("--heif-grid") && flags.has("--no-heif-grid"))
    throw UsageError("Choose either --heif-grid or --no-heif-grid");
  flags.require("--no-heif-grid", heif, "requires HEIF");
  flags.require("--bit-depth", avif || heif, "requires AVIF or HEIF");
  flags.require("--gainmap-bit-depth", (avif || heif) && map, "requires gain-map AVIF or HEIF");
  flags.require("--chroma", avif || heif, "requires AVIF or HEIF");
  if (flags.has("--chroma") && o.chroma != "420" && o.chroma != "422" && o.chroma != "444")
    throw UsageError("--chroma expects 420, 422 or 444");
  if (o.bit_depth % 2 || o.gainmap_bit_depth % 2 || (!map && o.bit_depth == 8))
    throw UsageError("Direct HDR requires 10 or 12 bits, gain-map layers accept 8, 10 or 12");
  flags.require("--effort", jxl, "requires JPEG XL");
  flags.require("--png-compression", png, "requires PNG");
  flags.require("--no-icc", png, "requires PNG");
  flags.require("--png-icc-name", png && o.embed_hdr_icc && o.output_transfer == "pq",
                "requires PQ PNG with embedded ICC");
  flags.require("--tiff-uncompressed", tiff, "requires TIFF");
  flags.require("--tiff-compression", tiff && o.tiff_compressed, "requires compressed TIFF");
  for (const auto& key : flags.keys)
    if ((key.starts_with("--frame-") || key.starts_with("--no-frame-")) && !o.photo_frame) throw UsageError(key + " requires --photo-frame");
}

void usage() {
  std::cout << "HDR Bridge CLI " HDRBRIDGE_VERSION R"(
  hdrbridge --help | --version
  hdrbridge inspect <input> [input options]
  hdrbridge convert <input> <output> [--format=<format>] [input options] [output options]
  hdrbridge verify <output> <format> [--representation=direct|gainmap]
      [--gainmap-scale=1|2|4] [--icc|--no-icc]

Formats: jpeg (Ultra HDR), png, avif, heif, jxl, tiff, jxr, exr.
Convert infers the format from the output extension unless specified.
HEIF defaults to direct 10-bit (.hif) or a 10-bit base and 10-bit ISO gain map (.heic).
For extraction use --format=gainmap-extract [--gainmap-format=original|png|tiff|jpeg].
Legacy --mode and mode names remain accepted.

Input options:
  --working=pq16|fp32  --input-space=<preset>
  --input-gamut=auto|rec2020|aces|acescg|adobe|dwg|dci-p3|p3-d65|prophoto|rec709
  --input-transfer=auto|st2084|hlg|acescc|acescct|adobe|intermediate|gamma18|gamma22|gamma24|gamma26|linear80|linear203|prophoto|rec709|rec2020|srgb
  Presets:
)";
  for (const auto& preset : hdrbridge::input_presets) std::cout << "    " << preset.name << '\n';
  std::cout << R"(
Output options:
  --overwrite  --no-exif  --no-xmp
  --gamut=rec2020|p3  --transfer=pq|hlg  --representation=direct|gainmap
  --quality=1..100  --lossy  --effort=1..10 (JPEG XL)  --avif-speed=0..9  --heif-speed=0..9
  AVIF/HEIF: --bit-depth=10|12 (also 8 for SDR base)  --gainmap-bit-depth=8|10|12 (default: base depth)  --chroma=420|422|444
  HEIF: --heif-grid | --no-heif-grid  Tile layers over 4096 px or disable tiling.
    Auto tiles 420/422 above 4096 px and all layers above the x265 single-image limit.
  --sdr-base=adaptive|reinhard  --preserve-sdr-base
  --base-quality=0..100  --gainmap-quality=0..100  --gainmap-scale=1|2|4
  --single-channel-gainmap | --rgb-gainmap
  --no-icc  --png-icc-name=<description>  --png-compression=1..9
  --tiff-compression=1..9 | --tiff-uncompressed
  --exr-precision=fp16|fp32  --exr-compression=1..9 | --exr-uncompressed
  EXR additionally supports --gamut=aces|acescg|prophoto|srgb (always linear).
  --photo-frame  --frame-font=<path>  --frame-logos=<directory>
  --frame-style=outer|inset|bar|overlay  --frame-background=blur|white|charcoal|light|dark
  --no-frame-camera  --no-frame-parameters
  --frame-caption1=<text>  --frame-caption2=<text>
  --luma-nits=0..10000 or --luma-mult=0..50 selects the brightness mode.
  --luma-mode=identity|nits|mult selects explicitly when both targets are supplied.
  --luma-midtone=0.05..0.95  --luma-color-boost=0..1

Verify checks scale for Ultra HDR or gain-map AVIF/HEIC/JXL and ICC for PNG only.
JSON results go to stdout, progress and errors to stderr. See CLI.md for examples.
)";
}
}

#ifdef _WIN32
extern "C" __declspec(dllexport) int hdrbridge_main(int argc, wchar_t** args) {
#else
int main(int argc, char** args) {
#endif
  try {
    if (argc < 2) throw UsageError("Missing command. See --help");
    const auto arg = [&](int i) {
#ifdef _WIN32
      const auto utf8 = std::filesystem::path(args[i]).u8string();
      return std::string(utf8.begin(), utf8.end());
#else
      return std::string(args[i]);
#endif
    };
    const std::string command = arg(1);
    if (argc == 2 && (command == "--help" || command == "-h")) { usage(); return 0; }
    if (argc == 2 && command == "--version") {
      std::cout << HDRBRIDGE_VERSION << '\n';
      return 0;
    }
    if (argc < 3) throw UsageError("Missing arguments. See --help");
    const std::filesystem::path input(args[2]);
    Flags flags;
    if (command == "inspect") {
      hdrbridge::DecodeOptions options;
      for (int i = 3; i < argc; ++i) {
        const auto flag = arg(i);
        flags.record(flag);
        if (!decode_option(flag, options)) throw UsageError("Unknown inspect option: " + flag);
      }
      std::cout << hdrbridge::to_json(hdrbridge::inspect(input, options)) << '\n';
      return 0;
    }
    if (command == "verify" && argc >= 4) {
      hdrbridge::VerificationRequirements requirements;
      for (int i = 4; i < argc; ++i) {
        const auto flag = arg(i);
        flags.record(flag);
        if (flag == "--representation=direct" || flag == "--representation=gainmap")
          requirements.representation = flag.substr(17);
        else if (flag == "--icc" || flag == "--no-icc")
          requirements.png_icc = flag == "--icc" ? hdrbridge::VerificationRequirements::PngIcc::required
                                                 : hdrbridge::VerificationRequirements::PngIcc::absent;
        else if (flag == "--gainmap-scale=1" || flag == "--gainmap-scale=2" || flag == "--gainmap-scale=4")
          requirements.gainmap_scale = flag.back() - '0';
        else throw UsageError("invalid verification option: " + flag);
      }
      const auto mode = output_mode(arg(3));
      if (mode == "gainmap-extract") throw UsageError("Cannot verify an extracted map as HDR");
      check_representation(mode, requirements.representation, requirements.gainmap_scale != 0);
      flags.require("--icc", !flags.has("--no-icc"), "conflicts with --no-icc");
      if (mode != "png-pq16" && (flags.has("--icc") || flags.has("--no-icc")))
        throw UsageError("ICC checks require PNG");
      const auto result = hdrbridge::verify(input, mode, requirements);
      std::cout << hdrbridge::to_json(result) << '\n';
      return result.passed ? 0 : 1;
    }
#ifdef HDRBRIDGE_CLI_DIAGNOSTICS
    if (command == "benchmark-cache" && argc >= 7) {
      const bool overwrite = argc == 8 && arg(7) == "--overwrite";
      if (argc != 7 && !overwrite) throw UsageError("Expected two output/mode pairs and optional --overwrite");
      const auto benchmark_options = [&](int index) {
        hdrbridge::ConversionOptions options;
        options.mode = output_mode(arg(index));
        if (options.mode == "gainmap-extract") throw UsageError("Extraction does not use the image cache");
        validate_conversion(options, flags);
        set_quality(options);
        options.overwrite = overwrite;
        return options;
      };
      const auto first_options = benchmark_options(4);
      const auto second_options = benchmark_options(6);
      const auto a = std::filesystem::weakly_canonical(std::filesystem::absolute(args[3]));
      const auto b = std::filesystem::weakly_canonical(std::filesystem::absolute(args[5]));
#ifdef _WIN32
      const bool same = _wcsicmp(a.c_str(), b.c_str()) == 0;
#else
      const bool same = a == b;
#endif
      if (same || (std::filesystem::exists(a) && std::filesystem::exists(b) && std::filesystem::equivalent(a, b)))
        throw UsageError("Benchmark outputs must be distinct");
      for (const auto& path : {a, b}) {
        hdrbridge::detail::require_distinct_output(input, path);
        if (!overwrite && std::filesystem::exists(path)) throw std::runtime_error("Benchmark output exists");
      }
      const auto first = hdrbridge::convert(input, args[3], first_options);
      const auto second = hdrbridge::convert(input, args[5], second_options);
      std::cout << "[" << hdrbridge::to_json(first) << ",\n"
                << hdrbridge::to_json(second) << "]\n";
      return first.success && second.success ? 0 : 1;
    }
#endif
    if (command == "convert" && argc >= 4) {
      hdrbridge::ConversionOptions options;
      options.mode.clear();
      int quality = 0, base_quality = -1, gainmap_quality = -1;
      for (int i = 4; i < argc; ++i) {
        const std::string flag = arg(i);
        flags.record(flag);
        if (decode_option(flag, options.decode)) continue;
        if (flag == "--lossy") options.lossless = false;
        else if (flag == "--overwrite") options.overwrite = true;
        else if (flag == "--single-channel-gainmap") options.multi_channel_gainmap = false;
        else if (flag == "--rgb-gainmap") options.multi_channel_gainmap = true;
        else if (flag == "--no-icc") options.embed_hdr_icc = false;
        else if (flag == "--no-exif") options.copy_exif = false;
        else if (flag == "--no-xmp") options.copy_xmp = false;
        else if (flag.starts_with("--mode=") || flag.starts_with("--format=")) {
          if (!options.mode.empty()) throw UsageError("Specify only one output format");
          options.mode = output_mode(flag.substr(flag.find('=') + 1));
        }
        else if (flag.starts_with("--frame-logos=")) options.frame_logo_path = flag.substr(14);
        else if (flag.starts_with("--frame-style=") || flag.starts_with("--frame-background=")) {
          const bool style=flag.starts_with("--frame-style=");
          const std::vector<std::string> names=style ? std::vector<std::string>{"outer","inset","bar","overlay"}
                                                   : std::vector<std::string>{"blur","white","charcoal","light","dark"};
          const auto it=std::find(names.begin(),names.end(),flag.substr(flag.find('=')+1));
          if(it==names.end()) throw UsageError("Invalid frame option");
          (style ? options.frame_style : options.frame_background)=int(it-names.begin());
        }
        else if (flag == "--no-frame-camera") options.frame_camera = false;
        else if (flag == "--no-frame-parameters") options.frame_parameters = false;
        else if (flag == "--sdr-base=adaptive" || flag == "--sdr-base=reinhard")
          options.reinhard_base = flag == "--sdr-base=reinhard";
        else if (flag == "--preserve-sdr-base") options.preserve_sdr_base = true;
        else if (flag == "--photo-frame") options.photo_frame = true;
        else if (flag.rfind("--frame-font=", 0) == 0) options.frame_font_path = flag.substr(13);
        else if (flag.rfind("--frame-caption1=", 0) == 0) options.frame_caption1 = flag.substr(17);
        else if (flag.rfind("--frame-caption2=", 0) == 0) options.frame_caption2 = flag.substr(17);
        else if (flag.rfind("--luma-mode=", 0) == 0) {
          options.luma_mode = flag.substr(12);
          if (options.luma_mode != "identity" && options.luma_mode != "nits" &&
              options.luma_mode != "mult")
            throw UsageError("--luma-mode expects identity, nits or mult");
        }
        else if (flag.rfind("--luma-nits=", 0) == 0) options.luma_target_nits = option_value<double>(flag, 0, 10000);
        else if (flag.rfind("--luma-mult=", 0) == 0) options.luma_multiplier = option_value<double>(flag, 0, 50);
        else if (flag.rfind("--luma-midtone=", 0) == 0) options.luma_midtone_follow = option_value<double>(flag, 0.05, 0.95);
        else if (flag.rfind("--luma-color-boost=", 0) == 0) options.luma_color_boost = option_value<double>(flag, 0, 1);
        else if (flag.starts_with("--gainmap-format=")) {
          options.gainmap_export_format = flag.substr(17);
        }
        else if (flag.rfind("--gamut=", 0) == 0) {
          options.output_gamut = flag.substr(8);
        }
        else if (flag.starts_with("--exr-compression=")) options.exr_compression_level = option_value(flag, 1, 9);
        else if (flag == "--exr-uncompressed") options.exr_compressed = false;
        else if (flag.starts_with("--exr-precision=")) {
          if (flag != "--exr-precision=fp16" && flag != "--exr-precision=fp32")
            throw UsageError("Expected fp16 or fp32");
          options.exr_float = flag == "--exr-precision=fp32";
        }
        else if (flag.rfind("--transfer=", 0) == 0) options.output_transfer = flag.substr(11);
        else if (flag.rfind("--representation=", 0) == 0) options.output_representation = flag.substr(17);
        else if (flag.rfind("--quality=", 0) == 0) quality = option_value(flag, 1, 100);
        else if (flag.rfind("--effort=", 0) == 0) options.effort = option_value(flag, 1, 10);
        else if (flag.starts_with("--heif-speed=")) options.heif_speed = option_value(flag, 0, 9);
        else if (flag == "--heif-grid") options.heif_grid = true;
        else if (flag == "--no-heif-grid") options.heif_grid = false;
        else if (flag.starts_with("--bit-depth=")) options.bit_depth = option_value(flag, 8, 12);
        else if (flag.starts_with("--gainmap-bit-depth=")) options.gainmap_bit_depth = option_value(flag, 8, 12);
        else if (flag.starts_with("--chroma=")) options.chroma = flag.substr(9);
        else if (flag.rfind("--avif-speed=", 0) == 0) options.avif_speed = option_value(flag, 0, 9);
        else if (flag.rfind("--base-quality=", 0) == 0) base_quality = option_value(flag, 0, 100);
        else if (flag.rfind("--gainmap-quality=", 0) == 0) gainmap_quality = option_value(flag, 0, 100);
        else if (flag.rfind("--gainmap-scale=", 0) == 0) {
          options.gainmap_scale = option_value(flag, 1, 4);
          if (options.gainmap_scale == 3) throw UsageError("--gainmap-scale expects 1, 2 or 4");
        }
        else if (flag.rfind("--png-icc-name=", 0) == 0) options.png_icc_name_override = flag.substr(15);
        else if (flag.rfind("--png-compression=", 0) == 0) options.png_compression_level = option_value(flag, 1, 9);
        else if (flag.rfind("--tiff-compression=", 0) == 0) options.tiff_compression_level = option_value(flag, 1, 9);
        else if (flag == "--tiff-uncompressed") options.tiff_compressed = false;
#ifdef HDRBRIDGE_CLI_DIAGNOSTICS
        else if (flag == "--diagnostic-icc-only") options.diagnostic_icc_only = true;
        else if (flag.rfind("--diagnostic-icc-profile=", 0) == 0)
          options.diagnostic_icc_profile_path = flag.substr(25);
        else if (flag.rfind("--diagnostic-tiff-metadata=", 0) == 0)
          options.diagnostic_tiff_metadata_source = flag.substr(27);
        else if (flag == "--diagnostic-windows-compatible-icc")
          options.diagnostic_windows_compatible_icc = true;
#endif
        else throw UsageError("unknown option: " + flag);
      }
      if (options.mode.empty()) options.mode = inferred_mode(args[3]);
      if (options.mode == "heif-pq10" && !flags.has("--representation")) {
        auto ext = std::filesystem::path(args[3]).extension().wstring();
        for (auto& c : ext) if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        if (ext == L".heic") options.output_representation = "gainmap";
      }
      if (!flags.has("--gainmap-bit-depth")) options.gainmap_bit_depth = options.bit_depth;
      const bool explicit_bg=flags.keys.count("--frame-background")!=0;
      if(options.frame_style==2 && !explicit_bg) options.frame_background=1;
      if((options.frame_style==3 && explicit_bg) || (options.frame_style<2 && options.frame_background>2) ||
         (options.frame_style==2 && !options.frame_background)) throw UsageError("Background incompatible with frame style");
      validate_conversion(options, flags);
      if (options.photo_frame && options.frame_font_path.empty()) options.frame_font_path = default_font();
      set_quality(options, quality, base_quality, gainmap_quality);
      std::atomic_bool cancel{false};
      const auto result = hdrbridge::convert(input, args[3], options,
          [](int value, const std::string& stage) { std::cerr << value << "% " << stage << '\n'; }, &cancel);
      std::cout << hdrbridge::to_json(result) << '\n';
      return result.success ? 0 : 1;
    }
    throw UsageError("Unknown command or missing arguments. See --help");
  } catch (const UsageError& e) {
    return report_error(2, e.what());
  } catch (const std::exception& e) {
    return report_error(1, e.what());
  }
}
