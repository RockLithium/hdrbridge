#pragma once
#include "hdrbridge_core.h"
#include "input_color.h"
#include "hdr_rgb_scope.h"
#include <array>
#include <cstdint>
#include <memory>
#include <string>
struct ANativeWindow;
namespace hdrbridge::android_preview {
enum class FrameResult { Unavailable = -1, Busy = 0, Drawn = 1 };
struct Loupe {
  int pixelX, pixelY;
  float x, y, radius, density, opacity;
  int top, right, bottom;
};
class Renderer {
 public:
  Renderer();
  ~Renderer();
  static int maxTextureSize();
  bool decode(const std::string&, uint32_t, std::string&, DecodeOptions);
  uint32_t width() const;
  uint32_t height() const;
  float peakRatio() const;
  float referenceNits() const;
  bool isSdr() const;
  const std::string& frameCaption1() const;
  const std::string& frameCaption2() const;
  std::array<float, 7> probe(int x, int y) const;
  const preview::RgbScope* updateScope(int resolution, bool wave);
  void setLumaParams(int mode, float targetNits, float mult, float bias, float colorBoost, bool bypass);
  float setFrameOptions(const ConversionOptions&);
  void setFrameEnabled(bool enabled);
  void setFrameAssets(const std::string& fontPath, const std::string& logoDir);
  int attach(ANativeWindow*, std::string&);
  FrameResult render(int, int, float, float, float, float, Loupe);
  void detach();
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
