#include "codecs/exr.h"

#include <OpenEXR/ImfChannelList.h>
#include <OpenEXR/ImfChromaticitiesAttribute.h>
#include <OpenEXR/ImfFloatAttribute.h>
#include <OpenEXR/ImfFrameBuffer.h>
#include <OpenEXR/ImfHeader.h>
#include <OpenEXR/ImfInputPart.h>
#include <OpenEXR/ImfIntAttribute.h>
#include <OpenEXR/ImfMultiPartInputFile.h>
#include <OpenEXR/ImfOutputFile.h>
#include <OpenEXR/ImfPartType.h>
#include <OpenEXR/ImfStringAttribute.h>
#include <OpenEXR/ImfThreading.h>

#include <charconv>
#include <cstring>

#include "color/input_transform.h"
#include "color/pq.h"
#include "finite_float.h"
#include "infrastructure/pixel_workers.h"
#include "infrastructure/progress.h"
#include "metadata/exif_payload.h"

namespace hdrbridge::detail {
namespace {
namespace ex = OPENEXR_IMF_NAMESPACE;
void configure_threads() {
  static std::once_flag once;
  std::call_once(once, [] { ex::setGlobalThreadCount(codec_background_workers()); });
}

using XY = std::array<double, 8>;
struct Space {
  std::string key, name, id;
  XY xy;
  uint16_t primaries = 0;
};
// Only entries with an output key can be selected by the encoder.
const Space spaces[]{
    {"rec2020", "Linear Rec.2020", "lin_rec2020_scene", chromaticities_for_primaries(9), 9},
    {"aces", "ACES", "lin_ap0_scene", kAP0},
    {"acescg", "ACEScg", "lin_ap1_scene", kAP1},
    {"p3", "Linear Display P3", "lin_p3d65_scene", chromaticities_for_primaries(12), 12},
    {"prophoto", "Linear ProPhoto RGB", "", kROMM},
    {"srgb", "Linear sRGB / Rec.709", "lin_rec709_scene", chromaticities_for_primaries(1), 1},
    {"", "Linear Adobe RGB (1998)", "lin_adobergb_scene", kAdobeRGB},
    {"", "Linear DaVinci Wide Gamut", "", kDWG},
    {"", "Linear DCI-P3", "", chromaticities_for_primaries(11), 11},
    {"", "Linear BT.470M", "", chromaticities_for_primaries(4), 4},
    {"", "Linear BT.470BG", "", chromaticities_for_primaries(5), 5},
    {"", "Linear SMPTE 170M / 240M", "", chromaticities_for_primaries(6), 6},
    {"", "Linear Film", "", chromaticities_for_primaries(8), 8},
    {"", "CIE 1931 XYZ", "", chromaticities_for_primaries(10), 10},
    {"", "Linear EBU Tech 3213", "", chromaticities_for_primaries(22), 22}};

std::string filename(const std::filesystem::path& path) {
  auto utf = path.u8string();
  return {utf.begin(), utf.end()};
}

std::string interop_id(const ex::Header& h) {
  const auto* id = h.findTypedAttribute<ex::StringAttribute>("colorInteropID");
  if (!id) return {};
  auto value = id->value();
  if (value.size() >= 4 && value[1] == 0 && value[2] == 0 && value[3] == 0 &&
      static_cast<unsigned char>(value[0]) == value.size() - 4)
    value.erase(0, 4);
  if (value == "Linear Rec. 2020") return "Linear Rec.2020";
  if (value == "Linear sRGB / Rec. 709") return "Linear sRGB / Rec.709";
  return value;
}

bool aces_container(const ex::Header& h) {
  const auto* flag = h.findTypedAttribute<ex::IntAttribute>("acesImageContainerFlag");
  return flag && flag->value() == 1;
}

XY resolve_space(const ex::Header& first, const ex::Header& h, SourceInfo& info) {
  XY xy = chromaticities_for_primaries(1);
  info.resolved_signaling_source.clear();
  auto consider = [&](const XY& candidate, const char* source) {
    if (info.resolved_signaling_source.empty()) {
      xy = candidate;
      info.resolved_signaling_source = source;
    } else if (!std::equal(xy.begin(), xy.end(), candidate.begin(),
                           [](double a, double b) { return std::abs(a - b) <= .001; })) {
      info.color_signaling_conflict = true;
    }
  };
  if (aces_container(first) || aces_container(h)) consider(kAP0, "acesImageContainerFlag");
  auto consider_id = [&](const ex::Header& header) {
    const auto id = interop_id(header);
    if (id.empty()) return;
    for (const auto& s : spaces) {
      if (id == s.name || id == s.id) {
        consider(s.xy, "colorInteropID");
        break;
      }
    }
  };
  consider_id(first);
  if (&first != &h) consider_id(h);
  if (auto attr = h.findTypedAttribute<ex::ChromaticitiesAttribute>("chromaticities")) {
    const auto& c = attr->value();
    consider({c.white.x, c.white.y, c.red.x, c.red.y, c.green.x, c.green.y, c.blue.x, c.blue.y},
             "chromaticities");
  }
  info.profile = "Custom linear RGB";
  for (const auto& s : spaces) {
    if (std::equal(xy.begin(), xy.end(), s.xy.begin(),
                   [](double a, double b) { return std::abs(a - b) <= 1e-4; })) {
      info.profile = s.name;
      info.primaries = s.primaries;
      break;
    }
  }
  return xy;
}

struct Layer {
  int part = -1;
  std::string prefix;
  bool grey = false;
};

Layer select_layer(ex::MultiPartInputFile& file) {
  const bool aces = aces_container(file.header(0));
  if (!aces && interop_id(file.header(0)) == "data")
    throw std::runtime_error("OpenEXR contains only non-color data");
  Layer best;
  int score = -1;
  for (int p = 0; p < file.parts(); ++p) {
    const auto& h = file.header(p);
    if (h.hasType() && ex::isDeepData(h.type())) continue;
    if (p && !aces_container(h) && interop_id(h) == "data") continue;
    const auto& channels = h.channels();
    for (auto i = channels.begin(); i != channels.end(); ++i) {
      std::string name = i.name();
      auto prefix = name.substr(0, name.rfind('.') + 1);
      bool grey = name == prefix + "Y";
      if (!grey && (name != prefix + "R" || !channels.findChannel(prefix + "G") ||
                    !channels.findChannel(prefix + "B")))
        continue;
      auto label = prefix.empty() && h.hasName() ? h.name() + "." : prefix;
      int rank = grey ? 2 : 12;
      if (label.empty())
        rank += 6;
      else if (label == "beauty." || label == "Beauty." || label == "RGBA." || label == "RGB.")
        rank += 5;
      else if (label == "left." || label == "Left.")
        rank += 4;
      if (h.hasView() && h.view() == "right") rank -= 2;
      if (rank > score) {
        score = rank;
        best = {p, prefix, grey};
      }
    }
  }
  if (best.part < 0) throw std::runtime_error("No flat RGB or Y layer in OpenEXR");
  return best;
}

int extent(int lo, int hi) {
  auto n = int64_t(hi) - lo + 1;
  if (n < 1 || n > INT_MAX / 16) throw std::runtime_error("Invalid EXR window");
  return int(n);
}

// OpenEXR RgbaYca reconstruction taps at odd offsets 1 through 13.
template<class T>
double interpolate_chroma(const T* line, size_t stride, int pos, int length) {
  constexpr double taps[]{.627123, -.186077, .087929, -.043159, .019597, -.007540, .002128};
  double sum = 0;
  for (int k = 0; k < 7; ++k) {
    const auto left = size_t(std::max(0, pos / 2 - k));
    const auto right = size_t(std::min(length / 2 - 1, pos / 2 + k + 1));
    sum += taps[k] * (double(line[left * stride]) + double(line[right * stride]));
  }
  return sum;
}

void reconstruct_chroma(float* pixels, int w, int height, int channel, std::atomic_bool* cancel) {
  // Expand backwards into the unused slots of the existing interleaved buffer.
  parallel_row_blocks(height / 2, w, [&](size_t begin, size_t end) {
    for (size_t j = begin; j < end; ++j) {
      check_cancel(cancel);
      auto* row = pixels + 3 * j * w + channel;
      for (int x = w - 2; x >= 0; x -= 2)
        row[3 * x] = finite_float(row[3 * (x / 2)]);
      for (int x = 1; x < w; x += 2)
        row[3 * x] = finite_float(interpolate_chroma(row, 6, x, w));
    }
  });
}

DecodedImage load(const std::filesystem::path& path, DecodeOptions options, std::atomic_bool* cancel,
                  bool header_only, Verification* verify) {
  configure_threads();
  ex::MultiPartInputFile file(filename(path).c_str());
  auto layer = select_layer(file);
  ex::InputPart part(file, layer.part);
  const auto& h = part.header();
  const auto& dw = h.dataWindow();
  const auto& view = h.displayWindow();
  int w = extent(dw.min.x, dw.max.x), height = extent(dw.min.y, dw.max.y);
  DecodedImage d;
  auto& info = d.info;
  info.path = path;
  info.format = "OpenEXR";
  info.width = extent(view.min.x, view.max.x);
  info.height = extent(view.min.y, view.max.y);
  info.asset_kind = "direct-hdr";
  info.color_signal_kind = "OpenEXR";
  info.transfer = 8;
  info.full_range = info.range_known = true;
  auto xy = resolve_space(file.header(0), h, info);
  float white = kBt2408WhiteNits;
  if (auto l = h.findTypedAttribute<ex::FloatAttribute>("whiteLuminance");
      l && std::isfinite(l->value()) && l->value() > 0)
    white = l->value();
  char digits[32];
  const auto end = std::to_chars(digits, digits + sizeof digits, white).ptr;
  info.native_color_description = info.profile + " (" + std::string(digits, end) + " nit)";
  info.native_color_present = !info.resolved_signaling_source.empty();
  if (!info.native_color_present) info.resolved_signaling_source = "Assumed linear BT.709 RGB";
  if (info.native_color_present) {
    info.native_primaries = info.primaries;
    info.native_transfer = 8;
    info.native_full_range = info.native_range_known = true;
  }
  info.codec = "OpenEXR ";
  std::string compression;
  ex::getCompressionNameFromId(h.compression(), compression);
  info.codec += compression;
  if (file.parts() > 1 || !layer.prefix.empty()) info.codec += " part " + std::to_string(layer.part);
  if (!layer.prefix.empty()) info.codec += " " + layer.prefix.substr(0, layer.prefix.size() - 1);
  auto channel = [&](const char* key) { return h.channels().findChannel(layer.prefix + key); };
  bool yc = layer.grey && channel("RY") && channel("BY");
  bool alpha = channel("A") != nullptr;
  info.has_alpha = alpha || dw.min.x > view.min.x || dw.min.y > view.min.y || dw.max.x < view.max.x ||
                   dw.max.y < view.max.y;
  info.chroma = layer.grey ? (yc ? "Y/RY/BY" : "Y") : "RGB";
  info.color_model = layer.grey && !yc ? "Gray" : "RGB";
  std::array<std::string, 4> keys{"R", "G", "B", "A"};
  if (layer.grey) keys = {"Y", "RY", "BY", "A"};
  std::array<const ex::Channel*, 4> channels{};
  bool mixed = false;
  auto type = channel(keys[0].c_str())->type;
  for (int i = 0; i < 4; ++i) {
    if ((i == 3 && !alpha) || (layer.grey && !yc && (i == 1 || i == 2))) {
      keys[i].clear();
      continue;
    }
    keys[i] = layer.prefix + keys[i];
    const auto& c = h.channels()[keys[i]];
    channels[i] = &c;
    if ((c.xSampling != 1 || c.ySampling != 1) &&
        !(yc && (i == 1 || i == 2) && c.xSampling == 2 && c.ySampling == 2))
      throw std::runtime_error("Unsupported EXR channel sampling");
    mixed |= type != c.type;
    info.bit_depth = std::max(info.bit_depth, c.type == ex::HALF ? 16u : 32u);
    info.is_float |= c.type != ex::UINT;
  }
  info.pixel_format = info.chroma + (alpha ? "A " : " ") +
                      (mixed               ? "mixed"
                       : type == ex::FLOAT ? "FP32"
                       : type == ex::HALF  ? "FP16"
                                           : "UINT");
  auto metadata = [&](const char* key, std::vector<uint8_t>& data) {
    if (auto attr = h.findTypedAttribute<ex::StringAttribute>(key)) {
      const auto& str = attr->value();
      size_t start = 0;
      if (str.size() >= 4) {
        uint32_t n;
        std::memcpy(&n, str.data(), 4);
        if (n == str.size() - 4) start = 4;
      }
      data.assign(str.begin() + start, str.end());
    }
    return !data.empty();
  };
  info.xmp_present = metadata("adobe:xmp", d.xmp);
  info.exif_present = metadata("hdrbridgeExif", d.exif);
  info.xmp_status = info.xmp_present ? "present" : "absent";
  info.exif_status = info.exif_present ? "present" : "absent";
  if (header_only) return d;
  const size_t count = size_t(info.width) * info.height;
  const bool fp = options.working == WorkingFormat::linear_fp32;
  if (!verify) {
    if (count > SIZE_MAX / 12) throw std::runtime_error("EXR image too large");
    if (fp)
      d.linear.resize(count * 3);
    else
      d.rgb.resize(count * 3);
    if (info.has_alpha) d.alpha.resize(count);
  }
  auto color = options.color;
  const bool automatic = color.transfer == InputTransfer::automatic;
  if (automatic) color.transfer = InputTransfer::linear203;
  // Only bypass the matrix for exact Rec.2020 coordinates at EXR header precision.
  const auto rec2020 = chromaticities_for_primaries(9);
  if (color.gamut == InputGamut::automatic &&
      std::equal(xy.begin(), xy.end(), rec2020.begin(),
                 [](double a, double b) { return float(a) == float(b); }))
    color.gamut = InputGamut::rec2020;
  const auto weights = luminance_weights_for_xy(xy);
  if (yc && std::abs(weights[1]) < 1e-12) throw std::runtime_error("Invalid EXR chroma weights");
  const auto transform = color.gamut == InputGamut::automatic
                             ? InputTransform(color.transfer, rgb_to_rec2020_matrix(xy), weights)
                             : InputTransform(color);
  d.measured_reference = transform.measured_reference();
  if (options.color != InputColor{}) info.interpretation = input_color_name(options.color);
  if (verify) {
    verify->width = info.width;
    verify->height = info.height;
    verify->bit_depth = info.bit_depth;
    verify->pixel_format = info.pixel_format;
    verify->color_encoding = info.native_color_description;
    verify->min_value = INFINITY;
    verify->max_value = -INFINITY;
  }
  check_cancel(cancel);
  const size_t samples = size_t(w) * height;
  const int components = layer.grey && !yc ? 1 : 3;
  const bool in_place = fp && !verify && components == 3 && dw == view && !yc;
  const bool subsampled = yc && (channels[1]->xSampling == 2 || channels[2]->xSampling == 2);
  auto decode = [&]<class T>() {
    std::vector<T> storage, coverage;
    if (!in_place) storage.resize(samples * components);
    if (alpha) coverage.resize(samples);
    T* pixels = storage.data();
    if constexpr (std::is_same_v<T, float>) {
      if (in_place) pixels = d.linear.data();
    }
    ex::FrameBuffer fb;
    for (int i = 0; i < 4; ++i) {
      if (!channels[i]) continue;
      const auto& c = *channels[i];
      const size_t stride = sizeof(T) * (i == 3 ? 1 : components);
      fb.insert(keys[i],
                ex::Slice::Make(sizeof(T) == 2 ? ex::HALF : ex::FLOAT, i == 3 ? coverage.data() : pixels + i,
                                dw, stride, stride * w, c.xSampling, c.ySampling));
    }
    part.setFrameBuffer(fb);
    part.readPixels(dw.min.y, dw.max.y);
    if constexpr (std::is_same_v<T, float>) {
      if (subsampled && !verify) {
        for (int i : {1, 2})
          if (channels[i]->xSampling == 2) reconstruct_chroma(pixels, w, height, i, cancel);
      }
    }
    std::mutex range_mutex;
    parallel_row_blocks(height, w, [&](size_t begin, size_t end) {
      double low = INFINITY, high = -INFINITY;
      for (size_t j = begin; j < end; ++j) {
        check_cancel(cancel);
        const int y = dw.min.y + int(j);
        for (int x = 0; x < w; ++x) {
          std::array<double, 4> v{0, 0, 0, 1};
          for (int i = 0; i < 4; ++i) {
            if (!channels[i]) continue;
            const auto& c = *channels[i];
            double value;
            if (i == 3) {
              value = float(coverage[j * w + x]);
            } else if (!verify && c.ySampling == 2) {
              const auto* column = pixels + 3 * x + i;
              value = j % 2 ? interpolate_chroma(column, 3 * w, int(j), height)
                            : float(column[(j / 2) * w * 3]);
            } else {
              value = float(pixels[((j / c.ySampling) * w + x / c.xSampling) * components + i]);
            }
            if (verify) {
              if (!std::isfinite(value)) throw std::runtime_error("Nonfinite OpenEXR sample");
              low = std::min(low, value);
              high = std::max(high, value);
            }
            v[i] = finite_float(value) / (c.type == ex::UINT ? 4294967295. : 1.);
          }
          if (verify || !view.intersects(Imath::V2i(dw.min.x + x, y))) continue;
          size_t n = size_t(y - view.min.y) * info.width + (dw.min.x + x - view.min.x);
          if (layer.grey) {
            double l = v[0], r = yc ? (v[1] + 1) * l : l, b = yc ? (v[2] + 1) * l : l;
            v[0] = r;
            v[1] = yc ? (l - r * weights[0] - b * weights[2]) / weights[1] : l;
            v[2] = b;
          }
          double scale = automatic ? white / kBt2408WhiteNits : 1.;
          if (info.has_alpha) {
            const auto a = uint16_t(std::lround(std::clamp(v[3], 0., 1.) * 65535));
            d.alpha[n] = a;
            if (a) scale *= 65535. / a;
            else if (v[0] == 0 && v[1] == 0 && v[2] == 0) {
              if (in_place) std::fill_n(d.linear.data() + 3 * n, 3, 0.f);
              continue;
            }
          }
          auto rgb = transform({v[0] * scale, v[1] * scale, v[2] * scale});
          for (int i = 0; i < 3; ++i) {
            if (fp)
              d.linear[3 * n + i] = finite_float(rgb[i]);
            else
              d.rgb[3 * n + i] = uint16_t(std::lround(forward_pq(finite_float(rgb[i])) * 65535));
          }
        }
      }
      if (verify) {
        std::lock_guard lock(range_mutex);
        verify->min_value = std::min(verify->min_value, low);
        verify->max_value = std::max(verify->max_value, high);
      }
    });
  };
  if (!mixed && type == ex::HALF && !in_place && !subsampled)
    decode.template operator()<Imath::half>();
  else
    decode.template operator()<float>();

  // Populate the packed bit mask after parallel writes to avoid shared-word races.
  if (!verify && alpha) {
    for (size_t n = 0; n < count; ++n) {
      if (d.alpha[n]) continue;
      const auto nonzero = [n](const auto& rgb) {
        return rgb[3 * n] != 0 || rgb[3 * n + 1] != 0 || rgb[3 * n + 2] != 0;
      };
      if (fp ? nonzero(d.linear) : nonzero(d.rgb)) {
        if (d.additive_alpha.empty()) d.additive_alpha.resize(count);
        d.additive_alpha[n] = true;
      }
    }
  }
  if (verify) {
    verify->passed = verify->range_measured = true;
    verify->checks.push_back("Decoded OpenEXR layer and checked finite channel values");
  }
  return d;
}
}  // namespace

DecodedImage read_exr(const std::filesystem::path& path, DecodeOptions opts, std::atomic_bool* cancel,
                      bool header_only) {
  return load(path, opts, cancel, header_only, nullptr);
}

Verification verify_exr(const std::filesystem::path& path, std::atomic_bool* cancel) {
  Verification v;
  load(path, {}, cancel, false, &v);
  return v;
}

void write_exr(const std::filesystem::path& path, const DecodedImage& d, const ConversionOptions& o,
               std::atomic_bool* cancel) {
  auto s = std::find_if(std::begin(spaces), std::end(spaces),
                        [&](auto& item) { return !item.key.empty() && item.key == o.output_gamut; });
  if (s == std::end(spaces) || o.output_transfer == "hlg")
    throw std::runtime_error("Invalid linear EXR output space");
  const auto& xy = s->xy;
  const auto matrix = s->key == "rec2020" ? std::array<double, 9>{1, 0, 0, 0, 1, 0, 0, 0, 1}
                                          : invert_gamut_matrix(rgb_to_rec2020_matrix(xy));
  int w = d.info.width, h = d.info.height;
  ex::Header header(w, h);
  header.compression() = o.exr_compressed ? ex::ZIP_COMPRESSION : ex::NO_COMPRESSION;
  header.zipCompressionLevel() = std::clamp(o.exr_compression_level, 1, 9);
  auto point = [&](int i) { return Imath::V2f(float(xy[i]), float(xy[i + 1])); };
  header.insert("chromaticities",
                ex::ChromaticitiesAttribute(ex::Chromaticities(point(2), point(4), point(6), point(0))));
  header.insert("whiteLuminance", ex::FloatAttribute(float(kBt2408WhiteNits)));
  if (!s->id.empty()) header.insert("colorInteropID", ex::StringAttribute(s->id));
  if (s->key == "aces" && !o.exr_float && !o.exr_compressed)
    header.insert("acesImageContainerFlag", ex::IntAttribute(1));
  int channels = d.alpha.empty() ? 3 : 4;
  const char* names[]{"R", "G", "B", "A"};
  auto type = o.exr_float ? ex::FLOAT : ex::HALF;
  for (int i = 0; i < channels; ++i) header.channels().insert(names[i], ex::Channel(type));
  auto metadata = [&](const char* key, const std::vector<uint8_t>& data) {
    if (!data.empty()) header.insert(key, ex::StringAttribute(std::string(data.begin(), data.end())));
  };
  if (o.copy_exif && !d.exif.empty()) metadata("hdrbridgeExif", exif_tiff_payload(d.exif, w, h));
  if (o.copy_xmp) metadata("adobe:xmp", d.xmp);
  configure_threads();
  ex::OutputFile file(filename(path).c_str(), header);
  const auto& lut = pq_nits_lut();
  auto encode = [&]<class T>() {
    const size_t stride = sizeof(T) * channels;
    std::vector<T> buf(size_t(w) * channels * h);
    parallel_row_blocks(h, w, [&](size_t begin, size_t end) {
      for (size_t y = begin; y < end; ++y) {
        check_cancel(cancel);
        for (size_t p = y * w; p < (y + 1) * w; ++p) {
          auto src = [&](int c) {
            return d.linear.empty() ? lut[d.rgb[p * 3 + c]] : double(d.linear[p * 3 + c]);
          };
          auto rgb = apply_gamut_matrix(matrix, src(0), src(1), src(2));
          double a = channels == 4 ? d.alpha[p] / 65535. : 1.;
          if (channels == 4) buf[p * channels + 3] = T(float(a));
          if (channels == 4 && !d.additive_alpha.empty() && d.additive_alpha[p]) a = 1;
          for (int c = 0; c < 3; ++c) {
            auto value = finite_float(rgb[c] * a / kBt2408WhiteNits);
            if constexpr (sizeof(T) == 2) value = std::clamp(value, -65504.f, 65504.f);
            buf[p * channels + c] = T(value);
          }
        }
      }
    });
    check_cancel(cancel);
    ex::FrameBuffer fb;
    for (int c = 0; c < channels; ++c)
      fb.insert(names[c], ex::Slice::Make(type, buf.data() + c, {0, 0}, w, h, stride, stride * w));
    file.setFrameBuffer(fb);
    file.writePixels(h);
  };
  if (o.exr_float)
    encode.template operator()<float>();
  else
    encode.template operator()<Imath::half>();
}
}  // namespace hdrbridge::detail
