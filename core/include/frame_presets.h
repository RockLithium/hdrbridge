#pragma once
#include <algorithm>
#include <cmath>

namespace hdrbridge::frame {
inline constexpr float pad=.04f, radius=.013f, camera=.030f, parameters=.022f, gap=.009f;
inline constexpr float sigma=.0125f, strength=.95f, gamma=2.4f, blur=.60f;
inline constexpr float text_offset=.004f, text_sigma=.007f, text_strength=.35f, max_white=1000;
inline constexpr float bar_height=.094f, separation=.045f, bar_mix=.5f;
inline constexpr float fade_height=.17f, fade_opacity=.64f, fade_power=1.8f;
inline bool solid(int bg) { return bg==1 || bg==2; }
template<class Options>
inline bool has_caption(const Options& o, bool camera, bool parameters) {
  return (o.frame_camera && (camera || !o.frame_caption1.empty())) ||
         (o.frame_parameters && (parameters || !o.frame_caption2.empty()));
}
template<class Options>
inline bool visible(const Options& o, bool camera, bool parameters) {
  return o.frame_style<2 || has_caption(o,camera,parameters);
}
inline float ink(int style,int bg) {
  if(style==1 || style==3) return 1.f; // Captions over the photo always use white.
  if(bg==1 || bg==3) return style==2 ? .00303527f : 0.f;
  return 1.f;
}
inline float surface(float v,int bg) {
  if(bg==1) return 1;
  if(bg==2) return .00699541f;
  if(bg==0) return v*blur;
  const float a=v<=.0031308f ? 12.92f*v : 1.055f*std::pow(v,1/2.4f)-.055f;
  const float b=a*bar_mix+(bg==3 ? 1-bar_mix : 0);
  return b<=.04045f ? b/12.92f : std::pow((b+.055f)/1.055f,2.4f);
}
}
