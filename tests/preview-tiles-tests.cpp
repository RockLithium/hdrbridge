#include "hdr_rgb_scope.h"
#include "hdr_preview_tiles.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

bool approx(float a, float b, float eps = 1e-2f) {
  return std::abs(a - b) <= eps;
}

void preview_tile_boundaries() {
  using hdrbridge::preview::split_texture_axis;
  constexpr uint32_t limit = 16384;
  for (const auto& [length, sizes] : std::vector<std::pair<uint32_t, std::vector<uint32_t>>>{
           {16384, {16384}}, {16390, {8195, 8195}}, {32766, {16383, 16383}},
           {32769, {10923, 10923, 10923}}, {32770, {10924, 10923, 10923}}}) {
    const auto spans = split_texture_axis(length, limit);
    require(spans.size() == sizes.size(), "preview tile count");
    uint32_t offset = 0;
    for (size_t i = 0; i < spans.size(); ++i) {
      const auto& span = spans[i];
      const uint32_t left_border = i > 0;
      const uint32_t right_border = i + 1 < spans.size();
      require(span.offset == offset && span.length == sizes[i] &&
              span.sample_offset == offset - left_border &&
              span.sample_length == span.length + left_border + right_border &&
              span.sample_length <= limit, "preview tile or filtering border");
      offset += span.length;
    }
    require(offset == length, "preview tiles cover each pixel");
  }
  require(hdrbridge::preview::texture_tiles(16390, 32770, limit).size() == 6,
          "preview tile grid");
}

}  // namespace

