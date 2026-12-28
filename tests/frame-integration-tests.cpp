#include "test-directory.h"
#include "hdrbridge_core.h"
#include "frame_presets.h"
#include "png-fixture.h"
#include <algorithm>
#include <atomic>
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
static void createPng(const fs::path& path, bool hdr, bool camera = true, bool black = false) {
  const auto exif = fixtureExif();
  PngFixture options{.hdr = hdr, .exif = rotated_exif};
  if (camera) options.exif = exif;
  write_png16(path, 64, 48, [=](unsigned x, unsigned y, unsigned c) {
    if (black) return 0u;
    return hdr ? 30000 + x * 130 + y * 75 + c * 500 : 4000 + x * 500 + y * 150 + c * 500;
  }, options);
}
static bool check(const Verification& v,const std::string& expected){return std::find(v.checks.begin(),v.checks.end(),expected)!=v.checks.end();}
int main(){try{
  const UniqueTempDir temp("hdrbridge-frame");
  auto src=temp.path/"hdr.png",sdr=temp.path/"sdr.png";createPng(src,true);createPng(sdr,false);
  ConversionOptions o;o.mode="ultrahdr";o.photo_frame=true;o.frame_font_path=HDRBRIDGE_FRAME_FONT;
  o.output_gamut="p3";o.gainmap_scale=1;o.multi_channel_gainmap=true;
  // This fixture has only Make, so provide an explicit caption on the first run.
  o.frame_caption1="FRAME TEST";auto jpeg=convert(src,temp.path/"frame.jpg",o);
  require(jpeg.success&&jpeg.verification.passed,"framed Ultra HDR verified");
  require(jpeg.verification.gain_map_channels==3,"RGB gain map");require(jpeg.verification.gain_map_width==jpeg.verification.width&&jpeg.verification.gain_map_height==jpeg.verification.height,"full-resolution gain map");
  o.mode="png-pq16";o.output_transfer="hlg";
  auto png=convert(src,temp.path/"frame.png",o);
  require(png.success&&png.verification.passed,"framed PNG HLG verified");
  require(png.timings.canonical_cache_hit,"paired frame cache reused");
  require(png.verification.exact_roundtrip,"HDR PNG exact decoding");
  require(png.verification.width==jpeg.verification.width&&png.verification.height==jpeg.verification.height,"paired canvas dimensions");
  auto encoded=read(temp.path/"frame.png");require(chunk(encoded,"eXIf").empty(),"source EXIF must not be copied");
  require(chunk(encoded,"cICP")==std::vector<uint8_t>{12,18,0,1},"frame PNG signals Display P3/HLG");

  o.mode="avif-pq10";o.output_gamut="rec2020";o.output_transfer="pq";
  const auto avifPqPath=temp.path/"frame-pq.avif";
  const auto avifPq=convert(src,avifPqPath,o);
  require(avifPq.success&&avifPq.verification.passed,"framed AVIF PQ verified");
  require(avifPq.timings.canonical_cache_hit,"paired frame cache reused for AVIF PQ");
  const auto avifPqInfo=inspect(avifPqPath);
  require(avifPqInfo.format=="AVIF"&&avifPqInfo.asset_kind=="direct-hdr"&&avifPqInfo.primaries==9&&avifPqInfo.transfer==16&&!avifPqInfo.exif_present&&!avifPqInfo.xmp_present,"frame AVIF PQ signals Rec.2020/PQ without metadata");

  o.mode="avif-pq10";o.output_gamut="p3";o.output_transfer="hlg";
  const auto avifHlgPath=temp.path/"frame-hlg.avif";
  const auto avifHlg=convert(src,avifHlgPath,o);
  require(avifHlg.success&&avifHlg.verification.passed,"framed AVIF HLG verified");
  const auto avifHlgInfo=inspect(avifHlgPath);
  require(avifHlgInfo.format=="AVIF"&&avifHlgInfo.asset_kind=="direct-hdr"&&avifHlgInfo.primaries==12&&avifHlgInfo.transfer==18&&!avifHlgInfo.exif_present&&!avifHlgInfo.xmp_present,"frame AVIF HLG signals Display P3/HLG without metadata");

  o.mode="ultrahdr";o.output_gamut="rec2020";o.output_transfer="pq";
  const auto jpeg2020Path=temp.path/"frame-2020.jpg";
  const auto jpeg2020=convert(src,jpeg2020Path,o);
  require(jpeg2020.success&&jpeg2020.verification.passed,"Rec.2020 frame JPEG verified");
  require(inspect(jpeg2020Path).icc_primaries==12,"framed Ultra HDR JPEG base ICC signals Display P3");

  o.mode="png-pq16";
  o.frame_caption1.clear();auto automatic=convert(src,temp.path/"automatic.png",o);
  require(automatic.success&&automatic.verification.passed,"automatic caption frame PNG verified");
  o.frame_caption1.clear();auto noCaptionSource=temp.path/"empty.png";createPng(noCaptionSource,true,false);
  auto noCaption=convert(noCaptionSource,temp.path/"empty-frame.png",o);
  require(noCaption.success&&noCaption.verification.passed,"empty caption frame PNG verified");
  require(automatic.verification.height>noCaption.verification.height,"source camera EXIF still supplies automatic caption");
  {
    auto mixed = o;
    mixed.frame_caption1 = "EOS \xe5\x8c\x97\xe4\xba\xac \xf4\x8f\xbf\xbd"; // Beijing and a missing glyph.
    const auto preview = render_preview_frame_overlay(1440, 960, {}, {}, HDRBRIDGE_FRAME_FONT, {}, 1440, mixed);
    require(std::any_of(preview.text_alpha.begin(), preview.text_alpha.end(), [](auto a) { return a != 0; }),
            "missing glyph must not suppress the caption preview");
    require(convert(src, temp.path/"mixed.png", mixed).verification.passed,
            "mixed caption with missing glyph must still export");
  }
  ConversionOptions legacy_mode;legacy_mode.mode="photo-frame";bool legacyRejected=false;
  try{convert(src,temp.path/"legacy-frame.png",legacy_mode);}catch(const std::exception& e){legacyRejected=std::string(e.what()).find("mode not implemented")!=std::string::npos;}
  require(legacyRejected&&!fs::exists(temp.path/"legacy-frame.png"),"removed standalone photo-frame mode rejected");
  ConversionOptions unified_sdr; unified_sdr.mode = "png-pq16";
  require(convert(sdr, temp.path / "unified-sdr.png", unified_sdr).verification.passed,
          "unified pipeline converts SDR input to HDR PNG");

  {
    auto check_gm_frame = [&](const fs::path& input, const std::string& mode,
                              const std::string& rep, const std::string& ext) {
      ConversionOptions gm;
      gm.mode = mode; gm.output_representation = rep; gm.output_gamut = "p3";
      gm.gainmap_scale = 1; gm.multi_channel_gainmap = true;
      gm.photo_frame = true; gm.frame_font_path = HDRBRIDGE_FRAME_FONT; gm.frame_caption1 = "GM FRAME";
      gm.avif_speed = 9; gm.effort = 2; gm.overwrite = true;
      auto r = convert(input, temp.path / ("gm-frame." + ext), gm);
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

  {
    const auto rgba_src = temp.path / "rgba-center-hole.png";
    write_png16(rgba_src, 32, 24, [](unsigned x, unsigned y, unsigned c) {
      if (x >= 12 && x < 20 && y >= 8 && y < 16) return 0;
      return c == 3 ? 65535 : 38000;
    }, {.alpha = true});

    ConversionOptions pf;
    pf.mode = "png-pq16";
    pf.photo_frame = true;
    pf.frame_font_path = HDRBRIDGE_FRAME_FONT;
    pf.frame_caption1 = "ALPHA";
    pf.overwrite = true;
    const auto framed_out = temp.path / "rgba-center-framed.png";
    auto r = convert(rgba_src, framed_out, pf);
    require(r.success && r.verification.passed, "RGBA photo frame conversion failed");
    const auto pv = decode_preview(framed_out, std::max(r.verification.width, r.verification.height));
    const size_t cx = pv.width / 2u;
    const size_t cy = pv.height / 2u;
    const uint16_t center_r_half = pv.rgba_fp16[(cy * pv.width + cx) * 4u];
    auto bar=pf;
    bar.frame_style=2;
    bar.frame_background=1;
    auto with_bar=convert(rgba_src,temp.path/"bar.png",bar);
    require(with_bar.verification.width==32 && with_bar.verification.height==26,"short-edge bar geometry");
    bar.frame_camera=bar.frame_parameters=false;
    for (int style : {2,3}) {
      bar.frame_style=style;
      bar.frame_background=style==2 ? 1 : 0;
      require(!frame::visible(bar,true,true),"hidden captions bypass preview composition");
      auto blank=temp.path/(style==2 ? "empty-bar.png" : "empty-overlay.png");
      auto result=convert(rgba_src,blank,bar);
      require(result.verification.width==32 && result.verification.height==24 &&
              decode_preview(blank,32).rgba_fp16[(12*32+16)*4+3]==0,"empty frame preserves source alpha");
      bar.frame_camera=true;
      require(frame::visible(bar,false,false),"custom camera restores frame preview");
      bar.frame_camera=false;
    }
    require(center_r_half > 0x2000u,
            "transparent photo-frame interior must show blurred background rather than black");
  }

  {
    const auto black = temp.path / "black.png";
    createPng(black, false, false, true);
    ConversionOptions u;
    u.mode = "ultrahdr";
    u.output_gamut = "p3";
    require(convert(black, temp.path / "black.jpg", u).verification.passed,
            "black Ultra HDR image without an overlay is valid");
#ifdef _WIN32
    ConversionOptions jxr;
    jxr.mode = "jxr-scrgb-fp16";
    for (bool framed : {false, true}) {
      jxr.photo_frame = framed;
      jxr.frame_font_path = HDRBRIDGE_FRAME_FONT;
      const auto dest = temp.path / (framed ? "black-frame.jxr" : "black.jxr");
      const auto result = convert(black, dest, jxr);
      require(result.verification.passed && result.verification.exact_roundtrip &&
              result.verification.max_value <= 1.0 && verify(dest, jxr.mode).passed,
              "black scRGB image must pass exact WIC roundtrip and standalone verification");
    }
    jxr.photo_frame = false;
    jxr.luma_mode = "mult";
    jxr.luma_multiplier = 0.25;
    const auto dark = convert(sdr, temp.path / "dimmed.jxr", jxr);
    require(dark.verification.passed && dark.verification.exact_roundtrip &&
            dark.verification.max_value > 0 && dark.verification.max_value < 1,
            "sub-white scRGB image must pass exact WIC roundtrip");
#endif
  }
  for (bool change_font : {false, true}) {
    const auto source = temp.path / (change_font ? "font-source.png" : "changing.png");
    const auto font = temp.path / (change_font ? "changing.ttf" : "fixed.ttf");
    fs::copy_file(src, source);
    fs::copy_file(HDRBRIDGE_FRAME_FONT, font);
    const auto target = temp.path / "stale.png";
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
  auto cancelled=temp.path/"cancel.png";std::atomic_bool stop{true};bool cancelledError=false;try{convert(src,cancelled,o,{},&stop);}catch(const std::exception&){cancelledError=true;}require(cancelledError&&!fs::exists(cancelled),"cancel leaves no output");
  auto existing=temp.path/"exists.png";{std::ofstream f(existing,std::ios::binary);f<<"preserve";}auto before=read(existing);bool overwriteError=false;try{convert(src,existing,o);}catch(const std::exception&){overwriteError=true;}require(overwriteError&&read(existing)==before,"existing output preserved");
  std::cout<<"photo frame integration tests passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
