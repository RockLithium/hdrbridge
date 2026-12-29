#include "finite_float.h"
#include "color/sdr_input.h"
#include "color/input_transform.h"
#include "color/gamut.h"
#include "color/luminance_mapping.h"
#include "color/pq.h"
#include "color/signaling.h"
#include "infrastructure/pixel_workers.h"
#include <lcms2.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>

namespace hdrbridge::detail {
namespace {

constexpr std::array<double, 8> kRec2020{.3127, .3290, .7080, .2920, .1700, .7970, .1310, .0460};

std::array<double, 8> chromaticities(uint16_t primaries) {
  return chromaticities_for_primaries(primaries);
}

double linearize(double value, const SdrColorEncoding& color, size_t channel) {
  if (!std::isfinite(value)) return 0.0;
  value = (value - color.signal_offset) * color.signal_scale;
  const auto tabulated = color.curves[channel];
  if (!tabulated.empty()) {
    const double index = std::clamp(value, 0.0, 1.0) * (tabulated.size() - 1);
    const auto lo = static_cast<size_t>(index);
    const auto hi = std::min(lo + 1, tabulated.size() - 1);
    return std::lerp(tabulated[lo], tabulated[hi], index - lo) / 65535.0;
  }
  if (color.gamma > 0.0) return std::pow(std::max(value, 0.0), color.gamma);
  if (color.transfer == 8) return value;
  if (color.transfer == 11) {
    // IEC 61966-2-4 (xvYCC): symmetric extended-range BT.709 transfer.
    const double mag = std::abs(value);
    const double linear = mag < .081 ? mag / 4.5 : std::pow((mag + .099) / 1.099, 1.0 / .45);
    return std::copysign(linear, value);
  }
  if (color.transfer == 12) {
    // ITU-R BT.1361 extended color gamut transfer.
    if (value < -.02025) return -std::pow((-4.0 * value + .099) / 1.099, 1.0 / .45) / 4.0;
    if (value < .081) return value / 4.5;
    return std::pow((value + .099) / 1.099, 1.0 / .45);
  }
  // Extend the positive transfer by odd symmetry for sub-black channel
  // values. The gamut matrix may bring them back into the output gamut.
  if (value < 0.0 && color.signal_offset > 0.0 && color.transfer != 9 && color.transfer != 10)
    return -linearize(color.signal_offset - value / color.signal_scale, color, channel);
  value = std::max(value, 0.0);
  switch (color.transfer) {
    case 4: return std::pow(value, 2.2);
    case 5: return std::pow(value, 2.8);
    case 7: return value < .0912 ? value / 4.0 : std::pow((value + .1115) / 1.1115, 1.0 / .45);
    case 9: return value == 0.0 ? 0.0 : std::pow(10.0, 2.0 * (value - 1.0));
    case 10: return value == 0.0 ? 0.0 : std::pow(10.0, 2.5 * (value - 1.0));
    case 13: return value <= .04045 ? value / 12.92 : std::pow((value + .055) / 1.055, 2.4);
    case 14: return value < 4.5 * .018053968510807 ? value / 4.5
        : std::pow((value + .09929682680944) / 1.09929682680944, 1.0 / .45);
    case 15: return value < .08145 ? value / 4.5 : std::pow((value + .0993) / 1.0993, 1.0 / .45);
    case 17: return (52.37 / 48.0) * std::pow(value, 2.6);
    default: return value < .081 ? value / 4.5 : std::pow((value + .099) / 1.099, 1.0 / .45);
  }
}

using Profile = std::unique_ptr<void, decltype(&cmsCloseProfile)>;
using Curve = std::unique_ptr<cmsToneCurve, decltype(&cmsFreeToneCurve)>;
using Transform = std::unique_ptr<void, decltype(&cmsDeleteTransform)>;

Profile linear_profile(const std::array<double, 8>& xy) {
  const cmsCIExyY white{xy[0], xy[1], 1.0};
  const cmsCIExyYTRIPLE rgb{{xy[2], xy[3], 1.0}, {xy[4], xy[5], 1.0}, {xy[6], xy[7], 1.0}};
  Curve curve(cmsBuildGamma(nullptr, 1.0), cmsFreeToneCurve);
  cmsToneCurve* curves[]{curve.get(), curve.get(), curve.get()};
  return Profile(curve ? cmsCreateRGBProfile(&white, &rgb, curves) : nullptr, cmsCloseProfile);
}

uint16_t encode_pq(double linear) {
  if (!(linear > 0.0)) return 0u;
  const double nits = linear * kBt2408WhiteNits;
  if (nits >= kPqMaxNits) return 65535u;
  return static_cast<uint16_t>(std::lround(transfer::nits_to_pq(nits) * 65535.0));
}

}  // namespace

SdrColorEncoding sdr_input_color(SourceInfo& info, std::span<const uint8_t> icc_data,
                                 bool prefer_native) {
  SdrColorEncoding result;
  const bool native = info.native_color_present &&
      (specified_cicp(info.native_primaries) || specified_cicp(info.native_transfer));
  const auto icc = parse_icc_signal(icc_data.data(), icc_data.size());
  if (icc.valid && !(native && prefer_native)) {
    result.icc = icc_data;
    info.primaries = icc.primaries;
    info.transfer = icc.transfer ? icc.transfer : icc.sdr_transfer;
    info.resolved_signaling_source = "ICC";
  } else {
    result.primaries = native && specified_cicp(info.native_primaries) ? info.native_primaries : 1;
    result.transfer = native && specified_cicp(info.native_transfer) ? info.native_transfer : 13;
    info.primaries = result.primaries;
    info.transfer = result.transfer;
    const bool inferred = !native || !specified_cicp(info.native_primaries) ||
                          !specified_cicp(info.native_transfer);
    info.resolved_signaling_source = native
        ? (inferred ? "Native + SDR defaults" : "Native") : "Assumed sRGB";
  }
  info.color_signal_kind = info.resolved_signaling_source;
  return result;
}

static void convert_sdr_impl(DecodedImage& image, const SdrColorEncoding& color,
                             const FloatSamples& floating_rgb, bool fp32) {
  if (color.icc.empty() && !supported_sdr_cicp(color.primaries, color.transfer)) {
    throw std::runtime_error("unsupported SDR color primaries or transfer characteristic");
  }
  if (image.info.transfer == 16 || image.info.transfer == 18 ||
      (image.info.native_color_present &&
       (image.info.native_transfer == 16 || image.info.native_transfer == 18))) {
    throw std::runtime_error("source declares PQ or HLG outside a supported Direct HDR representation");
  }
  const size_t count = (floating_rgb.empty() ? image.rgb.size() : floating_rgb.size()) / 3u;
  if (fp32) image.linear.resize(count * 3);
  else if (!floating_rgb.empty()) image.rgb.resize(floating_rgb.size());
  auto store = [&](size_t index, double value) {
    if (fp32) image.linear[index] = finite_float(value * kBt2408WhiteNits);
    else image.rgb[index] = encode_pq(value);
  };
  if (!count) return;
  const bool custom_xy = color.xy != std::array<double, 8>{};
  if (color.icc.empty()) {
    const bool is_rec2020 = !custom_xy && color.primaries == 9;
    const std::array<double, 9> matrix = is_rec2020 ? std::array<double, 9>{}
        : (!custom_xy && color.primaries == 12) ? kP3ToRec2020
        : (!custom_xy && color.primaries == 1) ? kRec709ToRec2020
        : rgb_to_rec2020_matrix(custom_xy ? color.xy : chromaticities(color.primaries));
    // A per-code lookup avoids evaluating three transfer curves per SDR pixel.
    std::array<std::vector<double>, 3> lut;
    const bool per_channel_curves = !color.curves[0].empty();
    if (floating_rgb.empty()) {
      for (size_t c = 0; c < (per_channel_curves ? 3u : 1u); ++c) {
        lut[c].resize(65536);
        for (size_t i = 0; i < lut[c].size(); ++i) lut[c][i] = linearize(i / 65535.0, color, c);
      }
    }
    parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
      for (size_t p = begin; p < end; ++p) {
        std::array<double, 3> rgb;
        for (size_t c = 0; c < 3; ++c) {
          const size_t i = p * 3u + c;
          rgb[c] = floating_rgb.empty() ? lut[per_channel_curves ? c : 0][image.rgb[i]]
                                       : linearize(floating_rgb[i], color, c);
        }
        if (!is_rec2020) {
          rgb = apply_gamut_matrix(matrix, rgb[0], rgb[1], rgb[2]);
        }
        for (size_t c = 0; c < 3; ++c) store(p * 3u + c, rgb[c]);
      }
    });
    return;
  }

  if (color.icc.size() > std::numeric_limits<cmsUInt32Number>::max()) {
    throw std::runtime_error("SDR input ICC profile is too large");
  }
  const auto source = Profile(
      cmsOpenProfileFromMem(color.icc.data(), static_cast<cmsUInt32Number>(color.icc.size())),
      cmsCloseProfile);
  const auto target = linear_profile(kRec2020);
  const auto space = source ? cmsGetColorSpace(source.get()) : cmsSigXYZData;
  const size_t channels = space == cmsSigGrayData ? 1u : 3u;
  Transform transform(source && target && (space == cmsSigRgbData || space == cmsSigGrayData)
      ? cmsCreateTransform(source.get(), channels == 1 ? TYPE_GRAY_FLT : TYPE_RGB_FLT,
                           target.get(), TYPE_RGB_FLT, INTENT_RELATIVE_COLORIMETRIC,
                           cmsFLAGS_NOOPTIMIZE | cmsFLAGS_NOCACHE)
      : nullptr, cmsDeleteTransform);
  if (!transform) throw std::runtime_error("cannot apply SDR input ICC or chromaticities");
  const bool apply_range = color.signal_offset != 0.0 || color.signal_scale != 1.0;
  constexpr size_t block = 2048;
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    std::array<float, block * 3u> samples{}, linear{};
    for (size_t start = begin; start < end; start += block) {
      const size_t size = std::min(end - start, block);
      for (size_t p = 0; p < size; ++p) {
        for (size_t c = 0; c < channels; ++c) {
          const size_t i = (start + p) * 3u + c;
          const double value = floating_rgb.empty() ? image.rgb[i] / 65535.0 : floating_rgb[i];
          const double ranged = std::isfinite(value)
              ? (apply_range ? (value - color.signal_offset) * color.signal_scale : value)
              : 0.0;
          samples[p * channels + c] = static_cast<float>(ranged);
        }
      }
      cmsDoTransform(transform.get(), samples.data(), linear.data(), static_cast<cmsUInt32Number>(size));
      for (size_t i = 0; i < size * 3u; ++i) store(start * 3u + i, linear[i]);
    }
  });
}

