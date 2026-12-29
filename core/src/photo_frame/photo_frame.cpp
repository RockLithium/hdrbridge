#include "color/gainmap_base.h"
#include "finite_float.h"
#include "photo_frame/caption_glyph.h"
#include <unordered_map>
#include "photo_frame/photo_frame.h"
#include "photo_frame/frame_composite.h"
#include "photo_frame/frame_exif.h"
#include "canonical/cache.h"
#include "canonical/input.h"
#include "codecs/avif.h"
#include "codecs/png.h"
#include "codecs/ultrahdr.h"
#include "color/gamut.h"
#include "color/pq.h"
#include "color/luminance_mapping.h"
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

struct FrameCharacter {
  int code;
  const CaptionGlyph* fallback;
};
struct FrameRow { std::vector<FrameCharacter> text; float scale; int width; int height; int ascent; };

struct FrameLayout {
  FrameLayout() = default;
  FrameLayout(FrameLayout&&) = default;  // Rows reference glyphs in this layout.
  stbtt_fontinfo font{};
  std::unordered_map<uint64_t, CaptionGlyph> glyphs;
  std::vector<FrameRow> rows;
  std::vector<uint8_t> logo_alpha;
  int logo_width = 0, logo_height = 0, logo_gap = 0;
  int ow = 0, oh = 0, ox = 0, oy = 0, contentx = 0;
  int style=0, bg=0, row_y=0, margin=0;
  bool camera=false;
  float cw = 0.0f;
};

static FrameCharacter caption_character(FrameLayout& layout, int c, float scale) {
  if (stbtt_FindGlyphIndex(&layout.font, c)) return {c, nullptr};
  // Match the primary font's em, leaving room for the taller ideographic ink box.
  const float em = .9f * scale / stbtt_ScaleForMappingEmToPixels(&layout.font, 1);
  const auto key = (uint64_t(std::lround(em * 64)) << 32) | uint32_t(c);
  auto [it, inserted] = layout.glyphs.try_emplace(key);
  if (inserted) it->second = system_caption_glyph(c, em);
  if (it->second.advance > 0) return {c, &it->second};
  return {stbtt_FindGlyphIndex(&layout.font, 0xfffd) ? 0xfffd : '?', nullptr};
}

static void advance_character(const stbtt_fontinfo& font, const std::vector<FrameCharacter>& text,
                              size_t i, float scale, float& cursor) {
  if (text[i].fallback) {
    cursor += text[i].fallback->advance;
    return;
  }
  int advance = 0, bearing = 0;
  stbtt_GetCodepointHMetrics(&font, text[i].code, &advance, &bearing);
  cursor += advance * scale;
  if (i + 1 < text.size() && !text[i + 1].fallback)
    cursor += stbtt_GetCodepointKernAdvance(&font, text[i].code, text[i + 1].code) * scale;
}

