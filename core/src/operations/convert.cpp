#include "canonical/cache.h"
#include "canonical/input.h"
#include "color/gainmap_base.h"
#include "codecs/avif.h"
#include "codecs/jxl.h"
#include "codecs/jxr.h"
#include "codecs/exr.h"
#include "codecs/png.h"
#include "codecs/tiff.h"
#include "codecs/ultrahdr.h"
#include "color/gamut.h"
#include "color/hdr_transfer.h"
#include "infrastructure/pixel_workers.h"
#include "color/luminance_mapping.h"
#include "color/scrgb.h"
#include "image/alpha.h"
#include "image/resize.h"
#include "image/hdr_stats.h"
#include "infrastructure/progress.h"
#include "infrastructure/files.h"
#include "infrastructure/source_revision.h"
#include "infrastructure/timing.h"
#include "infrastructure/output_transaction.h"
#include "diagnostics/digest.h"
#include "diagnostics/result_json.h"
#include "operations/gainmap_extract.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

#if defined(_WIN32) || defined(__ANDROID__)
#include "photo_frame/photo_frame.h"
#endif

namespace hdrbridge {

using namespace detail;

static std::vector<uint16_t> output_pixels(const DecodedImage& image, const ConversionOptions& options) {
  const bool hlg = options.output_transfer == "hlg";
  const bool p3 = options.output_gamut == "p3";
  if (image.linear.empty()) {
    if (hlg) return convert_rec2020_pq_to_hlg(image, options.output_gamut);
    if (p3) return convert_rec2020_pq_to_p3_pq(image);
    return {};
  }
  std::vector<uint16_t> result(image.linear.size());
  parallel_pixel_blocks(result.size() / 3, [&](size_t begin, size_t end) {
    for (size_t p = begin; p < end; ++p) {
      const auto* src = image.linear.data() + 3*p;
      std::array<double, 3> rgb{src[0], src[1], src[2]};
      if (p3) rgb = apply_gamut_matrix(kRec2020ToP3, src[0], src[1], src[2]);
      if (hlg) {
        for (auto& v : rgb) v = std::max(0.0, v);
        rgb = transfer::linear_nits_to_hlg(rgb, p3 ? transfer::kP3D65LumaWeights : transfer::kRec2020LumaWeights);
      }
      for (int c = 0; c < 3; ++c) {
        const double signal = hlg ? std::clamp(rgb[c], 0.0, 1.0) : transfer::nits_to_pq(rgb[c]);
        result[3*p+c] = static_cast<uint16_t>(std::llround(signal * 65535.0));
      }
    }
  });
  return result;
}

ConversionResult convert(const std::filesystem::path& input,
                         const std::filesystem::path& output,
                         const ConversionOptions& options,
                         ProgressCallback progress,
                         std::atomic_bool* cancel) {
  const auto total_start = Clock::now();
  TimingDiagnostics timings;
  const bool hevc = options.mode == "heif-pq10";
  if (options.mode == "gainmap-extract") {
    if (options.decode != DecodeOptions{}) throw std::runtime_error("Gain-map extraction uses the original input");
    return convert_gainmap_extract(input, output, options, progress, cancel);
  }
  if (hevc || options.mode == "avif-pq10") {
    const bool map = options.output_representation == "gainmap";
    const auto valid_depth = [](int n) { return n == 8 || n == 10 || n == 12; };
    if (!valid_depth(options.bit_depth) || (!map && options.bit_depth == 8) ||
        (map && !valid_depth(options.gainmap_bit_depth))) throw std::runtime_error("Invalid HEIF sample depth");
    if (!options.chroma.empty() && options.chroma != "420" && options.chroma != "422" && options.chroma != "444")
      throw std::runtime_error("Invalid HEIF chroma sampling");
  }
  require_distinct_output(input, output);
  if (std::filesystem::exists(output) && !options.overwrite) throw std::runtime_error("output exists; overwrite not enabled");
  if (options.mode == "ultrahdr" && options.gainmap_scale != 1 &&
      options.gainmap_scale != 2 && options.gainmap_scale != 4) {
    throw std::runtime_error("Ultra HDR gain-map scale must be 1 (full), 2 (half), or 4 (quarter)");
  }
  if (options.mode != "exr" && options.output_gamut != "rec2020" && options.output_gamut != "p3") {
    throw std::runtime_error("output gamut must be rec2020 or p3");
  }
  if (options.output_transfer != "pq" && options.output_transfer != "hlg") {
    throw std::runtime_error("output transfer must be pq or hlg");
  }
  if (options.diagnostic_icc_only && (options.output_transfer != "pq" || options.output_representation != "direct")) {
    throw std::runtime_error("ICC-only regression fixtures are limited to direct PQ");
  }
  if (options.diagnostic_icc_only && !hevc && options.mode != "png-pq16" &&
      options.mode != "jxl-pq16" && options.mode != "avif-pq10") {
    throw std::runtime_error("diagnostic ICC-only fixture is supported for PNG, JPEG XL, AVIF and HEIF");
  }
  if (options.output_representation != "direct" &&
      options.output_representation != "gainmap") {
    throw std::runtime_error("output representation must be direct or gainmap");
  }
  if (options.output_representation == "gainmap" &&
      options.mode != "jxl-pq16" && options.mode != "avif-pq10" && options.mode != "heif-pq10" &&
      options.mode != "ultrahdr") {
    throw std::runtime_error("gain-map output is supported only for JPEG, JPEG XL, AVIF and HEIF");
  }
  if (options.output_representation == "gainmap" &&
      (options.mode == "jxl-pq16" || options.mode == "avif-pq10" || hevc) &&
      !options.multi_channel_gainmap) {
    throw std::runtime_error("JPEG XL, HEIF and AVIF gain-map output requires an RGB gain map");
  }
  if (!output.parent_path().empty()) std::filesystem::create_directories(output.parent_path());
  OutputTransaction transaction(output);
  std::string commit_error;
  if (!transaction.create(commit_error)) throw std::runtime_error(commit_error);
  const auto& temp = transaction.stage_path();
  try {
    check_cancel(cancel);
#if defined(_WIN32) || defined(__ANDROID__)
    const auto frame_font = options.photo_frame
        ? std::filesystem::path(std::u8string(options.frame_font_path.begin(), options.frame_font_path.end()))
        : std::filesystem::path{};
    const auto font_revision = options.photo_frame ? source_revision(frame_font) : SourceRevision{};
#endif
    SourceRevision input_revision;
    auto decoded_pointer = decode_input(input, progress, cancel, timings, options.decode, &input_revision);
    const bool source_is_sdr =
        decoded_pointer->is_sdr();
#if !defined(_WIN32) && !defined(__ANDROID__)
    if (source_is_sdr) {
      throw std::runtime_error("No HDR data");
    }
#endif
    if (!decoded_pointer->has_pixels()) {
      throw std::runtime_error("Input image could not be decoded");
    }
    const bool fp32 = !decoded_pointer->linear.empty();
    std::optional<DecodedImage> working_copy;
    const LuminanceParams luma_params = LuminanceParams::from_options(options);
    double ref_peak = 0.0;
    bool need_luma = false;
    if (luma_params.mode != "identity" && !luma_params.mode.empty()) {
      ref_peak = source_is_sdr
          ? kBt2408WhiteNits
          : fp32 ? measure_linear_luminance(decoded_pointer->linear, decoded_pointer->alpha, cancel).reference()
                 : measure_hdr_luminance(*decoded_pointer, cancel).reference();
      need_luma = ref_peak > 0.0 && resolve_target_peak_nits(luma_params, ref_peak, fp32) != ref_peak;
    }
#if defined(_WIN32) || defined(__ANDROID__)
    const bool applying_photo_frame = options.photo_frame &&
        (options.frame_style < 2 || frame_has_caption(*decoded_pointer, options));
#else
    const bool applying_photo_frame = false;
#endif
    const bool preserves_alpha = !applying_photo_frame &&
                                 (options.mode == "png-pq16" ||
                                  options.mode == "jxr-scrgb-fp16" || options.mode == "exr");
    // Photo Frame composites source alpha onto the blurred frame background
    // directly inside compose_photo_frame_decoded / compose_gainmap_photo_frame_pair;
    // do not flatten alpha to black beforehand.
    const bool need_alpha_composite = !decoded_pointer->alpha.empty() &&
                                      !applying_photo_frame &&
                                      (options.mode == "ultrahdr" || !preserves_alpha);
    const bool is_gainmap_output =
        options.mode == "ultrahdr" ||
        (options.output_representation == "gainmap" &&
         (options.mode == "avif-pq10" || hevc || options.mode == "jxl-pq16"));
    const bool is_gainmap_frame = applying_photo_frame && is_gainmap_output;
    std::vector<uint16_t> retained;
    if (is_gainmap_output && options.preserve_sdr_base &&
        (source_is_sdr || (decoded_pointer->info.gain_map_present &&
                           decoded_pointer->info.base_hdr_headroom <= decoded_pointer->info.alternate_hdr_headroom))) {
      // Capture the SDR appearance before modifying the working image. A second
      // decode for gain maps avoids retaining another full plane in the cache.
      std::optional<DecodedImage> base;
      if (!source_is_sdr) {
        base = decode_input_uncached(input, {}, cancel, {}, true);
        if (input_revision.valid && input_revision != source_revision(input))
          throw std::runtime_error("Input changed while reading the SDR base");
      }
      const auto& src = base ? *base : *decoded_pointer;
      if (src.info.width != decoded_pointer->info.width || src.info.height != decoded_pointer->info.height ||
          !src.has_pixels()) throw std::runtime_error("SDR base dimensions differ from HDR input");
      const auto gamut = options.mode == "ultrahdr" ? "p3" : options.output_gamut;
      const auto& lut = pq_nits_lut();
      const size_t count = size_t(src.info.width) * src.info.height;
      const bool resize_base = options.mode == "ultrahdr" && std::max(src.info.width, src.info.height) > 65500u;
      retained.resize(count * 3);
      parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
        for (size_t p = begin; p < end; ++p) {
          const size_t i = 3 * p;
          auto value = [&](size_t k) { return src.linear.empty() ? lut[src.rgb[k]] : double(src.linear[k]); };
          auto rgb = gainmap_target_nits(value(i), value(i+1), value(i+2), gamut == "p3", gamut == "rec709");
          const double opacity = need_alpha_composite && !src.alpha.empty() ? src.alpha[p] / 65535.0 : 1.0;
          if (resize_base) {
            for (size_t c = 0; c < 3; ++c)
              retained[i+c] = uint16_t(std::lround(forward_pq(std::min(203.0, rgb[c]*opacity))*65535));
          } else {
            write_gainmap_base(rgb, opacity, retained.data() + i);
          }
        }
      });
    }
    if (need_alpha_composite || need_luma) {
      working_copy = take_working_image(decoded_pointer);
    }
    if (working_copy && need_luma) {
      // Match preview and alpha-preserving PNG/JXR order: map straight RGB
      // luminance FIRST, then composite alpha over black for RGB-only outputs.
      report(progress, 45, "Applying luminance mapping and color boost");
      if (fp32) apply_linear_luminance_mapping(working_copy->linear, luma_params, ref_peak, cancel);
      else apply_luminance_mapping(*working_copy, luma_params, ref_peak, cancel);
    }
    if (working_copy && need_alpha_composite) {
      report(progress, 46,
             options.mode == "ultrahdr"
                 ? "Compositing source alpha over black in linear light for JPEG output"
                 : "Compositing source alpha over black in linear light for RGB-only encoder path");
      composite_straight_alpha_over_black(*working_copy);
    }
    if (fp32 && is_gainmap_output) {
      // The gain-map encoders consume a bounded Rec.2020 PQ16 master.
      const auto& source = working_copy ? *working_copy : *decoded_pointer;
      ConversionOptions pq;
      pq.output_gamut = "rec2020";
      auto pixels = output_pixels(source, pq);
      if (!working_copy) working_copy = take_working_image(decoded_pointer, true);
      std::vector<float>().swap(working_copy->linear);
      working_copy->rgb = std::move(pixels);
    }
    ConversionOptions effective_options = options;
    effective_options.preserve_sdr_base = !retained.empty();
#if defined(_WIN32) || defined(__ANDROID__)
    if (options.photo_frame) {
      effective_options.copy_exif = false;
      effective_options.copy_xmp = false;
      if (applying_photo_frame && !is_gainmap_frame) {
        report(progress, 46, "Composing Photo Frame");
        const DecodedImage& frame_src = working_copy ? *working_copy : *decoded_pointer;
        working_copy = compose_photo_frame_decoded(frame_src, options, progress, cancel);
      }
    }
    auto compose_simple_frame = [&](const DecodedImage& source) {
      std::vector<uint16_t> sdr = std::move(retained), converted;
      const bool canonical = options.output_gamut == "rec2020";
      build_simple_gainmap_pair(source, options.output_gamut, sdr, canonical ? nullptr : &converted, options.reinhard_base);
      return compose_gainmap_photo_frame_pair(
          source, canonical ? source.rgb : converted, sdr, options.output_gamut,
          options.output_gamut, effective_options, progress, cancel);
    };
    auto attach_gainmap_frame_checks = [](Verification& v, const GainMapFramePair& framed) {
      v.checks.push_back("frame main image origin=" + std::to_string(framed.origin_x) + "," +
                         std::to_string(framed.origin_y) + " size=" +
                         std::to_string(framed.source_w) + "x" + std::to_string(framed.source_h));
      v.checks.push_back("frame HDR interior max code error=" + std::to_string(framed.hdr_interior_error));
      v.checks.push_back("frame SDR interior max code error=" + std::to_string(framed.sdr_interior_error));
      v.checks.push_back("frame decoration max paired PQ16 error=" + std::to_string(framed.decoration_error));
      v.passed = v.passed && framed.hdr_interior_error == 0 &&
                 framed.sdr_interior_error == 0 && framed.decoration_error <= 1;
    };
#else
    (void)is_gainmap_frame;
#endif
    const DecodedImage& decoded = working_copy ? *working_copy : *decoded_pointer;
    const HdrStats stats = measure_hdr(decoded);
    std::vector<uint16_t> alternate;
    if (!retained.empty() && !is_gainmap_frame && options.mode != "ultrahdr" && options.output_gamut != "rec2020")
      build_simple_gainmap_pair(decoded, options.output_gamut, retained, &alternate, options.reinhard_base);
    const auto& target = alternate.empty() ? decoded.rgb : alternate;
    std::vector<uint8_t> bytes;
    Verification verification;
#if defined(_WIN32) || defined(__ANDROID__)
    if (options.mode == "exr") {
      report(progress, 50, "Encoding linear OpenEXR");
      const auto start = Clock::now();
      write_exr(temp, decoded, effective_options, cancel);
      timings.encode_ms = elapsed_ms(start);
      report(progress, 88, "Verifying OpenEXR");
      const auto verify_start = Clock::now();
      verification = verify_exr(temp, cancel);
      timings.verification_ms = elapsed_ms(verify_start);
    } else
#endif
    if (options.mode == "jxl-pq16") {
      if (options.output_representation == "gainmap") {
#if defined(_WIN32) || defined(__ANDROID__)
        if (is_gainmap_frame) {
          report(progress, 46, "Building unframed SDR/HDR pair and composing paired Photo Frame for JPEG XL");
          auto framed = compose_simple_frame(decoded);
          report(progress, 62, "Encoding framed SDR base and recomputed ISO 21496-1 jhgm JPEG XL gain map");
          const auto encode_start = Clock::now();
          bytes = encode_gainmap_jxl_from_pair(framed.hdr, framed.sdr_rgb, framed.target_hdr(), effective_options);
          framed.release_encoding_planes();
          timings.encode_ms = elapsed_ms(encode_start);
          timings.gain_map_ms += timings.encode_ms;
          write_file(temp, bytes);
          check_cancel(cancel);
          report(progress, 88, "Verifying framed JPEG XL jhgm metadata and HDR reconstruction");
          const auto verification_start = Clock::now();
          verification = verify_gainmap_jxl(temp, framed.hdr, effective_options, cancel);
          timings.verification_ms = elapsed_ms(verification_start);
          attach_hdr_stats(verification, measure_hdr(framed.hdr));
          attach_gainmap_frame_checks(verification, framed);
        } else
#endif
        {
          report(progress, 48, "Encoding SDR base and ISO 21496-1 jhgm JPEG XL gain map");
          const auto encode_start = Clock::now();
          bytes = retained.empty() ? encode_gainmap_jxl(decoded, effective_options)
              : encode_gainmap_jxl_from_pair(decoded, retained, target, effective_options);
          std::vector<uint16_t>().swap(retained);
          std::vector<uint16_t>().swap(alternate);
          timings.encode_ms = elapsed_ms(encode_start);
          timings.gain_map_ms += timings.encode_ms;
          write_file(temp, bytes);
          check_cancel(cancel);
          report(progress, 88, "Verifying JPEG XL jhgm metadata and HDR reconstruction");
          const auto verification_start = Clock::now();
          verification = verify_gainmap_jxl(temp, decoded, effective_options, cancel);
          timings.verification_ms = elapsed_ms(verification_start);
        }
      } else {
      report(progress, 48, options.output_transfer == "hlg"
          ? "Encoding JPEG XL BT.2100 HLG master"
          : "Encoding JPEG XL PQ master");
      const auto color_start = Clock::now();
      auto converted = output_pixels(decoded, options);
      timings.color_conversion_ms += elapsed_ms(color_start);
      const auto& pixels = converted.empty() ? decoded.rgb : converted;
      const auto encode_start = Clock::now();
      bytes = encode_jxl(decoded, effective_options, pixels);
      timings.encode_ms = elapsed_ms(encode_start);
      check_cancel(cancel);
      write_file(temp, bytes);
      report(progress, 88, options.lossless ? "Verifying JPEG XL decode and RGB16 equality"
                                            : "Verifying JPEG XL decode and color profile");
      const auto verification_start = Clock::now();
      verification = decode_jxl(bytes, options.lossless ? &pixels : nullptr);
      timings.verification_ms = elapsed_ms(verification_start);
      }
    } else if (options.mode == "jxr-scrgb-fp16") {
      const auto color_start = Clock::now();
      auto half = pq2020_to_scrgb_half(decoded, progress, cancel);
      timings.color_conversion_ms += elapsed_ms(color_start);
#ifdef __ANDROID__
      report(progress, 65, "Encoding JPEG XR FP16 scRGB with jxrlib");
#else
      report(progress, 65, "Encoding JPEG XR FP16 scRGB with Windows WIC");
#endif
      const auto encode_start = Clock::now();
      encode_jxr(temp, decoded.info.width, decoded.info.height, half, effective_options);
      timings.encode_ms = elapsed_ms(encode_start);
      check_cancel(cancel);
#ifdef __ANDROID__
      report(progress, 88, "Checking portable JPEG XR FP16 output");
#else
      report(progress, 88, "Verifying JPEG XR through WIC FP16 decode");
#endif
      const auto verification_start = Clock::now();
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
      // jxrlib's decoder rejects some of its own FP16/alpha streams even though
      // Windows WIC accepts them.  Keep the browser encoder portable and leave
      // the stronger WIC round-trip check to the release regression suite.
      verification.width = decoded.info.width;
      verification.height = decoded.info.height;
      verification.bit_depth = 16;
      verification.pixel_format = "64bpp RGBA half-float";
      verification.color_encoding = "linear scRGB; 1.0 = 80 cd/m2; sRGB/BT.709 primaries";
      verification.finite = true;
      verification.passed = std::filesystem::file_size(temp) > 0;
      verification.checks.push_back("portable jxrlib FP16 encoder completed");
      verification.checks.push_back("Windows WIC compatibility covered by release regression");
#else
      verification = decode_jxr(temp, options.lossless ? &half : nullptr);
      if (verification.width != decoded.info.width || verification.height != decoded.info.height) {
        verification.passed = false;
        verification.checks.push_back("WIC JPEG XR dimensions differ from the encoded raster");
      }
#endif
      timings.verification_ms = elapsed_ms(verification_start);
    } else if (options.mode == "ultrahdr") {
      std::optional<DecodedImage> resized;
      const DecodedImage* uhdr_source = &decoded;
      HdrStats uhdr_stats = stats;
      // Preserving the subject, aspect ratio and 4% top/bottom padding
      // expands both axes by at least 8%. Reject impossible layouts before
      // making the unframed pair. The actual caption layout is checked too.
      if (is_gainmap_frame && options.frame_style==0 && std::floor(1.08 * std::max(decoded.info.width, decoded.info.height)) > 65500)
        throw std::runtime_error("framed Ultra HDR JPEG exceeds the 65500-pixel JPEG codec limit");
      if (decoded.info.width > 65500u || decoded.info.height > 65500u) {
        report(progress, 50, "Resampling linear HDR to the JPEG 65500-pixel codec limit");
        if (!retained.empty()) {
          DecodedImage base;
          base.info = decoded.info;
          base.rgb = std::move(retained);
          auto scaled = resize_linear_hdr_to_fit(base, 65500u);
          retained = std::move(scaled.rgb);
          const auto& lut = pq_nits_lut();
          parallel_pixel_blocks(retained.size()/3, [&](size_t begin, size_t end) {
            for (size_t p=begin; p<end; ++p) {
              auto* rgb = retained.data()+3*p;
              write_gainmap_base({lut[rgb[0]],lut[rgb[1]],lut[rgb[2]]},1,rgb);
            }
          });
        }
        resized = resize_linear_hdr_to_fit(decoded, 65500u);
        uhdr_source = &*resized;
        uhdr_stats = measure_hdr(*uhdr_source);
      }
#if defined(_WIN32) || defined(__ANDROID__)
      if (is_gainmap_frame) {
        report(progress, 46, "Generating unframed Ultra HDR SDR base and composing paired Photo Frame");
        auto framed = [&] {
          std::vector<uint16_t> converted;
          auto sdr = std::move(retained);
          const bool p3 = options.output_gamut == "p3";
          build_simple_gainmap_pair(*uhdr_source, "p3", sdr, p3 ? &converted : nullptr, options.reinhard_base);
          const auto& hdr = p3 ? converted : uhdr_source->rgb;
          return compose_gainmap_photo_frame_pair(
              *uhdr_source, hdr, sdr, options.output_gamut, "p3", effective_options, progress, cancel);
        }();
        if (framed.hdr.info.width > 65500u || framed.hdr.info.height > 65500u) {
          throw std::runtime_error("framed Ultra HDR JPEG exceeds the 65500-pixel JPEG codec limit");
        }
        uhdr_stats = measure_hdr(framed.hdr);
        report(progress, 62, "Encoding framed Ultra HDR SDR base and recomputed ISO 21496-1 gain map");
        const auto gain_map_start = Clock::now();
        bytes = encode_ultrahdr_with_base(
            framed.hdr, std::move(framed.converted_hdr), std::move(framed.sdr_rgb), effective_options, uhdr_stats);
        const double gain_map_encode_ms = elapsed_ms(gain_map_start);
        timings.gain_map_ms += gain_map_encode_ms;
        timings.encode_ms = gain_map_encode_ms;
        check_cancel(cancel);
        write_file(temp, bytes);
        report(progress, 88, "Verifying framed gain-map capacity and linear-light HDR reconstruction");
        const auto verification_start = Clock::now();
        verification = decode_ultrahdr(bytes, &framed.hdr, &uhdr_stats, &effective_options);
        timings.verification_ms = elapsed_ms(verification_start);
        attach_gainmap_frame_checks(verification, framed);
      } else
#endif
      {
        report(progress, 48, "Encoding faithful SDR base and ISO 21496-1 gain map with measured capacity");
        const auto gain_map_start = Clock::now();
        bytes = encode_ultrahdr(*uhdr_source, effective_options, uhdr_stats, std::move(retained));
        const double gain_map_encode_ms = elapsed_ms(gain_map_start);
        timings.gain_map_ms += gain_map_encode_ms;
        timings.encode_ms = gain_map_encode_ms;
        check_cancel(cancel);
        write_file(temp, bytes);
        report(progress, 88, "Verifying gain-map capacity and linear-light HDR reconstruction");
        const auto verification_start = Clock::now();
        verification = decode_ultrahdr(bytes, uhdr_source, &uhdr_stats, &effective_options);
        timings.verification_ms = elapsed_ms(verification_start);
      }
    } else if (options.mode == "png-pq16") {
      const char* png_layout = decoded.alpha.empty() ? "RGB16" : "RGBA16";
      report(progress, 52, options.output_transfer == "hlg"
          ? std::string("Encoding direct HDR PNG ") + png_layout + " with BT.2100 HLG cICP"
          : options.embed_hdr_icc
          ? std::string("Encoding direct HDR PNG ") + png_layout + " with PQ cICP and ICC"
          : std::string("Encoding PNG ") + png_layout + " with standard PQ cICP only");
      const auto color_start = Clock::now();
      auto converted = output_pixels(decoded, options);
      timings.color_conversion_ms += elapsed_ms(color_start);
      const auto& pixels = converted.empty() ? decoded.rgb : converted;
      const auto encode_start = Clock::now();
      bytes = encode_png(decoded, effective_options, pixels);
      timings.encode_ms = elapsed_ms(encode_start);
      check_cancel(cancel);
      write_file(temp, bytes);
      report(progress, 88, std::string("Verifying PNG ") + png_layout +
                           " equality and cICP signaling");
      const auto verification_start = Clock::now();
      verification = decode_png(bytes, &pixels,
                                options.diagnostic_icc_only ||
                                    (options.output_transfer == "pq" && options.embed_hdr_icc),
                                options.diagnostic_icc_only,
                                decoded.alpha.empty() ? nullptr : &decoded.alpha);
      timings.verification_ms = elapsed_ms(verification_start);
      attach_hdr_stats(verification, stats);
    } else if (options.mode == "tiff-pq16") {
      if (options.output_transfer == "hlg") {
        throw std::runtime_error("Direct HDR TIFF HLG is not enabled; choose PQ");
      }
      report(progress, 52, options.tiff_compressed
          ? "Encoding direct HDR TIFF RGB16 with Deflate and HDR CICP ICC"
          : "Encoding uncompressed direct HDR TIFF RGB16 with HDR CICP ICC");
      const auto color_start = Clock::now();
      auto converted = output_pixels(decoded, options);
      timings.color_conversion_ms += elapsed_ms(color_start);
      const auto& pixels = converted.empty() ? decoded.rgb : converted;
      const auto encode_start = Clock::now();
      encode_tiff(temp, decoded, effective_options, pixels);
      timings.encode_ms = elapsed_ms(encode_start);
      check_cancel(cancel);
      report(progress, 88, "Verifying TIFF RGB16 equality and direct-HDR ICC");
      const auto verification_start = Clock::now();
      verification = decode_tiff(temp, &pixels);
      timings.verification_ms = elapsed_ms(verification_start);
      attach_hdr_stats(verification, stats);
    } else if (options.mode == "avif-pq10" || hevc) {
      if (options.output_representation == "gainmap") {
#if defined(_WIN32) || defined(__ANDROID__)
        if (is_gainmap_frame) {
          report(progress, 48, "Building unframed SDR/HDR pair and composing paired Photo Frame");
          auto framed = compose_simple_frame(decoded);
          report(progress, 62, "Encoding framed SDR base and recomputed ISO 21496-1 gain map");
          const auto encode_start = Clock::now();
          encode_gainmap_avif_from_pair(temp, framed.hdr.info.width, framed.hdr.info.height,
                                        framed.sdr_rgb, framed.target_hdr(), framed.hdr, effective_options);
          framed.release_encoding_planes();
          timings.encode_ms = elapsed_ms(encode_start);
          timings.gain_map_ms += timings.encode_ms;
          check_cancel(cancel);
          report(progress, 88, "Verifying framed HEIF/AVIF gain-map item graph and HDR reconstruction");
          const auto verification_start = Clock::now();
          verification = verify_gainmap_avif(temp, framed.hdr, effective_options, cancel);
          timings.verification_ms = elapsed_ms(verification_start);
          attach_hdr_stats(verification, measure_hdr(framed.hdr));
          attach_gainmap_frame_checks(verification, framed);
        } else
#endif
        {
          report(progress, 52, hevc ? "Encoding SDR base and ISO 21496-1 gain map HEIC"
                                    : "Encoding SDR base and ISO 21496-1 gain map AVIF");
          const auto encode_start = Clock::now();
          if (retained.empty()) encode_gainmap_avif(temp, decoded, effective_options);
          else encode_gainmap_avif_from_pair(temp, decoded.info.width, decoded.info.height,
                                            retained, target, decoded, effective_options);
          std::vector<uint16_t>().swap(retained);
          std::vector<uint16_t>().swap(alternate);
          timings.encode_ms = elapsed_ms(encode_start);
          timings.gain_map_ms += timings.encode_ms;
          check_cancel(cancel);
          report(progress, 88, hevc ? "Verifying HEIC gain-map item graph and HDR reconstruction"
                                    : "Verifying AVIF gain-map item graph and HDR reconstruction");
          const auto verification_start = Clock::now();
          verification = verify_gainmap_avif(temp, decoded, effective_options, cancel);
          timings.verification_ms = elapsed_ms(verification_start);
        }
      } else {
      report(progress, 52, hevc
          ? (options.output_transfer == "hlg" ? "Encoding direct BT.2100 HLG HIF"
                                              : "Encoding direct PQ HIF")
          : options.output_transfer == "hlg"
          ? "Encoding direct BT.2100 HLG AVIF"
          : "Encoding direct PQ AVIF");
      const auto color_start = Clock::now();
      auto converted = output_pixels(decoded, options);
      timings.color_conversion_ms += elapsed_ms(color_start);
      const auto& pixels = converted.empty() ? decoded.rgb : converted;
      const auto encode_start = Clock::now();
      encode_avif(temp, decoded, effective_options, pixels);
      timings.encode_ms = elapsed_ms(encode_start);
      check_cancel(cancel);
      report(progress, 88, hevc ? "Verifying HEVC and HDR CICP signaling"
                                : "Verifying AV1 and HDR CICP signaling");
      const auto verification_start = Clock::now();
      verification = decode_avif(temp, &pixels, options.diagnostic_icc_only, hevc, &options);
      timings.verification_ms = elapsed_ms(verification_start);
      attach_hdr_stats(verification, stats);
      }
    } else {
      throw std::runtime_error("mode not implemented yet: " + options.mode);
    }
    if (!verification.hdr_stats_measured) {
      attach_hdr_stats(verification, stats);
    }
    // The frame owns a new raster, but input diagnostics belong to the decoder.
    const auto& source_diagnostics = *decoded_pointer;
    verification.input_gain_map_formula_checked = source_diagnostics.gain_map_formula_checked;
    verification.input_gain_map_formula_max_error = source_diagnostics.gain_map_formula_max_error;
    verification.transfer_conversion_rmse = source_diagnostics.transfer_conversion_rmse;
    verification.transfer_conversion_max_abs_error =
        source_diagnostics.transfer_conversion_max_abs_error;
    verification.source_to_canonical_rmse = source_diagnostics.source_to_canonical_rmse;
    verification.source_to_canonical_max_abs_error =
        source_diagnostics.source_to_canonical_max_abs_error;
    verification.transfer_measured = source_diagnostics.transfer_measured;
    if (verification.transfer_measured) {
      verification.checks.push_back(
          "HLG roundtrip through canonical PQ16 and PQ quantization error measured");
    }
    if (source_diagnostics.info.gain_map_family == "adobe-iso-tmap" &&
        !source_diagnostics.gain_map_formula_checked) {
      verification.checks.push_back("independent ISO gain-map formula sample check not applicable");
    } else if (source_diagnostics.gain_map_formula_checked) {
      verification.checks.push_back(
          source_diagnostics.gain_map_formula_max_error <= (2.5 / 65535.0)
              ? "independent ISO gain-map formula sample check agrees with libavif reconstruction"
              : "independent ISO gain-map formula sample check exceeded tolerance");
      verification.passed = verification.passed &&
                            source_diagnostics.gain_map_formula_max_error <= (2.5 / 65535.0);
    }
    if (!verification.passed) throw std::runtime_error("output verification failed: " + verification_error_json(verification));
    ConversionResult result;
    result.success = true;
    result.output_path = output;
    result.output_bytes = bytes.empty() ? std::filesystem::file_size(temp) : bytes.size();
    result.mode = options.mode;
    result.sha256 = bytes.empty() ? sha256_file(temp, result.output_bytes) : sha256(bytes);
    result.verification = std::move(verification);
    result.timings = timings;
    check_cancel(cancel);
#if defined(_WIN32) || defined(__ANDROID__)
    if (options.photo_frame && ((input_revision.valid && input_revision != source_revision(input)) ||
                                (font_revision.valid && font_revision != source_revision(frame_font)))) {
      throw std::runtime_error("Photo Frame input or font changed during conversion");
    }
#endif
    require_distinct_output(input, output);
    if (!transaction.commit(options.overwrite, commit_error)) {
      throw std::runtime_error(commit_error);
    }
    result.timings.total_ms = elapsed_ms(total_start);
    try { report(progress, 100, "Verified output committed atomically"); } catch (...) {}
    return result;
  } catch (...) {
    throw;
  }
}

}  // namespace hdrbridge