void convert_sdr_input(DecodedImage& image, const SdrColorEncoding& color, const FloatSamples& samples) {
  convert_sdr_impl(image, color, samples, false);
}

void decode_sdr_rgb(DecodedImage& image, DecodeOptions options, const SdrColorEncoding& source,
                    const FloatSamples& samples) {
  if (options.color != InputColor{}) return interpret_rgb(image, options, source, samples);
  const bool fp32 = options.working == WorkingFormat::linear_fp32;
  convert_sdr_impl(image, source, samples, fp32);
  if (fp32) std::vector<uint16_t>().swap(image.rgb);
}

void interpret_rgb(DecodedImage& image, DecodeOptions options, const SdrColorEncoding& source,
                   const FloatSamples& samples, const std::array<int, 3>& limited_depths) {
  const auto color = options.color;
  auto tc = color.transfer;
  if (tc == InputTransfer::automatic) {
    if (source.transfer == 16) tc = InputTransfer::st2084;
    else if (source.transfer == 18) tc = InputTransfer::hlg;
    else if (source.transfer == 8 && image.info.asset_kind == "direct-hdr") tc = InputTransfer::linear80;
  }
  const bool auto_sdr = tc == InputTransfer::automatic;
  Profile profile(nullptr, cmsCloseProfile);
  std::array<const cmsToneCurve*, 3> curves{};
  bool gray_profile = false;
  if (!source.icc.empty() && (auto_sdr || color.gamut == InputGamut::automatic)) {
    profile.reset(cmsOpenProfileFromMem(source.icc.data(), static_cast<cmsUInt32Number>(source.icc.size())));
    if (!profile || !cmsIsMatrixShaper(profile.get()))
      throw std::runtime_error("This ICC profile requires both input gamut and transfer overrides");
    gray_profile = cmsGetColorSpace(profile.get()) == cmsSigGrayData;
    if (auto_sdr && gray_profile) {
      const auto* curve = static_cast<const cmsToneCurve*>(cmsReadTag(profile.get(), cmsSigGrayTRCTag));
      if (!curve) throw std::runtime_error("Missing ICC gray curve");
      curves.fill(curve);
    } else if (auto_sdr) {
      constexpr cmsTagSignature tags[]{cmsSigRedTRCTag, cmsSigGreenTRCTag, cmsSigBlueTRCTag};
      for (int c = 0; c < 3; ++c) {
        curves[c] = static_cast<const cmsToneCurve*>(cmsReadTag(profile.get(), tags[c]));
        if (!curves[c]) throw std::runtime_error("Missing ICC channel curve");
      }
    }
  }
  const auto transform = [&] {
    if (color.gamut != InputGamut::automatic)
      return InputTransform({color.gamut, auto_sdr ? InputTransfer::linear203 : tc});
    // A gray profile specifies a neutral axis, without RGB colorants.
    if (gray_profile) return InputTransform({InputGamut::rec2020, tc});
    if (profile) {
      std::array<double, 9> matrix;
      std::array<double, 3> weights;
      if (!icc_rgb_to_rec2020_and_luma(source.icc, matrix, weights))
        throw std::runtime_error("Missing ICC colorants");
      return InputTransform(tc, matrix, weights);
    }
    if (source.xy != std::array<double, 8>{})
      return InputTransform(tc, rgb_to_rec2020_matrix(source.xy), luminance_weights_for_xy(source.xy));
    switch (source.primaries) {
      case 1: return InputTransform({InputGamut::rec709, tc});
      case 9: return InputTransform({InputGamut::rec2020, tc});
      case 12: return InputTransform({InputGamut::p3_d65, tc});
      default: return InputTransform(tc, rgb_to_rec2020_matrix(chromaticities_for_primaries(source.primaries)),
                                     luminance_weights_for_primaries(source.primaries));
    }
  }();
  const size_t size = samples.empty() ? image.rgb.size() : samples.size();
  if (!size || size % 3) throw std::runtime_error("Missing source RGB samples");
  const bool fp32 = options.working == WorkingFormat::linear_fp32;
  if (fp32) image.linear.resize(size);
  else image.rgb.resize(size);
  std::array<double, 3> scale{};
  for (int c = 0; c < 3; ++c)
    scale[c] = limited_depths[c] ? (256.0 - std::ldexp(1.0, 8 - limited_depths[c])) / 219.0 : source.signal_scale;
  const auto signal = [&](double raw, int c) {
    return limited_depths[c] ? raw * scale[c] - 16.0/219.0 : (raw - source.signal_offset) * scale[c];
  };
  std::vector<double> log_lut;
  if (const auto log = transform.camera_log(); log && samples.empty() && size >= 65536 &&
      limited_depths[0] == limited_depths[1] && limited_depths[1] == limited_depths[2]) {
    log_lut.resize(65536);
    for (size_t i = 0; i < log_lut.size(); ++i)
      log_lut[i] = kBt2408WhiteNits * log(signal(i / 65535.0, 0));
  }
  parallel_pixel_blocks(size / 3, [&](size_t begin, size_t end) {
    for (size_t p = begin; p < end; ++p) {
      InputTransform::RGB rgb;
      for (int c = 0; c < 3; ++c) {
        const size_t i = 3*p + c;
        if (!log_lut.empty()) {
          rgb[c] = log_lut[image.rgb[i]];
          continue;
        }
        const double raw = samples.empty() ? image.rgb[i] / 65535.0 : samples[i];
        const double v = signal(raw, c);
        if (!auto_sdr) rgb[c] = v;
        else rgb[c] = kBt2408WhiteNits * (curves[c] ? cmsEvalToneCurveFloat(curves[c], static_cast<float>(v))
                                                   : linearize(raw, source, c));
      }
      rgb = auto_sdr || !log_lut.empty() ? transform.to_rec2020(rgb) : transform(rgb);
      for (int c = 0; c < 3; ++c) {
        if (fp32) image.linear[3*p+c] = finite_float(rgb[c]);
        else image.rgb[3*p+c] = encode_pq(rgb[c] / kBt2408WhiteNits);
      }
    }
  });
  if (fp32) std::vector<uint16_t>().swap(image.rgb);
  image.measured_reference = !auto_sdr && transform.measured_reference();
}

