#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace hdrbridge::detail {

struct Aperture {
  uint32_t x, y, width, height;

  Aperture scaled(uint32_t w, uint32_t h, uint32_t mw, uint32_t mh) const {
    if (!w || !h || !mw || !mh) throw std::runtime_error("invalid gain-map dimensions");
    const auto round_edge = [](uint32_t edge, uint32_t from, uint32_t to) {
      return static_cast<uint32_t>((uint64_t(edge) * to + from / 2) / from);
    };
    const auto left = std::min(mw - 1, round_edge(x, w, mw));
    const auto top = std::min(mh - 1, round_edge(y, h, mh));
    return {left, top, std::max(1u, round_edge(x + width, w, mw) - left),
                       std::max(1u, round_edge(y + height, h, mh) - top)};
  }

  template<class T>
  void apply(std::vector<T>& pixels, uint32_t stride, uint32_t channels) const {
    if (pixels.empty()) return;
    if (!width || !height || uint64_t(x) + width > stride ||
        uint64_t(y) + height > pixels.size() / channels / stride)
      throw std::runtime_error("invalid clean aperture");
    const size_t row = size_t(width) * channels;
    if (x || y || width != stride) {
      for (size_t i = 0; i < height; ++i)
        std::memmove(pixels.data() + i * row, pixels.data() + ((i + y) * stride + x) * channels,
                     row * sizeof(T));
    }
    pixels.resize(row * height);
  }
};

}  // namespace hdrbridge::detail
