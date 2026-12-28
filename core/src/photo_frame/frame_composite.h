#pragma once
#include "frame_presets.h"
#include "infrastructure/pixel_workers.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <vector>
#include <utility>

// Linear-light primitives for the photo-frame compositor. RGB channels share
// the caller's luminance units; alpha is straight and is flattened on black.
namespace hdrbridge::frame {
struct Pixel { float r, g, b; };
inline Pixel mix(Pixel a, Pixel b, float t) {
  return {a.r+(b.r-a.r)*t,a.g+(b.g-a.g)*t,a.b+(b.b-a.b)*t};
}
template <class Read>
inline Pixel sample(const Read& read, int w, int h, float x, float y) {
  x=std::clamp(x,0.f,float(w-1)); y=std::clamp(y,0.f,float(h-1));
  int x0=int(x), y0=int(y), x1=std::min(x0+1,w-1), y1=std::min(y0+1,h-1);
  return mix(mix(read(size_t(y0)*w+x0),read(size_t(y0)*w+x1),x-x0),
             mix(read(size_t(y1)*w+x0),read(size_t(y1)*w+x1),x-x0),y-y0);
}
template <class Read>
inline std::vector<Pixel> resize(const Read& read, int w, int h, int nw, int nh) {
  if (w<=0||h<=0||nw<=0||nh<=0) throw std::runtime_error("invalid frame image size");
  std::vector<Pixel> out(size_t(nw)*nh);
  detail::parallel_row_blocks(size_t(nh), size_t(nw), [&](size_t begin, size_t end) {
    for(size_t y=begin;y<end;++y) for(int x=0;x<nw;++x)
      out[y*nw+x]=sample(read,w,h,(x+.5f)*w/nw-.5f,(float(y)+.5f)*h/nh-.5f);
  });
  return out;
}
inline void box_axis(std::vector<Pixel>& p, int w, int h, int radius, bool vertical, std::atomic_bool* cancel = nullptr) {
  std::vector<Pixel> out(p.size());
  const int lines = vertical ? w : h;
  const int length = vertical ? h : w;
  const float inv = 1.f / float(2 * radius + 1);
  auto idx = [&](int line, int pos) -> size_t {
    return vertical ? size_t(pos) * w + line : size_t(line) * w + pos;
  };
  detail::parallel_row_blocks(size_t(lines), size_t(length), [&](size_t begin, size_t end) {
    for (size_t l = begin; l < end; ++l) {
      if (cancel && !(l % 32) && cancel->load()) return;
      double r = 0, g = 0, b = 0;
      auto add = [&](int pos, int sign) {
        auto a = p[idx(int(l), std::clamp(pos, 0, length - 1))];
        r += sign * a.r; g += sign * a.g; b += sign * a.b;
      };
      for (int i = -radius; i <= radius; ++i) add(i, 1);
      for (int x = 0; x < length; ++x) {
        out[idx(int(l), x)] = {float(r * inv), float(g * inv), float(b * inv)};
        add(x - radius, -1);
        add(x + radius + 1, 1);
      }
    }
  });
  if (cancel && cancel->load()) throw std::runtime_error("conversion cancelled");
  p.swap(out);
}
// Adaptive long-edge <= 1024 background blur (no upscaling for smaller images).
template <class Read>
inline auto background(const Read& source,int w,int h,int outw,int outh,std::atomic_bool* cancel = nullptr,int bg=0,bool bar=false) {
  const int max_src = std::max(w, h);
  int bw = w, bh = h;
  if (max_src > 1024) {
    const double s = 1024.0 / double(max_src);
    bw = std::max(1, int(std::lround(w * s)));
    bh = std::max(1, int(std::lround(h * s)));
  }
  const int r = std::max(1, int(std::lround(std::max(bw, bh) * (68.0f / 1024.0f))));
  std::vector<Pixel> p;
  if (bg==1 || bg==2) { bw=bh=1; p.resize(1); } else if (bw == w && bh == h) {
    p.resize(size_t(w)*h);
    for (size_t i = 0; i < p.size(); ++i) p[i] = source(i);
  } else {
    p = resize(source, w, h, bw, bh);
  }
  for (int i = 0; i < 2; ++i) {
    box_axis(p, bw, bh, r, false, cancel);
    box_axis(p, bw, bh, r, true, cancel);
  }
  return [p = std::move(p), bw, bh, outw, outh, bg, bar, h](int x, int y) {
    const auto q = sample([&](size_t i) { return p[i]; }, bw, bh,
                          (x+.5f)*bw/outw-.5f, (y+.5f-(bar && y>=h ? outh-h : 0))*bh/(bar ? h : outh)-.5f);
    return Pixel{surface(q.r,bg),surface(q.g,bg),surface(q.b,bg)};
  };
}
inline float coverage(float px,float py,float x,float y,float w,float h) {
  const float r=radius*h;
  const float dx=std::min(px-x,x+w-px);
  const float dy=std::min(py-y,y+h-py);
  // Keep half-pixel distances exact on straight edges, independent of the corner radius.
  const float inset=dx>=r || dy>=r ? std::min(dx,dy) : r-std::hypot(r-dx,r-dy);
  return std::clamp(.5f+inset,0.f,1.f);
}
inline std::vector<float> shadow(std::vector<float> mask,int w,int h,float sigma,std::atomic_bool* cancel = nullptr,float strength=frame::strength) {
  if (w<=0||h<=0||mask.size()!=size_t(w)*h||sigma<=0) throw std::runtime_error("invalid frame shadow");
  int radius=int(std::ceil(3*sigma)); std::vector<double> cdf(size_t(radius)*2+1);
  double sum=0; for(int i=-radius;i<=radius;++i) {double v=std::exp(-double(i)*i/(2*double(sigma)*sigma));cdf[size_t(i+radius)]=v;sum+=v;}
  for(auto& v:cdf)v/=sum;
  for(size_t i=1;i<cdf.size();++i)cdf[i]+=cdf[i-1];
  // Each line is fully accumulated before any of its samples are replaced.
  auto axis=[&](bool vertical) {
    const int lines=vertical?w:h,length=vertical?h:w;
    detail::parallel_row_blocks(size_t(lines), size_t(length), [&](size_t begin, size_t end) {
      std::vector<double> values(length),tails(size_t(length)+1);
      for(size_t line=begin;line<end;++line){
        if(cancel && !(line%32) && cancel->load()) return;
        std::fill(values.begin(),values.end(),0.);std::fill(tails.begin(),tails.end(),0.);
        const auto index=[&](int x){return vertical?size_t(x)*w+line:line*w+x;};
        double previous=0;
        for(int i=0;i<=length;++i){const double current=i==length?0.:mask[index(i)],delta=current-previous;previous=current;if(delta==0.)continue;
          const int first=std::max(0,i-radius),last=std::min(length-1,i+radius);
          for(int x=first;x<=last;++x)values[x]+=delta*cdf[size_t(x-i+radius)];
          const int tail=std::max(0,i+radius+1);if(tail<length)tails[tail]+=delta;
        }
        double accumulated=0;for(int x=0;x<length;++x){accumulated+=tails[x];mask[index(x)]=float(values[x]+accumulated);}
      }
    });
    if(cancel && cancel->load()) throw std::runtime_error("conversion cancelled");
  };
  axis(false);
  axis(true);
  detail::parallel_pixel_blocks(mask.size(), [&](size_t begin, size_t end) {
    for(size_t i=begin;i<end;++i) mask[i]=1-std::pow(std::clamp(1-strength*mask[i],0.f,1.f),gamma);
  });
  return mask;
}
} // namespace hdrbridge::frame