void convert_cmyk_input(DecodedImage& image, const FloatSamples& cmyk_ink_01,
                        std::span<const uint8_t> icc, DecodeOptions options) {
  if (image.info.color_signaling_conflict ||
      (image.info.native_color_present && hdr_transfer(image.info.native_transfer)) ||
      (image.info.icc_present && hdr_transfer(image.info.icc_transfer))) {
    throw std::runtime_error("CMYK color model conflicts with PQ/HLG HDR transfer tag");
  }
  if (icc.empty()) {
    throw std::runtime_error("CMYK profile required");
  }
  if (icc.size() > std::numeric_limits<cmsUInt32Number>::max()) {
    throw std::runtime_error("CMYK ICC profile is too large");
  }
  const auto source = Profile(
      cmsOpenProfileFromMem(icc.data(), static_cast<cmsUInt32Number>(icc.size())),
      cmsCloseProfile);
  if (!source || cmsGetColorSpace(source.get()) != cmsSigCmykData) {
    throw std::runtime_error("CMYK profile required (embedded ICC is not a CMYK profile)");
  }
  const size_t pixel_count = static_cast<size_t>(image.info.width) * image.info.height;
  if (cmyk_ink_01.size() % 4u != 0u || cmyk_ink_01.size() / 4u != pixel_count) {
    throw std::runtime_error("CMYK input buffer size does not match image dimensions");
  }
  const auto target = linear_profile(kRec2020);
  Transform transform(target
      ? cmsCreateTransform(source.get(), TYPE_CMYK_FLT, target.get(), TYPE_RGB_FLT,
                           INTENT_RELATIVE_COLORIMETRIC,
                           cmsFLAGS_NOOPTIMIZE | cmsFLAGS_NOCACHE | cmsFLAGS_BLACKPOINTCOMPENSATION)
      : nullptr, cmsDeleteTransform);
  if (!transform) throw std::runtime_error("cannot create CMYK ICC color transform");
  const size_t count = pixel_count;
  const bool fp32 = options.working == WorkingFormat::linear_fp32;
  if (fp32) image.linear.resize(count * 3u);
  else image.rgb.resize(count * 3u);
  constexpr size_t block = 2048;
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    std::array<float, block * 4u> cmyk_pct{};
    std::array<float, block * 3u> linear{};
    for (size_t start = begin; start < end; start += block) {
      const size_t size = std::min(end - start, block);
      for (size_t i = 0; i < size * 4u; ++i) {
        const float v = cmyk_ink_01[start * 4u + i];
        // LittleCMS TYPE_CMYK_FLT uses ink percentage [0.0, 100.0].
        cmyk_pct[i] = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) * 100.0f : 0.0f;
      }
      cmsDoTransform(transform.get(), cmyk_pct.data(), linear.data(), static_cast<cmsUInt32Number>(size));
      for (size_t i = 0; i < size * 3u; ++i) {
        if (fp32) image.linear[start * 3u + i] = finite_float(linear[i] * 203.0);
        else image.rgb[start * 3u + i] = encode_pq(linear[i]);
      }
    }
  });
  image.info.asset_kind = "non-HDR";
  image.info.color_model = "CMYK";
  image.info.resolved_signaling_source = image.info.color_signal_kind = "ICC";
  image.info.full_range = image.info.range_known = true;
}

