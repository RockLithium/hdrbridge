#pragma once
#include "input_color.h"
#include <cstdint>
#include <memory>
#include <string>
struct ANativeWindow;
namespace hdrbridge::android_preview {
enum class FrameResult { Unavailable = -1, Busy = 0, Drawn = 1 };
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
  const int* histogramBins() const;
  void computeLiveHistogram(int out768[768], bool bypass) const;
  void setLumaParams(int mode, float targetNits, float mult, float bias, float colorBoost, bool bypass);
  void setFrameEnabled(bool enabled);
  void setFrameAssets(const std::string& fontPath, const std::string& logoDir);
  int attach(ANativeWindow*, std::string&);
  FrameResult render(int, int, float, float, float, float = 0.0f);
  void detach();
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
