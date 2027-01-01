#include "frame_presets.h"
#include "finite_float.h"
#include "hdr_preview.h"
#include "hdrbridge_core.h"
#include "hdr_preview_tiles.h"
#include "infrastructure/pixel_workers.h"
#include <android/native_window.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <android/data_space.h>
#include <android/hardware_buffer.h>
#include <android/surface_control.h>
#include <dlfcn.h>
#include <poll.h>
#include <unistd.h>
#include <array>
#include <mutex>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <limits>

namespace hdrbridge::android_preview {
namespace {
constexpr EGLint kComponentType = 0x3339, kFloat = 0x333B;
constexpr EGLint kColorspace = 0x309D, kScRgbLinear = 0x3350, kPq = 0x3340;
// EGL's default display is shared across preview sessions. Keep it initialized
// for the process lifetime so one session cannot terminate another's context.
EGLDisplay sharedDisplay() {
  static EGLDisplay display = [] {
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    return d != EGL_NO_DISPLAY && eglInitialize(d, nullptr, nullptr) ? d : EGL_NO_DISPLAY;
  }();
  return display;
}
// Resolve newer Android entry points at runtime so the library can load on API 26.
struct SurfaceApi {
  void* library = nullptr;
  decltype(&AHardwareBuffer_allocate) allocate = nullptr;
  decltype(&AHardwareBuffer_release) releaseBuffer = nullptr;
  ASurfaceControl* (*create)(ANativeWindow*, const char*) = nullptr;
  void (*acquire)(ASurfaceControl*) = nullptr;
  void (*release)(ASurfaceControl*) = nullptr;
  ASurfaceTransaction* (*transaction)() = nullptr;
  void (*destroyTransaction)(ASurfaceTransaction*) = nullptr;
  void (*apply)(ASurfaceTransaction*) = nullptr;
  void (*reparent)(ASurfaceTransaction*, ASurfaceControl*, ASurfaceControl*) = nullptr;
  void (*visibility)(ASurfaceTransaction*, ASurfaceControl*, int8_t) = nullptr;
  void (*zorder)(ASurfaceTransaction*, ASurfaceControl*, int32_t) = nullptr;
  void (*buffer)(ASurfaceTransaction*, ASurfaceControl*, AHardwareBuffer*, int) = nullptr;
  void (*transparency)(ASurfaceTransaction*, ASurfaceControl*, int8_t) = nullptr;
  void (*dataspace)(ASurfaceTransaction*, ASurfaceControl*, ADataSpace) = nullptr;
  void (*geometry)(ASurfaceTransaction*, ASurfaceControl*, const ARect&, const ARect&, int32_t) = nullptr;
  void (*brightness)(ASurfaceTransaction*, ASurfaceControl*, float, float) = nullptr;
  void (*completion)(ASurfaceTransaction*, void*, ASurfaceTransaction_OnComplete) = nullptr;
  int (*previousFence)(ASurfaceTransactionStats*, ASurfaceControl*) = nullptr;
  PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC clientBuffer = nullptr;
  PFNEGLCREATEIMAGEKHRPROC createImage = nullptr;
  PFNEGLDESTROYIMAGEKHRPROC destroyImage = nullptr;
  PFNGLEGLIMAGETARGETTEXTURE2DOESPROC imageTexture = nullptr;
  PFNEGLCREATESYNCKHRPROC createSync = nullptr;
  PFNEGLDESTROYSYNCKHRPROC destroySync = nullptr;
  PFNEGLDUPNATIVEFENCEFDANDROIDPROC dupFence = nullptr;
  SurfaceApi() {
    library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!library) return;
#define LOAD(member, symbol) member = reinterpret_cast<decltype(member)>(dlsym(library, #symbol))
    LOAD(allocate, AHardwareBuffer_allocate); LOAD(releaseBuffer, AHardwareBuffer_release);
    LOAD(create, ASurfaceControl_createFromWindow); LOAD(acquire, ASurfaceControl_acquire); LOAD(release, ASurfaceControl_release);
    LOAD(transaction, ASurfaceTransaction_create); LOAD(destroyTransaction, ASurfaceTransaction_delete); LOAD(apply, ASurfaceTransaction_apply);
    LOAD(reparent, ASurfaceTransaction_reparent); LOAD(visibility, ASurfaceTransaction_setVisibility); LOAD(zorder, ASurfaceTransaction_setZOrder);
    LOAD(buffer, ASurfaceTransaction_setBuffer); LOAD(transparency, ASurfaceTransaction_setBufferTransparency);
    LOAD(dataspace, ASurfaceTransaction_setBufferDataSpace); LOAD(geometry, ASurfaceTransaction_setGeometry);
    LOAD(brightness, ASurfaceTransaction_setExtendedRangeBrightness); LOAD(completion, ASurfaceTransaction_setOnComplete);
    LOAD(previousFence, ASurfaceTransactionStats_getPreviousReleaseFenceFd);
#undef LOAD
#define EGL_LOAD(member, type, symbol) member = reinterpret_cast<type>(eglGetProcAddress(symbol))
    EGL_LOAD(clientBuffer, PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC, "eglGetNativeClientBufferANDROID");
    EGL_LOAD(createImage, PFNEGLCREATEIMAGEKHRPROC, "eglCreateImageKHR"); EGL_LOAD(destroyImage, PFNEGLDESTROYIMAGEKHRPROC, "eglDestroyImageKHR");
    EGL_LOAD(imageTexture, PFNGLEGLIMAGETARGETTEXTURE2DOESPROC, "glEGLImageTargetTexture2DOES");
    EGL_LOAD(createSync, PFNEGLCREATESYNCKHRPROC, "eglCreateSyncKHR"); EGL_LOAD(destroySync, PFNEGLDESTROYSYNCKHRPROC, "eglDestroySyncKHR");
    EGL_LOAD(dupFence, PFNEGLDUPNATIVEFENCEFDANDROIDPROC, "eglDupNativeFenceFDANDROID");
#undef EGL_LOAD
  }
  bool ready() const { return allocate && releaseBuffer && create && acquire && release && transaction && destroyTransaction && apply && reparent && visibility && zorder && buffer && transparency && dataspace && geometry && brightness && completion && previousFence && clientBuffer && createImage && destroyImage && imageTexture && createSync && destroySync && dupFence; }
};
SurfaceApi& surfaceApi() { static SurfaceApi api; return api; }
struct RingState {
  std::mutex mutex;
  std::array<bool, 3> busy{};
  std::array<int, 3> fence{{-1,-1,-1}};
  int current = -1;
  ~RingState() { for (int fd : fence) if (fd >= 0) close(fd); }
};
struct Completion { std::shared_ptr<RingState> ring; ASurfaceControl* surface; int previous; };
void completed(void* data, ASurfaceTransactionStats* stats) {
  std::unique_ptr<Completion> c(static_cast<Completion*>(data)); auto& api=surfaceApi();
  if (stats && c->previous >= 0) {
    int fd = api.previousFence(stats, c->surface);
    std::lock_guard<std::mutex> lock(c->ring->mutex);
    c->ring->fence[c->previous] = fd;
    c->ring->busy[c->previous] = false;
  }
  api.release(c->surface);
}
bool extension(const char* list, const char* name) {
  if (!list) return false;
  const size_t n = std::strlen(name);
  for (const char* p = list; (p = std::strstr(p, name)); p += n)
    if ((p == list || p[-1] == ' ') && (p[n] == 0 || p[n] == ' ')) return true;
  return false;
}
GLuint shader(GLenum type, const char* source) {
  GLuint s = glCreateShader(type); glShaderSource(s, 1, &source, nullptr); glCompileShader(s);
  GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) { glDeleteShader(s); return 0; } return s;
}
inline double nitsToPq(double nits) {
  if (!(nits > 0.0)) return 0.0;
  const double y = std::min(nits * (1.0 / 10000.0), 1.0);
  const double ym = std::pow(y, 2610.0 / 16384.0);
  return std::pow((3424.0 / 4096.0 + (2413.0 / 4096.0 * 32.0) * ym) /
                      (1.0 + (2392.0 / 4096.0 * 32.0) * ym),
                  (2523.0 / 4096.0) * 128.0);
}
using SampleList = std::vector<std::array<float, 4>>;  // straight Rec.2020 nits and alpha
template<class T>
std::shared_ptr<SampleList> sampleBackground(int bgW, int bgH, uint32_t srcW, uint32_t srcH, const T* srcPx) {
  const preview::TextureSample<T> lut;
  auto bgSrc = std::make_shared<SampleList>(size_t(bgW) * bgH);
  for (int by = 0; by < bgH; ++by) {
    const double v = (by + 0.5) * srcH / bgH - 0.5;
    const int y0 = std::clamp(static_cast<int>(std::floor(v)), 0, static_cast<int>(srcH) - 1);
    const int y1 = std::min(y0 + 1, static_cast<int>(srcH) - 1);
    const float fy = static_cast<float>(std::clamp(v - y0, 0.0, 1.0));
    for (int bx = 0; bx < bgW; ++bx) {
      const double u = (bx + 0.5) * srcW / bgW - 0.5;
      const int x0 = std::clamp(static_cast<int>(std::floor(u)), 0, static_cast<int>(srcW) - 1);
      const int x1 = std::min(x0 + 1, static_cast<int>(srcW) - 1);
      const float fx = static_cast<float>(std::clamp(u - x0, 0.0, 1.0));
      const float weights[4] = {
          (1.0f - fx) * (1.0f - fy), fx * (1.0f - fy),
          (1.0f - fx) * fy, fx * fy};
      const size_t idxs[4] = {
          (static_cast<size_t>(y0) * srcW + x0) * 4u,
          (static_cast<size_t>(y0) * srcW + x1) * 4u,
          (static_cast<size_t>(y1) * srcW + x0) * 4u,
          (static_cast<size_t>(y1) * srcW + x1) * 4u};
      float r = 0.0f, g = 0.0f, b = 0.0f, alpha = 0.0f;
      for (int k = 0; k < 4; ++k) {
        const T* px = srcPx + idxs[k];
        const float wa = weights[k] * std::clamp(lut[px[3]], 0.0f, 1.0f);
        alpha += wa;
        r += lut[px[0]] * wa;
        g += lut[px[1]] * wa;
        b += lut[px[2]] * wa;
      }
      if constexpr (std::is_same_v<T, float>) {
        const double scale = alpha > 0.f ? 128.0 / alpha : 0.0;
        (*bgSrc)[static_cast<size_t>(by) * bgW + bx] = {
            finite_float(r * scale), finite_float(g * scale), finite_float(b * scale), alpha};
        continue;
      }
      const float scale = alpha > 0.f ? 80.f / alpha : 0.f;
      r *= scale; g *= scale; b *= scale;
      const auto component = [&](float v) { return std::max(0.f, v); };
      (*bgSrc)[static_cast<size_t>(by) * bgW + bx] = {
          component(0.627404f * r + 0.329283f * g + 0.043313f * b),
          component(0.069097f * r + 0.919541f * g + 0.011362f * b),
          component(0.016391f * r + 0.088013f * g + 0.895595f * b), alpha};
    }
  }
  return bgSrc;
}
template<class T>
std::shared_ptr<SampleList> cpuBackground(int bgW, int bgH, const PreviewImage& image,
                                         const std::vector<T>& pixels, std::vector<preview::MipLevel>& levels) {
  for (auto it = levels.rbegin(); it != levels.rend(); ++it) {
    if (std::max(it->width, it->height) >= 144)
      return sampleBackground(bgW, bgH, it->width, it->height, it->pixels<T>().data());
  }
  return sampleBackground(bgW, bgH, image.width, image.height, pixels.data());
}
GLuint computeProgram(const char* source) {
  GLuint stage = shader(GL_COMPUTE_SHADER, source);
  if (!stage) return 0;
  GLuint program = glCreateProgram();
  glAttachShader(program, stage);
  glLinkProgram(program);
  glDeleteShader(stage);
  GLint linked = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  if (linked) return program;
  glDeleteProgram(program);
  return 0;
}
struct FrameOverlayMeta {
  uint32_t width = 0;
  uint32_t height = 0;
  float ox_norm = 0.0f;
  float oy_norm = 0.0f;
  float w_norm = 0.0f;
  float h_norm = 0.0f;
  float radius_norm = 0.0f;
  float shadow_sigma_norm = 0.0f;
  float captionScale=1.f;
};
}
struct Renderer::Impl {
  PreviewImage image;
  std::vector<preview::MipLevel> mipLevels;
  float peak = 1;
  EGLDisplay display = EGL_NO_DISPLAY; EGLContext context = EGL_NO_CONTEXT; EGLSurface surface = EGL_NO_SURFACE;
  GLuint program = 0, vao = 0;
  bool opaque = false;
  uint32_t textureLimit = 0;
  struct Texture { preview::Tile tile; GLuint name = 0; };
  struct Level {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<preview::TileSpan> cols;
    std::vector<preview::TileSpan> rows;
    std::vector<Texture> textures;
  };
  std::vector<Level> levels;
  std::vector<preview::LevelExtent> levelExtents;
  struct Uniforms {
    GLint image0 = -1, image1 = -1, bgTex = -1, overlayTex = -1;
    GLint lodBlend = -1, mode = -1, flip = -1, headroom = -1, peak = -1;
    GLint lens = -1, map0 = -1, fbox = -1, fprm = -1;
    GLint linearWorking = -1, lumaBypass = -1, frameEnabled = -1, framePass = -1, imgAspect = -1;
    GLint fullUvRect = -1, bounds = -1, sampleRect0 = -1, sampleRect1 = -1;
  } uniforms;
  mutable std::mutex stateMu;
  int mode = 0, ringWidth = 0, ringHeight = 0;
  float referenceNits = 203.0f;
  bool isSdr = false;
  std::string caption1;
  std::string caption2;
  int lumaMode = 0;  // 0=identity, 1=nits, 2=mult
  float lumaTargetNits = 1000.0f;
  float lumaMult = 1.0f;
  float lumaBias = 0.50f;
  float lumaColorBoost = 0.0f;
  bool fp32 = false;
  bool lumaBypass = false;
  ConversionOptions frameOptions;
  bool frameEnabled = false;
  uint64_t bgDirtyGen = 1;
  uint64_t bgUploadedGen = 0;  // GL thread only
  preview::RgbScope scope;
  GLuint scopePrograms[2]{}, scopeBuffers[2]{}, clearProgram = 0;
  std::array<float, 4> renderedMap{};
  float photoX = 0, photoY = 0, photoScale = 0, cornerRadius = 0;
  std::array<double,4> pixel(unsigned x, unsigned y) const;
  bool computeScope(const preview::ScopeGrid& grid, int resolution, bool wave);
  std::shared_ptr<const SampleList> bgSrc20;
  int bgW = 0, bgH = 0;
  GLuint bgTex = 0;  // GL thread only
  GLuint frameOverlayTex = 0;  // GL thread only
  std::string frameFontPath;
  std::string frameLogoDir;
  uint64_t frameAssetsGen = 1;
  uint64_t frameOvBuiltGen = 0;
  uint64_t frameOvUploadedGen = 0;  // GL thread only
  FrameOverlayMeta frameOvMeta;
  // GL-thread reusable scratch buffers for blurred background texture upload.
  std::vector<float> bgBuf;
  std::vector<float> bgTmp;
  std::vector<uint16_t> bgOut;
  std::vector<uint8_t> bgOut8;
  ASurfaceControl* child = nullptr;
  struct Slot { AHardwareBuffer* buffer=nullptr; EGLImageKHR image=EGL_NO_IMAGE_KHR; GLuint texture=0, framebuffer=0; };
  std::array<Slot, 3> slots{};
  std::shared_ptr<RingState> ring;
  void clearTextures(bool contextCurrent = true) {
    if (contextCurrent) {
      for (const auto& level : levels) {
        for (const auto& texture : level.textures) glDeleteTextures(1, &texture.name);
      }
    }
    levels.clear();
    levelExtents.clear();
  }
  bool dropExtraMipLevels(bool contextCurrent = true) {
    if (levels.size() <= 1u) return false;
    if (contextCurrent) {
      for (size_t i = 1u; i < levels.size(); ++i) {
        for (const auto& texture : levels[i].textures) glDeleteTextures(1, &texture.name);
      }
    }
    levels.resize(1u);
    if (levelExtents.size() > 1u) levelExtents.resize(1u);
    return true;
  }
  template<class T>
  bool uploadLevel(uint32_t w, uint32_t h, const T* rgba, uint32_t maxLimit, Level& out) {
    while (glGetError() != GL_NO_ERROR) {}
    glActiveTexture(GL_TEXTURE0);
    out.width = w;
    out.height = h;
    out.cols = preview::split_texture_axis(w, maxLimit);
    out.rows = preview::split_texture_axis(h, maxLimit);
    out.textures.reserve(out.cols.size() * out.rows.size());
    glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(w));
    for (const auto& y : out.rows) {
      for (const auto& x : out.cols) {
        const preview::Tile tile{x, y};
        auto& texture = out.textures.emplace_back(Texture{tile});
        glGenTextures(1, &texture.name);
        glBindTexture(GL_TEXTURE_2D, texture.name);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, fp32 ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, fp32 ? GL_NEAREST : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        const auto* pixels = rgba +
            (static_cast<size_t>(tile.y.sample_offset) * w + tile.x.sample_offset) * 4u;
        glTexImage2D(GL_TEXTURE_2D, 0, fp32 ? GL_RGBA32F : GL_RGBA16F, tile.x.sample_length, tile.y.sample_length,
                     0, GL_RGBA, fp32 ? GL_FLOAT : GL_HALF_FLOAT, pixels);
        if (glGetError() != GL_NO_ERROR) {
          glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
          for (const auto& partial : out.textures) glDeleteTextures(1, &partial.name);
          out.textures.clear();
          return false;
        }
      }
    }
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    return true;
  }
  // The full-resolution texture stays resident. Read back just the small
  // frame background once, even when the surface is subsequently reattached.
  template<class T> bool readBackground(const std::vector<T>& pixels) {
    if (bgSrc20) return true;
    size_t k = 0;
    for (size_t i = 1; i < levels.size(); ++i)
      if (std::max(levels[i].width, levels[i].height) >= 144) k = i;
    const auto& level = levels[k];
    const auto w = level.width, h = level.height;
    if (!k) {
      bgSrc20 = sampleBackground(bgW, bgH, w, h, pixels.data());
      return true;
    }
    std::vector<float> data(size_t(w) * h * 4);
    GLint previous = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous);
    GLuint fb = 0;
    glGenFramebuffers(1, &fb);
    if (!fb) return false;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           level.textures.front().name, 0);
    const bool complete = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (complete) glReadPixels(0, 0, w, h, GL_RGBA, GL_FLOAT, data.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, previous);
    glDeleteFramebuffers(1, &fb);
    if (!complete || glGetError() != GL_NO_ERROR) return false;
    if constexpr (std::is_same_v<T, float>) {
      bgSrc20 = sampleBackground(bgW, bgH, w, h, data.data());
    } else {
      // FP16 stores scRGB, FP32 stores linear BT.2020, so keep the sampling type.
      std::vector<T> small(data.size());
      std::transform(data.begin(), data.end(), small.begin(), preview::TextureSample<T>::encode);
      bgSrc20 = sampleBackground(bgW, bgH, w, h, small.data());
    }
    return true;
  }
  bool generateMips() {
    GLint minor = 0;
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (minor < 1) return false;
    static constexpr char code[] = R"(
precision highp float;
precision highp int;
layout(local_size_x=16,local_size_y=8)in;
layout(binding=0) uniform highp sampler2D src;
#ifdef FULL
layout(rgba32f,binding=0) writeonly uniform highp image2D dst;
#else
layout(rgba16f,binding=0) writeonly uniform highp image2D dst;
#endif
vec4 quant(vec4 v){
#ifndef FULL
 uvec4 b=floatBitsToUint(v);
 vec4 r=uintBitsToFloat((b+0x1000u)&0xffffe000u);
 vec4 d=sign(v)*floor(abs(v)*16777216.+.5)/16777216.;
 return mix(clamp(r,-65504.,65504.),d,lessThan(abs(v),vec4(.00006103515625)));
#else
 return v;
#endif
}
// A 2n-1 to n reduction overlaps at most three source texels.
vec3 weights(int i,int l) {
 if((l&1)==0) return vec3(.5,.5,0);
 int n=(l+1)>>1;
 return vec3(i,n,n-1-i)/float(l);
}
vec4 row(ivec2 p,vec3 w){
 vec4 r=texelFetch(src,p+ivec2(1,0),0)*w.y;
 if(w.x>0.) r+=texelFetch(src,p,0)*w.x;
 if(w.z>0.) r+=texelFetch(src,p+ivec2(2,0),0)*w.z;
 return r;
}
void main(){
 ivec2 id=ivec2(gl_GlobalInvocationID.xy),s=textureSize(src,0);
 if(any(greaterThanEqual(id,(s+1)>>1)))return;
 ivec2 p=id*2;
 vec4 v;
 if(((s.x|s.y)&1)==0){
    v=.25*(texelFetch(src,p,0)+texelFetch(src,p+ivec2(1,0),0)+texelFetch(src,p+ivec2(0,1),0)+texelFetch(src,p+1,0));
 }else{
    p-=s&1;
    vec3 x=weights(id.x,s.x),y=weights(id.y,s.y);
    v=row(p+ivec2(0,1),x)*y.y;
    if(y.x>0.)v+=row(p,x)*y.x;
    if(y.z>0.)v+=row(p+ivec2(0,2),x)*y.z;
 }
 imageStore(dst,id,quant(vec4(v.rgb,1.)));
})";
    std::string source = "#version 310 es\n";
    if (fp32) source += "#define FULL\n";
    source += code;
    const GLuint compute = computeProgram(source.c_str());
    if (!compute) return false;
    glUseProgram(compute);
    glDeleteProgram(compute);
    const GLenum format = fp32 ? GL_RGBA32F : GL_RGBA16F;
    auto w = image.width, h = image.height;
    bool success = true;
    while (std::max(w, h) > 64) {
      w = (w + 1) / 2;
      h = (h + 1) / 2;
      const auto previous = levels.back().textures.front().name;
      auto& level = levels.emplace_back();
      level.width = w;
      level.height = h;
      level.cols = {{0, w, 0, w}};
      level.rows = {{0, h, 0, h}};
      auto& tex = level.textures.emplace_back(Texture{{level.cols[0], level.rows[0]}});
      glGenTextures(1, &tex.name);
      glBindTexture(GL_TEXTURE_2D, tex.name);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, fp32 ? GL_NEAREST : GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, fp32 ? GL_NEAREST : GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glTexStorage2D(GL_TEXTURE_2D, 1, format, w, h);
      glBindTexture(GL_TEXTURE_2D, previous);
      glBindImageTexture(0, tex.name, 0, GL_FALSE, 0, GL_WRITE_ONLY, format);
      if (glGetError() != GL_NO_ERROR) { success = false; break; }
      glDispatchCompute((w + 15) / 16, (h + 7) / 8, 1);
      glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
      if (glGetError() != GL_NO_ERROR) { success = false; break; }
      levelExtents.push_back({w, h});
    }
    glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
    glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_WRITE_ONLY, format);
    glUseProgram(program);
    return success && glGetError() == GL_NO_ERROR;
  }
  bool uploadTextures() {
    return fp32 ? uploadTextures(image.rgba_fp32) : uploadTextures(image.rgba_fp16);
  }
  template<class T> bool uploadTextures(const std::vector<T>& pixels) {
    GLint limit = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    if (limit <= 0) return false;
    const uint32_t maxLimit = std::min(textureLimit, static_cast<uint32_t>(limit));
    levels.clear();
    levelExtents.clear();
    levels.reserve(1u + mipLevels.size());
    levelExtents.reserve(1u + mipLevels.size());
    if (!uploadLevel(image.width, image.height, pixels.data(), maxLimit, levels.emplace_back())) {
      clearTextures();
      return false;
    }
    levelExtents.push_back({image.width, image.height});
    if (opaque && levels.front().textures.size() == 1 && mipLevels.empty()) {
      try {
        if ((std::max(image.width, image.height) <= 64 || generateMips()) && readBackground(pixels))
          return true;
      } catch (const std::bad_alloc&) {}
      dropExtraMipLevels();
      glUseProgram(program);
      while (glGetError() != GL_NO_ERROR) {}
    }
    if (mipLevels.empty() && std::max(image.width, image.height) > 64u) {
      try {
        // First-upload fallback still needs straight-alpha filtering. Only a
        // reattached surface has a cached background and a premultiplied base.
        const bool reattaching = bgSrc20 != nullptr;
        mipLevels = preview::build_2x_mip_levels(image.width, image.height, pixels, 64u, nullptr, reattaching);
      } catch (const std::exception&) {
        mipLevels.clear();
      }
    }
    if (!bgSrc20) {
      bgSrc20 = cpuBackground(bgW, bgH, image, pixels, mipLevels);
      for (auto& mip : mipLevels) preview::premultiply_for_upload(mip.pixels<T>());
    }
    for (auto& mip : mipLevels) {
      try {
        Level mipLevel;
        if (!uploadLevel(mip.width, mip.height, mip.pixels<T>().data(), maxLimit, mipLevel)) {
          break;
        }
        levels.push_back(std::move(mipLevel));
        levelExtents.push_back({mip.width, mip.height});
      } catch (const std::exception&) {
        break;
      }
    }
    std::vector<preview::MipLevel>().swap(mipLevels);
    return true;
  }
  void clearSlots(bool contextCurrent = true) {
    auto& api=surfaceApi();
    for(auto& s: slots) {
      if(contextCurrent && s.framebuffer) glDeleteFramebuffers(1,&s.framebuffer);
      if(contextCurrent && s.texture) glDeleteTextures(1,&s.texture);
      if(s.image!=EGL_NO_IMAGE_KHR) api.destroyImage(display,s.image);
      if(s.buffer) api.releaseBuffer(s.buffer);
      s=Slot{};
    }
    ring.reset(); ringWidth=ringHeight=0;
  }
  bool makeSlots(int w,int h) {
    if(w==ringWidth && h==ringHeight) return true;
    clearSlots(); auto& api=surfaceApi();
    AHardwareBuffer_Desc desc{}; desc.width=w; desc.height=h; desc.layers=1;
    desc.format=AHARDWAREBUFFER_FORMAT_R10G10B10A2_UNORM;
    desc.usage=AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE|AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER|AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    for(auto& s: slots) {
      if(api.allocate(&desc,&s.buffer)!=0 || !s.buffer) { clearSlots(); return false; }
      EGLClientBuffer b=api.clientBuffer(s.buffer);
      const EGLint attrs[]={EGL_IMAGE_PRESERVED_KHR,EGL_TRUE,EGL_NONE};
      if(!b || (s.image=api.createImage(display,EGL_NO_CONTEXT,EGL_NATIVE_BUFFER_ANDROID,b,attrs))==EGL_NO_IMAGE_KHR) { clearSlots(); return false; }
      glGenTextures(1,&s.texture); glBindTexture(GL_TEXTURE_2D,s.texture); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
      api.imageTexture(GL_TEXTURE_2D,static_cast<GLeglImageOES>(s.image));
      glGenFramebuffers(1,&s.framebuffer); glBindFramebuffer(GL_FRAMEBUFFER,s.framebuffer); glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,s.texture,0);
      if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE || glGetError()!=GL_NO_ERROR) { glBindFramebuffer(GL_FRAMEBUFFER,0); clearSlots(); return false; }
    }
    glBindFramebuffer(GL_FRAMEBUFFER,0); ring=std::make_shared<RingState>(); ringWidth=w; ringHeight=h; return true;
  }
};
Renderer::Renderer() : impl_(std::make_unique<Impl>()) {}
Renderer::~Renderer() { detach(); }
int Renderer::maxTextureSize() {
  EGLDisplay d = sharedDisplay(); if (d == EGL_NO_DISPLAY) return 0;
  EGLDisplay oldDisplay = eglGetCurrentDisplay();
  EGLContext oldContext = eglGetCurrentContext();
  EGLSurface oldDraw = eglGetCurrentSurface(EGL_DRAW), oldRead = eglGetCurrentSurface(EGL_READ);
  EGLint attrs[] = {EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT_KHR,EGL_NONE}; EGLConfig cfg; EGLint n=0;
  int result=0;
  if (eglChooseConfig(d,attrs,&cfg,1,&n) && n) {
    EGLint ca[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE}; EGLContext c=eglCreateContext(d,cfg,EGL_NO_CONTEXT,ca);
    EGLint pa[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE}; EGLSurface s=eglCreatePbufferSurface(d,cfg,pa);
    if(c!=EGL_NO_CONTEXT && s!=EGL_NO_SURFACE && eglMakeCurrent(d,s,s,c)) { glGetIntegerv(GL_MAX_TEXTURE_SIZE,&result); eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT); }
    if(s!=EGL_NO_SURFACE) eglDestroySurface(d,s); if(c!=EGL_NO_CONTEXT) eglDestroyContext(d,c);
  }
  if (oldDisplay != EGL_NO_DISPLAY && oldContext != EGL_NO_CONTEXT)
    eglMakeCurrent(oldDisplay, oldDraw, oldRead, oldContext);
  return result;
}
bool Renderer::decode(const std::string& path, uint32_t limit, std::string& error, DecodeOptions options) {
  try {
    auto image = decode_preview(path, std::numeric_limits<uint32_t>::max(), {}, nullptr, options);
    auto prepare = [&]<class T>(std::vector<T>& pixels) {
      if (!image.width || !image.height || pixels.empty()) { error="Image decode produced no pixels"; return false; }
      const preview::TextureSample<T> lut;
      float peak = 1.f;
      bool opaque = true;
      std::mutex peakMutex;
      hdrbridge::detail::parallel_pixel_blocks(pixels.size() / 4, [&](size_t begin, size_t end) {
        float local = 1.f;
        bool allOpaque = true;
        for (size_t i = begin; i < end; ++i) {
          const auto* px = pixels.data() + 4 * i;
          const float alpha = std::clamp(lut[px[3]], 0.f, 1.f);
          const float r = lut[px[0]], g = lut[px[1]], b = lut[px[2]];
          if constexpr (std::is_same_v<T, float>) {
            local = std::max(local, alpha * 1.6f * std::max({
                1.660491f*r - .587641f*g - .072850f*b, -.124550f*r + 1.132900f*g - .008349f*b,
                -.018151f*r - .100579f*g + 1.118730f*b}));
          } else local = std::max(local, alpha * std::max({r,g,b}));
          allOpaque &= alpha == 1.f;
        }
        std::lock_guard lock(peakMutex);
        peak = std::max(peak, local);
        opaque &= allOpaque;
      });
      const double sc = std::min(1.0, 144.0 / std::max(image.width, image.height));
      const int bgW = std::max(4, static_cast<int>(std::lround(image.width * sc)));
      const int bgH = std::max(4, static_cast<int>(std::lround(image.height * sc)));
      std::shared_ptr<SampleList> bgSrc;
      std::vector<preview::MipLevel> mipLevels;
      // Preserve straight-alpha filtering and the existing cross-texture borders.
      if (!opaque || std::max(image.width, image.height) > limit) {
        try {
          mipLevels = preview::build_2x_mip_levels(image.width, image.height, pixels);
        } catch (const std::exception&) {
          mipLevels.clear();
        }
        bgSrc = cpuBackground(bgW, bgH, image, pixels, mipLevels);
        if (!opaque) preview::premultiply_for_upload(pixels);
        for (auto& mip : mipLevels) preview::premultiply_for_upload(mip.pixels<T>());
      }
      const float reference = hdrbridge::finite_float(image.reference_nits);
      const bool sdr = image.is_sdr;
      const std::string cap1 = image.frame_caption1;
      const std::string cap2 = image.frame_caption2;
      {
        std::lock_guard<std::mutex> lock(impl_->stateMu);
        impl_->referenceNits = reference;
        impl_->isSdr = sdr;
        impl_->caption1 = cap1;
        impl_->caption2 = cap2;
        impl_->opaque = opaque;
        impl_->bgSrc20 = std::move(bgSrc);
        impl_->bgW = bgW;
        impl_->bgH = bgH;
        ++impl_->bgDirtyGen;
        ++impl_->frameAssetsGen;
        impl_->frameOvBuiltGen = 0;
        impl_->frameOvMeta = {};
        impl_->scope.invalidate();
        impl_->fp32 = image.linear_fp32;
        impl_->image = std::move(image);
        impl_->mipLevels = std::move(mipLevels);
        impl_->peak = std::clamp(peak / (203.f / 80.f), 1.f, 16.f);
        impl_->textureLimit = limit;
      }
      return true;
    };
    return image.linear_fp32 ? prepare(image.rgba_fp32) : prepare(image.rgba_fp16);
  } catch(const std::exception& e) { error=e.what(); return false; }
}
uint32_t Renderer::width() const { return impl_->image.width; }
uint32_t Renderer::height() const { return impl_->image.height; }
float Renderer::peakRatio() const { return impl_->peak; }
float Renderer::referenceNits() const { return impl_->referenceNits; }
bool Renderer::isSdr() const { return impl_->isSdr; }
const std::string& Renderer::frameCaption1() const { return impl_->caption1; }
const std::string& Renderer::frameCaption2() const { return impl_->caption2; }
bool Renderer::Impl::computeScope(const preview::ScopeGrid& grid, int resolution, bool wave) {
  using Scope = preview::RgbScope;
  const GLuint scopeProgram = scopePrograms[wave];
  if (!scopeProgram || !clearProgram || levels.empty()) return false;
  while (glGetError() != GL_NO_ERROR) {}
  const auto bytes = Scope::bytes(wave);
  auto& buffer = scopeBuffers[wave];
  if (!buffer) {
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, buffer);
    glBufferData(GL_SHADER_STORAGE_BUFFER, bytes, nullptr, GL_DYNAMIC_READ);
    if (glGetError() != GL_NO_ERROR) {
      glDeleteBuffers(1, &buffer);
      buffer = 0;
      return false;
    }
  }
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
  glUseProgram(clearProgram);
  glDispatchCompute(bytes / (128 * sizeof(uint32_t)), 1, 1);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
  glUseProgram(scopeProgram);
  glUniform4fv(glGetUniformLocation(scopeProgram, "map0"), 1, renderedMap.data());
  glUniform1i(glGetUniformLocation(scopeProgram, "linearWorking"), fp32);
  glActiveTexture(GL_TEXTURE0);
  const GLint extent = glGetUniformLocation(scopeProgram, "extent");
  const GLint tile = glGetUniformLocation(scopeProgram, "tile");
  glUniform4ui(glGetUniformLocation(scopeProgram, "lattice"), grid.x.length, grid.y.length, grid.x.size, grid.y.size);
  for (const auto& tex : levels.front().textures) {
    const auto& [x, y] = tex.tile;
    glBindTexture(GL_TEXTURE_2D, tex.name);
    const unsigned sx = grid.x.first(x.offset), sy = grid.y.first(y.offset);
    const unsigned nx = grid.x.end(x.offset + x.length) - sx, ny = grid.y.end(y.offset + y.length) - sy;
    if (!nx || !ny) continue;
    glUniform4ui(extent, nx, ny, sx, sy);
    glUniform2ui(tile, x.sample_offset, y.sample_offset);
    glUniform4ui(glGetUniformLocation(scopeProgram, "bounds"), x.offset, y.offset, x.offset + x.length, y.offset + y.length);
    const unsigned groupWidth = wave ? 16 : 128;
    glDispatchCompute((nx + groupWidth - 1) / groupWidth, (ny + 7) / 8, 1);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
  }
  glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
  glUseProgram(program);
  if (glGetError() != GL_NO_ERROR) return false;
  if (wave) scope.waveform.reserve(Scope::plane);
  auto* counts = static_cast<const uint32_t*>(glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, bytes, GL_MAP_READ_BIT));
  if (!counts) return false;
  scope.update(counts, grid.x.size * grid.y.size, renderedMap, resolution, wave);
  return glUnmapBuffer(GL_SHADER_STORAGE_BUFFER) == GL_TRUE;
}

