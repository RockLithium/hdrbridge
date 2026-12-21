#include "hdrbridge_core.h"
#include "color/luminance_mapping.h"
#include "color/gamut.h"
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
    const auto luma = [](const std::array<double, 3>& c) {
      return .2627 * c[0] + .6780 * c[1] + .0593 * c[2];
    };
    // At the reference luminance the requested target gives exactly 2x RGB.
    const std::array<double, 3> orange{6000, 3000, 1500};
    const double ref = luma(orange);
    const auto clipped = map_preview_rgb(orange, ref, 2 * ref, .5, 0);
    require(clipped[0] == 10000 && std::abs(clipped[1] - 6000) < 1e-6 &&
            std::abs(clipped[2] - 3000) < 1e-6, "overexposure must clip channels independently");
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