static FrameLayout compute_frame_layout(int w, int h,
                                        const std::vector<uint8_t>& font_bytes,
                                        const std::string& caption1,
                                        const std::string& caption2,
                                        const FrameLogo& logo, const ConversionOptions& options, float shrink=1.f) {
  FrameLayout layout;
  layout.style=options.frame_style;
  layout.bg=options.frame_background;
  layout.camera=!caption1.empty() || !logo.svg.empty();
  const bool single=layout.style>=2;
  const float unit=single ? float(std::min(w,h)) : float(h);
  const float size1=frame::camera*unit*shrink;
  if (w <= 0 || h <= 0 || h > std::numeric_limits<int>::max() / 4)
    throw std::runtime_error("invalid Photo Frame dimensions");
  if (font_bytes.empty()) throw std::runtime_error("frame font is missing");
  if (!stbtt_InitFont(&layout.font, font_bytes.data(), stbtt_GetFontOffsetForIndex(font_bytes.data(), 0)))
    throw std::runtime_error("invalid frame font");
  auto utf8 = [&](const std::string& text, float scale) {
    std::vector<FrameCharacter> out;
    for (size_t i = 0; i < text.size();) {
      int c = 0;
      if (!decode_utf8_next(text, i, c)) {
        throw std::runtime_error("invalid UTF-8 frame caption");
      }
      out.push_back(caption_character(layout, c, scale));
    }
    return out;
  };
  if (!logo.svg.empty()) {
    auto svg = logo.svg; svg.push_back(0);
    std::unique_ptr<NSVGimage, decltype(&nsvgDelete)> image(nsvgParse(svg.data(), "px", 96), nsvgDelete);
    if (!image || !image->shapes || !std::isfinite(image->width) || !std::isfinite(image->height) ||
        image->width <= 0 || image->height <= 0)
      throw std::runtime_error("invalid camera logo SVG");
    const float scale = stbtt_ScaleForPixelHeight(&layout.font, size1);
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
    layout.logo_gap = caption1.empty() ? 0 : std::max(1, int(std::lround(frame::gap * unit * shrink)));
    std::unique_ptr<NSVGrasterizer, decltype(&nsvgDeleteRasterizer)> rasterizer(
        nsvgCreateRasterizer(), nsvgDeleteRasterizer);
    if (!rasterizer) throw std::runtime_error("cannot create camera logo renderer");
    std::vector<uint8_t> rgba(size_t(layout.logo_width) * layout.logo_height * 4);
    nsvgRasterize(rasterizer.get(), image.get(), 0, 0, float(layout.logo_height) / image->height,
                  rgba.data(), layout.logo_width, layout.logo_height, layout.logo_width * 4);
    layout.logo_alpha.resize(size_t(layout.logo_width) * layout.logo_height);
    for (size_t i = 0; i < layout.logo_alpha.size(); ++i) layout.logo_alpha[i] = rgba[i * 4 + 3];
  }
  auto make_row = [&](const std::string& text, float size) {
    if (text.empty()) return;
    float scale = stbtt_ScaleForPixelHeight(&layout.font, size);
    int asc = 0, desc = 0, gap = 0;
    stbtt_GetFontVMetrics(&layout.font, &asc, &desc, &gap);
    auto codepoints = utf8(text, scale);
    float width = 0;
    for (size_t i = 0; i < codepoints.size(); ++i)
      advance_character(layout.font, codepoints, i, scale, width);
    if (!(width >= 0 && double(width) < std::numeric_limits<int>::max() / 2))
      throw std::runtime_error("Photo Frame caption too wide");
    layout.rows.push_back({std::move(codepoints), scale, int(std::ceil(width)) + 60,
                           int(std::ceil(std::max(size, (asc - desc) * scale))),
                           int(std::ceil(asc * scale))});
  };
  if (caption1.empty() && layout.logo_width) {
    const float size = size1, scale = stbtt_ScaleForPixelHeight(&layout.font, size);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&layout.font, &asc, &desc, &gap);
    layout.rows.push_back({{}, scale, 60, int(std::ceil(std::max(size, (asc - desc) * scale))),
                           int(std::ceil(asc * scale))});
  } else {
    make_row(caption1, size1);
  }
  if (layout.logo_width && !layout.rows.empty())
    layout.rows.front().width += layout.logo_width + layout.logo_gap;
  make_row(caption2, single ? size1 : frame::parameters*h*shrink);
  layout.cw = float(w);
  layout.margin=int(std::round(unit*frame::pad));
  if (layout.style!=0) {
    int needed=0, height=0;
    for(const auto& row:layout.rows) {
      needed=single ? needed+row.width-60 : std::max(needed,row.width-60);
      height=single ? std::max(height,row.height) : height+row.height;
    }
    const int space=std::max(1,w-2*layout.margin-int(single && layout.rows.size()>1 ? frame::separation*unit : 0));
    if(needed>space && shrink>.01f)
      return compute_frame_layout(w,h,font_bytes,caption1,caption2,logo,options,shrink*.98f*space/needed);
    const int bar=layout.style==2 && !layout.rows.empty() ? std::max(1,int(std::round(unit*frame::bar_height))) : 0;
    const int border=single ? 0 : int(frame::pad*h);
    layout.ox=layout.oy=layout.contentx=border;
    layout.ow=w+2*border;
    layout.oh=h+2*border+bar;
    layout.row_y=bar ? h+(bar-height)/2 : border+h-layout.margin-height;
    return layout;
  }
  int row_height = 0;
  for (auto& row : layout.rows) { layout.cw = std::max(layout.cw, float(row.width)); row_height += row.height; }
  float ch = layout.rows.empty() ? float(h) : std::max(float(h), float(int(std::floor((1+frame::pad) * h)) + row_height));
  float pad = frame::pad * h, ratio = float(w) / h, a = layout.cw + 2 * pad, z = ch + 2 * pad;
  float raww = std::max(a, z * ratio), rawh = std::max(z, a / ratio);
  if (!(raww >= 1 && rawh >= 1 && double(raww) <= std::numeric_limits<int>::max() &&
        double(rawh) <= std::numeric_limits<int>::max()))
    throw std::runtime_error("Photo Frame dimensions exceed the supported range");
  layout.ow = int(std::floor(raww));
  layout.oh = int(std::floor(rawh));
  if (size_t(layout.ow) > std::numeric_limits<size_t>::max() / sizeof(frame::Pixel) / size_t(layout.oh))
    throw std::runtime_error("Photo Frame dimensions exceed the supported range");
  layout.contentx = int(std::floor(pad + (raww - a) / 2));
  layout.oy = int(std::floor(pad + (rawh - z) / 2));
  layout.ox = layout.contentx + int(std::floor((layout.cw - w) / 2));
  layout.row_y=layout.oy+int((1+frame::pad)*h);
  return layout;
}

