#include "hdrbridge_core.h"
#include "color/luminance_mapping.h"
#include "color/gamut.h"
#include "color/pq.h"
#include <png.h>
#include <zlib.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs=std::filesystem;
using namespace hdrbridge;
static void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
struct Temp {
  fs::path dir;
  Temp(){auto n=std::chrono::high_resolution_clock::now().time_since_epoch().count();dir=fs::temp_directory_path()/("hdrbridge-frame-integration-"+std::to_string(n));require(fs::create_directory(dir),"cannot create unique test directory");}
  ~Temp(){std::error_code e;fs::remove_all(dir,e);}
};
static void writer(png_structp p,png_bytep data,png_size_t n){auto* v=static_cast<std::vector<uint8_t>*>(png_get_io_ptr(p));v->insert(v->end(),data,data+n);}
static void flush(png_structp){}
static uint32_t be32(const uint8_t* p){return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3];}
static std::vector<uint8_t> read(const fs::path& p){std::ifstream f(p,std::ios::binary);require(bool(f),"read test file");return {std::istreambuf_iterator<char>(f),{}};}
static std::vector<uint8_t> chunk(const std::vector<uint8_t>& bytes,const char* name){
  for(size_t p=8;p+12<=bytes.size();) {size_t n=be32(bytes.data()+p);if(n>bytes.size()-p-12)break;
    if(std::equal(name,name+4,bytes.begin()+p+4))return {bytes.begin()+p+8,bytes.begin()+p+8+n};p+=n+12;}
  return {};
}
static std::vector<uint8_t> fixtureExif(){
  // TIFF IFD0: Orientation=6, Make="TEST". Normalization rotates source.
  return {'I','I',42,0,8,0,0,0,2,0,
    0x12,0x01,3,0,1,0,0,0,6,0,0,0,
    0x0f,0x01,2,0,5,0,0,0,38,0,0,0,
    0,0,0,0,'T','E','S','T',0};
}
static void createPng(const fs::path& path,bool hdr,bool camera=true,bool black=false) {
  png_structp p=png_create_write_struct(PNG_LIBPNG_VER_STRING,nullptr,nullptr,nullptr);require(p,"create png writer");
  png_infop info=png_create_info_struct(p);require(info,"create png info");
  if(setjmp(png_jmpbuf(p)))throw std::runtime_error("create fixture png");
  std::vector<uint8_t> bytes;png_set_write_fn(p,&bytes,writer,flush);
  constexpr unsigned w=64,h=48;png_set_IHDR(p,info,w,h,16,PNG_COLOR_TYPE_RGB,PNG_INTERLACE_NONE,PNG_COMPRESSION_TYPE_BASE,PNG_FILTER_TYPE_BASE);
  auto exif=camera ? fixtureExif() : std::vector<uint8_t>{'I','I',42,0,8,0,0,0,1,0,0x12,0x01,3,0,1,0,0,0,6,0,0,0,0,0,0,0};png_set_eXIf_1(p,info,static_cast<png_uint_32>(exif.size()),exif.data());png_write_info(p,info);
  // libpng expects big-endian samples unless png_set_swap is used.
  std::vector<uint8_t> row(w*6);for(unsigned y=0;y<h;++y){for(unsigned x=0;x<w;++x)for(unsigned c=0;c<3;++c){uint16_t v=black?0:hdr?uint16_t(30000+x*130+y*75+c*500):uint16_t(4000+x*500+y*150+c*500);row[x*6+c*2]=uint8_t(v>>8);row[x*6+c*2+1]=uint8_t(v);}png_write_row(p,row.data());}
  png_write_end(p,info);png_destroy_write_struct(&p,&info);
  if(hdr){std::vector<uint8_t> c={0,0,0,4,'c','I','C','P',9,16,0,1,0,0,0,0};uLong crc=crc32(0L,Z_NULL,0);crc=crc32(crc,c.data()+4,8);for(int i=0;i<4;++i)c[12+i]=uint8_t(crc>>(24-8*i));bytes.insert(bytes.begin()+33,c.begin(),c.end());}
  std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));require(bool(f),"write fixture");
}
static bool check(const Verification& v,const std::string& expected){return std::find(v.checks.begin(),v.checks.end(),expected)!=v.checks.end();}
int main(){try{
  Temp temp;auto src=temp.dir/"hdr.png",sdr=temp.dir/"sdr.png";createPng(src,true);createPng(sdr,false);
  ConversionOptions o;o.mode="ultrahdr";o.photo_frame=true;o.frame_font_path=HDRBRIDGE_FRAME_FONT;
  o.output_gamut="p3";o.gainmap_scale=1;o.multi_channel_gainmap=true;
  // This fixture has only Make, so provide an explicit caption on the first run.
  o.frame_caption1="FRAME TEST";auto jpeg=convert(src,temp.dir/"frame.jpg",o);
  require(jpeg.success&&jpeg.verification.passed,"framed Ultra HDR verified");
  require(jpeg.verification.gain_map_channels==3,"RGB gain map");require(jpeg.verification.gain_map_width==jpeg.verification.width&&jpeg.verification.gain_map_height==jpeg.verification.height,"full-resolution gain map");
  o.mode="png-pq16";o.output_transfer="hlg";
  auto png=convert(src,temp.dir/"frame.png",o);
  require(png.success&&png.verification.passed,"framed PNG HLG verified");
  require(png.timings.canonical_cache_hit,"paired frame cache reused");
  require(png.verification.exact_roundtrip,"HDR PNG exact decoding");
  require(png.verification.width==jpeg.verification.width&&png.verification.height==jpeg.verification.height,"paired canvas dimensions");
  auto encoded=read(temp.dir/"frame.png");require(chunk(encoded,"eXIf").empty(),"source EXIF must not be copied");
  require(chunk(encoded,"cICP")==std::vector<uint8_t>{12,18,0,1},"frame PNG signals Display P3/HLG");

  o.mode="avif-pq10";o.output_gamut="rec2020";o.output_transfer="pq";
  const auto avifPqPath=temp.dir/"frame-pq.avif";
  const auto avifPq=convert(src,avifPqPath,o);
  require(avifPq.success&&avifPq.verification.passed,"framed AVIF PQ verified");
  require(avifPq.timings.canonical_cache_hit,"paired frame cache reused for AVIF PQ");
  const auto avifPqInfo=inspect(avifPqPath);
  require(avifPqInfo.format=="AVIF"&&avifPqInfo.asset_kind=="direct-hdr"&&avifPqInfo.primaries==9&&avifPqInfo.transfer==16&&!avifPqInfo.exif_present&&!avifPqInfo.xmp_present,"frame AVIF PQ signals Rec.2020/PQ without metadata");

  o.mode="avif-pq10";o.output_gamut="p3";o.output_transfer="hlg";
  const auto avifHlgPath=temp.dir/"frame-hlg.avif";
  const auto avifHlg=convert(src,avifHlgPath,o);
  require(avifHlg.success&&avifHlg.verification.passed,"framed AVIF HLG verified");
  const auto avifHlgInfo=inspect(avifHlgPath);
  require(avifHlgInfo.format=="AVIF"&&avifHlgInfo.asset_kind=="direct-hdr"&&avifHlgInfo.primaries==12&&avifHlgInfo.transfer==18&&!avifHlgInfo.exif_present&&!avifHlgInfo.xmp_present,"frame AVIF HLG signals Display P3/HLG without metadata");

  o.mode="ultrahdr";o.output_gamut="rec2020";o.output_transfer="pq";
  const auto jpeg2020Path=temp.dir/"frame-2020.jpg";
  const auto jpeg2020=convert(src,jpeg2020Path,o);
  require(jpeg2020.success&&jpeg2020.verification.passed,"Rec.2020 frame JPEG verified");
  require(inspect(jpeg2020Path).icc_primaries==12,"framed Ultra HDR JPEG base ICC signals Display P3");

  o.mode="png-pq16";
  o.frame_caption1.clear();auto automatic=convert(src,temp.dir/"automatic.png",o);
  require(automatic.success&&automatic.verification.passed,"automatic caption frame PNG verified");
  // A source without metadata gives empty automatic captions.
  o.frame_caption1.clear();auto noCaptionSource=temp.dir/"empty.png";createPng(noCaptionSource,true,false);
  auto noCaption=convert(noCaptionSource,temp.dir/"empty-frame.png",o);
  require(noCaption.success&&noCaption.verification.passed,"empty caption frame PNG verified");
  require(automatic.verification.height>noCaption.verification.height,"source camera EXIF still supplies automatic caption");
  ConversionOptions legacy_mode;legacy_mode.mode="photo-frame";bool legacyRejected=false;
  try{convert(src,temp.dir/"legacy-frame.png",legacy_mode);}catch(const std::exception& e){legacyRejected=std::string(e.what()).find("mode not implemented")!=std::string::npos;}
  require(legacyRejected&&!fs::exists(temp.dir/"legacy-frame.png"),"removed standalone photo-frame mode rejected");
  ConversionOptions unified_sdr; unified_sdr.mode = "png-pq16";
  require(convert(sdr, temp.dir / "unified-sdr.png", unified_sdr).verification.passed,
          "unified pipeline converts SDR input to HDR PNG");

  // Paired Gain Map + Frame exports share layout and preserve interior SDR/HDR pixels exactly.
  {
    auto check_gm_frame = [&](const fs::path& input, const std::string& mode,
                              const std::string& rep, const std::string& ext) {
      ConversionOptions gm;
      gm.mode = mode; gm.output_representation = rep; gm.output_gamut = "p3";
      gm.gainmap_scale = 1; gm.multi_channel_gainmap = true;
      gm.photo_frame = true; gm.frame_font_path = HDRBRIDGE_FRAME_FONT; gm.frame_caption1 = "GM FRAME";
      gm.avif_speed = 9; gm.effort = 2; gm.overwrite = true;
      auto r = convert(input, temp.dir / ("gm-frame." + ext), gm);
      require(r.success && r.verification.passed, "gainmap frame conversion failed");
      require(check(r.verification, "frame HDR interior max code error=0"), "GM frame HDR interior must be exact");
      require(check(r.verification, "frame SDR interior max code error=0"), "GM frame SDR interior must be exact");
      require(check(r.verification, "frame decoration max paired PQ16 error=0") ||
                  check(r.verification, "frame decoration max paired PQ16 error=1"),
              "GM frame decoration must match within 1 PQ16 code");
      return r.verification;
    };
    auto vj = check_gm_frame(src, "ultrahdr", "gainmap", "jpg");
    auto vx = check_gm_frame(src, "jxl-pq16", "gainmap", "jxl");
    auto va = check_gm_frame(src, "avif-pq10", "gainmap", "avif");
    require(vj.width == vx.width && vj.height == vx.height &&
                vj.width == va.width && vj.height == va.height,
            "paired GM frame canvas dimensions must match across JPEG/JXL/AVIF");
    check_gm_frame(sdr, "ultrahdr", "gainmap", "jpg");
  }

  // Transparent interior pixels in Photo Frame must blend onto blurred frame background, not black.
  {
    const auto rgba_src = temp.dir / "rgba-center-hole.png";
    const uint32_t w = 32, h = 24;
    FILE* f = nullptr;
    require(_wfopen_s(&f, rgba_src.c_str(), L"wb") == 0 && f, "open rgba frame fixture");
    png_structp p = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop inf = png_create_info_struct(p);
    png_init_io(p, f);
    png_set_IHDR(p, inf, w, h, 16, PNG_COLOR_TYPE_RGB_ALPHA, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(p, inf);
    png_byte cicp[4]{9, 16, 0, 1};
    png_write_chunk(p, reinterpret_cast<png_const_bytep>("cICP"), cicp, 4);
    std::vector<uint8_t> buf(size_t(w) * h * 8u);
    for (uint32_t y = 0; y < h; ++y) {
      for (uint32_t x = 0; x < w; ++x) {
        const bool hole = x >= 12 && x < 20 && y >= 8 && y < 16;
        const uint16_t v = hole ? 0u : 38000u;
        const uint16_t a = hole ? 0u : 65535u;
        const size_t i = (size_t(y) * w + x) * 8u;
        for (size_t c = 0; c < 3; ++c) {
          buf[i + c * 2u] = static_cast<uint8_t>(v >> 8u);
          buf[i + c * 2u + 1u] = static_cast<uint8_t>(v & 0xffu);
        }
        buf[i + 6u] = static_cast<uint8_t>(a >> 8u);
        buf[i + 7u] = static_cast<uint8_t>(a & 0xffu);
      }
    }
    std::vector<png_bytep> rows(h);
    for (uint32_t y = 0; y < h; ++y) rows[y] = buf.data() + size_t(y) * w * 8u;
    png_write_image(p, rows.data());
    png_write_end(p, inf);
    png_destroy_write_struct(&p, &inf);
    std::fclose(f);

    ConversionOptions pf;
    pf.mode = "png-pq16";
    pf.photo_frame = true;
    pf.frame_font_path = HDRBRIDGE_FRAME_FONT;
    pf.frame_caption1 = "ALPHA";
    pf.overwrite = true;
    const auto framed_out = temp.dir / "rgba-center-framed.png";
    auto r = convert(rgba_src, framed_out, pf);
    require(r.success && r.verification.passed, "RGBA photo frame conversion failed");
    const auto pv = decode_preview(framed_out, std::max(r.verification.width, r.verification.height));
    const size_t cx = pv.width / 2u;
    const size_t cy = pv.height / 2u;
    const uint16_t center_r_half = pv.rgba_fp16[(cy * pv.width + cx) * 4u];
    require(center_r_half > 0x2000u,
            "transparent photo-frame interior must show blurred background rather than black");
  }

  // Luminance mapping curve monotonicity + exact inverse round-trip + alpha-weighted P99.95.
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
    const auto black = temp.dir / "black.png";
    createPng(black, false, false, true);
    ConversionOptions u;
    u.mode = "ultrahdr";
    u.output_gamut = "p3";
    require(convert(black, temp.dir / "black.jpg", u).verification.passed,
            "black Ultra HDR image without an overlay is valid");
#ifdef _WIN32
    ConversionOptions jxr;
    jxr.mode = "jxr-scrgb-fp16";
    for (bool framed : {false, true}) {
      jxr.photo_frame = framed;
      jxr.frame_font_path = HDRBRIDGE_FRAME_FONT;
      const auto dest = temp.dir / (framed ? "black-frame.jxr" : "black.jxr");
      const auto result = convert(black, dest, jxr);
      require(result.verification.passed && result.verification.exact_roundtrip &&
              result.verification.max_value <= 1.0 && verify(dest, jxr.mode).passed,
              "black scRGB image must pass exact WIC roundtrip and standalone verification");
    }
    jxr.photo_frame = false;
    jxr.luma_mode = "mult";
    jxr.luma_multiplier = 0.25;
    const auto dark = convert(sdr, temp.dir / "dimmed.jxr", jxr);
    require(dark.verification.passed && dark.verification.exact_roundtrip &&
            dark.verification.max_value > 0 && dark.verification.max_value < 1,
            "sub-white scRGB image must pass exact WIC roundtrip");
#endif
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
  for (bool change_font : {false, true}) {
    const auto source = temp.dir / (change_font ? "font-source.png" : "changing.png");
    const auto font = temp.dir / (change_font ? "changing.ttf" : "fixed.ttf");
    fs::copy_file(src, source);
    fs::copy_file(HDRBRIDGE_FRAME_FONT, font);
    const auto target = temp.dir / "stale.png";
    ConversionOptions frame;
    frame.mode = "png-pq16";
    frame.photo_frame = true;
    frame.frame_font_path = font.string();
    bool changed = false, rejected = false;
    try {
      convert(source, target, frame, [&](int percent, const std::string&) {
        if (!changed && percent >= 60) {
          std::ofstream(change_font ? font : source, std::ios::binary | std::ios::app).put(' ');
          changed = true;
        }
      });
    } catch (const std::exception& e) {
      rejected = std::string(e.what()).find("changed during conversion") != std::string::npos;
    }
    require(changed && rejected && !fs::exists(target), "frame input changed before commit");
  }
  auto cancelled=temp.dir/"cancel.png";std::atomic_bool stop{true};bool cancelledError=false;try{convert(src,cancelled,o,{},&stop);}catch(const std::exception&){cancelledError=true;}require(cancelledError&&!fs::exists(cancelled),"cancel leaves no output");
  auto existing=temp.dir/"exists.png";{std::ofstream f(existing,std::ios::binary);f<<"preserve";}auto before=read(existing);bool overwriteError=false;try{convert(src,existing,o);}catch(const std::exception&){overwriteError=true;}require(overwriteError&&read(existing)==before,"existing output preserved");
  std::cout<<"photo frame integration tests passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