std::array<double,4> Renderer::Impl::pixel(unsigned x, unsigned y) const {
  const auto& lut = preview::detail::half_to_float_lut();
  const auto& [ref, target, bias, boost] = renderedMap;
  const size_t i = (size_t(y) * image.width + x) * 4;
  const auto read = [&](int c) -> double {
    return fp32 ? image.rgba_fp32[i+c] : lut[image.rgba_fp16[i+c]];
  };
  const double a = std::clamp(read(3), 0., 1.);
  const double scale = a > 0 ? (fp32 ? 128. : 80.) / a : 0.;
  const double r = read(0)*scale, g = read(1)*scale, b = read(2)*scale;
  const auto mapped = map_preview_rgb(fp32 ? std::array<double,3>{r,g,b} :
      std::array<double,3>{std::max(0., .627404*r+.329283*g+.043313*b),
                           std::max(0., .069097*r+.919541*g+.011362*b),
                           std::max(0., .016391*r+.088013*g+.895595*b)}, ref,target,bias,boost,fp32);
  return {mapped[0], mapped[1], mapped[2], a};
}

std::array<float, 7> Renderer::probe(int x, int y) const {
  const auto& p = *impl_;
  std::array<float, 7> out{0,0,0,1,p.photoX,p.photoY,p.photoScale};
  const int w = int(p.image.width), h = int(p.image.height);
  if (x < 0 || y < 0 || x >= w || y >= h) return out;
  if (p.cornerRadius > 0) {
    const float dx = std::max(0.f, p.cornerRadius - (std::min(x,w-1-x)+.5f));
    const float dy = std::max(0.f, p.cornerRadius - (std::min(y,h-1-y)+.5f));
    if (dx*dx+dy*dy > p.cornerRadius*p.cornerRadius) return out;
  }
  const auto rgba = p.pixel(x, y);
  for (int c = 0; c < 4; ++c) out[c] = finite_float(rgba[c]);
  return out;
}