template <typename BlendFn>
static void draw_frame_overlay(const FrameLayout& layout, int, BlendFn&& blend_pixel) {
  int row_y = layout.row_y;
  size_t row_index = 0;
  for (const auto& row : layout.rows) {
    float cursor = layout.contentx + (layout.cw - row.width) * .5f + 30;
    if(layout.style>=2)
      cursor=row_index==0 && layout.camera ? float(layout.margin) : float(layout.ow-layout.margin-row.width+60);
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
      const auto& ch = row.text[ci];
      int gw = 0, gh = 0, xoff = 0, yoff = 0;
      unsigned char* bitmap = nullptr;
      if (auto* g = ch.fallback) {
        gw = g->width;
        gh = g->height;
        xoff = g->x;
        yoff = g->y;
      } else {
        bitmap = stbtt_GetCodepointBitmap(&layout.font, 0, row.scale, ch.code, &gw, &gh, &xoff, &yoff);
      }
      const auto* glyph = ch.fallback ? ch.fallback->alpha.data() : bitmap;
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
      if (bitmap) stbtt_FreeBitmap(bitmap, nullptr);
      advance_character(layout.font, row.text, ci, row.scale, cursor);
    }
    if(layout.style<2) row_y += row.height;
    ++row_index;
  }
}

struct FrameStroke { int x; float alpha; };

struct FrameLayers {
  int w, h, ox, oy;
  bool square;
  float opacity=1;
  std::vector<float> shade, fade;
  int shade_start=0, shadow_start=0, stride=0;
  float dark(int x,int y) const {
    const int fy = y - (h - int(fade.size()));
    const float gradient = fy>=0 && fy<int(fade.size()) ? fade[fy] : 0;
    if(y<shadow_start) return gradient;
    const size_t i=size_t(y-shadow_start)*stride+x;
    return i<shade.size() ? gradient + (1-gradient)*shade[i] : gradient;
  }
  std::vector<float> shadow;
  std::vector<std::vector<FrameStroke>> strokes;

  float coverage(int x, int y) const {
    if(square) return y<h ? 1.f : 0.f;
    return frame::coverage(x + .5f, y + .5f, float(ox), float(oy), float(w), float(h));
  }