bool icc_rgb_to_rec2020_and_luma(std::span<const uint8_t> icc,
                                 std::array<double, 9>& out_matrix,
                                 std::array<double, 3>& out_luma_weights) {
  if (icc.empty() || icc.size() > std::numeric_limits<cmsUInt32Number>::max()) return false;
  const auto source = Profile(
      cmsOpenProfileFromMem(icc.data(), static_cast<cmsUInt32Number>(icc.size())),
      cmsCloseProfile);
  if (!source || cmsGetColorSpace(source.get()) != cmsSigRgbData) return false;
  const auto* r = static_cast<const cmsCIEXYZ*>(cmsReadTag(source.get(), cmsSigRedColorantTag));
  const auto* g = static_cast<const cmsCIEXYZ*>(cmsReadTag(source.get(), cmsSigGreenColorantTag));
  const auto* b = static_cast<const cmsCIEXYZ*>(cmsReadTag(source.get(), cmsSigBlueColorantTag));
  if (!r || !g || !b) return false;
  // Build linear proxy from the profile's own chromaticity (via unit primaries transform).
  const auto target = linear_profile(kRec2020);
  if (!target) return false;
  Curve linear_trc(cmsBuildGamma(nullptr, 1.0), cmsFreeToneCurve);
  if (!linear_trc) return false;
  cmsHPROFILE linear_src_raw = cmsCreateProfilePlaceholder(nullptr);
  if (!linear_src_raw) return false;
  Profile linear_src(linear_src_raw, cmsCloseProfile);
  cmsSetProfileVersion(linear_src.get(), 4.3);
  cmsSetDeviceClass(linear_src.get(), cmsSigDisplayClass);
  cmsSetColorSpace(linear_src.get(), cmsSigRgbData);
  cmsSetPCS(linear_src.get(), cmsSigXYZData);
  const cmsCIEXYZ* d50 = cmsD50_XYZ();
  cmsWriteTag(linear_src.get(), cmsSigMediaWhitePointTag, d50);
  cmsWriteTag(linear_src.get(), cmsSigRedColorantTag, r);
  cmsWriteTag(linear_src.get(), cmsSigGreenColorantTag, g);
  cmsWriteTag(linear_src.get(), cmsSigBlueColorantTag, b);
  cmsWriteTag(linear_src.get(), cmsSigRedTRCTag, linear_trc.get());
  cmsWriteTag(linear_src.get(), cmsSigGreenTRCTag, linear_trc.get());
  cmsWriteTag(linear_src.get(), cmsSigBlueTRCTag, linear_trc.get());
  Transform xform(cmsCreateTransform(linear_src.get(), TYPE_RGB_FLT,
                                     target.get(), TYPE_RGB_FLT,
                                     INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_NOOPTIMIZE),
                  cmsDeleteTransform);
  if (!xform) return false;
  const std::array<float, 9> basis{1, 0, 0, 0, 1, 0, 0, 0, 1};
  std::array<float, 9> cols{};
  cmsDoTransform(xform.get(), basis.data(), cols.data(), 3);
  out_matrix = {
      cols[0], cols[3], cols[6],
      cols[1], cols[4], cols[7],
      cols[2], cols[5], cols[8],
  };
  // Recover unadapted source-white luminance weights by inverting the profile's
  // chromatic adaptation tag (chad: XYZ_src -> XYZ_D50). Using D50-adapted
  // rXYZ/gXYZ/bXYZ directly biases HLG OOTF for D65 wide-gamut profiles
  // such as Adobe RGB.
  std::array<double, 3> luma_y{r->Y, g->Y, b->Y};
  const auto apply_row1_luma = [&](double row1_0, double row1_1, double row1_2) {
    const double yr = row1_0 * r->X + row1_1 * r->Y + row1_2 * r->Z;
    const double yg = row1_0 * g->X + row1_1 * g->Y + row1_2 * g->Z;
    const double yb = row1_0 * b->X + row1_1 * b->Y + row1_2 * b->Z;
    if (yr >= 0.0 && yg >= 0.0 && yb >= 0.0 &&
        std::isfinite(yr + yg + yb) && yr + yg + yb > 1e-12) {
      luma_y = {yr, yg, yb};
    }
  };
  const auto* chad = static_cast<const cmsCIEXYZ*>(cmsReadTag(source.get(), cmsSigChromaticAdaptationTag));
  if (chad) {
    const double m00 = chad[0].X, m01 = chad[0].Y, m02 = chad[0].Z;
    const double m10 = chad[1].X, m11 = chad[1].Y, m12 = chad[1].Z;
    const double m20 = chad[2].X, m21 = chad[2].Y, m22 = chad[2].Z;
    const double c00 =  (m11 * m22 - m12 * m21);
    const double c01 = -(m10 * m22 - m12 * m20);
    const double c02 =  (m10 * m21 - m11 * m20);
    const double det = m00 * c00 + m01 * c01 + m02 * c02;
    if (std::abs(det) > 1e-12) {
      const double inv = 1.0 / det;
      // Second row of inv(chad) maps D50 XYZ -> unadapted source-white Y.
      apply_row1_luma(c01 * inv,
                      (m00 * m22 - m02 * m20) * inv,
                      -(m00 * m12 - m02 * m10) * inv);
    }
  } else if (const auto* wtpt = static_cast<const cmsCIEXYZ*>(
                 cmsReadTag(source.get(), cmsSigMediaWhitePointTag))) {
    // Legacy ICC v2 profiles often omit chad while storing the native illuminant
    // (e.g. D65 for Adobe RGB) in wtpt and D50-adapted colorants in rXYZ/gXYZ/bXYZ.
    // Only unadapt when wtpt differs from D50 and the colorants actually sum to D50.
    const double wsum = wtpt->X + wtpt->Y + wtpt->Z;
    const double csum_x = r->X + g->X + b->X;
    const double csum_y = r->Y + g->Y + b->Y;
    const double csum_z = r->Z + g->Z + b->Z;
    const bool colorants_are_d50 =
        std::abs(csum_x - d50->X) < 0.01 &&
        std::abs(csum_y - d50->Y) < 0.01 &&
        std::abs(csum_z - d50->Z) < 0.01;
    if (colorants_are_d50 && wsum > 1e-6 && wtpt->Y > 1e-6) {
      const double d50_sum = d50->X + d50->Y + d50->Z;
      const double d50_x = d50->X / d50_sum;
      const double d50_y = d50->Y / d50_sum;
      const double wx = wtpt->X / wsum;
      const double wy = wtpt->Y / wsum;
      if (std::abs(wx - d50_x) > 1e-4 || std::abs(wy - d50_y) > 1e-4) {
        const auto unadapt = bradford_adaptation_matrix(d50_x, d50_y, wx, wy);
        apply_row1_luma(unadapt[3], unadapt[4], unadapt[5]);
      }
    }
  }
  const double sum = luma_y[0] + luma_y[1] + luma_y[2];
  out_luma_weights = sum > 1e-12
      ? std::array<double, 3>{luma_y[0] / sum, luma_y[1] / sum, luma_y[2] / sum}
      : transfer::kRec2020LumaWeights;
  return true;
}

