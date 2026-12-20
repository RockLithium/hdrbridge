#include "photo_frame/photo_frame.h"
#include "photo_frame/frame_composite.h"
#include "photo_frame/frame_exif.h"
#include "canonical/cache.h"
#include "canonical/input.h"
#include "codecs/avif.h"
#include "codecs/png.h"
#include "codecs/ultrahdr.h"
#include "codecs/uhdr_helpers.h"
#include "color/gamut.h"
#include "color/pq.h"
#include "infrastructure/source_revision.h"
#include "infrastructure/pixel_workers.h"
#include "infrastructure/progress.h"
#include "infrastructure/timing.h"
#include "infrastructure/files.h"
#include "infrastructure/output_transaction.h"
#include "diagnostics/digest.h"
#include <lcms2.h>
#include <csetjmp>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <limits>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__ANDROID__)
#include <fstream>
#endif
#include <stdexcept>
#include <jpeglib.h>
#include <ultrahdr/ultrahdrcommon.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#define NANOSVG_IMPLEMENTATION
#include "nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvgrast.h"

namespace hdrbridge::detail {

struct FramePair {
  DecodedImage hdr;
  std::vector<frame::Pixel> sdr; // linear Rec.2020, in units of 203 nits
  int origin_x=0, origin_y=0, source_w=0, source_h=0;
  unsigned interior_error=0, decoration_error=0;
};

struct FrameLogo {
  std::string svg;
  std::string signature;
};

static FrameLogo frame_load_logo(const std::filesystem::path& folder,const std::string& key) {
  if(key.empty() || folder.empty())return {};
  const auto path=folder/(key+"-w.svg");
  if(!std::filesystem::exists(path))return {};
  const auto bytes=read_file(path);
  if(bytes.empty() || bytes.size()>1024*1024)throw std::runtime_error("invalid camera logo size");
  return {std::string(bytes.begin(),bytes.end()),sha256(bytes)};
}

static std::array<float, 3> gamut_convert_linear_203(
    float r, float g, float b,
    const std::string& src_gamut, const std::string& dst_gamut) {
  if (src_gamut == dst_gamut) return {r, g, b};
  std::array<double, 3> r20{r, g, b};
  if (src_gamut == "p3") r20 = apply_gamut_matrix(kP3ToRec2020, r, g, b);
  else if (src_gamut == "rec709") r20 = apply_gamut_matrix(kRec709ToRec2020, r, g, b);
  if (dst_gamut == "rec2020") {
    return {static_cast<float>(r20[0]), static_cast<float>(r20[1]), static_cast<float>(r20[2])};
  }
  const auto out = dst_gamut == "p3"
      ? apply_gamut_matrix(kRec2020ToP3, r20[0], r20[1], r20[2])
      : apply_gamut_matrix(kRec2020ToRec709, r20[0], r20[1], r20[2]);
  return {static_cast<float>(out[0]), static_cast<float>(out[1]), static_cast<float>(out[2])};
}

static const std::array<double, 4097>& srgb_encode_sqrt_lut() {
  static const std::array<double, 4097> lut = [] {
    std::array<double, 4097> t{};
    const double u_min = std::sqrt(0.0031308);
    const double u_span = 1.0 - u_min;
    for (size_t i = 0; i <= 4096; ++i) {
      const double u = u_min + (static_cast<double>(i) / 4096.0) * u_span;
      const double v = u * u;
      t[i] = 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
    }
    return t;
  }();
  return lut;
}

static uint16_t encode_srgb16(double linear) {
  if (!(linear > 0.0)) return 0;
  const double v = std::min(linear, 1.0);
  if (v <= 0.0031308) {
    return static_cast<uint16_t>(std::lround(std::clamp(12.92 * v, 0.0, 1.0) * 65535.0));
  }
  if (v >= 1.0) return 65535;
  static const double kUMin = std::sqrt(0.0031308);
  static const double kInvUSpan = 4096.0 / (1.0 - kUMin);
  const double pos = std::clamp((std::sqrt(v) - kUMin) * kInvUSpan, 0.0, 4096.0);
  const size_t idx = std::min<size_t>(static_cast<size_t>(pos), 4095u);
  const double frac = pos - static_cast<double>(idx);
  const auto& lut = srgb_encode_sqrt_lut();
  const double srgb = lut[idx] + (lut[idx + 1] - lut[idx]) * frac;
  return static_cast<uint16_t>(std::lround(std::clamp(srgb, 0.0, 1.0) * 65535.0));
}

static const std::array<float, 65536>& srgb16_to_linear_lut() {
  static const std::array<float, 65536> lut = [] {
    std::array<float, 65536> t{};
    for (size_t i = 0; i < 65536; ++i) {
      const double v = static_cast<double>(i) / 65535.0;
      t[i] = static_cast<float>(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
    }
    return t;
  }();
  return lut;
}

static float decode_srgb16(uint16_t code) {
  return srgb16_to_linear_lut()[code];
}

static bool decode_utf8_next(const std::string& text, size_t& i, int& out_cp) {
  if (i >= text.size()) return false;
  const unsigned char a = static_cast<unsigned char>(text[i++]);
  if (a < 0x80) {
    out_cp = a;
    return true;
  }
  int c = a;
  int extra = 0;
  if ((a & 0xe0) == 0xc0) { c = a & 0x1f; extra = 1; }
  else if ((a & 0xf0) == 0xe0) { c = a & 0x0f; extra = 2; }
  else if ((a & 0xf8) == 0xf0) { c = a & 0x07; extra = 3; }
  else return false;
  for (int j = 0; j < extra; ++j) {
    if (i >= text.size()) return false;
    const unsigned char cont = static_cast<unsigned char>(text[i++]);
    if ((cont & 0xc0) != 0x80) return false;
    c = (c << 6) | (cont & 0x3f);
  }
  if ((extra == 1 && c < 0x80) || (extra == 2 && c < 0x800) ||
      (extra == 3 && c < 0x10000) || c > 0x10ffff ||
      (c >= 0xd800 && c <= 0xdfff)) {
    return false;
  }
  out_cp = c;
  return true;
}

static uint16_t encode_pq16_from_203(float linear_203) {
  return static_cast<uint16_t>(std::lround(65535.0 * transfer::nits_to_pq(std::max(0.0f, linear_203) * 203.0)));
}

struct FrameRow { std::vector<int> text; float scale; int width; int height; int ascent; };

struct FrameLayout {
  stbtt_fontinfo font{};
  std::vector<FrameRow> rows;
  std::vector<uint8_t> logo_alpha;
  int logo_width = 0, logo_height = 0, logo_gap = 0;
  int ow = 0, oh = 0, ox = 0, oy = 0, contentx = 0;
  float cw = 0.0f;
};

// The layout preserves subject resolution and aspect ratio even for long
// panoramas. Check the actual working set before allocating full-size planes.
static void check_frame_storage(int w, int h, int ow, int oh, bool paired) {
  uint64_t available = std::numeric_limits<size_t>::max();
#ifdef _WIN32
  MEMORYSTATUSEX mem{};
  mem.dwLength = sizeof(mem);
  if (GlobalMemoryStatusEx(&mem))
    available = std::min<uint64_t>(available, std::min(mem.ullAvailPageFile, mem.ullAvailVirtual));
#elif defined(__ANDROID__)
  std::ifstream mem("/proc/meminfo");
  std::string key, units;
  uint64_t kb;
  while (mem >> key >> kb >> units) {
    if (key == "MemAvailable:") {
      available = std::min<uint64_t>(available, kb * 1024);
      break;
    }
  }
#endif
  // Background, mask, shadow, working SDR and one or three RGB16 outputs.
  const uint64_t dst_bytes = 2 * sizeof(frame::Pixel) + 2 * sizeof(float) + (paired ? 18 : 6);
  const uint64_t src_bytes = 2 * sizeof(frame::Pixel);
  const uint64_t src = uint64_t(w) * h, dst = uint64_t(ow) * oh;
  if (src > available / src_bytes || dst > (available - src * src_bytes) / dst_bytes)
    throw std::runtime_error("insufficient memory for Photo Frame layout");
}

static void resolve_caption_glyph(const stbtt_fontinfo& font, int& c, bool automatic) {
  if (stbtt_FindGlyphIndex(&font, c)) return;
  // Camera strings can contain symbols outside the bundled font. Use the
  // same visible substitution for automatic captions in preview and export.
  if (automatic && stbtt_FindGlyphIndex(&font, '?')) {
    c = '?';
    return;
  }
  throw std::runtime_error("frame font does not support a caption character (Unicode code point " +
                           std::to_string(c) + ")");
}

static FrameLayout compute_frame_layout(int w, int h,
                                        const std::vector<uint8_t>& font_bytes,
                                        const std::string& caption1,
                                        const std::string& caption2,
                                        const FrameLogo& logo, const ConversionOptions& options) {
  FrameLayout layout;
  if (w <= 0 || h <= 0 || h > std::numeric_limits<int>::max() / 4)
    throw std::runtime_error("invalid Photo Frame dimensions");
  if (font_bytes.empty()) throw std::runtime_error("frame font is missing");
  if (!stbtt_InitFont(&layout.font, font_bytes.data(), stbtt_GetFontOffsetForIndex(font_bytes.data(), 0)))
    throw std::runtime_error("invalid frame font");
  auto utf8 = [](const std::string& text) {
    std::vector<int> out;
    for (size_t i = 0; i < text.size();) {
      int c = 0;
      if (!decode_utf8_next(text, i, c)) {
        throw std::runtime_error("invalid UTF-8 frame caption");
      }
      out.push_back(c);
    }
    return out;
  };
  if (!logo.svg.empty()) {
    auto svg = logo.svg; svg.push_back(0);
    std::unique_ptr<NSVGimage, decltype(&nsvgDelete)> image(nsvgParse(svg.data(), "px", 96), nsvgDelete);
    if (!image || !image->shapes || !std::isfinite(image->width) || !std::isfinite(image->height) ||
        image->width <= 0 || image->height <= 0)
      throw std::runtime_error("invalid camera logo SVG");
    const float scale = stbtt_ScaleForPixelHeight(&layout.font, .03f * h);
    int ascent = 0;
    for (const char c : std::string("QSOPNYuiyl90")) {
      int x0, y0, x1, y1;
      stbtt_GetCodepointBitmapBox(&layout.font, c, scale, scale, &x0, &y0, &x1, &y1);
      ascent = std::max(ascent, -y0);
    }
    layout.logo_height = std::max(1, ascent);
    const double lw = std::ceil(layout.logo_height * double(image->width) / image->height);
    if (lw > 65500) throw std::runtime_error("camera logo aspect ratio is too large");
    layout.logo_width = std::max(1, int(lw));
    layout.logo_gap = caption1.empty() ? 0 : std::max(1, int(std::lround(.009f * h)));
    std::unique_ptr<NSVGrasterizer, decltype(&nsvgDeleteRasterizer)> rasterizer(
        nsvgCreateRasterizer(), nsvgDeleteRasterizer);
    if (!rasterizer) throw std::runtime_error("cannot create camera logo renderer");
    std::vector<uint8_t> rgba(size_t(layout.logo_width) * layout.logo_height * 4);
    nsvgRasterize(rasterizer.get(), image.get(), 0, 0, float(layout.logo_height) / image->height,
                  rgba.data(), layout.logo_width, layout.logo_height, layout.logo_width * 4);
    layout.logo_alpha.resize(size_t(layout.logo_width) * layout.logo_height);
    for (size_t i = 0; i < layout.logo_alpha.size(); ++i) layout.logo_alpha[i] = rgba[i * 4 + 3];
  }
  auto make_row = [&](const std::string& text, float size, bool automatic) {
    if (text.empty()) return;
    float scale = stbtt_ScaleForPixelHeight(&layout.font, size);
    int asc = 0, desc = 0, gap = 0;
    stbtt_GetFontVMetrics(&layout.font, &asc, &desc, &gap);
    auto codepoints = utf8(text);
    for (int& c : codepoints) resolve_caption_glyph(layout.font, c, automatic);
    float width = 0;
    for (size_t i = 0; i < codepoints.size(); ++i) {
      int advance = 0, bearing = 0;
      stbtt_GetCodepointHMetrics(&layout.font, codepoints[i], &advance, &bearing);
      width += advance * scale;
      if (i + 1 < codepoints.size())
        width += stbtt_GetCodepointKernAdvance(&layout.font, codepoints[i], codepoints[i + 1]) * scale;
    }
    if (!(width >= 0 && double(width) < std::numeric_limits<int>::max() / 2))
      throw std::runtime_error("Photo Frame caption too wide");
    layout.rows.push_back({codepoints, scale, int(std::ceil(width)) + 60,
                           int(std::ceil(std::max(size, (asc - desc) * scale))),
                           int(std::ceil(asc * scale))});
  };
  if (caption1.empty() && layout.logo_width) {
    const float size = .03f * h, scale = stbtt_ScaleForPixelHeight(&layout.font, size);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&layout.font, &asc, &desc, &gap);
    layout.rows.push_back({{}, scale, 60, int(std::ceil(std::max(size, (asc - desc) * scale))),
                           int(std::ceil(asc * scale))});
  } else {
    make_row(caption1, .03f * h, options.frame_caption1.empty());
  }
  if (layout.logo_width && !layout.rows.empty())
    layout.rows.front().width += layout.logo_width + layout.logo_gap;
  make_row(caption2, .022f * h, options.frame_caption2.empty());
  layout.cw = float(w);
  int row_height = 0;
  for (auto& row : layout.rows) { layout.cw = std::max(layout.cw, float(row.width)); row_height += row.height; }
  float ch = layout.rows.empty() ? float(h) : std::max(float(h), float(int(std::floor(1.04f * h)) + row_height));
  float pad = .04f * h, ratio = float(w) / h, a = layout.cw + 2 * pad, z = ch + 2 * pad;
  float raww = std::max(a, z * ratio), rawh = std::max(z, a / ratio);
  if (!(raww >= 1 && rawh >= 1 && double(raww) <= std::numeric_limits<int>::max() &&
        double(rawh) <= std::numeric_limits<int>::max()))
    throw std::runtime_error("Photo Frame dimensions exceed the supported range");
  layout.ow = int(std::floor(raww));
  layout.oh = int(std::floor(rawh));
  layout.contentx = int(std::floor(pad + (raww - a) / 2));
  layout.oy = int(std::floor(pad + (rawh - z) / 2));
  layout.ox = layout.contentx + int(std::floor((layout.cw - w) / 2));
  return layout;
}

template <typename BlendFn>
static void draw_frame_overlay(const FrameLayout& layout, int h, BlendFn&& blend_pixel) {
  int row_y = layout.oy + int(std::floor(1.04f * h));
  size_t row_index = 0;
  for (const auto& row : layout.rows) {
    float cursor = layout.contentx + (layout.cw - row.width) * .5f + 30;
    if (row_index == 0 && layout.logo_width) {
      const int lx = int(std::lround(cursor));
      const int ly = int(std::lround(row_y + row.ascent - layout.logo_height + .03f * layout.logo_height));
      for (int y = 0; y < layout.logo_height; ++y) {
        for (int x = 0; x < layout.logo_width; ++x) {
          const int px = lx + x, py = ly + y;
          if (px < 0 || py < 0 || px >= layout.ow || py >= layout.oh) continue;
          const float alpha = layout.logo_alpha[size_t(y) * layout.logo_width + x] / 255.f;
          if (alpha == 0.f) continue;
          blend_pixel(size_t(py) * layout.ow + px, alpha);
        }
      }
      cursor += layout.logo_width + layout.logo_gap;
    }
    for (size_t ci = 0; ci < row.text.size(); ++ci) {
      int c = row.text[ci];
      int gw = 0, gh = 0, xoff = 0, yoff = 0;
      unsigned char* glyph = stbtt_GetCodepointBitmap(&layout.font, 0, row.scale, c, &gw, &gh, &xoff, &yoff);
      int gx = int(std::floor(cursor)) + xoff, gy = row_y + row.ascent + yoff;
      for (int y = 0; y < gh; ++y) {
        for (int x = 0; x < gw; ++x) {
          int px = gx + x, py = gy + y;
          if (px < 0 || py < 0 || px >= layout.ow || py >= layout.oh) continue;
          const float alpha = glyph[y * gw + x] / 255.f;
          if (alpha == 0.f) continue;
          blend_pixel(size_t(py) * layout.ow + px, alpha);
        }
      }
      stbtt_FreeBitmap(glyph, nullptr);
      int advance = 0, bearing = 0;
      stbtt_GetCodepointHMetrics(&layout.font, c, &advance, &bearing);
      cursor += advance * row.scale;
      if (ci + 1 < row.text.size())
        cursor += stbtt_GetCodepointKernAdvance(&layout.font, c, row.text[ci + 1]) * row.scale;
    }
    row_y += row.height;
    ++row_index;
  }
}

static void resolve_frame_assets(const DecodedImage& source,
                                 const ConversionOptions& options,
                                 std::vector<uint8_t>& font_bytes,
                                 std::string& c1, std::string& c2,
                                 FrameLogo& logo) {
  if (options.frame_font_path.empty()) throw std::runtime_error("photo frame requires a font path");
  font_bytes = read_file(std::filesystem::u8path(options.frame_font_path));
  const auto fields = frame_exif::caption_fields(source.exif, source.xmp);
  auto captions = frame_exif::captions(fields);
  const auto key = frame_exif::camera_logo_key(fields.value("Make", std::string{}),
                                               fields.value("Model", std::string{}));
  std::filesystem::path logo_folder;
  if (!options.frame_logo_path.empty()) {
    logo_folder = std::filesystem::u8path(options.frame_logo_path);
  } else {
    const auto font_dir = std::filesystem::u8path(options.frame_font_path).parent_path();
    const auto sibling = font_dir / "frame-logos";
    logo_folder = std::filesystem::exists(sibling) ? sibling : (font_dir.parent_path() / "frame-logos");
  }
  logo = options.frame_caption1.empty() ? frame_load_logo(logo_folder, key) : FrameLogo{};
  if (logo.svg.empty() && !key.empty()) {
    const auto make = fields.value("Make", std::string{});
    if (!make.empty()) {
      captions.first = captions.first.empty() ? make : make + " " + captions.first;
    }
  }
  c1 = options.frame_caption1.empty() ? captions.first : options.frame_caption1;
  c2 = options.frame_caption2.empty() ? captions.second : options.frame_caption2;
}

static FramePair frame_compose_hdr(const DecodedImage& source,
                            const ProgressCallback& progress,
                            std::atomic_bool* cancel,
                            const std::vector<uint8_t>& font_bytes,
                            const std::string& caption1, const std::string& caption2,
                            const FrameLogo& logo, const ConversionOptions& options) {
  const int w = static_cast<int>(source.info.width);
  const int h = static_cast<int>(source.info.height);
  if (w <= 0 || h <= 0 || source.rgb.size() != size_t(w)*h*3)
    throw std::runtime_error("invalid HDR frame source");

  const auto layout = compute_frame_layout(w, h, font_bytes, caption1, caption2, logo, options);
  check_frame_storage(w, h, layout.ow, layout.oh, false);
  // Exact 3-line Reinhard tone-map matching libultrahdr (linear Rec.2020 in 203-nit units).
  const auto& pq_lut = pq_nits_lut();
  constexpr float kHeadroom = 10000.0f / 203.0f;
  constexpr float kInvHeadroomSq = 1.0f / (kHeadroom * kHeadroom);
  std::vector<frame::Pixel> base(size_t(w) * h), flattened(base.size());
  parallel_pixel_blocks(base.size(), [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      const float r = static_cast<float>(pq_lut[source.rgb[i * 3u + 0u]] / 203.0);
      const float g = static_cast<float>(pq_lut[source.rgb[i * 3u + 1u]] / 203.0);
      const float bl = static_cast<float>(pq_lut[source.rgb[i * 3u + 2u]] / 203.0);
      const float max_hdr = std::max({r, g, bl});
      const float max_sdr = max_hdr * (1.0f + max_hdr * kInvHeadroomSq) / (1.0f + max_hdr);
      const float s = max_hdr > 0.0f ? max_sdr / max_hdr : 0.0f;
      base[i] = {r * s, g * s, bl * s};
      const float a = source.alpha.empty() ? 1.f : source.alpha[i] / 65535.f;
      flattened[i] = {base[i].r * a, base[i].g * a, base[i].b * a};
    }
  });
  check_cancel(cancel);
  report(progress,48,"Rendering frame background");
  const int ow = layout.ow, oh = layout.oh, ox = layout.ox, oy = layout.oy;
  auto background=frame::background(flattened,w,h,ow,oh,cancel);
  check_cancel(cancel);
  std::vector<float> mask(size_t(ow)*oh);
  parallel_row_blocks(static_cast<size_t>(oh), static_cast<size_t>(ow), [&](size_t begin, size_t end) {
    for (size_t y = begin; y < end; ++y) {
      for (int x = 0; x < ow; ++x) {
        mask[y * ow + x] = frame::coverage(x + .5f, float(y) + .5f, float(ox), float(oy), float(w), float(h));
      }
    }
  });
  auto shadow=frame::shadow(mask,ow,oh,.025f*h,cancel);
  FramePair result;
  result.origin_x=ox;result.origin_y=oy;result.source_w=w;result.source_h=h;
  result.hdr.info=source.info; result.hdr.exif=source.exif; result.hdr.xmp=source.xmp;
  const auto& lut = pq_nits_lut();
  result.hdr.info.width=ow; result.hdr.info.height=oh;
  result.hdr.alpha.clear(); result.hdr.rgb.resize(size_t(ow)*oh*3);
  result.sdr.resize(size_t(ow)*oh);
  parallel_row_blocks(static_cast<size_t>(oh), static_cast<size_t>(ow), [&](size_t begin, size_t end) {
    for (size_t y = begin; y < end; ++y) {
      if (!(y % 32)) check_cancel(cancel);
      for (int x = 0; x < ow; ++x) {
        const size_t dst = y * ow + x;
        auto bg = background[dst];
        const float factor = 1.f - shadow[dst];
        bg = {bg.r * factor, bg.g * factor, bg.b * factor};
        auto d = bg;
        float m = 0.f;
        size_t src = 0;
        if (x >= ox && x < ox + w && int(y) >= oy && int(y) < oy + h) {
          src = size_t(int(y) - oy) * w + (x - ox);
          m = mask[dst] * (source.alpha.empty() ? 1.f : source.alpha[src] / 65535.f);
          d = frame::mix(bg, base[src], m);
        }
        result.sdr[dst] = d;
        for (int c = 0; c < 3; ++c) {
          if (m == 1.f) {
            result.hdr.rgb[dst * 3 + c] = source.rgb[src * 3 + c];
          } else {
            float v = c == 0 ? bg.r : c == 1 ? bg.g : bg.b;
            if (m > 0.f) {
              const double hv = lut[source.rgb[src * 3 + c]] / 203.0;
              v = float(v * (1.f - m) + hv * m);
            }
            result.hdr.rgb[dst * 3 + c] = encode_pq16_from_203(v);
          }
        }
      }
    }
  });
  draw_frame_overlay(layout, h, [&](size_t i, float alpha) {
    auto& q = result.sdr[i];
    q = frame::mix(q, {1, 1, 1}, alpha);
    for (int c = 0; c < 3; ++c)
      result.hdr.rgb[i * 3 + c] = encode_pq16_from_203(c == 0 ? q.r : c == 1 ? q.g : q.b);
  });
  struct ErrorAccum { unsigned interior = 0, decoration = 0; };
  std::vector<ErrorAccum> accums(std::max<size_t>(1u, default_worker_count()));
  const size_t check_workers = parallel_indexed_row_blocks(
      static_cast<size_t>(oh), static_cast<size_t>(ow),
      [&](size_t worker, size_t y_begin, size_t y_end) {
    auto& local = accums[worker];
    for (size_t y = y_begin; y < y_end; ++y) {
      for (int x = 0; x < ow; ++x) {
        const size_t i = y * ow + x;
        const float m = mask[i];
        if (x >= ox && x < ox + w && int(y) >= oy && int(y) < oy + h) {
          const size_t src = size_t(int(y) - oy) * w + (x - ox);
          if (m == 1.f && (source.alpha.empty() || source.alpha[src] == 65535)) {
            for (int c = 0; c < 3; ++c) {
              local.interior = std::max(
                  local.interior,
                  unsigned(std::abs(int(result.hdr.rgb[i * 3 + c]) - int(source.rgb[src * 3 + c]))));
            }
          }
        }
        if (m == 0.f) {
          const auto q = result.sdr[i];
          const float v[3]{q.r, q.g, q.b};
          for (int c = 0; c < 3; ++c) {
            const int expected = int(encode_pq16_from_203(v[c]));
            local.decoration = std::max(
                local.decoration,
                unsigned(std::abs(int(result.hdr.rgb[i * 3 + c]) - expected)));
          }
        }
      }
    }
  });
  for (size_t worker = 0; worker < check_workers; ++worker) {
    result.interior_error = std::max(result.interior_error, accums[worker].interior);
    result.decoration_error = std::max(result.decoration_error, accums[worker].decoration);
  }
  return result;
}

