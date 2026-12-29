#include "hdrbridge_core.h"
#include "finite_float.h"
#include "color/luminance_mapping.h"
#include "color/gamut.h"
#include "color/input_transform.h"
#include "color/sdr_input.h"
#include "image/hdr_stats.h"
#include "color/pq.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace hdrbridge;

static void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

int main() try {
  {
    std::array<InputColor, 3> draft{{{}, {InputGamut::rec2020, InputTransfer::hlg},
                                    {InputGamut::rec709, InputTransfer::hlg}}};
    auto selection = InputSelection::read(draft);
    require(!selection.transfer && !selection.gamut, "mixed nonpreset selection");
    selection.gamut = InputGamut::p3_d65;
    require(selection.update(draft[0]).transfer == InputTransfer::automatic &&
            selection.update(draft[2]).transfer == InputTransfer::hlg, "preserve mixed transfers");
    require(input_color_name(draft[2]) == "sRGB / Rec.709 / HLG", "custom input pair");
    struct LogReference {
      InputTransfer transfer;
      double black, gray18, white90;
    };
    constexpr LogReference camera_codes[] = {
        {InputTransfer::apple_log, .150476452, .488272459, .681686796},
        {InputTransfer::logc3, .092809, .391006832, .559431892},
        {InputTransfer::logc4, .092864125, .278395837, .417959359},
        {InputTransfer::film_gen5, .092465753, .383561644, .521383526},
        {InputTransfer::canon_log2, .092864125, .398254693, .562304265},
        {InputTransfer::canon_log3, .12512219, .343389370, .564473583},
        {InputTransfer::dlog, .0929, .398764556, .572944426},
        {InputTransfer::flog, .092864, .459318459, .689503346},
        {InputTransfer::flog2, .092864, .391007242, .557132364},
        {InputTransfer::llog, .09, .435313904, .619557106},
        {InputTransfer::log3g10, .091551488, .333332912, .483360528},
        {InputTransfer::nlog, .124372628, .363667770, .589634333},
        {InputTransfer::slog3, 95./1023, 420./1023, .584452842},
        {InputTransfer::vlog, .125, .423311449, .588167438},
    };
    for (const auto& preset : input_presets) {
      require(input_preset(preset.color) == &preset, "ambiguous preset");
      if (preset.color == InputColor{}) continue;
      const detail::InputTransform decode(preset.color);
      const auto tc = preset.color.transfer;
      const auto code = std::find_if(std::begin(camera_codes), std::end(camera_codes),
                                     [&](auto ref) { return ref.transfer == tc; });
      if (code != std::end(camera_codes)) {
        require(decode.measured_reference(), "camera log must use measured luminance");
        for (const auto [value, expected] : {std::pair{code->black, 0.}, std::pair{code->gray18, 36.54},
                                             std::pair{code->white90, 182.7}})
          for (double c : decode({value,value,value}))
            require(std::abs(c - expected) < .005, preset.name);
        continue;
      }
      const double unit = tc == InputTransfer::intermediate ? .513837 :
          tc == InputTransfer::acescc || tc == InputTransfer::acescct ? 9.72 / 17.52 : 1.;
      const auto white = decode({unit,unit,unit});
      const double reference = preset.color.transfer == InputTransfer::st2084 ? 10000 :
          preset.color.transfer == InputTransfer::hlg ? 1000 :
          preset.color.transfer == InputTransfer::linear80 ? 80 : 203;
      for (double c : white) require(std::abs(c - reference) < .001, "input white adaptation");
    }
    const detail::InputTransform cc({InputGamut::rec2020, InputTransfer::acescc});
    const detail::InputTransform cct({InputGamut::rec2020, InputTransfer::acescct});
    const auto a = cc({(9.72 - 16) / 17.52, (9.72 - 15) / 17.52, 2});
    require(std::abs(cc({-.822136104, 0, 0})[0] / 203 + .00425632625) < 1e-8,
            "Resolve signed ACEScc");
    const auto b = cct({.0729055341958355, .155251141552511, 0});
    require(std::abs(a[0]) < 1e-12 && std::abs(a[1] - 203. / 32768) < 1e-12 &&
            a[2] == 203. * 65504, "ACEScc toe and ceiling");
    require(std::abs(b[0]) < 1e-12 && std::abs(b[1] - 203. / 128) < 1e-12 &&
            b[2] < 0, "ACEScct linear toe");
    const detail::InputTransform apple2({InputGamut::apple_wg, InputTransfer::apple_log});
    const auto blue = apple2({.150476452, .150476452, .681686796});
    require(std::abs(blue[0] + 23.21747) < .001 && std::abs(blue[1] + 31.67470) < .001 &&
            std::abs(blue[2] - 198.43740) < .001, "Apple Log 2 blue in linear Rec.2020");
    const detail::InputTransform p3({InputGamut::p3_d65, InputTransfer::srgb});
    require(p3({1,0,0})[2] < 0, "keep signed P3 residual before storage");
    const detail::InputTransform bmd({InputGamut::blackmagic, InputTransfer::linear203});
    for (double channel : bmd({1,1,1}))
      require(std::abs(channel - 203) < 1e-10, "Bradford adaptation must preserve neutral white");
  }
  {
    // Both sides of the LUT threshold must expand the range once, before decoding.
    const DecodeOptions opts{{InputGamut::sgamut3_cine, InputTransfer::slog3}, WorkingFormat::linear_fp32};
    detail::DecodedImage ramp;
    ramp.rgb.resize(65536 * 3);
    for (size_t i = 0; i < ramp.rgb.size(); ++i) ramp.rgb[i] = static_cast<uint16_t>(i);
    detail::DecodedImage pixel;
    pixel.rgb = {0, 31567, 65535};
    std::copy(pixel.rgb.begin(), pixel.rgb.end(), ramp.rgb.begin());
    detail::interpret_rgb(pixel, opts, {}, {}, {10,10,10});
    detail::interpret_rgb(ramp, opts, {}, {}, {10,10,10});
    require(pixel.measured_reference == true && ramp.measured_reference == true,
            "camera log must use measured luminance with and without the LUT");
    require(pixel.linear.size() == 3 && ramp.linear.size() == 65536 * 3 &&
            std::equal(pixel.linear.begin(), pixel.linear.end(), ramp.linear.begin()) &&
            pixel.linear[0] < 0 && pixel.linear[2] > 10000, "camera log table lost range or gamut");
  }
  {
    const float limit = std::numeric_limits<float>::max();
    const detail::InputTransform hlg({InputGamut::rec2020, InputTransfer::hlg});
    const detail::InputTransform pq({InputGamut::rec2020, InputTransfer::st2084});
    require(finite_float(hlg({14,14,14})[0]) == limit &&
            finite_float(pq({2,-2,0})[1]) == -limit && finite_float(NAN) == 0, "extended transfer overflow");
    std::vector<float> highlights(3, limit);
    detail::LuminanceParams lift;
    lift.mode = "mult";
    lift.multiplier = 50;
    require(!detail::apply_linear_luminance_mapping(highlights, lift, limit) &&
            detail::resolve_target_peak_nits(lift, limit / 2, true) == limit,
            "multiplier must stop at the FP32 ceiling");
    require(detail::measure_linear_luminance(highlights, {}).reference() == limit, "saturated FP32 reference");
  }
  {
    std::vector<float> rgb{12000,12000,12000, -5,-2,0};
    const auto stats = detail::measure_linear_luminance(rgb, {});
    detail::LuminanceParams params;
    params.mode = "mult";
    require(stats.reference() == 12000 && !detail::apply_linear_luminance_mapping(rgb, params, stats.reference()),
            "linear identity must preserve superwhite");
    params.multiplier = 2;
    require(detail::apply_linear_luminance_mapping(rgb, params, stats.reference()) &&
            rgb[0] == 24000 && rgb[3] == -5 && rgb[4] == -2, "extended PQ and nonpositive Y");
    detail::DecodedImage image;
    image.info.width = 2;
    image.info.height = 1;
    image.linear = rgb;
    require(detail::measure_hdr(image).p9999_nits == 24000, "linear percentile clipped to PQ ceiling");
    rgb = {8000,-1,0};
    params.color_boost = 1;
    detail::apply_linear_luminance_mapping(rgb, params, .2627 * 8000 - .678);
    require(rgb[0] == 16000 && rgb[1] == -2 && rgb[2] == 0, "ICtCp must retain out-of-range residuals");
  }
  {
    const auto luma = [](const std::array<double, 3>& c) {
      return .2627 * c[0] + .6780 * c[1] + .0593 * c[2];
    };
    // At the reference luminance the requested target gives exactly 2x RGB.
    const std::array<double, 3> orange{6000, 3000, 1500};
    const double ref = luma(orange);
    const auto clipped = map_preview_rgb(orange, ref, 2 * ref, .5, 0);
    require(clipped[0] == 10000 && std::abs(clipped[1] - 6000) < 1e-6 &&
            std::abs(clipped[2] - 3000) < 1e-6, "overexposure must clip channels independently");
    const auto over = map_preview_rgb(orange, ref / 2, 10000, .5, 0);
    require(over[0] == 10000 && over[1] == 10000 && over[2] > 7000,
            "super-peak brightness must scale RGB before channel clipping");
    const auto red = map_preview_rgb({1000,0,0}, 1000, 2000, .5, 1);
    const auto plain = map_preview_rgb({1000,0,0}, 1000, 2000, .5, 0);
    require(std::abs(red[0] - plain[0]) < 1e-6 && red[1] == 0 && red[2] == 0,
            "negative channels must be clipped before restoring luminance");
    for (double target : {4658., 8931.}) {
      const auto a = map_preview_rgb({0,0,1000}, 1000, target - 2, .5, 1);
      const auto b = map_preview_rgb({0,0,1000}, 1000, target + 2, .5, 1);
      for (size_t c = 0; c < 3; ++c)
        require(std::abs(a[c] - b[c]) < 5, "blue must not jump at a signed luminance zero crossing");
      require(std::abs(luma(b) - luma(map_preview_rgb({0,0,1000}, 1000, target + 2, .5, 0))) < 1e-6,
              "boost must restore luminance before peak clipping");
    }
  }
  {
    double dp = 0.0;
    const double lifted = detail::map_luminance_nits(203.0, 500.0, 1000.0, 0.50, dp);
    const double back = detail::map_luminance_nits(lifted, 1000.0, 500.0, 0.50, dp);
    require(lifted > 203.0 && std::abs(back - 203.0) < 1e-4, "luminance map inverse round-trip failed");
    detail::DecodedImage img;
    img.info.width = 4; img.info.height = 1;
    img.rgb = {50000,50000,50000, 38000,38000,38000, 38000,38000,38000, 38000,38000,38000};
    img.alpha = {0, 65535, 65535, 65535};
    const double p_alpha = detail::measure_hdr_luminance(img).p9995;
    img.alpha.clear();
    const double p_opaque = detail::measure_hdr_luminance(img).p9995;
    require(p_alpha < p_opaque, "P99.95 must weight transparent pixels by alpha");
  }
  {
    detail::DecodedImage image;
    image.info.width = image.info.height = 100;
    image.rgb.assign(30000, 0);
    image.rgb[0] = image.rgb[1] = image.rgb[2] = 40000;
    const auto sparse = detail::measure_hdr_luminance(image);
    require(sparse.p9995 == 0.0, "sparse image has a valid zero percentile");
    detail::LuminanceParams params;
    params.mode = "nits";
    params.target_nits = 203;
    const auto& lut = detail::pq_nits_lut();
    require(sparse.reference() == double(float(lut[40000])), "zero percentile uses visible maximum");
    const auto mapped = map_preview_rgb({lut[40000], lut[40000], lut[40000]},
                                        sparse.reference(), 203, .5, 0);
    require(detail::apply_luminance_mapping(image, params, sparse.reference()), "map isolated highlight");
    require(image.rgb[0] == std::llround(detail::forward_pq(mapped[0]) * 65535),
            "zero percentile preview and export must share the mapping");
    image.rgb.assign(30000, 0);
    require(detail::measure_hdr_luminance(image).reference() == 0.0 &&
            !detail::apply_luminance_mapping(image, params, 0.0), "black has no usable reference");
    for (double input : {60.0, 10.0, 0.1, 0.0000001}) {
      for (double target : {0.0, input * .5, input, input * 2, 80.0}) {
        double delta = 0;
        const auto y = detail::map_luminance_nits(input, input, target, .5, delta);
        const auto rgb = map_preview_rgb({input, input, input}, input, target, .5, 0);
        require(std::abs(y - target) < 1e-8 && std::abs(rgb[1] - target) < 1e-8,
                "dark reference must reach absolute target in both directions");
      }
      params.mode = "mult";
      for (double mult : {0.0, .01, .25, 1.0, 2.0}) {
        params.multiplier = mult;
        require(detail::resolve_target_peak_nits(params, input) == input * mult,
                "dark reference must retain its requested multiplier");
      }
      const auto code = static_cast<uint16_t>(std::llround(detail::forward_pq(input) * 65535));
      image.rgb.assign(30000, code);
      const auto ref = detail::measure_hdr_luminance(image).reference();
      params.multiplier = 1;
      require(ref > 0 && !detail::apply_luminance_mapping(image, params, ref) && image.rgb[0] == code,
              "1x is bit-exact for dark HDR");
      params.multiplier = 2;
      require(detail::apply_luminance_mapping(image, params, ref) &&
              image.rgb[0] == std::llround(detail::forward_pq(2 * ref) * 65535),
              "2x maps the dark reference without a minimum target or dead band");
    }
    // A zero target maps the percentile to black, not the entire raster.
    image.rgb.assign(30000, 32768);
    std::fill_n(image.rgb.begin(), 3, 60000);
    const auto stats = detail::measure_hdr_luminance(image);
    require(stats.reference() == double(float(lut[32768])) && stats.maximum > stats.reference(),
            "rare highlight must remain above P99.95");
    const auto highlight = map_preview_rgb({lut[60000], lut[60000], lut[60000]},
                                           stats.reference(), 0, .5, 0);
    require(highlight[0] > 0 && highlight[0] < lut[60000], "preview must retain excess PQ above P99.95");
    for (const auto* mode : {"mult", "nits"}) {
      auto photo = image;
      params.mode = mode;
      params.multiplier = 0;
      params.target_nits = 0;
      require(detail::apply_luminance_mapping(photo, params, stats.reference()) &&
              photo.rgb[0] == std::llround(detail::forward_pq(highlight[0]) * 65535) &&
              photo.rgb[0] > 0 && photo.rgb[3] == 0,
              "0x and 0 nits must map P99.95 to black and preserve the excess highlight");
    }
    image.rgb.assign(30000, 44000);
    require(detail::measure_hdr_luminance(image).p9995 == double(float(lut[44000])), "flat high-word bucket");
    std::atomic_bool cancel{true};
    bool stopped = false;
    try { (void)detail::measure_hdr_luminance(image, &cancel); }
    catch (const std::exception&) { stopped = true; }
    require(stopped, "percentile calculation must honor cancellation");
    bool invalid = false;
    try { (void)detail::rgb_to_rec2020_matrix({.3127,.329,.64,.33,.64,.33,.15,.06}); }
    catch (const std::runtime_error&) { invalid = true; }
    require(invalid, "reject degenerate color primaries");
  }
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