const preview::RgbScope* Renderer::updateScope(int resolution, bool wave) {
  auto& p = *impl_;
  if (p.scope.matches(p.renderedMap, resolution, wave)) return nullptr;
  const auto grid = preview::ScopeGrid::make(p.image.width, p.image.height, resolution);
  if (p.computeScope(grid, resolution, wave)) return &p.scope;
  std::vector<uint32_t> counts(wave ? preview::RgbScope::count : preview::RgbScope::bins);
  for (unsigned row = 0; row < grid.y.size; ++row) {
    for (unsigned col = 0; col < grid.x.size; ++col) {
      const auto [x, y] = grid.pixel(col, row);
      const auto mapped = p.pixel(x, y);
      for (unsigned c = 0; c < 3; ++c) {
        const auto pq = nitsToPq(mapped[c] * mapped[3]);
        if (wave) {
          const unsigned code = pq >= 1 ? 1023 : unsigned(pq * 1020);
          ++counts[(c * 1024 + code) * 1024 + x * 1024 / p.image.width];
        } else {
          ++counts[c * preview::RgbScope::side + preview::RgbScope::bin(pq)];
        }
      }
    }
  }
  p.scope.update(counts.data(), grid.x.size * grid.y.size, p.renderedMap, resolution, wave);
  return &p.scope;
}