int main() {
  try {
    using namespace hdrbridge::preview;
    static_assert(RgbScope::bins == 3 * 1024);
    for (unsigned i = 0; i < 1024; ++i)
      require(RgbScope::bin((i + .5) / 1024.) == i, "distinct PQ histogram bins");
    require(RgbScope::bin(-.1) == 0 && RgbScope::bin(1.) == 1023 &&
            RgbScope::bin(1.1) == 1023, "PQ histogram bounds");
    // A 3:2 scale must not favor any of the three stripe phases.
    const auto grid = ScopeGrid::make(6144, 96, 0);
    unsigned stripes[3]{};
    for (unsigned row = 0; row < grid.y.size; ++row)
      for (unsigned col = 0; col < grid.x.size; ++col)
        ++stripes[grid.pixel(col, row)[0] % 3];
    for (unsigned hits : stripes)
      require(std::abs(3.0 * hits / (grid.x.size * grid.y.size) - 1) < .02,
              "Auto scope sampling biased toward a stripe phase");

    for (int mode : {0, 1, 2, 3}) {
      const auto g = ScopeGrid::make(4097, 129, mode);
      std::vector<bool> seen(g.x.length * g.y.length);
      for (unsigned row = 0; row < g.y.size; ++row) {
        for (unsigned col = 0; col < g.x.size; ++col) {
          const auto [x, y] = g.pixel(col, row);
          require(x < g.x.length && y < g.y.length, "scope sample outside image");
          const unsigned index = y * g.x.length + x;
          require(!seen[index], "duplicate scope sample");
          seen[index] = true;
        }
      }
    }

    preview_tile_boundaries();

    {
      constexpr uint16_t one = 0x3c00;
      std::vector<uint16_t> edge{one, 0, 0, one, 0, 0, one, 0};
      premultiply_for_upload(edge);
      require(edge[6] == 0, "a hidden blue texel must not contaminate bilinear filtering");
      const auto mip = downsample_2x_rgba(2, 1, edge.data(), nullptr, true);
      require(mip.rgba_fp16 == std::vector<uint16_t>({0x3800, 0, 0, 0x3800}),
              "premultiplied odd-sized mip after GPU reattach");
      edge.insert(edge.end(), {one, 0, 0, one, 0, 0, 0, 0});
      const auto even = downsample_2x_rgba(2, 2, edge.data(), nullptr, true);
      require(even.rgba_fp16 == mip.rgba_fp16, "even mip matches odd mip");
    }

    {
      const auto spans0 = split_texture_axis(20u, 8u);
      const auto spans1 = split_texture_axis(10u, 8u);
      const auto merged = trilinear_axis_spans(20u, 20u, spans0, 10u, spans1, 0.5f);
      require(merged.size() == spans0.size() + spans1.size() - 1u,
              "Expected split at every distinct tile boundary across both levels");
      double cursor = 0.0;
      for (const auto& s : merged) {
        require(std::abs(s.base_start - cursor) <= 1e-9 && s.base_end > s.base_start,
                "Sub-spans must form a strictly continuous partition");
        require(s.tile0 < spans0.size() && s.tile1 < spans1.size(),
                "Sub-span tile index out of range");
        cursor = s.base_end;
      }
      require(std::abs(cursor - 20.0) <= 1e-9, "Sub-spans must cover full axis");

      const auto single = trilinear_axis_spans(20u, 20u, spans0, 10u, spans1, 0.0f);
      require(single.size() == spans0.size(), "blend == 0 must not subdivide level0 tiles");
    }

    const auto& lut = detail::half_to_float_lut();
    require(approx(lut[0x0001u], std::ldexp(1.0f, -24), 1e-12f) &&
            approx(lut[0x0002u], std::ldexp(1.0f, -23), 1e-12f) &&
            approx(lut[0x0200u], std::ldexp(1.0f, -15), 1e-12f) &&
            approx(lut[0x7c00u], 65504.0f, 1e-2f) &&
            approx(lut[0xfc00u], -65504.0f, 1e-2f), "FP16 LUT edge-value mismatch");

    std::vector<uint16_t> fast_2x2(2u * 2u * 4u, 0u);
    for (size_t i = 0; i < 4u; ++i) fast_2x2[i * 4u] = 0x0002u;
    fast_2x2[1] = 0x7c00u;  // +Inf
    fast_2x2[2] = 0xfc00u;  // -Inf
    const std::vector<float> extended{1e34f, -1e32f, 0, 1, 0, 0, 0, 0};
    auto linear = downsample_2x_rgba(2, 1, extended.data());
    premultiply_for_upload(linear.rgba_fp32);
    require(linear.rgba_fp32[0] == extended[0] * .5f && linear.rgba_fp32[1] == extended[1] * .5f &&
            linear.rgba_fp32[3] == .5f, "FP32 mip preserves extended RGB and alpha");
    const auto fast_down = downsample_2x_rgba(2u, 2u, fast_2x2.data());
    require(fast_down.rgba_fp16[0] == 0x0002u &&
            approx(lut[fast_down.rgba_fp16[1]], 65504.0f / 4.0f, 32.0f) &&
            approx(lut[fast_down.rgba_fp16[2]], -65504.0f / 4.0f, 32.0f),
            "2x2 subnormal/Inf fast-path mismatch");

    std::vector<uint16_t> odd_src(5u * 5u * 4u, 0u);
    for (uint32_t y = 0; y < 5u; ++y) {
      for (uint32_t x = 0; x < 5u; ++x) {
        const size_t idx = (static_cast<size_t>(y) * 5u + x) * 4u;
        const bool tail = (x >= 3u || y >= 3u);
        odd_src[idx + 0] = detail::float_to_half(tail ? 8.0f : 2.0f);
        odd_src[idx + 1] = detail::float_to_half(tail ? 0.5f : -0.5f);
        odd_src[idx + 2] = detail::float_to_half(1.0f);
        odd_src[idx + 3] = detail::float_to_half(1.0f);
      }
    }
    odd_src[0] = 0x7e00u;  // NaN in [0..5/3)x[0..5/3)
    const auto odd_down = downsample_2x_rgba(5u, 5u, odd_src.data());
    require(odd_down.width == 3u && odd_down.height == 3u, "Expected 5x5 -> 3x3 downsample");
    require(approx(lut[odd_down.rgba_fp16[0]], 1.28f, 2e-2f) &&
            approx(lut[odd_down.rgba_fp16[1]], -0.5f) &&
            approx(lut[odd_down.rgba_fp16[32]], 8.0f, 2e-2f) &&
            approx(lut[odd_down.rgba_fp16[33]], 0.5f, 2e-2f),
            "Odd area-box 2x downsample mismatch");

    std::vector<uint16_t> base(1024u * 512u * 4u, detail::float_to_half(1.0f));
    const auto mips = build_2x_mip_levels(1024u, 512u, base, 64u);
    require(mips.size() == 4u && mips[0].width == 512u && mips[3].width == 64u &&
            approx(lut[mips[3].rgba_fp16[0]], 1.0f), "2x mip chain mismatch");

    std::atomic_bool cancelled{true};
    require(build_2x_mip_levels(1024u, 512u, base, 64u, &cancelled).empty(),
            "Cancelled mipmap generation must abort cleanly");

    const std::vector<LevelExtent> extents = {
        {16320, 12240}, {8160, 6120}, {4080, 3060}, {2040, 1530}, {1020, 765},
    };
    struct TrilinearCase { float scale; size_t l0; size_t l1; float blend; };
    for (const TrilinearCase tc : {
             TrilinearCase{1.5f, 0u, 0u, 0.0f},
             TrilinearCase{1.0f, 0u, 0u, 0.0f},
             TrilinearCase{0.70710678f, 0u, 0u, 0.0f},
             TrilinearCase{0.50f, 1u, 1u, 0.0f},
             TrilinearCase{0.35355339f, 1u, 1u, 0.0f},
             TrilinearCase{0.27262693f, 1u, 2u, 0.5f},
             TrilinearCase{0.25f, 2u, 2u, 0.0f},
             TrilinearCase{0.01f, 4u, 4u, 0.0f},
         }) {
      const auto sel = select_trilinear_levels(16320u, 12240u, tc.scale, extents);
      require(sel.level0 == tc.l0 && sel.level1 == tc.l1 &&
              approx(sel.blend, tc.blend, 1e-4f), "Trilinear LOD selection mismatch");
    }

    const auto fb = select_trilinear_levels(
        16320u, 12240u, 0.10f, {{16320u, 12240u}, {8160u, 6120u}});
    require(fb.level0 == 1u && fb.level1 == 1u && fb.blend == 0.0f,
            "Trilinear selection must clamp cleanly to deepest uploaded level");

    {
      const uint16_t h10 = detail::float_to_half(10.0f);
      const uint16_t h1 = detail::float_to_half(1.0f);
      std::vector<uint16_t> even_alpha = {
          h10, 0, 0, h1,  0, h10, 0, 0,
          h10, 0, 0, h1,  0, h10, 0, 0,
      };
      const auto me = downsample_2x_rgba(2u, 2u, even_alpha.data());
      require(approx(lut[me.rgba_fp16[0]], 10.0f, 1e-2f) &&
                  approx(lut[me.rgba_fp16[1]], 0.0f, 1e-5f) &&
                  approx(lut[me.rgba_fp16[3]], 0.5f, 1e-3f),
              "Even 2x2 mipmap must not bleed transparent neighbor RGB");
      std::vector<uint16_t> odd_alpha(3u * 3u * 4u, 0u);
      for (size_t i = 0; i < 9u; ++i) odd_alpha[i * 4u + 1u] = h10;
      odd_alpha[0] = h10; odd_alpha[1] = 0; odd_alpha[3] = h1;
      const auto mo = downsample_2x_rgba(3u, 3u, odd_alpha.data());
      require(approx(lut[mo.rgba_fp16[0]], 10.0f, 1e-2f) &&
                  approx(lut[mo.rgba_fp16[1]], 0.0f, 1e-5f) &&
                  mo.rgba_fp16[12] == 0u && mo.rgba_fp16[13] == 0u && mo.rgba_fp16[15] == 0u,
              "Odd mipmap must not bleed transparent neighbor RGB");
    }

    const auto non2 = select_trilinear_levels(
        12485u, 16648u, 0.70710678f, {{12485u, 16648u}, {6243u, 8324u}, {3122u, 4162u}});
    require(non2.level0 == 0u && non2.level1 == 0u && approx(non2.blend, 0.0f, 1e-3f),
            "Non-power-of-two trilinear blend mismatch");

    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
