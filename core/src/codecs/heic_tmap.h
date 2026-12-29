#pragma once

#include "codecs/heif_helpers.h"
#include <avif/avif.h>
#include <libheif/heif_items.h>
#include <libheif/heif_properties.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace hdrbridge::detail {

struct ToneMapItems {
  heif_item_id base, gain, tone;
};

inline void append_be32(std::vector<uint8_t>& out, uint32_t n) {
  for (int shift : {24, 16, 8, 0}) out.push_back(static_cast<uint8_t>(n >> shift));
}

inline ToneMapItems add_tone_map(heif_context* ctx, heif_item_id base, heif_item_id gain,
                                  const avifGainMap& map, uint32_t width, uint32_t height, uint8_t primaries) {
  // One byte HEIF version followed by ISO 21496-1 metadata, with individual denominators.
  std::vector<uint8_t> data{0,0,0,0,0,static_cast<uint8_t>(map.useBaseColorSpace ? 0xc0 : 0x80)};
  auto fraction = [&](auto f) {
    append_be32(data, static_cast<uint32_t>(f.n));
    append_be32(data, f.d);
  };
  fraction(map.baseHdrHeadroom);
  fraction(map.alternateHdrHeadroom);
  for (int c = 0; c < 3; ++c) {
    fraction(map.gainMapMin[c]);
    fraction(map.gainMapMax[c]);
    fraction(map.gainMapGamma[c]);
    fraction(map.baseOffset[c]);
    fraction(map.alternateOffset[c]);
  }
  heif_item_id tone{};
  require_heif(heif_context_add_item(ctx, "tmap", data.data(), static_cast<int>(data.size()), &tone), "add tmap");
  // In 1.23.1 add_item can return a success boolean as the item ID.
  const int count = heif_context_get_number_of_items(ctx);
  std::vector<heif_item_id> items(count);
  heif_context_get_list_of_item_IDs(ctx, items.data(), count);
  const auto item = std::find_if(items.begin(), items.end(), [&](auto id) {
    return heif_item_get_item_type(ctx, id) == heif_fourcc('t','m','a','p');
  });
  if (item == items.end()) throw std::runtime_error("Missing HEIC tone-map item");
  tone = *item;
  const heif_item_id inputs[]{base, gain};
  require_heif(heif_context_add_item_references(ctx, heif_fourcc('d','i','m','g'), tone, inputs, 2), "link tmap");
  std::vector<uint8_t> ispe(4);
  append_be32(ispe, width);
  append_be32(ispe, height);
  require_heif(heif_item_add_raw_property(ctx, tone, heif_fourcc('i','s','p','e'), nullptr,
                                          ispe.data(), ispe.size(), 0, nullptr), "add tmap dimensions");
  const uint8_t colr[]{'n','c','l','x',0,primaries,0,16,0,9,128};
  require_heif(heif_item_add_raw_property(ctx, tone, heif_fourcc('c','o','l','r'), nullptr,
                                          colr, sizeof(colr), 0, nullptr), "add tmap color");
  heif_context_add_compatible_brand(ctx, heif_fourcc('t','m','a','p'));
  return {base, gain, tone};
}

// libheif 1.23 exposes neither an altr writer nor a hidden-item setter.
// Only accept its own single-extent, 32-bit still-image layout here.
inline void finish_tone_map(std::vector<uint8_t>& file, ToneMapItems ids) {
  auto check = [](bool ok) {
    if (!ok) throw std::runtime_error("Unexpected libheif layout while writing HEIC tmap");
  };
  auto read = [&](size_t pos, size_t count) {
    check(pos <= file.size() && count <= file.size() - pos);
    uint32_t value = 0;
    while (count--) value = (value << 8) | file[pos++];
    return value;
  };
  auto increase = [&](size_t pos, uint32_t extra) {
    uint32_t n = read(pos, 4);
    check(n <= UINT32_MAX - extra);
    n += extra;
    for (int j = 3; j >= 0; --j, n >>= 8) file[pos + j] = static_cast<uint8_t>(n);
  };
  auto find = [&](size_t pos, size_t end, const char* type) {
    while (end - pos >= 8) {
      const uint32_t size = read(pos, 4);
      check(size >= 8 && size <= end - pos);
      if (!std::memcmp(file.data() + pos + 4, type, 4)) return pos;
      pos += size;
    }
    throw std::runtime_error(std::string("Missing HEIC box: ") + type);
  };
  const size_t meta = find(0, file.size(), "meta");
  const size_t end = meta + read(meta, 4);
  check(end >= meta + 12 && find(0, file.size(), "mdat") >= end);
  const size_t iinf = find(meta + 12, end, "iinf");
  check(read(iinf + 8, 1) == 0);
  const size_t count = read(iinf + 12, 2);
  size_t pos = iinf + 14;
  unsigned found = 0;
  for (size_t i = 0; i < count; ++i) {
    check(pos <= end && find(pos, end, "infe") == pos && read(pos, 4) >= 20 && read(pos + 8, 1) == 2);
    const auto id = read(pos + 12, 2);
    if (id == ids.gain) { file[pos + 11] |= 1; found |= 1; }
    if (id == ids.tone) { file[pos + 11] &= 0xfe; found |= 2; }
    pos += read(pos, 4);
  }
  check(found == 3);
  std::vector<uint8_t> group{0,0,0,36,'g','r','p','l',0,0,0,28,'a','l','t','r',0,0,0,0};
  append_be32(group, 0x10000);
  append_be32(group, 2);
  append_be32(group, ids.tone);
  append_be32(group, ids.base);
  const auto extra = static_cast<uint32_t>(group.size());
  const size_t iloc = find(meta + 12, end, "iloc");
  const auto version = read(iloc + 8, 1);
  check(version <= 1 && read(iloc + 12, 2) == 0x4440 && read(iloc + 14, 2) == count);
  pos = iloc + 16;
  for (size_t i = 0; i < count; ++i, pos += 18) {
    // Grid descriptors live in idat. Only absolute mdat offsets move.
    const auto method = version ? read(pos + 2, 2) : 0;
    if (version) pos += 2;
    check(method <= 1);
    check(pos + 18 <= end && read(pos + 8, 2) == 1);
    if (!method) increase(pos + 4, extra);
  }
  increase(meta, extra);
  file.insert(file.begin() + end, group.begin(), group.end());
}

}  // namespace hdrbridge::detail