  FrameLayers(const FrameLayout& layout, int width, int height, std::atomic_bool* cancel,bool preview=false)
      : w(width), h(height), ox(layout.ox), oy(layout.oy), square(layout.style>=2), strokes(layout.oh) {
    const int ow = layout.ow, oh = layout.oh;
    opacity=layout.style==2 && layout.bg!=1 ? .96f : 1.f;
    if(!square && !preview) {
    std::vector<float> mask(size_t(ow) * oh);
    parallel_row_blocks(oh, ow, [&](size_t begin, size_t end) {
      for (size_t y = begin; y < end; ++y) {
        if (!(y % 32)) check_cancel(cancel);
        for (int x = 0; x < ow; ++x) mask[y * ow + x] = coverage(x, int(y));
      }
    });
    shadow = frame::shadow(std::move(mask), ow, oh, frame::sigma * h, cancel);
    // A transparent hole should see the same shadow as the preview at d=0.
    const float edge=1-std::pow(1-frame::strength*.5f,frame::gamma);
    for(auto& v:shadow) v=std::min(v,edge);
    }
    // Preserve the original blending order for overlapping glyphs and logos.
    draw_frame_overlay(layout, h, [&](size_t i, float alpha) {
      strokes[i / ow].push_back({int(i % ow), alpha*opacity});
    });
    stride=ow;
    if(layout.rows.empty()) return;
    if(layout.style==1 || layout.style==3) {
      const int unit=layout.style==3 ? std::min(w,h) : h;
      const float sigma=unit*frame::text_sigma;
      const int offset=int(std::round(unit*frame::text_offset));
      shade_start=shadow_start=std::max(0,layout.row_y-int(4*sigma)-4);
      shade.resize(size_t(oh-shadow_start)*ow);
      for(int y=shadow_start;y+offset<oh;++y)
        for(auto st:strokes[y]) {
          auto& dst=shade[size_t(y+offset-shadow_start)*ow+st.x];
          dst+=(1-dst)*st.alpha;
        }
      shade=frame::shadow(std::move(shade),ow,oh-shadow_start,sigma,cancel,frame::text_strength);
    }
    if(layout.style==3) {
      const int start=int(h*(1-frame::fade_height));
      shade_start=std::min(shade_start,start);
      fade.resize(h-start);
      for(int y=start;y<h;++y)
        fade[y-start]=frame::fade_opacity*std::pow(float(y-start+1)/(h-start),frame::fade_power);
    }
  }
};

bool frame_has_caption(const DecodedImage& source,const ConversionOptions& options) {
  if(!options.frame_camera && !options.frame_parameters) return false;
  const auto fields=frame_exif::caption_fields(source.exif,source.xmp);
  const auto c=frame_exif::captions(fields);
  const bool camera=!c.first.empty() ||
      !frame_exif::camera_logo_key(fields.value("Make",std::string{}),fields.value("Model",std::string{})).empty();
  return frame::has_caption(options,camera,!c.second.empty());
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
  if(!options.frame_camera) { c1.clear(); logo={}; }
  if(!options.frame_parameters) c2.clear();
}

