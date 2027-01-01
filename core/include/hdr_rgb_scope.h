#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace hdrbridge::preview {

// Partition the whole source before tiling. A cell crossing a seam runs on both
// tiles, but only the tile containing its chosen pixel counts it.
struct ScopeAxis {
  unsigned length, size;
  unsigned exact_stride = length % size ? 0 : length / size;
  unsigned drop_range = std::min(length - size, UINT32_MAX / size) + 1;

  // Along each line the phase steps backwards by drop modulo length.
  // Limiting jitter to min(drop, length-size-drop) makes the selected
  // pixel strictly increasing even at a wrap. Bound i*drop for 32-bit GPUs.
  unsigned pixel(unsigned i, unsigned fraction, unsigned seed) const {
    if (exact_stride) return i * exact_stride + ((fraction * exact_stride) >> 16);
    const unsigned span = length - size;
    const unsigned drop = (seed >> 16) % drop_range;
    // drop fits in 16 bits, so fraction * (limit + 1) fits in 32.
    const unsigned limit = std::min(drop, span - drop);
    const unsigned phase = unsigned((uint64_t(seed & 65535u) * length) >> 16);
    const unsigned shift = i * drop % length;
    unsigned offset = phase + ((fraction * (limit + 1)) >> 16);
    offset = (offset < shift ? offset + length : offset) - shift;
    if (offset >= length) offset -= length;
    return unsigned((uint64_t(i) * length + offset) / size);
  }
  unsigned first(unsigned offset) const { return unsigned(uint64_t(offset) * size / length); }
  unsigned end(unsigned offset) const { return unsigned((uint64_t(offset) * size + length - 1) / length); }
};

struct ScopeGrid {
  ScopeAxis x, y;

  static ScopeGrid make(unsigned w, unsigned h, int resolution) {
    const unsigned longest = std::max(w, h);
    const auto axis = [&](unsigned n) -> ScopeAxis {
      if (resolution == 0 && longest > 4096)
        return {n, std::max(1u, unsigned((4096ull * n + longest / 2) / longest))};
      const unsigned stride = resolution == 1 ? 4 : resolution == 2 ? 2 : 1;
      return {n, std::max(1u, n / stride)};
    };
    return {axis(w), axis(h)};
  }

  static uint32_t mix(unsigned col, unsigned row) {
    uint32_t h = col * 0x9E3779B9u + row * 0x85EBCA6Bu;
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
  }

  std::array<unsigned, 2> pixel(unsigned col, unsigned row) const {
    if (x.length == x.size && y.length == y.size) return {col, row};
    const unsigned h = mix(col, row);
    const unsigned px = x.pixel(col, h & 65535u, mix(row, 726u));
    // Key Y by the selected source column so rows cannot collide at that X.
    return {px, y.pixel(row, h >> 16, mix(px, 1726u))};
  }
};

struct RgbScope {
  static constexpr unsigned side = 1024, plane = side * side, count = 3 * plane;
  static constexpr unsigned bins = 3 * side;
  // 1024 equal PQ intervals. Clamp 1.0 and over-range samples into the last interval.
  static unsigned bin(double pq) {
    return std::min(side - 1, unsigned(std::clamp(pq, 0., 1.) * side));
  }
  static constexpr unsigned bytes(bool wave) { return (wave ? count : bins) * sizeof(uint32_t); }
  std::array<int, bins> histogram{};
  std::vector<uint32_t> waveform;
  std::array<float, 4> params{};
  int resolution = -1;
  bool is_wave = false;
  void invalidate() { resolution = -1; }
  bool matches(const std::array<float, 4>& key, int quality, bool wave) const {
    return resolution == quality && is_wave == wave && params == key;
  }

  void update(const uint32_t* counts, unsigned samples, const std::array<float, 4>& key, int quality, bool wave) {
    params = key;
    resolution = quality;
    is_wave = wave;
    if (!wave) {
      std::copy_n(counts, bins, histogram.begin());
      return;
    }
    const double exposure = 64.0 * side / std::max(1u, samples);
    std::array<unsigned, 256> intensity{};
    for (unsigned i = 1; i < intensity.size(); ++i)
      intensity[i] = unsigned(std::round(255 * std::sqrt(i * exposure / (1 + i * exposure))));
    const auto trace = [&](unsigned index) {
      const unsigned n = counts[index];
      return n < intensity.size() ? intensity[n] :
          unsigned(std::round(255 * std::sqrt(n * exposure / (1 + n * exposure))));
    };
    waveform.resize(plane);
    for (unsigned i = 0; i < plane; ++i) {
      const auto rgb = (trace(i) << 16) | (trace(i + plane) << 8) | trace(i + 2 * plane);
      waveform[i ^ (plane - side)] = rgb ? 0xff000000u | rgb : 0u;
    }
  }
};

}  // namespace hdrbridge::preview