GainMapFramePair compose_gainmap_photo_frame_pair(
    const DecodedImage& canonical_hdr,
    const std::vector<uint16_t>& unframed_hdr_pq16,
    const std::vector<uint16_t>& unframed_sdr_srgb16,
    const std::string& hdr_gamut,
    const std::string& sdr_gamut,
    const ConversionOptions& options,
    const ProgressCallback& progress,
    std::atomic_bool* cancel) {
  const int w = static_cast<int>(canonical_hdr.info.width);
  const int h = static_cast<int>(canonical_hdr.info.height);
  const size_t src_count = static_cast<size_t>(w) * h;
  if (w <= 0 || h <= 0 || canonical_hdr.rgb.size() != src_count * 3u ||
      unframed_hdr_pq16.size() != src_count * 3u ||
      unframed_sdr_srgb16.size() != src_count * 3u) {
    throw std::runtime_error("invalid gain-map frame source pair");
  }
  std::vector<uint8_t> font_bytes;
  std::string c1, c2;
  FrameLogo logo;
  resolve_frame_assets(canonical_hdr, options, font_bytes, c1, c2, logo);

  const auto layout = compute_frame_layout(w, h, font_bytes, c1, c2, logo, options);
  if (options.mode == "ultrahdr" && (layout.ow > 65500 || layout.oh > 65500))
    throw std::runtime_error("framed Ultra HDR JPEG exceeds the 65500-pixel JPEG codec limit");
  check_frame_storage(w, h, layout.ow, layout.oh, true);
  // Decode the unframed SDR base (already produced by the target format's normal
  // Gain Map export path) to linear light in sdr_gamut (203-nit units).
  std::vector<frame::Pixel> sdr_linear(src_count), flattened_sdr(src_count);
  parallel_pixel_blocks(src_count, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      const float r = decode_srgb16(unframed_sdr_srgb16[i * 3u + 0u]);
      const float g = decode_srgb16(unframed_sdr_srgb16[i * 3u + 1u]);
      const float b = decode_srgb16(unframed_sdr_srgb16[i * 3u + 2u]);
      sdr_linear[i] = {r, g, b};
      const float a = canonical_hdr.alpha.empty() ? 1.f : canonical_hdr.alpha[i] / 65535.f;
      flattened_sdr[i] = {r * a, g * a, b * a};
    }
  });
  check_cancel(cancel);
  report(progress, 48, "Rendering paired SDR/HDR frame background");
  const int ow = layout.ow, oh = layout.oh, ox = layout.ox, oy = layout.oy;
  const size_t dst_count = static_cast<size_t>(ow) * oh;
  auto background = frame::background(flattened_sdr, w, h, ow, oh, cancel);
  check_cancel(cancel);
  std::vector<float> mask(dst_count);
  parallel_row_blocks(static_cast<size_t>(oh), static_cast<size_t>(ow), [&](size_t begin, size_t end) {
    for (size_t y = begin; y < end; ++y) {
      for (int x = 0; x < ow; ++x) {
        mask[y * ow + x] = frame::coverage(x + .5f, float(y) + .5f, float(ox), float(oy), float(w), float(h));
      }
    }
  });
  auto shadow = frame::shadow(mask, ow, oh, .025f * h, cancel);

  GainMapFramePair result;
  result.origin_x = ox; result.origin_y = oy; result.source_w = w; result.source_h = h;
  result.hdr.info = canonical_hdr.info;
  result.hdr.info.width = static_cast<uint32_t>(ow);
  result.hdr.info.height = static_cast<uint32_t>(oh);
  result.hdr.alpha.clear();
  result.hdr.exif.clear();
  result.hdr.xmp.clear();
  result.hdr.rgb.resize(dst_count * 3u);
  result.hdr_rgb.resize(dst_count * 3u);
  result.sdr_rgb.resize(dst_count * 3u);
  std::vector<frame::Pixel> sdr_work(dst_count);

  const auto& lut = pq_nits_lut();
  const bool hdr_eq_rec2020 = hdr_gamut == "rec2020";
  const bool hdr_eq_sdr = hdr_gamut == sdr_gamut;
  const bool sdr_eq_rec2020 = sdr_gamut == "rec2020";

  parallel_row_blocks(static_cast<size_t>(oh), static_cast<size_t>(ow), [&](size_t begin, size_t end) {
    for (size_t y = begin; y < end; ++y) {
      if (!(y % 32)) check_cancel(cancel);
      for (int x = 0; x < ow; ++x) {
        const size_t dst = y * ow + x;
        const float factor = 1.f - shadow[dst];
        const frame::Pixel bg_s{background[dst].r * factor, background[dst].g * factor, background[dst].b * factor};
        float m = 0.f;
        size_t src = 0;
        const bool inside = x >= ox && x < ox + w && int(y) >= oy && int(y) < oy + h;
        if (inside) {
          src = static_cast<size_t>(int(y) - oy) * w + (x - ox);
          m = mask[dst] * (canonical_hdr.alpha.empty() ? 1.f : canonical_hdr.alpha[src] / 65535.f);
        }
        if (m == 1.f) {
          sdr_work[dst] = sdr_linear[src];
          for (size_t c = 0; c < 3u; ++c) {
            result.sdr_rgb[dst * 3u + c] = unframed_sdr_srgb16[src * 3u + c];
            result.hdr_rgb[dst * 3u + c] = unframed_hdr_pq16[src * 3u + c];
            result.hdr.rgb[dst * 3u + c] = canonical_hdr.rgb[src * 3u + c];
          }
        } else {
          const auto bg_h = hdr_eq_sdr
              ? std::array<float, 3>{bg_s.r, bg_s.g, bg_s.b}
              : gamut_convert_linear_203(bg_s.r, bg_s.g, bg_s.b, sdr_gamut, hdr_gamut);
          const auto bg_c = sdr_eq_rec2020
              ? std::array<float, 3>{bg_s.r, bg_s.g, bg_s.b}
              : hdr_eq_rec2020 ? bg_h
              : gamut_convert_linear_203(bg_s.r, bg_s.g, bg_s.b, sdr_gamut, "rec2020");
          const frame::Pixel d_s = m > 0.f ? frame::mix(bg_s, sdr_linear[src], m) : bg_s;
          sdr_work[dst] = d_s;
          result.sdr_rgb[dst * 3u + 0u] = encode_srgb16(d_s.r);
          result.sdr_rgb[dst * 3u + 1u] = encode_srgb16(d_s.g);
          result.sdr_rgb[dst * 3u + 2u] = encode_srgb16(d_s.b);
          for (size_t c = 0; c < 3u; ++c) {
            float vh = bg_h[c];
            float vc = bg_c[c];
            if (m > 0.f) {
              const float sh = static_cast<float>(lut[unframed_hdr_pq16[src * 3u + c]] / 203.0);
              const float sc = static_cast<float>(lut[canonical_hdr.rgb[src * 3u + c]] / 203.0);
              vh = vh * (1.f - m) + sh * m;
              vc = vc * (1.f - m) + sc * m;
            }
            result.hdr_rgb[dst * 3u + c] = encode_pq16_from_203(vh);
            result.hdr.rgb[dst * 3u + c] = hdr_eq_rec2020
                ? result.hdr_rgb[dst * 3u + c]
                : encode_pq16_from_203(vc);
          }
        }
      }
    }
  });

  draw_frame_overlay(layout, h, [&](size_t i, float alpha) {
    auto& q = sdr_work[i];
    q = frame::mix(q, {1.f, 1.f, 1.f}, alpha);
    result.sdr_rgb[i * 3u + 0u] = encode_srgb16(q.r);
    result.sdr_rgb[i * 3u + 1u] = encode_srgb16(q.g);
    result.sdr_rgb[i * 3u + 2u] = encode_srgb16(q.b);
    const auto qh = hdr_eq_sdr
        ? std::array<float, 3>{q.r, q.g, q.b}
        : gamut_convert_linear_203(q.r, q.g, q.b, sdr_gamut, hdr_gamut);
    const auto qc = sdr_eq_rec2020
        ? std::array<float, 3>{q.r, q.g, q.b}
        : hdr_eq_rec2020 ? qh
        : gamut_convert_linear_203(q.r, q.g, q.b, sdr_gamut, "rec2020");
    for (size_t c = 0; c < 3u; ++c) {
      result.hdr_rgb[i * 3u + c] = encode_pq16_from_203(qh[c]);
      result.hdr.rgb[i * 3u + c] = hdr_eq_rec2020
          ? result.hdr_rgb[i * 3u + c]
          : encode_pq16_from_203(qc[c]);
    }
  });

  struct ErrorAccum { unsigned hdr_int = 0, sdr_int = 0, deco = 0; };
  std::vector<ErrorAccum> accums(default_worker_count());
  const size_t check_workers = parallel_indexed_row_blocks(
      static_cast<size_t>(oh), static_cast<size_t>(ow),
      [&](size_t worker, size_t y_begin, size_t y_end) {
    auto& local = accums[worker];
    for (size_t y = y_begin; y < y_end; ++y) {
      for (int x = 0; x < ow; ++x) {
        const size_t i = y * ow + x;
        const float m = mask[i];
        if (x >= ox && x < ox + w && int(y) >= oy && int(y) < oy + h) {
          const size_t src = static_cast<size_t>(int(y) - oy) * w + (x - ox);
          if (m == 1.f && (canonical_hdr.alpha.empty() || canonical_hdr.alpha[src] == 65535)) {
            for (size_t c = 0; c < 3u; ++c) {
              local.hdr_int = std::max(
                  local.hdr_int,
                  unsigned(std::abs(int(result.hdr_rgb[i * 3u + c]) - int(unframed_hdr_pq16[src * 3u + c]))));
              local.sdr_int = std::max(
                  local.sdr_int,
                  unsigned(std::abs(int(result.sdr_rgb[i * 3u + c]) - int(unframed_sdr_srgb16[src * 3u + c]))));
            }
          }
        }
        if (m == 0.f) {
          const auto q = sdr_work[i];
          const auto qc = sdr_eq_rec2020
              ? std::array<float, 3>{q.r, q.g, q.b}
              : gamut_convert_linear_203(q.r, q.g, q.b, sdr_gamut, "rec2020");
          for (size_t c = 0; c < 3u; ++c) {
            const int expected = int(encode_pq16_from_203(qc[c]));
            local.deco = std::max(
                local.deco,
                unsigned(std::abs(int(result.hdr.rgb[i * 3u + c]) - expected)));
          }
        }
      }
    }
  });
  for (size_t worker = 0; worker < check_workers; ++worker) {
    result.hdr_interior_error = std::max(result.hdr_interior_error, accums[worker].hdr_int);
    result.sdr_interior_error = std::max(result.sdr_interior_error, accums[worker].sdr_int);
    result.decoration_error = std::max(result.decoration_error, accums[worker].deco);
  }
  return result;
}