static FramePair frame_compose_hdr(const DecodedImage& source,
                            const ProgressCallback& progress,
                            std::atomic_bool* cancel,
                            const std::vector<uint8_t>& font_bytes,
                            const std::string& caption1, const std::string& caption2,
                            const FrameLogo& logo, const ConversionOptions& options) {
  const int w = static_cast<int>(source.info.width);
  const int h = static_cast<int>(source.info.height);
  const bool fp32 = !source.linear.empty();
  if (w <= 0 || h <= 0 || (fp32 ? source.linear.size() : source.rgb.size()) != size_t(w)*h*3)
    throw std::runtime_error("invalid HDR frame source");

  const auto layout = compute_frame_layout(w, h, font_bytes, caption1, caption2, logo, options);
  const auto& pq_lut = pq_nits_lut();
  const auto nits = [&](size_t i) -> double {
    return fp32 ? static_cast<double>(source.linear[i]) : pq_lut[source.rgb[i]];
  };
  constexpr float kHeadroom = 10000.0f / 203.0f;
  constexpr float kInvHeadroomSq = 1.0f / (kHeadroom * kHeadroom);
  const auto base = [&](size_t i) {
    const float r = static_cast<float>(std::max(0.0, nits(i * 3u)) / 203.0);
    const float g = static_cast<float>(std::max(0.0, nits(i * 3u + 1u)) / 203.0);
    const float b = static_cast<float>(std::max(0.0, nits(i * 3u + 2u)) / 203.0);
    const float max_hdr = std::max({r, g, b});
    const float max_sdr = max_hdr > 1e19f
          ? max_hdr * ((1.0f + max_hdr * kInvHeadroomSq) / (1.0f + max_hdr))
          : max_hdr * (1.0f + max_hdr * kInvHeadroomSq) / (1.0f + max_hdr);
    const float s = max_hdr > 0.0f ? max_sdr / max_hdr : 0.0f;
    return frame::Pixel{r * s, g * s, b * s};
  };
  const auto flattened = [&](size_t i) {
    const auto q = base(i);
    const float a = source.alpha.empty() ? 1.f : source.alpha[i] / 65535.f;
    return frame::Pixel{q.r * a, q.g * a, q.b * a};
  };
  check_cancel(cancel);
  report(progress,48,"Rendering frame background");
  const int ow = layout.ow, oh = layout.oh, ox = layout.ox, oy = layout.oy;
  const auto background = frame::background(flattened, w, h, ow, oh, cancel,layout.bg,layout.style==2);
  check_cancel(cancel);
  const FrameLayers layers(layout, w, h, cancel);
  const float ink=frame::ink(layout.style,layout.bg);
  const float hdr_ink=layout.style==1 && !layout.rows.empty() ?
      std::clamp(float((fp32 ? measure_linear_luminance(source.linear,source.alpha,cancel) : measure_hdr_luminance(source,cancel)).p9995),203.f,frame::max_white)/203.f : ink;
  FramePair result;
  result.origin_x=ox;result.origin_y=oy;result.source_w=w;result.source_h=h;
  result.hdr.info=source.info; result.hdr.exif=source.exif; result.hdr.xmp=source.xmp;

  result.hdr.info.width=ow; result.hdr.info.height=oh;
  if (fp32) result.hdr.linear.resize(size_t(ow)*oh*3);
  else result.hdr.rgb.resize(size_t(ow)*oh*3);
  const auto write = [&](size_t i, float v) {
    if (fp32) result.hdr.linear[i] = finite_float(v * 203.0);
    else result.hdr.rgb[i] = encode_pq16_from_203(v);
  };
  struct ErrorAccum { unsigned interior = 0, decoration = 0; };
  std::vector<ErrorAccum> accums(std::max<size_t>(1u, default_worker_count()));
  const size_t check_workers = parallel_indexed_row_blocks(
      static_cast<size_t>(oh), static_cast<size_t>(ow),
      [&](size_t worker, size_t y_begin, size_t y_end) {
    auto& local = accums[worker];
    std::vector<frame::Pixel> row(ow);
    std::vector<float> coverage(ow);
    for (size_t y = y_begin; y < y_end; ++y) {
      if (!(y % 32)) check_cancel(cancel);
      for (int x = 0; x < ow; ++x) {
        coverage[x] = layers.coverage(x, int(y));
        const size_t dst = y * ow + x;
        auto bg = background(x, int(y));
        const float factor = layers.square ? 1.f : 1.f - layers.shadow[dst];
        bg = {bg.r * factor, bg.g * factor, bg.b * factor};
        auto d = bg;
        float m = 0.f;
        size_t src = 0;
        if (x >= ox && x < ox + w && int(y) >= oy && int(y) < oy + h) {
          src = size_t(int(y) - oy) * w + (x - ox);
          m = coverage[x] * (source.alpha.empty() ? 1.f : source.alpha[src] / 65535.f);
          d = frame::mix(bg, base(src), m);
        }
        row[x] = d;
        for (int c = 0; c < 3; ++c) {
          if (m == 1.f) {
            if (fp32) result.hdr.linear[dst * 3 + c] = source.linear[src * 3 + c];
            else result.hdr.rgb[dst * 3 + c] = source.rgb[src * 3 + c];
          } else {
            float v = c == 0 ? bg.r : c == 1 ? bg.g : bg.b;
            if (m > 0.f) {
              const double hv = nits(src * 3 + c) / 203.0;
              v = float(v * (1.f - m) + hv * m);
            }
            write(dst * 3 + c, v);
          }
        }
      }
      for (int x = 0; x < ow; ++x) {
        const size_t i = y * ow + x;
        const float m = coverage[x];
        if (x >= ox && x < ox + w && int(y) >= oy && int(y) < oy + h) {
          const size_t src = size_t(int(y) - oy) * w + (x - ox);
          if (m == 1.f && (source.alpha.empty() || source.alpha[src] == 65535)) {
            for (int c = 0; c < 3; ++c) {
              if (fp32) {
                if (result.hdr.linear[i * 3 + c] != source.linear[src * 3 + c]) local.interior = 1;
                continue;
              }
              local.interior = std::max(
                  local.interior,
                  unsigned(std::abs(int(result.hdr.rgb[i * 3 + c]) - int(source.rgb[src * 3 + c]))));
            }
          }
        }
        if (m == 0.f) {
          const auto q = row[x];
          const float v[3]{q.r, q.g, q.b};
          for (int c = 0; c < 3; ++c) {
            if (fp32) {
              if (result.hdr.linear[i * 3 + c] != v[c] * 203.f) local.decoration = 2;
              continue;
            }
            const int expected = int(encode_pq16_from_203(v[c]));
            local.decoration = std::max(
                local.decoration,
                unsigned(std::abs(int(result.hdr.rgb[i * 3 + c]) - expected)));
          }
        }
      }
      auto paint=[&](int x,float a,float color,float hdr) {
        const size_t i=y*ow+x;
        for(int c=0;c<3;++c) {
          const size_t k=i*3+c;
          (void)color;
          const float old=fp32 ? result.hdr.linear[k] : float(pq_lut[result.hdr.rgb[k]]);
          write(k,old/203.f*(1-a)+hdr*a);

        }
      };
      if(!layers.shade.empty() && int(y)>=layers.shade_start)
        for(int x=0;x<ow;++x) if(float a=layers.dark(x,int(y));a>0) paint(x,a,0,0);
      for(auto st:layers.strokes[y]) paint(st.x,st.alpha,ink,hdr_ink);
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
  const auto sdr_linear = [&](size_t i) {
    return frame::Pixel{decode_srgb16(unframed_sdr_srgb16[i * 3u]),
                        decode_srgb16(unframed_sdr_srgb16[i * 3u + 1u]),
                        decode_srgb16(unframed_sdr_srgb16[i * 3u + 2u])};
  };
  // Keep the shared decoration tied to the adjusted image even when the
  // foreground uses the original SDR base.
  const bool regenerate = options.preserve_sdr_base && layout.bg != 1 && layout.bg != 2;
  const GainMapSource adjusted(canonical_hdr, sdr_gamut);
  const auto curve = regenerate ? adjusted.curve(src_count, options.reinhard_base) : GainMapCurve(0);
  const auto flattened_sdr = [&](size_t i) {
    auto q = sdr_linear(i);
    if (regenerate) {
      const auto rgb = adjusted.rgb(i * 3);
      uint16_t encoded[3];
      write_gainmap_base(rgb, curve.scale(rgb), encoded);
      q = frame::Pixel{decode_srgb16(encoded[0]),decode_srgb16(encoded[1]),decode_srgb16(encoded[2])};
    }
    const float a = canonical_hdr.alpha.empty() ? 1.f : canonical_hdr.alpha[i] / 65535.f;
    return frame::Pixel{q.r * a, q.g * a, q.b * a};
  };
  check_cancel(cancel);
  report(progress, 48, "Rendering paired SDR/HDR frame background");
  const int ow = layout.ow, oh = layout.oh, ox = layout.ox, oy = layout.oy;
  const size_t dst_count = static_cast<size_t>(ow) * oh;
  const auto background = frame::background(flattened_sdr, w, h, ow, oh, cancel,layout.bg,layout.style==2);
  check_cancel(cancel);
  const FrameLayers layers(layout, w, h, cancel);
  const float ink=frame::ink(layout.style,layout.bg);
  const float hdr_ink=layout.style==1 && !layout.rows.empty() ?
      std::clamp(float(measure_hdr_luminance(canonical_hdr,cancel).p9995),203.f,frame::max_white)/203.f : ink;
  GainMapFramePair result;
  result.origin_x = ox; result.origin_y = oy; result.source_w = w; result.source_h = h;
  result.hdr.info = canonical_hdr.info;
  result.hdr.info.width = static_cast<uint32_t>(ow);
  result.hdr.info.height = static_cast<uint32_t>(oh);
  result.hdr.alpha.clear();
  result.hdr.exif.clear();
  result.hdr.xmp.clear();
  result.hdr.rgb.resize(dst_count * 3u);
  if (hdr_gamut != "rec2020") result.converted_hdr.resize(dst_count * 3u);
  result.sdr_rgb.resize(dst_count * 3u);

  const auto& lut = pq_nits_lut();
  const bool hdr_eq_rec2020 = hdr_gamut == "rec2020";
  const bool hdr_eq_sdr = hdr_gamut == sdr_gamut;
  const bool sdr_eq_rec2020 = sdr_gamut == "rec2020";

  struct ErrorAccum { unsigned hdr_int = 0, sdr_int = 0, deco = 0; };
  std::vector<ErrorAccum> accums(default_worker_count());
  const size_t check_workers = parallel_indexed_row_blocks(
      static_cast<size_t>(oh), static_cast<size_t>(ow),
      [&](size_t worker, size_t y_begin, size_t y_end) {
    auto& local = accums[worker];
    std::vector<frame::Pixel> row(ow);
    std::vector<float> coverage(ow);
    for (size_t y = y_begin; y < y_end; ++y) {
      if (!(y % 32)) check_cancel(cancel);
      for (int x = 0; x < ow; ++x) {
        coverage[x] = layers.coverage(x, int(y));
        const size_t dst = y * ow + x;
        const float factor = layers.square ? 1.f : 1.f - layers.shadow[dst];
        const auto bg = background(x, int(y));
        const frame::Pixel bg_s{bg.r * factor, bg.g * factor, bg.b * factor};
        float m = 0.f;
        size_t src = 0;
        const bool inside = x >= ox && x < ox + w && int(y) >= oy && int(y) < oy + h;
        if (inside) {
          src = static_cast<size_t>(int(y) - oy) * w + (x - ox);
          m = coverage[x] * (canonical_hdr.alpha.empty() ? 1.f : canonical_hdr.alpha[src] / 65535.f);
        }
        if (m == 1.f) {
          row[x] = sdr_linear(src);
          for (size_t c = 0; c < 3u; ++c) {
            result.sdr_rgb[dst * 3u + c] = unframed_sdr_srgb16[src * 3u + c];
            if (!hdr_eq_rec2020) result.converted_hdr[dst * 3u + c] = unframed_hdr_pq16[src * 3u + c];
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
          const frame::Pixel d_s = m > 0.f ? frame::mix(bg_s, sdr_linear(src), m) : bg_s;
          row[x] = d_s;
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
            if (!hdr_eq_rec2020) result.converted_hdr[dst * 3u + c] = encode_pq16_from_203(vh);
            result.hdr.rgb[dst * 3u + c] = encode_pq16_from_203(hdr_eq_rec2020 ? vh : vc);
          }
        }
      }
      for (int x = 0; x < ow; ++x) {
        const size_t i = y * ow + x;
        const float m = coverage[x];
        if (x >= ox && x < ox + w && int(y) >= oy && int(y) < oy + h) {
          const size_t src = static_cast<size_t>(int(y) - oy) * w + (x - ox);
          if (m == 1.f && (canonical_hdr.alpha.empty() || canonical_hdr.alpha[src] == 65535)) {
            for (size_t c = 0; c < 3u; ++c) {
              local.hdr_int = std::max(
                  local.hdr_int,
                  unsigned(std::abs(int(result.target_hdr()[i * 3u + c]) - int(unframed_hdr_pq16[src * 3u + c]))));
              local.sdr_int = std::max(
                  local.sdr_int,
                  unsigned(std::abs(int(result.sdr_rgb[i * 3u + c]) - int(unframed_sdr_srgb16[src * 3u + c]))));
            }
          }
        }
        if (m == 0.f) {
          const auto q = row[x];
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
      auto paint=[&](int x,float a,float color,float hdr) {
        const size_t i=y*ow+x;
        for(int c=0;c<3;++c) {
          const size_t k=i*3+c;
          result.sdr_rgb[k]=encode_srgb16(decode_srgb16(result.sdr_rgb[k])*(1-a)+color*a);
          auto mix_hdr=[&](uint16_t& v){v=encode_pq16_from_203(float(lut[v]/203.)*(1-a)+hdr*a);};
          mix_hdr(result.hdr.rgb[k]);
          if(!hdr_eq_rec2020) mix_hdr(result.converted_hdr[k]);

        }
      };
      if(!layers.shade.empty() && int(y)>=layers.shade_start)
        for(int x=0;x<ow;++x) if(float a=layers.dark(x,int(y));a>0) paint(x,a,0,0);
      for(auto st:layers.strokes[y]) paint(st.x,st.alpha,ink,hdr_ink);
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
    uint32_t max_edge, const ConversionOptions& options) {
  PreviewFrameOverlay ov;
  if (!src_w || !src_h || font_path.empty() || max_edge == 0) return ov;
  try {
    const double sc = std::min(1.0, static_cast<double>(max_edge) / std::max(src_w, src_h));
    const int w = std::max(16, static_cast<int>(std::lround(src_w * sc)));
    const int h = std::max(16, static_cast<int>(std::lround(src_h * sc)));

    detail::DecodedImage src;
    src.exif=exif; src.xmp=xmp;
    auto opt=options;
    opt.frame_font_path=font_path;
    opt.frame_logo_path=logo_dir;
    std::vector<uint8_t> bytes;
    std::string c1,c2;
    detail::FrameLogo logo;
    detail::resolve_frame_assets(src,opt,bytes,c1,c2,logo);
    const auto layout=detail::compute_frame_layout(w,h,bytes,c1,c2,logo,opt);
    const int ow=layout.ow,oh=layout.oh;
    if(ow>16384 || oh>16384) return ov;
    detail::FrameLayers layers(layout,w,h,nullptr,true);
    ov.width=ow; ov.height=oh;
    ov.ox_norm=float(layout.ox)/ow; ov.oy_norm=float(layout.oy)/oh;
    ov.w_norm=float(w)/ow; ov.h_norm=float(h)/oh;
    ov.radius_norm=layers.square ? 0 : frame::radius*h/oh;
    ov.shadow_sigma_norm=layers.square ? 0 : frame::sigma*h/oh;
    // Upload only the bottom strip. Keep a transparent guard row for mip filtering.
    int first=layers.shade.empty()?oh:layers.shade_start;
    for(int y=0;y<first;++y) if(!layers.strokes[y].empty()) { first=y;break; }
    first=std::max(0,first-2);
    ov.text_alpha.resize(size_t(ow)*(oh-first)*2);
    for(int y=first;y<oh;++y) {
      for(auto st:layers.strokes[y]) {
        auto& a=ov.text_alpha[2*(size_t(y-first)*ow+st.x)];
        a=uint8_t(std::round(a+(255-a)*st.alpha));
      }
      if(!layers.shade.empty() && y>=layers.shade_start)
        for(int x=0;x<ow;++x)
          ov.text_alpha[2*(size_t(y-first)*ow+x)+1]=uint8_t(std::round(255*layers.dark(x,y)));
    }
  } catch (...) {
    ov = {};
  }
  return ov;
}

}  // namespace hdrbridge
