#include "finite_float.h"
#include "hdr_preview.h"
#include "hdrbridge_core.h"
#include "hdr_preview_tiles.h"
#include <android/native_window.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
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
struct FrameOverlayMeta {
  uint32_t width = 0;
  uint32_t height = 0;
  float ox_norm = 0.0f;
  float oy_norm = 0.0f;
  float w_norm = 0.0f;
  float h_norm = 0.0f;
  float radius_norm = 0.0f;
  float shadow_sigma_norm = 0.0f;
};
}
struct Renderer::Impl {
  PreviewImage image;
  std::vector<preview::MipLevel> mipLevels;
  float peak = 1;
  EGLDisplay display = EGL_NO_DISPLAY; EGLContext context = EGL_NO_CONTEXT; EGLSurface surface = EGL_NO_SURFACE;
  GLuint program = 0, vao = 0;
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
    GLint map0 = -1, fbox = -1, fprm = -1;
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
  bool frameEnabled = false;
  uint64_t bgDirtyGen = 1;
  uint64_t bgUploadedGen = 0;  // GL thread only
  std::array<int, 768> histBins{};
  std::shared_ptr<const SampleList> bgSrc20;
  std::shared_ptr<const SampleList> histSample20;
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
    if (mipLevels.empty() && std::max(image.width, image.height) > 64u) {
      try {
        // On reattach the retained base is already premultiplied for upload.
        mipLevels = preview::build_2x_mip_levels(image.width, image.height, pixels, 64u, nullptr, true);
      } catch (const std::exception&) {
        mipLevels.clear();
      }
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
      // Compute the display peak from visible pixels only.
      const preview::TextureSample<T> lut;
      float peak = 1.f;
      for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
        const auto* px = pixels.data() + i;
        const float alpha = std::clamp(lut[px[3]], 0.f, 1.f);
        const float r = lut[px[0]], g = lut[px[1]], b = lut[px[2]];
        if constexpr (std::is_same_v<T, float>) {
          peak = std::max(peak, alpha * 1.6f * std::max({
              1.660491f*r - .587641f*g - .072850f*b, -.124550f*r + 1.132900f*g - .008349f*b,
              -.018151f*r - .100579f*g + 1.118730f*b}));
        } else peak = std::max(peak, alpha * std::max({r,g,b}));
      }
      std::vector<preview::MipLevel> mipLevels;
      try {
        mipLevels = preview::build_2x_mip_levels(image.width, image.height, pixels);
      } catch (const std::exception&) {
        mipLevels.clear();
      }
      const double sc = std::min(1.0, 144.0 / std::max(image.width, image.height));
      const int bgW = std::max(4, static_cast<int>(std::lround(image.width * sc)));
      const int bgH = std::max(4, static_cast<int>(std::lround(image.height * sc)));
      auto bgSrc = std::make_shared<SampleList>(static_cast<size_t>(bgW) * static_cast<size_t>(bgH));
      {
        // Sample from the coarsest box-filtered mip level whose long edge is still >= 144 px
        // to avoid nearest-neighbor aliasing in both the blurred background and histograms.
        preview::MipLevel* chosenMip = nullptr;
        for (auto& mip : mipLevels) {
          if (std::max(mip.width, mip.height) >= 144u) chosenMip = &mip;
          else break;
        }
        const uint32_t srcW = chosenMip ? chosenMip->width : image.width;
        const uint32_t srcH = chosenMip ? chosenMip->height : image.height;
        const T* srcPx = chosenMip ? chosenMip->pixels<T>().data() : pixels.data();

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
      }
      auto histSample = std::make_shared<SampleList>();
      const size_t histStep = std::max<size_t>(1, bgSrc->size() / 16384u);
      histSample->reserve((bgSrc->size() + histStep - 1u) / histStep);
      for (size_t i = 0; i < bgSrc->size(); i += histStep) histSample->push_back((*bgSrc)[i]);
      // Compute initial histogram using the exact same Rec.2020 + alpha-weighted sample set
      // and PQ encoding as computeLiveHistogram() so identity/bypass histograms match 1:1.
      std::array<int, 768> bins{};
      for (const auto& c : *histSample) {
        for (int ch = 0; ch < 3; ++ch) {
          const double pq = nitsToPq(c[ch] * c[3]);
          const int bin = std::clamp(static_cast<int>(pq * 255.0), 0, 255);
          ++bins[ch * 256 + bin];
        }
      }
      preview::premultiply_for_upload(pixels);
      for (auto& mip : mipLevels) preview::premultiply_for_upload(mip.pixels<T>());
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
        impl_->bgSrc20 = std::move(bgSrc);
        impl_->histSample20 = std::move(histSample);
        impl_->bgW = bgW;
        impl_->bgH = bgH;
        ++impl_->bgDirtyGen;
        ++impl_->frameAssetsGen;
        impl_->frameOvBuiltGen = 0;
        impl_->frameOvMeta = {};
        impl_->histBins = bins;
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
const int* Renderer::histogramBins() const { return impl_->histBins.data(); }
void Renderer::computeLiveHistogram(int out768[768], bool bypass) const {
  if (!out768) return;
  std::fill(out768, out768 + 768, 0);
  std::shared_ptr<const SampleList> sample;
  int lumaMode = 0;
  float lumaTargetNits = 1000.0f, lumaMult = 1.0f, lumaBias = 0.50f, lumaColorBoost = 0.0f;
  float referenceNits = 203.0f;
  bool stateBypass = false;
  std::array<int, 768> baseHist{};
  {
    std::lock_guard<std::mutex> lock(impl_->stateMu);
    sample = impl_->histSample20;
    lumaMode = impl_->lumaMode;
    lumaTargetNits = impl_->lumaTargetNits;
    lumaMult = impl_->lumaMult;
    lumaBias = impl_->lumaBias;
    lumaColorBoost = impl_->lumaColorBoost;
    stateBypass = impl_->lumaBypass;
    referenceNits = impl_->referenceNits;
    baseHist = impl_->histBins;
  }
  if (!sample || sample->empty()) return;
  const bool bp = bypass || stateBypass || lumaMode == 0;
  const double ref = referenceNits;
  const double tgt = lumaMode == 1 ? std::clamp<double>(lumaTargetNits, 0.0, 10000.0)
                   : lumaMode == 2 ? (impl_->fp32 ? std::min(ref * lumaMult, double(std::numeric_limits<float>::max())) : std::clamp<double>(ref * lumaMult, 0.0, 10000.0))
                   : ref;
  // Early-exit: identity/bypass matches the exact precomputed Rec.2020 source histogram.
  if (bp || !std::isfinite(tgt) || ref <= 0.0 || tgt == ref) {
    std::copy(baseHist.begin(), baseHist.end(), out768);
    return;
  }
  const double bias = std::isfinite(lumaBias) ? std::clamp<double>(lumaBias, 0.005, 0.995) : 0.50;
  const double boost = std::isfinite(lumaColorBoost) ? std::clamp<double>(lumaColorBoost, 0.0, 1.0) : 0.0;
  for (const auto& c : *sample) {
    const auto m = map_preview_rgb({c[0], c[1], c[2]}, ref, tgt, bias, boost, impl_->fp32);
    for (int ch = 0; ch < 3; ++ch) {
      const double pq = nitsToPq(m[ch] * c[3]);
      const int bin = std::clamp(static_cast<int>(pq * 255.0), 0, 255);
      ++out768[ch * 256 + bin];
    }
  }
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
    const char* fs=R"(#version 300 es
      precision highp float;
      uniform highp sampler2D image0; uniform highp sampler2D image1; uniform sampler2D bgTex; uniform sampler2D overlayTex;
      uniform float lodBlend; uniform int mode; uniform float headroom; uniform float peak;
      uniform vec4 map0; // x=ref_peak_nits, y=target_nits, z=bias, w=color_boost
      uniform vec4 fbox; // ox_norm, oy_norm, w_norm, h_norm
      uniform vec4 fprm; // radius_norm, shadow_sigma_norm, has_overlay, frame_aspect
      uniform int linearWorking;
      uniform int lumaBypass;
      uniform int frameEnabled;
      uniform int framePass;  // 0=normal, 1=bg+shadow+overlay, 2=rounded fg photo
      uniform float imgAspect;
      in vec2 uv0; in vec2 uv1; in vec2 fuv; out vec4 color;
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
          vec3 bgSdr = max(texture(bgTex, clamp(frameUV, 0.0, 1.0)).rgb, 0.0) * 203.0;
          float md = max(d, 0.0);
          float sh = 0.40 * exp(-(md * md) / (2.0 * sig * sig));
          vec3 c20_nits = bgSdr * (1.0 - sh);
          if (fprm.z > 0.5) {
            float ovA = texture(overlayTex, clamp(frameUV, 0.0, 1.0)).r;
            c20_nits = mix(c20_nits, vec3(203.0), ovA);
          }
          return c20_nits;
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
        vec4 s=areaSample(uv0);
        if(lodBlend>0.) {
          s=mix(s,filtered(image1, uv1),lodBlend);
        }
        float alpha=clamp(s.a, 0.0, 1.0);
        vec3 c=alpha > 0.0 ? s.rgb / alpha : vec3(0.0);
        const mat3 m=mat3(0.627404,0.069097,0.016391, 0.329283,0.919541,0.088013, 0.043313,0.011362,0.895595);
        const mat3 mInv=mat3(1.660491,-0.124550,-0.018151, -0.587641,1.132900,-0.100579, -0.072850,-0.008349,1.118730);
        vec3 inputNits = linearWorking != 0 ? clamp(c * 128.0, -3.4028234e38, 3.4028234e38) : m * c * 80.0;
        vec3 c20_nits;
        if (framePass == 1) {
          c20_nits = frame_background(fuv);
        } else if (framePass == 2) {
          float ia = max(imgAspect, 0.1);
          vec2 metric = vec2(ia, 1.0);
          vec2 hsz = vec2(0.5, 0.5) * metric;
          float radP = max(fprm.x / max(fbox.w, 0.01), 0.001);
          vec2 q = abs((fuv - vec2(0.5)) * metric) - (hsz - radP);
          float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radP;
          float mask = 1.0 - smoothstep(-0.0018, 0.0018, d);
          if (mask <= 0.0) discard;
          // Composite in linear light before PQ/sRGB encoding. Pass 2's
          // coordinates are relative to the inset, not the full frame.
          vec3 foreground = apply_luma(inputNits);
          float coverage = mask * alpha;
          c20_nits = coverage >= 1.0 ? foreground :
              mix(frame_background(fbox.xy + fuv * fbox.zw), foreground, coverage);
        } else {
          // Lift straight RGB FIRST, then composite over black background using alpha.
          c20_nits = apply_luma(inputNits) * alpha;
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
    GLuint v=shader(GL_VERTEX_SHADER,vs), f=shader(GL_FRAGMENT_SHADER,fs);
    if(!v || !f) { if(v) glDeleteShader(v); if(f) glDeleteShader(f); return false; }
    p.program=glCreateProgram(); glAttachShader(p.program,v); glAttachShader(p.program,f); glLinkProgram(p.program); glDeleteShader(v); glDeleteShader(f); GLint ok=0; glGetProgramiv(p.program,GL_LINK_STATUS,&ok); if(!ok) return false;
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
FrameResult Renderer::render(int w,int h,float scale,float x,float y,float displayHeadroom) {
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
    snapFrameEnabled = p.frameEnabled;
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
  glUniform4f(u.map0, refNits, tgtNits, snapLumaBias, snapLumaColorBoost);
  glUniform1i(u.linearWorking, p.fp32 ? 1 : 0);
  glUniform1i(u.lumaBypass, bp ? 1 : 0);
  glUniform1i(u.frameEnabled, snapFrameEnabled ? 1 : 0);
  glUniform1i(u.bgTex, 2);
  const float imgAsp = srcH > 0 ? static_cast<float>(srcW) / static_cast<float>(srcH) : 1.0f;
  glUniform1f(u.imgAspect, imgAsp);
  if (snapFrameEnabled && snapBgSrc && !snapBgSrc->empty() && snapBgW > 0 && snapBgH > 0 &&
      (p.bgUploadedGen != snapBgGen || !p.bgTex)) {
    const int bw = snapBgW, bh = snapBgH;
    const size_t n = static_cast<size_t>(bw) * static_cast<size_t>(bh);
    p.bgBuf.resize(n * 3u);
    p.bgTmp.resize(n * 3u);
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
      const float s = mh > 0.0f ? (ms / mh) * 0.8f * c[3] : 0.0f;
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
        srcW, srcH, snapExif, snapXmp, snapFontPath, snapLogoDir, targetEdge);
    if (ov.width > static_cast<uint32_t>(maxTex) || ov.height > static_cast<uint32_t>(maxTex))
      ov = {};
    FrameOverlayMeta builtMeta{};
    if (ov.width > 0 && ov.height > 0 && !ov.text_alpha.empty()) {
      builtMeta = {ov.width, ov.height, ov.ox_norm, ov.oy_norm,
                   ov.w_norm, ov.h_norm, ov.radius_norm, ov.shadow_sigma_norm};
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
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, ov.width, ov.height,
                     0, GL_RED, GL_UNSIGNED_BYTE, ov.text_alpha.data());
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
    float fLeft = 2.0f * x / w - 1.0f;
    float fRight = 2.0f * (x + p.image.width * scale) / w - 1.0f;
    float fTop = 1.0f - 2.0f * y / h;
    float fBottom = 1.0f - 2.0f * (y + p.image.height * scale) / h;
    glUniform1i(framePassUniform, 1);
    glUniform4f(boundsUniform, fLeft, p.mode == 1 ? -fTop : fBottom, fRight, p.mode == 1 ? -fBottom : fTop);
    glUniform4f(fullUvRectUniform, 0.0f, 0.0f, 1.0f, 1.0f);
    glUniform4f(sampleRect0Uniform, 0.0f, 0.0f, 1.0f, 1.0f);
    glUniform4f(sampleRect1Uniform, 0.0f, 0.0f, 1.0f, 1.0f);
    glUniform1f(u.lodBlend, 0.0f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    // Inset photo rect matching photo_frame.cpp exactly
    drawScale = scale * hN;
    drawX = x + (p.image.width * scale) * oxN;
    drawY = y + (p.image.height * scale) * oyN;
    glUniform1i(framePassUniform, 2);
    glDisable(GL_BLEND);
  }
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
      if (p.program) glDeleteProgram(p.program);
      if (p.vao) glDeleteVertexArrays(1, &p.vao);
    }
    eglMakeCurrent(p.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (p.surface != EGL_NO_SURFACE) eglDestroySurface(p.display, p.surface);
    if (p.context != EGL_NO_CONTEXT) eglDestroyContext(p.display, p.context);
  }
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