bool convert_hdr_with_icc_to_rec2020_pq(DecodedImage& image, std::span<const uint8_t> icc,
                                        uint16_t transfer, const FloatSamples& floating_rgb) {
  std::array<double, 9> matrix{};
  std::array<double, 3> luma_weights{};
  if (!icc_rgb_to_rec2020_and_luma(icc, matrix, luma_weights)) return false;
  if (!floating_rgb.empty()) image.rgb.resize(floating_rgb.size());
  const size_t count = image.rgb.size() / 3u;
  if (!count) return true;
  const auto& lut = pq_nits_lut();
  parallel_pixel_blocks(count, [&](size_t begin, size_t end) {
    for (size_t p = begin; p < end; ++p) {
      std::array<double, 3> nits{};
      if (transfer == 18) {
        const std::array<double, 3> sig{
            floating_rgb.empty() ? image.rgb[p * 3u + 0u] / 65535.0 : static_cast<double>(floating_rgb[p * 3u + 0u]),
            floating_rgb.empty() ? image.rgb[p * 3u + 1u] / 65535.0 : static_cast<double>(floating_rgb[p * 3u + 1u]),
            floating_rgb.empty() ? image.rgb[p * 3u + 2u] / 65535.0 : static_cast<double>(floating_rgb[p * 3u + 2u])};
        nits = transfer::hlg_to_linear_nits(sig, luma_weights);
      } else {
        for (size_t c = 0; c < 3; ++c) {
          nits[c] = floating_rgb.empty()
              ? lut[image.rgb[p * 3u + c]]
              : transfer::pq_to_nits(static_cast<double>(floating_rgb[p * 3u + c]));
        }
      }
      const auto rec2020 = apply_gamut_matrix(matrix, nits[0], nits[1], nits[2]);
      for (size_t c = 0; c < 3; ++c) {
        image.rgb[p * 3u + c] = static_cast<uint16_t>(std::llround(
            transfer::nits_to_pq(std::clamp(rec2020[c], 0.0, kPqMaxNits)) * 65535.0));
      }
    }
  });
  return true;
}

}  // namespace hdrbridge::detail