DecodedImage compose_photo_frame_decoded(const DecodedImage& source,
                                         const ConversionOptions& options,
                                         const ProgressCallback& progress,
                                         std::atomic_bool* cancel) {
  std::vector<uint8_t> font_bytes;
  std::string c1, c2;
  FrameLogo logo;
  resolve_frame_assets(source, options, font_bytes, c1, c2, logo);
  FramePair pair = frame_compose_hdr(source, progress, cancel, font_bytes, c1, c2, logo, options);
  if (pair.interior_error != 0 || pair.decoration_error > 1)
    throw std::runtime_error("Photo Frame composition verification failed");
  pair.hdr.exif.clear();
  pair.hdr.xmp.clear();
  return std::move(pair.hdr);
}


}  // namespace hdrbridge::detail

namespace hdrbridge {

PreviewFrameOverlay render_preview_frame_overlay(
    uint32_t src_w, uint32_t src_h,
    const std::vector<uint8_t>& exif,
    const std::vector<uint8_t>& xmp,
    const std::string& font_path,
    const std::string& logo_dir,
    uint32_t max_edge) {
  PreviewFrameOverlay ov;
  if (!src_w || !src_h || font_path.empty() || max_edge == 0) return ov;
  try {
    const double sc = std::min(1.0, static_cast<double>(max_edge) / std::max(src_w, src_h));
    const int w = std::max(16, static_cast<int>(std::lround(src_w * sc)));
    const int h = std::max(16, static_cast<int>(std::lround(src_h * sc)));

    auto font_bytes = detail::read_file(std::filesystem::u8path(font_path));
    if (font_bytes.empty()) return ov;
    stbtt_fontinfo font{};
    if (!stbtt_InitFont(&font, font_bytes.data(), stbtt_GetFontOffsetForIndex(font_bytes.data(), 0))) return ov;

    const auto fields = frame_exif::caption_fields(exif, xmp);
    auto captions = frame_exif::captions(fields);
    const auto key = frame_exif::camera_logo_key(
        fields.value("Make", std::string{}), fields.value("Model", std::string{}));
    std::filesystem::path logo_folder;
    if (!logo_dir.empty()) {
      logo_folder = std::filesystem::u8path(logo_dir);
    } else {
      const auto fdir = std::filesystem::u8path(font_path).parent_path();
      const auto sib = fdir / "frame-logos";
      logo_folder = std::filesystem::exists(sib) ? sib : (fdir.parent_path() / "frame-logos");
    }
    const auto logo = detail::frame_load_logo(logo_folder, key);
    if (logo.svg.empty() && !key.empty()) {
      const auto make = fields.value("Make", std::string{});
      if (!make.empty()) {
        captions.first = captions.first.empty() ? make : make + " " + captions.first;
      }
    }
    const std::string& caption1 = captions.first;
    const std::string& caption2 = captions.second;

    auto utf8 = [](const std::string& text) {
      std::vector<int> out;
      for (size_t i = 0; i < text.size();) {
        int c = 0;
        if (!detail::decode_utf8_next(text, i, c)) return std::vector<int>{};
        out.push_back(c);
      }
      return out;
    };

    struct Row { std::vector<int> text; float scale; int width; int height; int ascent; };
    int logo_width = 0, logo_height = 0, logo_gap = 0;
    std::vector<uint8_t> logo_alpha;
    if (!logo.svg.empty()) {
      auto svg = logo.svg; svg.push_back(0);
      std::unique_ptr<NSVGimage, decltype(&::nsvgDelete)> image(::nsvgParse(svg.data(), "px", 96), ::nsvgDelete);
      if (image && image->shapes && std::isfinite(image->width) && std::isfinite(image->height) &&
          image->width > 0 && image->height > 0) {
        const float scale = stbtt_ScaleForPixelHeight(&font, 0.03f * h);
        int ascent = 0;
        for (const char c : std::string("QSOPNYuiyl90")) {
          int x0, y0, x1, y1;
          stbtt_GetCodepointBitmapBox(&font, c, scale, scale, &x0, &y0, &x1, &y1);
          ascent = std::max(ascent, -y0);
        }
        logo_height = std::max(1, ascent);
        const double lw = std::ceil(logo_height * double(image->width) / image->height);
        if (lw <= 65500) {
          logo_width = std::max(1, int(lw));
          logo_gap = caption1.empty() ? 0 : std::max(1, int(std::lround(0.009f * h)));
          std::unique_ptr<NSVGrasterizer, decltype(&::nsvgDeleteRasterizer)> rast(
              ::nsvgCreateRasterizer(), ::nsvgDeleteRasterizer);
          if (rast) {
            std::vector<uint8_t> rgba(size_t(logo_width) * logo_height * 4);
            ::nsvgRasterize(rast.get(), image.get(), 0, 0, float(logo_height) / image->height,
                            rgba.data(), logo_width, logo_height, logo_width * 4);
            logo_alpha.resize(size_t(logo_width) * logo_height);
            for (size_t i = 0; i < logo_alpha.size(); ++i) logo_alpha[i] = rgba[i * 4 + 3];
          }
        }
      }
    }

    const int pad30 = std::max(2, int(std::lround(30.0 * sc)));
    std::vector<Row> rows;
    auto make_row = [&](const std::string& text, float size) {
      if (text.empty()) return;
      float scale = stbtt_ScaleForPixelHeight(&font, size);
      int asc = 0, desc = 0, gap = 0;
      stbtt_GetFontVMetrics(&font, &asc, &desc, &gap);
      auto codepoints = utf8(text);
      for (int& c : codepoints) detail::resolve_caption_glyph(font, c, true);
      float width = 0;
      for (size_t i = 0; i < codepoints.size(); ++i) {
        int advance = 0, bearing = 0;
        stbtt_GetCodepointHMetrics(&font, codepoints[i], &advance, &bearing);
        width += advance * scale;
        if (i + 1 < codepoints.size()) width += stbtt_GetCodepointKernAdvance(&font, codepoints[i], codepoints[i + 1]) * scale;
      }
      if (!(width >= 0 && double(width) < std::numeric_limits<int>::max() / 2))
        throw std::runtime_error("Photo Frame caption too wide");
      rows.push_back({std::move(codepoints), scale, int(std::ceil(width)) + pad30 * 2,
                      int(std::ceil(std::max(size, (asc - desc) * scale))), int(std::ceil(asc * scale))});
    };
    if (caption1.empty() && logo_width) {
      const float size = 0.03f * h, scale = stbtt_ScaleForPixelHeight(&font, size);
      int asc = 0, desc = 0, gap = 0; stbtt_GetFontVMetrics(&font, &asc, &desc, &gap);
      rows.push_back({{}, scale, pad30 * 2, int(std::ceil(std::max(size, (asc - desc) * scale))), int(std::ceil(asc * scale))});
    } else {
      make_row(caption1, 0.03f * h);
    }
    if (logo_width && !rows.empty()) rows.front().width += logo_width + logo_gap;
    make_row(caption2, 0.022f * h);

    float cw = float(w);
    int row_height = 0;
    for (const auto& row : rows) { cw = std::max(cw, float(row.width)); row_height += row.height; }
    float ch = rows.empty() ? float(h) : std::max(float(h), float(int(std::floor(1.04f * h)) + row_height));
    float pad = 0.04f * h, ratio = float(w) / h, a = cw + 2 * pad, z = ch + 2 * pad;
    float raww = std::max(a, z * ratio), rawh = std::max(z, a / ratio);
    // Avoid allocating a mask that cannot be uploaded to the preview texture.
    if (!(raww >= 1 && rawh >= 1 && raww < 16385 && rawh < 16385)) return ov;
    int ow = int(std::floor(raww)), oh = int(std::floor(rawh));
    int contentx = int(std::floor(pad + (raww - a) / 2)), oy = int(std::floor(pad + (rawh - z) / 2));
    int ox = contentx + int(std::floor((cw - w) / 2));
    if (ow <= 0 || oh <= 0) return ov;

    ov.width = static_cast<uint32_t>(ow);
    ov.height = static_cast<uint32_t>(oh);
    ov.ox_norm = static_cast<float>(ox) / static_cast<float>(ow);
    ov.oy_norm = static_cast<float>(oy) / static_cast<float>(oh);
    ov.w_norm = static_cast<float>(w) / static_cast<float>(ow);
    ov.h_norm = static_cast<float>(h) / static_cast<float>(oh);
    ov.radius_norm = (0.013f * h) / static_cast<float>(oh);
    ov.shadow_sigma_norm = (0.025f * h) / static_cast<float>(oh);
    ov.text_alpha.assign(size_t(ow) * oh, 0);

    int row_y = oy + int(std::floor(1.04f * h));
    size_t row_index = 0;
    for (const auto& row : rows) {
      float cursor = contentx + (cw - row.width) * 0.5f + pad30;
      if (row_index == 0 && logo_width) {
        const int lx = int(std::lround(cursor));
        const int ly = int(std::lround(row_y + row.ascent - logo_height + 0.03f * logo_height));
        for (int y = 0; y < logo_height; ++y) {
          for (int x = 0; x < logo_width; ++x) {
            const int px = lx + x, py = ly + y;
            if (px < 0 || py < 0 || px >= ow || py >= oh) continue;
            const uint8_t la = logo_alpha[size_t(y) * logo_width + x];
            if (la == 0) continue;
            uint8_t& dst = ov.text_alpha[size_t(py) * ow + px];
            dst = static_cast<uint8_t>(std::min(255, int(dst) + int(la) * (255 - dst) / 255));
          }
        }
        cursor += logo_width + logo_gap;
      }
      for (size_t ci = 0; ci < row.text.size(); ++ci) {
        int c = row.text[ci];
        if (stbtt_FindGlyphIndex(&font, c) == 0) continue;
        int gw = 0, gh = 0, xoff = 0, yoff = 0;
        unsigned char* glyph = stbtt_GetCodepointBitmap(&font, 0, row.scale, c, &gw, &gh, &xoff, &yoff);
        if (glyph) {
          int gx = int(std::floor(cursor)) + xoff, gy = row_y + row.ascent + yoff;
          for (int y = 0; y < gh; ++y) {
            for (int x = 0; x < gw; ++x) {
              int px = gx + x, py = gy + y;
              if (px < 0 || py < 0 || px >= ow || py >= oh) continue;
              const uint8_t ga = glyph[y * gw + x];
              if (ga == 0) continue;
              uint8_t& dst = ov.text_alpha[size_t(py) * ow + px];
              dst = static_cast<uint8_t>(std::min(255, int(dst) + int(ga) * (255 - dst) / 255));
            }
          }
          stbtt_FreeBitmap(glyph, nullptr);
        }
        int advance = 0, bearing = 0;
        stbtt_GetCodepointHMetrics(&font, c, &advance, &bearing);
        cursor += advance * row.scale;
        if (ci + 1 < row.text.size()) cursor += stbtt_GetCodepointKernAdvance(&font, c, row.text[ci + 1]) * row.scale;
      }
      row_y += row.height;
      ++row_index;
    }
  } catch (...) {
    ov = {};
  }
  return ov;
}

}  // namespace hdrbridge