float Renderer::setFrameOptions(const ConversionOptions& options) {
  std::lock_guard<std::mutex> lock(impl_->stateMu);
  if(impl_->frameOptions.frame_background!=options.frame_background) ++impl_->bgDirtyGen;
  impl_->frameOptions=options;
  ++impl_->frameAssetsGen;
  const float w=float(impl_->image.width), h=float(impl_->image.height);
  if(w<=0 || h<=0) return 1.f;
  if(options.frame_style==1)
    return (1+2*frame::pad)/(1+2*frame::pad*h/w);
  if(options.frame_style==2 &&
      frame::has_caption(options,impl_->image.frame_has_logo || !impl_->caption1.empty(),!impl_->caption2.empty()))
    return 1+frame::bar_height*std::min(w,h)/h;
  return 1.f;
}
void Renderer::setFrameEnabled(bool enabled) {
  std::lock_guard<std::mutex> lock(impl_->stateMu);
  if (impl_->frameEnabled != enabled) {
    impl_->frameEnabled = enabled;
    ++impl_->bgDirtyGen;
  }
}
void Renderer::setFrameAssets(const std::string& fontPath, const std::string& logoDir) {
  std::lock_guard<std::mutex> lock(impl_->stateMu);
  if (impl_->frameFontPath != fontPath || impl_->frameLogoDir != logoDir) {
    impl_->frameFontPath = fontPath;
    impl_->frameLogoDir = logoDir;
    ++impl_->frameAssetsGen;
    impl_->frameOvBuiltGen = 0;
    impl_->frameOvMeta = {};
  }
}
void Renderer::setLumaParams(int mode, float targetNits, float mult, float bias, float colorBoost, bool bypass) {
  std::lock_guard<std::mutex> lock(impl_->stateMu);
  impl_->lumaMode = mode;
  impl_->lumaTargetNits = std::isfinite(targetNits) ? std::clamp(targetNits, 0.0f, 10000.0f) : 1000.0f;
  impl_->lumaMult = std::isfinite(mult) ? std::clamp(mult, 0.0f, 50.0f) : 1.0f;
  impl_->lumaBias = std::isfinite(bias) ? std::clamp(bias, 0.005f, 0.995f) : 0.50f;
  impl_->lumaColorBoost = std::isfinite(colorBoost) ? std::clamp(colorBoost, 0.0f, 1.0f) : 0.0f;
  impl_->lumaBypass = bypass;
  ++impl_->bgDirtyGen;
}
int Renderer::attach(ANativeWindow* window, std::string& error) {
  detach(); auto& p=*impl_; if(!window) { error="No preview surface"; return 0; }
  auto tryMode = [&](int mode) -> bool {
    p.display=sharedDisplay();
    if(p.display==EGL_NO_DISPLAY) return false;
    const char* ex=eglQueryString(p.display,EGL_EXTENSIONS); auto& api=surfaceApi();
    if(mode==1 && (!api.ready() || !extension(ex,"EGL_ANDROID_get_native_client_buffer") || !extension(ex,"EGL_KHR_image_base") || !extension(ex,"EGL_ANDROID_native_fence_sync"))) return false;
    if(mode==2 && !extension(ex,"EGL_EXT_gl_colorspace_bt2020_pq")) return false;
    if(mode==3 && (!extension(ex,"EGL_EXT_pixel_format_float") || !extension(ex,"EGL_EXT_gl_colorspace_scrgb_linear"))) return false;
    EGLint scAttrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT_KHR,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLint pqAttrs[]={EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT_KHR,EGL_RED_SIZE,10,EGL_GREEN_SIZE,10,EGL_BLUE_SIZE,10,EGL_ALPHA_SIZE,2,EGL_NONE};
    EGLint floatAttrs[]={EGL_SURFACE_TYPE,EGL_WINDOW_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT_KHR,EGL_RED_SIZE,16,EGL_GREEN_SIZE,16,EGL_BLUE_SIZE,16,EGL_ALPHA_SIZE,16,kComponentType,kFloat,EGL_NONE};
    EGLConfig cfg; EGLint n=0;
    if(!eglChooseConfig(p.display,mode==1?scAttrs:mode==2?pqAttrs:floatAttrs,&cfg,1,&n) || !n) return false;
    EGLint ca[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE}; p.context=eglCreateContext(p.display,cfg,EGL_NO_CONTEXT,ca);
    if(p.context==EGL_NO_CONTEXT) return false;
    if(mode==1) {
      p.child=api.create(window,"HdrBridge HDR"); EGLint pa[]={EGL_WIDTH,1,EGL_HEIGHT,1,EGL_NONE}; p.surface=eglCreatePbufferSurface(p.display,cfg,pa);
      if(!p.child) return false;
    } else {
      EGLint format=0; eglGetConfigAttrib(p.display,cfg,EGL_NATIVE_VISUAL_ID,&format); ANativeWindow_setBuffersGeometry(window,0,0,format);
      EGLint sa[]={kColorspace,mode==2?kPq:kScRgbLinear,EGL_NONE}; p.surface=eglCreateWindowSurface(p.display,cfg,window,sa);
    }
    if(p.surface==EGL_NO_SURFACE || !eglMakeCurrent(p.display,p.surface,p.surface,p.context)) return false;
    const char* vs=R"(#version 300 es
      precision highp float; uniform vec4 bounds; uniform vec4 sampleRect0; uniform vec4 sampleRect1; uniform vec4 fullUvRect; uniform int flip; out vec2 uv0; out vec2 uv1; out vec2 fuv;
      void main(){
        bool right=(gl_VertexID&1)==1, top=gl_VertexID>=2;
        bool sampleTop=(top!=(flip==1));
        uv0=vec2(right?sampleRect0.z:sampleRect0.x,sampleTop?sampleRect0.y:sampleRect0.w);
        uv1=vec2(right?sampleRect1.z:sampleRect1.x,sampleTop?sampleRect1.y:sampleRect1.w);
        fuv=vec2(right?fullUvRect.z:fullUvRect.x,sampleTop?fullUvRect.y:fullUvRect.w);
        gl_Position=vec4(right?bounds.z:bounds.x,top?bounds.w:bounds.y,0,1);
      })";
    static const char* colorMath = R"(
      float nits_to_pq(float nits) {
        float y = linearWorking != 0 ? max(nits / 10000.0, 0.0) : clamp(nits / 10000.0, 0.0, 1.0);
        if (y <= 0.0) return 0.0;
        float ym = pow(y, 0.1593017578125);
        return pow(max((0.8359375 + 18.8515625 * ym) / (1.0 + 18.6875 * ym), 0.0), 78.84375);
      }
      float pq_to_nits(float pq) {
        float p = max(pq, 0.0);
        if (p <= 0.0) return 0.0;
        float pm = pow(p, 1.0 / 78.84375);
        float num = max(pm - 0.8359375, 0.0);
        if (num <= 0.0) return 0.0;
        float den = 18.8515625 - 18.6875 * pm;
        if (den <= 0.0) return 3.4028234e38;
        return min(pow(num / den, 1.0 / 0.1593017578125) * 10000.0, 3.4028234e38);
      }
      vec3 rgb2020_to_ictcp(vec3 rgb_nits) {
        vec3 r = max(rgb_nits, 0.0);
        vec3 lms = vec3(
          dot(r, vec3(0.412109375, 0.523925781, 0.063964844)),
          dot(r, vec3(0.166748047, 0.720458984, 0.112792969)),
          dot(r, vec3(0.024169922, 0.075439453, 0.900390625))
        );
        vec3 lp = vec3(nits_to_pq(lms.x), nits_to_pq(lms.y), nits_to_pq(lms.z));
        return vec3(
          0.5 * lp.x + 0.5 * lp.y,
          1.61376953125 * lp.x - 3.323486328125 * lp.y + 1.709716796875 * lp.z,
          4.378173828125 * lp.x - 4.24560546875 * lp.y - 0.132568359375 * lp.z
        );
      }
      vec3 ictcp_to_rgb2020(vec3 ic) {
        float I = ic.x, Ct = ic.y, Cp = ic.z;
        vec3 lp = clamp(vec3(
          I + 0.0086090370379328 * Ct + 0.111029625003026 * Cp,
          I - 0.0086090370379328 * Ct - 0.111029625003026 * Cp,
          I + 0.560031335710679 * Ct - 0.320627174987319 * Cp
        ), 0.0, 1.0);
        vec3 lms = vec3(pq_to_nits(lp.x), pq_to_nits(lp.y), pq_to_nits(lp.z));
        return vec3(
          dot(lms, vec3(3.436606694, -2.50645212, 0.06984542)),
          dot(lms, vec3(-0.79132956, 1.98360045, -0.19227090)),
          dot(lms, vec3(-0.02594990, -0.09891371, 1.12486361))
        );
      }
      float schlick_bias(float u, float b) {
        float uc = clamp(u, 0.0, 1.0);
        float bc = clamp(b, 0.005, 0.995);
        return uc / (((1.0 / bc) - 2.0) * (1.0 - uc) + 1.0);
      }
      vec3 apply_luma(vec3 c20_nits) {
        if (linearWorking == 0) c20_nits = max(c20_nits, 0.0);
        if (lumaBypass != 0) return c20_nits;
        float p_nits = map0.x;
        float t_nits = map0.y;
        float bias = map0.z;
        float color_boost = max(map0.w, 0.0);
        if (p_nits <= 0.0 || t_nits == p_nits) return c20_nits;
        float y = dot(c20_nits, vec3(0.2627, 0.6780, 0.0593));
        if (y <= 0.0) return linearWorking != 0 ? c20_nits : vec3(0.0);
        float y_out = y;
        float delta_pq = 0.0;
        {
          float P = nits_to_pq(p_nits);
          float T = nits_to_pq(t_nits);
          float x = nits_to_pq(y);
          float y_pq = x;
          if (t_nits > p_nits) {
            y_pq = x + (T - P) * schlick_bias(clamp(x / P, 0.0, 1.0), bias);
          } else if (x <= P) {
            float b = clamp(bias, 0.005, 0.995);
            float k = 1.0 / b - 2.0;
            float A = T * k;
            float Q = P + (T + x) * k;
            float C = x * (k + 1.0);
            float disc = max(Q * Q - 4.0 * A * C, 0.0);
            float u = (2.0 * C) / max(Q + sqrt(disc), 1e-6);
            y_pq = T * clamp(u, 0.0, 1.0);
          } else {
            y_pq = max(x - (P - T), 0.0);
          }
          delta_pq = y_pq - x;
          y_out = pq_to_nits(y_pq);
        }
        vec3 original = clamp(c20_nits * min(y_out / y, 3.4028234e38), -3.4028234e38, 3.4028234e38);
        vec3 bounded = clamp(original, 0.0, 10000.0);
        vec3 mapped = bounded;
        if (color_boost > 0.0 && delta_pq > 0.0) {
          vec3 ic = rgb2020_to_ictcp(mapped);
          float gain = 1.0 + color_boost * 4.0 * delta_pq;
          ic.y *= gain; ic.z *= gain;
          vec3 exp_rgb = max(ictcp_to_rgb2020(ic), 0.0);
          vec3 weights = vec3(0.2627, 0.6780, 0.0593);
          float exp_y = dot(exp_rgb, weights);
          if (exp_y > 0.0) mapped = min(exp_rgb * (dot(mapped, weights) / exp_y), 10000.0);
        }
        return linearWorking != 0 ? original + (mapped - bounded) : mapped;
      }
    )";
    static const std::string fs=std::string(R"(#version 300 es
      precision highp float;
      uniform highp sampler2D image0; uniform highp sampler2D image1; uniform sampler2D bgTex; uniform sampler2D overlayTex;
      uniform float lodBlend; uniform int mode; uniform float headroom; uniform float peak;
      uniform vec4 map0; // x=ref_peak_nits, y=target_nits, z=bias, w=color_boost
      uniform vec4 fbox; // ox_norm, oy_norm, w_norm, h_norm
      uniform vec4 fprm; // radius_norm, shadow_sigma_norm, has_overlay, frame_aspect
      uniform int linearWorking;
      uniform int lumaBypass;
      uniform int frameEnabled;
      uniform int framePass;  // 0=photo, 1=frame, 2=inset photo, 3=loupe base, 4=loupe continuation, 5=probe marker
      uniform vec4 lens; // radius in source pixels, center x/y, corner radius
      uniform vec3 frameInk;
      uniform float imgAspect;
      in vec2 uv0; in vec2 uv1; in vec2 fuv; out vec4 color;
    )") + colorMath + R"(
      vec3 frame_background(vec2 frameUV) {
          vec2 bmin = fbox.xy;
          vec2 bmax = fbox.xy + fbox.zw;
          float fa = max(fprm.w, 0.1);
          vec2 metric = vec2(fa, 1.0);
          vec2 hsz = fbox.zw * 0.5 * metric;
          float rad = max(fprm.x, 0.001);
          float sig = max(fprm.y, 0.002);
          vec2 q = abs((frameUV - (bmin + bmax) * 0.5) * metric) - (hsz - rad);
          float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rad;
          vec3 bgSdr = max(texture(bgTex, clamp(vec2(frameUV.x,fprm.x==0.0 ? (frameUV.y-(frameUV.y>=fbox.w ? 1.0-fbox.w : 0.0))/fbox.w : frameUV.y), 0.0, 1.0)).rgb, 0.0) * 203.0;
          float md = max(d, 0.0);
          float dist=md/sig;
          return fprm.y==0.0 ? bgSdr : bgSdr*pow(clamp(1.0-0.5*frameInk.y*exp(-dist*(0.8+0.35*dist)),0.0,1.0),2.4);
      }
      vec3 caption(vec2 coord,vec3 base) {
          if(fprm.z<0.5) return base;
          coord.y=1.0-(1.0-coord.y)*frameInk.z;
          // Compute derivatives on both sides of the strip boundary.
          vec2 dx=dFdx(coord), dy=dFdy(coord);
          if(coord.y<0.0) return base;
          vec2 t=textureGrad(overlayTex,coord,dx,dy).rg;
          return mix(base*(1.0-t.y),vec3(frameInk.x),t.x);
      }
      // A half-footprint spans at most one texel. Encode its overlap
      // across the nearest texel boundary in a single bilinear tap.
      vec2 areaTap(vec2 mid, vec2 span) {
        vec2 edge = floor(mid + 0.5);
        return edge - 0.5 + clamp((mid - edge) / span + 0.5, 0.0, 1.0);
      }
      // RGBA32F linear filtering is optional on GLES 3.0.
      vec4 filtered(highp sampler2D tex, vec2 uv) {
        if (linearWorking == 0) return textureLod(tex, uv, 0.0);
        ivec2 sz = textureSize(tex, 0);
        vec2 p = clamp(uv * vec2(sz) - 0.5, vec2(0.0), vec2(sz - 1));
        ivec2 a = ivec2(floor(p)), b = min(a + 1, sz - 1);
        vec2 f = fract(p);
        return mix(mix(texelFetch(tex, a, 0), texelFetch(tex, ivec2(b.x,a.y), 0), f.x),
                   mix(texelFetch(tex, ivec2(a.x,b.y), 0), texelFetch(tex, b, 0), f.x), f.y);
      }
      vec4 areaSample(vec2 uv) {
        vec2 sizePx = vec2(textureSize(image0, 0));
        vec2 footprint = fwidth(uv) * sizePx;
        if (max(footprint.x, footprint.y) <= 1.00001)
          return filtered(image0, uv);
        vec2 span = clamp(footprint, 1.0, 2.0) * 0.5;
        vec2 lo = areaTap(uv * sizePx - span * 0.5, span) / sizePx;
        vec2 hi = areaTap(uv * sizePx + span * 0.5, span) / sizePx;
        return 0.25 * (filtered(image0, lo) + filtered(image0, hi)
                     + filtered(image0, vec2(lo.x, hi.y))
                     + filtered(image0, vec2(hi.x, lo.y)));
      }
      void main(){
        if (framePass == 5) {
          // fuv is measured in dp from the center of the selected source pixel.
          vec2 a = abs(fuv);
          float arm = max(a.x,a.y);
          float dist = abs(length(a)-10.);
          if (arm >= 4. && arm <= 14.) dist = min(dist,min(a.x,a.y));
          float aa = .5 / lens.x;
          float coverage = 1.-smoothstep(1.5-aa,1.5+aa,dist);
          float line = 1.-smoothstep(.5-aa,.5+aa,dist);
          float white = mode == 2 ? nits_to_pq(203.) :
              mode == 1 ? 1.055*pow(1./headroom,1./2.4)-.055 : 1.;
          color = vec4(vec3(white*line),coverage*(.8+.2*line)*lens.y);
          return;
        }
        vec4 s;
        if (framePass >= 3) {
          if (dot(fuv,fuv) > 1.0) discard;
          vec2 offset = floor(fuv*lens.x + 0.5);
          vec2 local = floor(uv0 + 0.5) + offset;
          vec2 pos = lens.yz + offset + 0.5;
          vec2 corner = max(vec2(0.), lens.w - min(pos, uv1-pos));
          bool inside = all(greaterThanEqual(local,vec2(0.))) &&
              all(lessThan(local,vec2(textureSize(image0,0)))) && dot(corner,corner) <= lens.w*lens.w;
          if (!inside && framePass == 4) discard;
          s = inside ? texelFetch(image0, ivec2(local), 0) : vec4(0.);
        } else {
          s=areaSample(uv0);
          if(lodBlend>0.) s=mix(s,filtered(image1, uv1),lodBlend);
        }
        float alpha=clamp(s.a, 0.0, 1.0);
        vec3 c=alpha > 0.0 ? s.rgb / alpha : vec3(0.0);
        const mat3 m=mat3(0.627404,0.069097,0.016391, 0.329283,0.919541,0.088013, 0.043313,0.011362,0.895595);
        const mat3 mInv=mat3(1.660491,-0.124550,-0.018151, -0.587641,1.132900,-0.100579, -0.072850,-0.008349,1.118730);
        vec3 inputNits = linearWorking != 0 ? clamp(c * 128.0, -3.4028234e38, 3.4028234e38) : m * c * 80.0;
        vec3 c20_nits;
        if (framePass == 1) {
          c20_nits = caption(fuv,frame_background(fuv));
        } else if (framePass == 2) {
          float ia = max(imgAspect, 0.1);
          vec2 metric = vec2(ia, 1.0);
          vec2 hsz = vec2(0.5, 0.5) * metric;
          float radP = max(fprm.x / max(fbox.w, 0.01), 0.001);
          vec2 q = abs((fuv - vec2(0.5)) * metric) - (hsz - radP);
          float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radP;
          float mask = fprm.x==0.0 ? 1.0 : 1.0 - smoothstep(-0.0018, 0.0018, d);
          if (mask <= 0.0) discard;
          // Composite in linear light before PQ/sRGB encoding. Pass 2's
          // coordinates are relative to the inset, not the full frame.
          vec3 foreground = apply_luma(inputNits);
          float coverage = mask * alpha;
          c20_nits = coverage >= 1.0 ? foreground :
              mix(frame_background(fbox.xy + fuv * fbox.zw), foreground, coverage);
          c20_nits=caption(fbox.xy+fuv*fbox.zw,c20_nits);
        } else {
          // Lift straight RGB FIRST, then composite over black background using alpha.
          c20_nits = apply_luma(inputNits) * alpha;
        }
        if (framePass >= 3) {
          vec2 a = abs(fuv);
          float arm = max(a.x,a.y);
          float line = 1.0-length(fuv);
          if (arm > .065 && arm < .28) line = min(line, min(a.x,a.y));
          if (line < .036) c20_nits = vec3(line < .013 ? 203.0 : 0.0);
        }
        if(mode==1) {
          vec3 r = c20_nits / 203.0;
          float y=dot(r,vec3(.2627,.6780,.0593));
          float dynPeak = lumaBypass != 0 ? peak : max(peak, max(map0.y / 203.0, 1.0));
          if(y>1.&&dynPeak>headroom+.001) {
            float hdrSpan=dynPeak-1.;
            float availSpan=max(headroom-1.,0.);
            float e=y-1.;
            float ym = 1.;
            if (availSpan > .001) {
              float compression = hdrSpan > 1e19 ? e*((hdrSpan-availSpan)/hdrSpan)/availSpan
                                                 : e*(hdrSpan-availSpan)/(availSpan*hdrSpan);
              ym += e/(1.+compression);
            }
            r*=ym/y;
          }
          vec3 x=clamp(r/headroom,0.,1.);
          c=mix(1.055*pow(max(x,vec3(1e-6)),vec3(1./2.4))-.055,12.92*x,lessThanEqual(x,vec3(.0031308)));
        }
        else if(mode==2) {
          c = clamp(vec3(nits_to_pq(c20_nits.r), nits_to_pq(c20_nits.g), nits_to_pq(c20_nits.b)), 0.0, 1.0);
        }
        else {
          c = any(greaterThan(abs(c20_nits), vec3(1e38))) ? mInv * (c20_nits / 203.0) : (mInv * c20_nits) / 203.0;
          c = clamp(c, -65504.0, 65504.0);
        }
        color=vec4(c, 1.0);
      })";
    GLuint v=shader(GL_VERTEX_SHADER,vs), f=shader(GL_FRAGMENT_SHADER,fs.c_str());
    if(!v || !f) { if(v) glDeleteShader(v); if(f) glDeleteShader(f); return false; }
    p.program=glCreateProgram(); glAttachShader(p.program,v); glAttachShader(p.program,f); glLinkProgram(p.program); glDeleteShader(v); glDeleteShader(f); GLint ok=0; glGetProgramiv(p.program,GL_LINK_STATUS,&ok); if(!ok) return false;
    GLint minor = 0;
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (minor >= 1) {
      static const std::string cs = std::string(R"(#version 310 es
        precision highp float;
        precision highp int;
        layout(local_size_x=16, local_size_y=8) in;
        layout(std430, binding=0) buffer Counters { uint bins[]; };
        uniform highp sampler2D image0;
        uniform uvec4 extent;
        uniform uvec2 tile;
        uniform uvec4 bounds;
        uniform uvec4 lattice;
        uniform vec4 map0;
        uniform int linearWorking;
        const int lumaBypass = 0;
      )") + colorMath + R"(
        uint scopeMix(uint col, uint row) {
          uint h = col * 0x9E3779B9u + row * 0x85EBCA6Bu;
          h ^= h >> 16;
          h *= 0x7FEB352Du;
          h ^= h >> 15;
          h *= 0x846CA68Bu;
          return h ^ (h >> 16);
        }
        // Keep in sync with ScopeAxis::pixel.
        uint scopePixel(uint i, uint n, uint m, uint fraction, uint seed) {
          uint stride = n / m, rem = n % m;
          if (rem == 0u) return i * stride + ((fraction * stride) >> 16);
          uint span = n - m;
          uint drop = (seed >> 16) % (min(span, 0xffffffffu / m) + 1u);
          uint limit = min(drop, span - drop);
          uint f = seed & 65535u;
          uint phase = f * (n >> 16) + ((f * (n & 65535u)) >> 16);
          uint offset = (phase + n - i * drop % n + ((fraction * (limit + 1u)) >> 16)) % n;
          return i * stride + (i * rem + offset) / m;
        }
        #ifdef HISTOGRAM
        shared uint localBins[3072];
        #endif
        void accumulatePixel(uvec2 id) {
          if (any(greaterThanEqual(id, extent.xy))) return;
          uvec2 sampleId = id + extent.zw;
          uvec2 sourceSize = lattice.xy, sampleSize = lattice.zw;
          uvec2 pos = sampleId;
          if (any(notEqual(sourceSize, sampleSize))) {
            uint h = scopeMix(sampleId.x, sampleId.y);
            pos.x = scopePixel(sampleId.x, sourceSize.x, sampleSize.x, h & 65535u, scopeMix(sampleId.y, 726u));
            pos.y = scopePixel(sampleId.y, sourceSize.y, sampleSize.y, h >> 16, scopeMix(pos.x, 1726u));
          }
          if (any(lessThan(pos, bounds.xy)) || any(greaterThanEqual(pos, bounds.zw))) return;
          vec4 s = texelFetch(image0, ivec2(pos - tile.xy), 0);
          float a = clamp(s.a, 0., 1.);
          vec3 c = a > 0. ? s.rgb / a : vec3(0.);
          const mat3 m=mat3(0.627404,0.069097,0.016391, 0.329283,0.919541,0.088013, 0.043313,0.011362,0.895595);
          vec3 nits = linearWorking != 0 ? clamp(c * 128., -3.4028234e38, 3.4028234e38) : m * c * 80.;
          vec3 rgb = apply_luma(nits) * a;
          uint col = pos.x * 1024u / sourceSize.x;
          for (uint ch = 0u; ch < 3u; ++ch) {
            float pq = clamp(nits_to_pq(rgb[ch]), 0., 1.);
            #ifdef HISTOGRAM
            uint binIndex = min(1023u, uint(pq * 1024.0));
            atomicAdd(localBins[ch * 1024u + binIndex], 1u);
            #else
            uint code = uint(pq * 1020.0);
            if (code == 1020u) code = 1023u;
            atomicAdd(bins[(ch * 1024u + code) * 1024u + col], 1u);
            #endif
          }
        }
        void main() {
          uvec2 id = gl_GlobalInvocationID.xy;
          #ifdef HISTOGRAM
          uint lane = gl_LocalInvocationIndex;
          for (uint i = lane; i < 3072u; i += 128u) localBins[i] = 0u;
          barrier();
          id.x += gl_WorkGroupID.x * 112u;
          for (uint i = 0u; i < 8u; ++i) accumulatePixel(id + uvec2(i * 16u, 0u));
          barrier();
          for (uint i = lane; i < 3072u; i += 128u)
            if (localBins[i] != 0u) atomicAdd(bins[i], localBins[i]);
          #else
          accumulatePixel(id);
          #endif
        })";
      p.clearProgram = computeProgram(R"(#version 310 es
        layout(local_size_x=128) in;
        layout(std430, binding=0) buffer Counters { highp uint bins[]; };
        void main() { bins[gl_GlobalInvocationID.x] = 0u; })");
      std::string histogram = cs;
      histogram.insert(histogram.find('\n') + 1, "#define HISTOGRAM\n");
      p.scopePrograms[0] = computeProgram(histogram.c_str());
      p.scopePrograms[1] = computeProgram(cs.c_str());
    }
    p.uniforms.image0 = glGetUniformLocation(p.program, "image0");
    p.uniforms.image1 = glGetUniformLocation(p.program, "image1");
    p.uniforms.bgTex = glGetUniformLocation(p.program, "bgTex");
    p.uniforms.overlayTex = glGetUniformLocation(p.program, "overlayTex");
    p.uniforms.lodBlend = glGetUniformLocation(p.program, "lodBlend");
    p.uniforms.mode = glGetUniformLocation(p.program, "mode");
    p.uniforms.flip = glGetUniformLocation(p.program, "flip");
    p.uniforms.headroom = glGetUniformLocation(p.program, "headroom");
    p.uniforms.peak = glGetUniformLocation(p.program, "peak");
    p.uniforms.map0 = glGetUniformLocation(p.program, "map0");
    p.uniforms.fbox = glGetUniformLocation(p.program, "fbox");
    p.uniforms.fprm = glGetUniformLocation(p.program, "fprm");
    p.uniforms.linearWorking = glGetUniformLocation(p.program, "linearWorking");
    p.uniforms.lumaBypass = glGetUniformLocation(p.program, "lumaBypass");
    p.uniforms.frameEnabled = glGetUniformLocation(p.program, "frameEnabled");
    p.uniforms.lens = glGetUniformLocation(p.program, "lens");
    p.uniforms.framePass = glGetUniformLocation(p.program, "framePass");
    p.uniforms.imgAspect = glGetUniformLocation(p.program, "imgAspect");
    p.uniforms.fullUvRect = glGetUniformLocation(p.program, "fullUvRect");
    p.uniforms.bounds = glGetUniformLocation(p.program, "bounds");
    p.uniforms.sampleRect0 = glGetUniformLocation(p.program, "sampleRect0");
    p.uniforms.sampleRect1 = glGetUniformLocation(p.program, "sampleRect1");
    glGenVertexArrays(1,&p.vao);
    if(mode==1 && !p.makeSlots(64,64)) return false;
    p.mode=mode; return true;
  };
  for(int mode: {1,2,3}) { if(tryMode(mode)) { error.clear(); return mode; } detach(); }
  error="No supported HDR SurfaceControl, PQ, or linear floating-point window configuration"; return 0;
}
FrameResult Renderer::render(int w,int h,float scale,float x,float y,float displayHeadroom,Loupe loupe) {
  auto& p=*impl_; if(p.surface==EGL_NO_SURFACE || !p.image.width || w<=0 || h<=0 || !std::isfinite(scale) || scale<=0 || !std::isfinite(x) || !std::isfinite(y)) return FrameResult::Busy;
  if(!eglMakeCurrent(p.display,p.surface,p.surface,p.context)) return FrameResult::Busy;
  int index=-1; auto& api=surfaceApi();
  if(p.mode==1) {
    if(!p.makeSlots(w,h)) {
      if(!p.dropExtraMipLevels(true)) return FrameResult::Busy;
      glFinish();
      if(!p.makeSlots(w,h)) return FrameResult::Busy;
    }
  }
  glActiveTexture(GL_TEXTURE0);
  if(p.levels.empty() && !p.uploadTextures()) return FrameResult::Unavailable;
  if(p.mode==1) {
    std::lock_guard<std::mutex> lock(p.ring->mutex);
    for(int i=0;i<3;++i) {
      if(p.ring->busy[i]) continue;
      int fd=p.ring->fence[i];
      if(fd>=0) { pollfd f{fd,POLLIN,0}; if(poll(&f,1,0)<=0 || !(f.revents&POLLIN)) continue; close(fd); p.ring->fence[i]=-1; }
      index=i; break;
    }
    if(index<0) return FrameResult::Busy;
    glBindFramebuffer(GL_FRAMEBUFFER,p.slots[index].framebuffer);
  } else glBindFramebuffer(GL_FRAMEBUFFER,0);
  glViewport(0,0,w,h); glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT); glUseProgram(p.program);
  // Snapshot all UI-shared state under stateMu so the render thread never races or reads freed buffers.
  int snapLumaMode = 0;
  float snapLumaTargetNits = 1000.0f, snapLumaMult = 1.0f, snapLumaBias = 0.50f, snapLumaColorBoost = 0.0f;
  ConversionOptions frameOptions;
  bool snapLumaBypass = false, snapFrameEnabled = false;
  float snapReferenceNits = 203.0f, snapPeak = 1.0f;
  uint64_t snapBgGen = 0, snapAssetsGen = 0, snapOvBuiltGen = 0;
  std::shared_ptr<const SampleList> snapBgSrc;
  int snapBgW = 0, snapBgH = 0;
  uint32_t srcW = 0, srcH = 0;
  std::string snapFontPath, snapLogoDir;
  FrameOverlayMeta ovMeta{};
  bool needOverlayBuild = false;
  std::vector<uint8_t> snapExif, snapXmp;
  {
    std::lock_guard<std::mutex> lock(p.stateMu);
    snapLumaMode = p.lumaMode;
    snapLumaTargetNits = p.lumaTargetNits;
    snapLumaMult = p.lumaMult;
    snapLumaBias = p.lumaBias;
    snapLumaColorBoost = p.lumaColorBoost;
    snapLumaBypass = p.lumaBypass;
    snapFrameEnabled = p.frameEnabled && frame::visible(p.frameOptions,
        p.image.frame_has_logo || !p.caption1.empty(), !p.caption2.empty());
    if(snapFrameEnabled) frameOptions=p.frameOptions;
    snapReferenceNits = p.referenceNits;
    snapPeak = p.peak;
    snapBgGen = p.bgDirtyGen;
    snapBgSrc = p.bgSrc20;
    snapBgW = p.bgW;
    snapBgH = p.bgH;
    srcW = p.image.width;
    srcH = p.image.height;
    snapAssetsGen = p.frameAssetsGen;
    snapOvBuiltGen = p.frameOvBuiltGen;
    ovMeta = p.frameOvMeta;
    needOverlayBuild = snapFrameEnabled && !p.frameFontPath.empty() &&
                       snapOvBuiltGen != snapAssetsGen && srcW > 0 && srcH > 0;
    if (needOverlayBuild) {
      snapFontPath = p.frameFontPath;
      snapLogoDir = p.frameLogoDir;
      snapExif = p.image.exif;
      snapXmp = p.image.xmp;
    }
  }
  const auto& u = p.uniforms;
  glUniform1i(u.image0, 0);
  glUniform1i(u.image1, 1);
  glUniform1i(u.mode, p.mode);
  glUniform1i(u.flip, p.mode == 1);
  const float refNits = snapReferenceNits;
  const bool bp = snapLumaBypass || snapLumaMode == 0 || refNits <= 0.0f;
  const float rawTgtNits = snapLumaMode == 1 ? std::clamp(snapLumaTargetNits, 0.0f, 10000.0f)
                         : snapLumaMode == 2 ? (p.fp32 ? hdrbridge::finite_float(double(refNits) * snapLumaMult) : std::clamp(refNits * snapLumaMult, 0.0f, 10000.0f))
                         : refNits;
  const float tgtNits = bp ? refNits : rawTgtNits;
  p.renderedMap = {refNits, tgtNits, snapLumaBias, snapLumaColorBoost};
  glUniform4fv(u.map0, 1, p.renderedMap.data());
  glUniform1i(u.linearWorking, p.fp32 ? 1 : 0);
  glUniform1i(u.lumaBypass, bp ? 1 : 0);
  glUniform1i(u.frameEnabled, snapFrameEnabled ? 1 : 0);
  glUniform1i(u.bgTex, 2);
  const float imgAsp = srcH > 0 ? static_cast<float>(srcW) / static_cast<float>(srcH) : 1.0f;
  glUniform1f(u.imgAspect, imgAsp);
  if (snapFrameEnabled && snapBgSrc && !snapBgSrc->empty() && snapBgW > 0 && snapBgH > 0 &&
      (p.bgUploadedGen != snapBgGen || !p.bgTex)) {
    const bool solid=frame::solid(frameOptions.frame_background);
    const int bw = solid ? 1 : snapBgW, bh = solid ? 1 : snapBgH;
    const size_t n = static_cast<size_t>(bw) * static_cast<size_t>(bh);
    p.bgBuf.resize(n * 3u);
    p.bgTmp.resize(n * 3u);
    if (!solid) {
      constexpr float kInvHrSq = (203.0f / 10000.0f) * (203.0f / 10000.0f);
      for (size_t i = 0; i < n; ++i) {
        const auto& c = (*snapBgSrc)[i];
        const auto mapped = map_preview_rgb({c[0], c[1], c[2]}, refNits, tgtNits,
                                            snapLumaBias, snapLumaColorBoost, p.fp32);
        const float r = float(mapped[0] / 203.0), g = float(mapped[1] / 203.0), bl = float(mapped[2] / 203.0);
        const float mh = std::max({r, g, bl});
        const float ms = mh > 1e19f
            ? mh * ((1.0f + mh * kInvHrSq) / (1.0f + mh))
            : mh * (1.0f + mh * kInvHrSq) / (1.0f + mh);
        const float s = mh > 0.0f ? (ms / mh) * c[3] : 0.0f;
        p.bgBuf[i * 3u] = r * s;
        p.bgBuf[i * 3u + 1u] = g * s;
        p.bgBuf[i * 3u + 2u] = bl * s;
      }
      const int rad = std::max(1, static_cast<int>(std::lround(std::max(bw, bh) * (68.0f / 1024.0f))));
      auto blurAxis = [&](bool vert) {
        const int lines = vert ? bw : bh, len = vert ? bh : bw;
        const float inv = 1.0f / (2 * rad + 1);
        auto idx = [&](int l, int pos) -> size_t {
          return (vert ? size_t(pos) * bw + l : size_t(l) * bw + pos) * 3u;
        };
        for (int l = 0; l < lines; ++l) {
          double sr = 0, sg = 0, sb = 0;
          for (int i = -rad; i <= rad; ++i) {
            const size_t kk = idx(l, std::clamp(i, 0, len - 1));
            sr += p.bgBuf[kk]; sg += p.bgBuf[kk + 1]; sb += p.bgBuf[kk + 2];
          }
          for (int px = 0; px < len; ++px) {
            const size_t o = idx(l, px);
            p.bgTmp[o] = float(sr * inv);
            p.bgTmp[o + 1] = float(sg * inv);
            p.bgTmp[o + 2] = float(sb * inv);
            const size_t k1 = idx(l, std::clamp(px - rad, 0, len - 1));
            const size_t k2 = idx(l, std::clamp(px + rad + 1, 0, len - 1));
            sr += p.bgBuf[k2] - p.bgBuf[k1];
            sg += p.bgBuf[k2 + 1] - p.bgBuf[k1 + 1];
            sb += p.bgBuf[k2 + 2] - p.bgBuf[k1 + 2];
          }
        }
        p.bgBuf.swap(p.bgTmp);
      };
      for (int pass = 0; pass < 2; ++pass) { blurAxis(false); blurAxis(true); }
    }
    for(auto& v:p.bgBuf) v=frame::surface(v,frameOptions.frame_background);
    p.bgOut.resize(n * 4u);
    for (size_t i = 0; i < n; ++i) {
      const float r = std::isfinite(p.bgBuf[i * 3u + 0]) ? std::max(p.bgBuf[i * 3u + 0], 0.0f) : 0.0f;
      const float g = std::isfinite(p.bgBuf[i * 3u + 1]) ? std::max(p.bgBuf[i * 3u + 1], 0.0f) : 0.0f;
      const float bl = std::isfinite(p.bgBuf[i * 3u + 2]) ? std::max(p.bgBuf[i * 3u + 2], 0.0f) : 0.0f;
      p.bgOut[i * 4u + 0] = preview::detail::float_to_half(r);
      p.bgOut[i * 4u + 1] = preview::detail::float_to_half(g);
      p.bgOut[i * 4u + 2] = preview::detail::float_to_half(bl);
      p.bgOut[i * 4u + 3] = 0x3c00u;  // 1.0 in IEEE FP16
    }
    if (!p.bgTex) glGenTextures(1, &p.bgTex);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, p.bgTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    while (glGetError() != GL_NO_ERROR) {}
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, bw, bh, 0, GL_RGBA, GL_HALF_FLOAT, p.bgOut.data());
    if (glGetError() != GL_NO_ERROR) {
      p.bgOut8.resize(n * 4u);
      for (size_t i = 0; i < n; ++i) {
        const float r = std::isfinite(p.bgBuf[i * 3u + 0]) ? p.bgBuf[i * 3u + 0] : 0.0f;
        const float g = std::isfinite(p.bgBuf[i * 3u + 1]) ? p.bgBuf[i * 3u + 1] : 0.0f;
        const float bl = std::isfinite(p.bgBuf[i * 3u + 2]) ? p.bgBuf[i * 3u + 2] : 0.0f;
        p.bgOut8[i * 4u + 0] = static_cast<uint8_t>(std::lround(std::clamp(r, 0.f, 1.f) * 255.f));
        p.bgOut8[i * 4u + 1] = static_cast<uint8_t>(std::lround(std::clamp(g, 0.f, 1.f) * 255.f));
        p.bgOut8[i * 4u + 2] = static_cast<uint8_t>(std::lround(std::clamp(bl, 0.f, 1.f) * 255.f));
        p.bgOut8[i * 4u + 3] = 255;
      }
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bw, bh, 0, GL_RGBA, GL_UNSIGNED_BYTE, p.bgOut8.data());
    }
    p.bgUploadedGen = snapBgGen;
  }
  if (needOverlayBuild) {
    GLint maxTex = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
    // Cap overlay resolution at 2048 px long edge (sharp on phone screens while slashing RAM/mipmap time).
    const uint32_t safeMaxSrc = static_cast<uint32_t>(std::max(512, std::min(2048, static_cast<int>(maxTex * 0.78))));
    const uint32_t targetEdge = std::min<uint32_t>(std::max(srcW, srcH), safeMaxSrc);
    PreviewFrameOverlay ov = render_preview_frame_overlay(
        srcW, srcH, snapExif, snapXmp, snapFontPath, snapLogoDir, targetEdge, frameOptions);
    if (ov.width > static_cast<uint32_t>(maxTex) || ov.height > static_cast<uint32_t>(maxTex))
      ov = {};
    FrameOverlayMeta builtMeta{};
    if (ov.width > 0 && ov.height > 0 && !ov.text_alpha.empty()) {
      builtMeta = {ov.width, ov.height, ov.ox_norm, ov.oy_norm,
                   ov.w_norm, ov.h_norm, ov.radius_norm, ov.shadow_sigma_norm,
                   float(ov.height)/float(ov.text_alpha.size()/(2*ov.width))};
    }
    bool accepted = false;
    {
      std::lock_guard<std::mutex> lock(p.stateMu);
      if (p.frameAssetsGen == snapAssetsGen) {
        p.frameOvMeta = builtMeta;
        p.frameOvBuiltGen = snapAssetsGen;
        accepted = true;
      }
    }
    if (accepted) {
      ovMeta = builtMeta;
      if (builtMeta.width > 0 && builtMeta.height > 0 && !ov.text_alpha.empty()) {
        if (!p.frameOverlayTex) glGenTextures(1, &p.frameOverlayTex);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, p.frameOverlayTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, ov.width, GLsizei(ov.text_alpha.size()/(2*ov.width)),
                     0, GL_RG, GL_UNSIGNED_BYTE, ov.text_alpha.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      } else if (p.frameOverlayTex) {
        glDeleteTextures(1, &p.frameOverlayTex);
        p.frameOverlayTex = 0;
      }
      p.frameOvUploadedGen = snapAssetsGen;
    }
    std::vector<uint8_t>().swap(ov.text_alpha);
  }
  glUniform1i(u.overlayTex, 3);
  if (p.frameOverlayTex) {
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, p.frameOverlayTex);
  }
  const float hfFallback = 1.0f / 1.185f;
  const bool hasOv = ovMeta.width > 0 && ovMeta.height > 0 && p.frameOverlayTex != 0 &&
                     p.frameOvUploadedGen == snapAssetsGen;
  const float oxN = hasOv ? ovMeta.ox_norm : (1.0f - hfFallback) * 0.5f;
  const float oyN = hasOv ? ovMeta.oy_norm : 0.04f * hfFallback;
  const float wN = hasOv ? ovMeta.w_norm : hfFallback;
  const float hN = hasOv ? ovMeta.h_norm : hfFallback;
  const float radN = hasOv ? ovMeta.radius_norm : 0.013f * hfFallback;
  const float sigN = hasOv ? ovMeta.shadow_sigma_norm : 0.025f * hfFallback;
  const float fAsp = (hasOv && ovMeta.height > 0)
                         ? static_cast<float>(ovMeta.width) / static_cast<float>(ovMeta.height)
                         : imgAsp;
  glUniform4f(u.fbox, oxN, oyN, wN, hN);
  glUniform3f(glGetUniformLocation(p.program,"frameInk"),frameOptions.frame_style==1 ?
      std::clamp(tgtNits,203.f,frame::max_white) : 203.f*frame::ink(frameOptions.frame_style,frameOptions.frame_background),frame::strength,ovMeta.captionScale);
  glUniform4f(u.fprm, radN, sigN, hasOv ? 1.0f : 0.0f, fAsp);
  if (p.bgTex) {
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, p.bgTex);
  }
  const GLint fullUvRectUniform = u.fullUvRect;
  float desired=std::clamp(std::max(snapPeak, bp ? 1.0f : tgtNits / 203.0f),1.f,16.f);
  float headroom=(displayHeadroom>0.f && std::isfinite(displayHeadroom)) ? std::clamp(displayHeadroom,1.f,desired) : desired;
  glUniform1f(u.headroom, headroom);
  glUniform1f(u.peak, desired);
  glBindVertexArray(p.vao);
  const GLint boundsUniform = u.bounds;
  const GLint sampleRect0Uniform = u.sampleRect0;
  const GLint sampleRect1Uniform = u.sampleRect1;
  const GLint framePassUniform = u.framePass;
  glUniform1i(framePassUniform, 0);
  float drawScale = scale, drawX = x, drawY = y;
  if (snapFrameEnabled) {
    const float ratio=wN/hN;

    const float fw=p.image.width*drawScale, fh=p.image.height*drawScale*ratio;
    const float left=x, top=y;
    float fLeft = 2.0f * left / w - 1.0f;
    float fRight = 2.0f * (left + fw) / w - 1.0f;
    float fTop = 1.0f - 2.0f * top / h;
    float fBottom = 1.0f - 2.0f * (top + fh) / h;
    glUniform1i(framePassUniform, 1);
    glUniform4f(boundsUniform, fLeft, p.mode == 1 ? -fTop : fBottom, fRight, p.mode == 1 ? -fBottom : fTop);
    glUniform4f(fullUvRectUniform, 0.0f, 0.0f, 1.0f, 1.0f);
    glUniform4f(sampleRect0Uniform, 0.0f, 0.0f, 1.0f, 1.0f);
    glUniform4f(sampleRect1Uniform, 0.0f, 0.0f, 1.0f, 1.0f);
    glUniform1f(u.lodBlend, 0.0f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    drawScale *= wN;
    drawX = left + fw * oxN;
    drawY = top + fh * oyN;
    glUniform1i(framePassUniform, 2);
    glDisable(GL_BLEND);
  }
  p.photoX = drawX;
  p.photoY = drawY;
  p.photoScale = drawScale;
  p.cornerRadius = snapFrameEnabled ? p.image.height * (radN / std::max(hN, .01f)) : 0;

  const auto selection = preview::select_trilinear_levels(
      p.image.width, p.image.height, drawScale, p.levelExtents);
  const auto& level0 = p.levels[selection.level0];
  const auto& level1 = p.levels[selection.level1];
  const auto xSpans = preview::trilinear_axis_spans(
      p.image.width, level0.width, level0.cols, level1.width, level1.cols, selection.blend);
  const auto ySpans = preview::trilinear_axis_spans(
      p.image.height, level0.height, level0.rows, level1.height, level1.rows, selection.blend);
  const double rx0 = static_cast<double>(level0.width) / p.image.width;
  const double ry0 = static_cast<double>(level0.height) / p.image.height;
  const double rx1 = static_cast<double>(level1.width) / p.image.width;
  const double ry1 = static_cast<double>(level1.height) / p.image.height;
  glUniform1f(u.lodBlend, selection.blend);
  for (const auto& ry : ySpans) {
    const float top = 1 - 2 * static_cast<float>(drawY + ry.base_start * drawScale) / h;
    const float bottom = 1 - 2 * static_cast<float>(drawY + ry.base_end * drawScale) / h;
    if (top <= -1 || bottom >= 1) continue;
    for (const auto& rx : xSpans) {
      const float left = 2 * static_cast<float>(drawX + rx.base_start * drawScale) / w - 1;
      const float right = 2 * static_cast<float>(drawX + rx.base_end * drawScale) / w - 1;
      if (right <= -1 || left >= 1) continue;
      const auto& tex0 = level0.textures[ry.tile0 * level0.cols.size() + rx.tile0];
      const auto& tex1 = level1.textures[ry.tile1 * level1.cols.size() + rx.tile1];
      glUniform4f(boundsUniform, left, p.mode==1 ? -top : bottom, right, p.mode==1 ? -bottom : top);
      glUniform4f(fullUvRectUniform,
                  static_cast<float>(rx.base_start) / p.image.width,
                  static_cast<float>(ry.base_start) / p.image.height,
                  static_cast<float>(rx.base_end) / p.image.width,
                  static_cast<float>(ry.base_end) / p.image.height);
      const float u0 = static_cast<float>(rx.base_start * rx0 - tex0.tile.x.sample_offset);
      const float v0 = static_cast<float>(ry.base_start * ry0 - tex0.tile.y.sample_offset);
      const float u0End = static_cast<float>(rx.base_end * rx0 - tex0.tile.x.sample_offset);
      const float v0End = static_cast<float>(ry.base_end * ry0 - tex0.tile.y.sample_offset);
      glUniform4f(sampleRect0Uniform,
                  u0 / tex0.tile.x.sample_length, v0 / tex0.tile.y.sample_length,
                  u0End / tex0.tile.x.sample_length, v0End / tex0.tile.y.sample_length);
      const float u1 = static_cast<float>(rx.base_start * rx1 - tex1.tile.x.sample_offset);
      const float v1 = static_cast<float>(ry.base_start * ry1 - tex1.tile.y.sample_offset);
      const float u1End = static_cast<float>(rx.base_end * rx1 - tex1.tile.x.sample_offset);
      const float v1End = static_cast<float>(ry.base_end * ry1 - tex1.tile.y.sample_offset);
      glUniform4f(sampleRect1Uniform,
                  u1 / tex1.tile.x.sample_length, v1 / tex1.tile.y.sample_length,
                  u1End / tex1.tile.x.sample_length, v1End / tex1.tile.y.sample_length);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, tex0.name);
      glActiveTexture(GL_TEXTURE1);
      glBindTexture(GL_TEXTURE_2D, tex1.name);
      glDrawArrays(GL_TRIANGLE_STRIP,0,4);
    }
  }
  glActiveTexture(GL_TEXTURE0);
  // Composite before presentation so the photo and its marker share one transform and fence.
  if (loupe.opacity > 0 && loupe.right > 0 && loupe.bottom > loupe.top) {
    const float cx = 2*(drawX + (loupe.pixelX+.5f)*drawScale)/w - 1;
    const float cy = (1 - 2*(drawY + (loupe.pixelY+.5f)*drawScale)/h) * (p.mode == 1 ? -1 : 1);
    const float dx = 32*loupe.density/w, dy = 32*loupe.density/h;
    glUniform1i(framePassUniform, 5);
    glUniform4f(boundsUniform, cx-dx, cy-dy, cx+dx, cy+dy);
    glUniform4f(fullUvRectUniform, -16,-16,16,16);
    glUniform4f(u.lens, loupe.density, loupe.opacity, 0, 0);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, p.mode == 1 ? loupe.top : h-loupe.bottom, loupe.right, loupe.bottom-loupe.top);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLE_STRIP,0,4);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
  }
  if (loupe.radius > 0) {
    const float radius = loupe.radius;
    const float span = radius / std::max(4.f, 4.f * scale);
    const float cx = 2*loupe.x/w - 1, cy = 1 - 2*loupe.y/h;
    const float dx = 2*radius/w, dy = 2*radius/h;
    glUniform4f(boundsUniform, cx-dx, (p.mode == 1 ? -cy : cy)-dy, cx+dx, (p.mode == 1 ? -cy : cy)+dy);
    glUniform4f(fullUvRectUniform, -1,-1,1,1);
    glUniform4f(sampleRect1Uniform, p.image.width, p.image.height, p.image.width, p.image.height);
    glUniform4f(u.lens, span, loupe.pixelX, loupe.pixelY, p.cornerRadius);
    // The first tile fills out-of-image areas black. Subsequent tiles only add their own pixels.
    glUniform1i(framePassUniform, 3);
    bool drawn = false;
    for (const auto& texture : p.levels.front().textures) {
      const auto& [tx,ty] = texture.tile;
      const float x0 = float(loupe.pixelX) - tx.sample_offset;
      const float y0 = float(loupe.pixelY) - ty.sample_offset;
      if (x0+span < -.5f || y0+span < -.5f || x0-span >= tx.sample_length-.5f || y0-span >= ty.sample_length-.5f)
        continue;
      glBindTexture(GL_TEXTURE_2D, texture.name);
      glUniform4f(sampleRect0Uniform, x0,y0,x0,y0);
      glDrawArrays(GL_TRIANGLE_STRIP,0,4);
      if (!drawn) glUniform1i(framePassUniform, 4);
      drawn = true;
    }
    if (!drawn) {
      glUniform4f(sampleRect0Uniform, -span-1,-span-1,-span-1,-span-1);
      glDrawArrays(GL_TRIANGLE_STRIP,0,4);
    }
  }
  if(p.mode!=1) return eglSwapBuffers(p.display,p.surface) ? FrameResult::Drawn : FrameResult::Busy;
  glBindFramebuffer(GL_FRAMEBUFFER,0);
  ASurfaceTransaction* tx=api.transaction(); if(!tx) { glFinish(); return FrameResult::Busy; }
  EGLSyncKHR sync=api.createSync(p.display,EGL_SYNC_NATIVE_FENCE_ANDROID,nullptr); int fence=-1;
  if(sync!=EGL_NO_SYNC_KHR) { glFlush(); fence=api.dupFence(p.display,sync); api.destroySync(p.display,sync); }
  if(fence<0) {
    glFinish();
    if(glGetError()!=GL_NO_ERROR) { api.destroyTransaction(tx); return FrameResult::Busy; }
  }
  auto c=std::make_unique<Completion>(); c->ring=p.ring; c->surface=p.child; api.acquire(p.child);
  { std::lock_guard<std::mutex> lock(p.ring->mutex); c->previous=p.ring->current; p.ring->current=index; p.ring->busy[index]=true; }
  ARect bounds{0,0,w,h}; api.visibility(tx,p.child,ASURFACE_TRANSACTION_VISIBILITY_SHOW); api.zorder(tx,p.child,1);
  api.buffer(tx,p.child,p.slots[index].buffer,fence); api.transparency(tx,p.child,ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
  api.dataspace(tx,p.child,static_cast<ADataSpace>(ADATASPACE_STANDARD_BT2020|ADATASPACE_TRANSFER_SRGB|ADATASPACE_RANGE_EXTENDED)); api.geometry(tx,p.child,bounds,bounds,0); api.brightness(tx,p.child,headroom,desired);
  api.completion(tx,c.release(),completed); api.apply(tx); api.destroyTransaction(tx); return FrameResult::Drawn;
}
void Renderer::detach() {
  auto& p=*impl_; auto& api=surfaceApi();
  if(p.child) { if(auto* tx=api.transaction()) { api.visibility(tx,p.child,ASURFACE_TRANSACTION_VISIBILITY_HIDE); api.reparent(tx,p.child,nullptr); api.apply(tx); api.destroyTransaction(tx); } api.release(p.child); p.child=nullptr; }
  if (p.display != EGL_NO_DISPLAY) {
    const bool current = p.context != EGL_NO_CONTEXT && p.surface != EGL_NO_SURFACE &&
        eglMakeCurrent(p.display, p.surface, p.surface, p.context);
    if (current) glFinish();
    // CPU-owned AHardwareBuffer/EGLImage references must also be released after context loss.
    p.clearSlots(current);
    p.clearTextures(current);
    if (current) {
      if (p.bgTex) { glDeleteTextures(1, &p.bgTex); p.bgTex = 0; }
      if (p.frameOverlayTex) { glDeleteTextures(1, &p.frameOverlayTex); p.frameOverlayTex = 0; }
      glDeleteBuffers(2, p.scopeBuffers);
      for (auto program : p.scopePrograms) if (program) glDeleteProgram(program);
      if (p.clearProgram) glDeleteProgram(p.clearProgram);
      if (p.program) glDeleteProgram(p.program);
      if (p.vao) glDeleteVertexArrays(1, &p.vao);
    }
    eglMakeCurrent(p.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (p.surface != EGL_NO_SURFACE) eglDestroySurface(p.display, p.surface);
    if (p.context != EGL_NO_CONTEXT) eglDestroyContext(p.display, p.context);
  }
  p.scopeBuffers[0] = p.scopeBuffers[1] = 0;
  p.scopePrograms[0] = p.scopePrograms[1] = p.clearProgram = 0;
  p.scope.invalidate();
  p.bgTex = 0;
  p.frameOverlayTex = 0;
  p.bgUploadedGen = 0;
  p.frameOvUploadedGen = 0;
  p.uniforms = {};
  {
    std::lock_guard<std::mutex> lock(p.stateMu);
    p.frameOvBuiltGen = 0;
    p.frameOvMeta = {};
  }
  p.display=EGL_NO_DISPLAY; p.surface=EGL_NO_SURFACE; p.context=EGL_NO_CONTEXT; p.program=p.vao=0; p.mode=0;
}
}
