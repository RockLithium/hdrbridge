#pragma once
#include <cstdint>
#include <vector>

namespace hdrbridge::detail {
struct CaptionGlyph {
  float advance = 0;
  int x = 0, y = 0, width = 0, height = 0;
  std::vector<uint8_t> alpha;
};

CaptionGlyph system_caption_glyph(int codepoint, float em);
}
