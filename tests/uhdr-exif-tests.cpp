#include "metadata/exif_payload.h"
#include <cstdlib>
#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x))                                                                  \
      std::abort();                                                            \
  } while (false)
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
using B = std::vector<uint8_t>;
static void put16(B &b, size_t p, uint16_t v, bool le) {
  b[p + !le] = uint8_t(v);
  b[p + le] = uint8_t(v >> 8);
}
static void put32(B &b, size_t p, uint32_t v, bool le) {
  for (int i = 0; i < 4; ++i)
    b[p + i] = uint8_t(v >> (8 * (le ? i : 3 - i)));
}
static void entry(B &b, size_t p, uint16_t tag, uint16_t type, uint32_t n,
                  uint32_t value, bool le) {
  put16(b, p, tag, le);
  put16(b, p + 2, type, le);
  put32(b, p + 4, n, le);
  put32(b, p + 8, value, le);
}
static B fixture(bool le, bool prefix, int orientation, bool xiaomi) {
  const size_t x = prefix ? 6 : 0;
  B b(x + 220, 0);
  if (prefix)
    std::memcpy(b.data(), "Exif\0\0", 6);
  b[x] = b[x + 1] = le ? 'I' : 'M';
  put16(b, x + 2, 42, le);
  put32(b, x + 4, 8, le);
  put16(b, x + 8, 5, le);
  entry(b, x + 10, 0x112, 3, 1, 0, le);
  put16(b, x + 18, uint16_t(orientation), le);
  entry(b, x + 22, 0x10f, 2, 7, 170, le);
  entry(b, x + 34, 0x110, 2, 8, 177, le);
  entry(b, x + 46, 0x8825, 4, 1, 190, le);
  entry(b, x + 58, 0x8769, 4, 1, 80, le);
  put32(b, x + 70, 200, le);
  put16(b, x + 80, 2, le);
  entry(b, x + 82, 0x927c, 7, 12, 150, le);
  entry(b, x + 94, 0x829a, 5, 1, 162, le);
  put32(b, x + 106, 210, le);
  std::memcpy(b.data() + x + 150, xiaomi ? "Xiaomi\0\1ABCD" : "Other!\0\1ABCD",
              12);
  std::memcpy(b.data() + x + 170, "Xiaomi\0", 7);
  std::memcpy(b.data() + x + 177, "Model X\0", 8);
  return b;
}
int main() {
  for (bool le : {false, true})
    for (bool prefix : {false, true})
      for (int orientation : {0, 1, 2, 3, 4, 5, 6, 7, 8}) {
        auto b = fixture(le, prefix, orientation, true);
        using hdrbridge::detail::exif_tiff_payload;
        const size_t x = prefix ? 6 : 0;
        auto out = exif_tiff_payload(b, 32, 40);
        CHECK(!out.empty());
        auto u16 = [&](size_t pos) {
          return unsigned(out.at(pos + !le)) | unsigned(out.at(pos + le)) << 8;
        };
        auto u32 = [&](size_t pos) {
          return u16(pos + (le ? 0 : 2)) | u16(pos + (le ? 2 : 0)) << 16;
        };
        auto field = [&](size_t dir, unsigned tag) -> size_t {
          for (unsigned i = 0; i < u16(dir); ++i) {
            const size_t pos = dir + 2 + i * 12;
            if (u16(pos) == tag) return pos + 8;
          }
          return 0;
        };
        const auto root = u32(4);
        const auto sub = u32(field(root, 0x8769));
        CHECK(u16(field(root, 0x112)) == 1);
        CHECK(u32(field(root, 0x100)) == 32 && u32(field(root, 0x101)) == 40);
        CHECK(u32(field(sub, 0xa002)) == 32 && u32(field(sub, 0xa003)) == 40);
        CHECK(u16(field(sub, 0xa001)) == 65535);
        CHECK(!field(sub, 0x927c) && field(sub, 0x829a));
        CHECK(std::search(out.begin(), out.end(), b.begin() + x + 150, b.begin() + x + 162) == out.end());
        CHECK(std::memcmp(&out.at(u32(field(root, 0x110))), "Model X", 8) == 0);
        CHECK(exif_tiff_payload(out, 32, 40) == out);
        for (size_t pointer : {54u, 66u}) {
          auto empty = b;
          put32(empty, x + pointer, 0, le);
          const auto kept = exif_tiff_payload(empty, 32, 40);
          CHECK(std::search(kept.begin(), kept.end(), b.begin() + x + 177, b.begin() + x + 185) != kept.end());
          for (unsigned invalid = 1; invalid < 8; ++invalid) {
            put32(empty, x + pointer, invalid, le);
            CHECK(exif_tiff_payload(empty, 32, 40).empty());
          }
        }
        auto no_root = b;
        put32(no_root, x + 4, 0, le);
        CHECK(exif_tiff_payload(no_root, 32, 40).empty());
        auto raw = fixture(le, false, 0, false);
        B heif(7, 0);
        heif[3] = 3;
        heif.insert(heif.end(), raw.begin(), raw.end());
        CHECK(exif_tiff_payload(heif, 32, 40) == out);
        put32(b, x + 30, 99999, le);
        CHECK(exif_tiff_payload(b, 32, 40).empty());
        b.resize(x + 100);
        CHECK(exif_tiff_payload(b, 32, 40).empty());
      }
  // Oversized HEIF EXIF (e.g. large MakerNote + padding > 64KB APP1 limit)
  // must be repacked compactly for JPEG output while keeping Make/Model.
  for (bool le : {false, true}) {
    auto base = fixture(le, false, 6, true);
    B heif_big(10, 0);
    heif_big[3] = 6;
    std::memcpy(heif_big.data() + 4, "Exif\0\0", 6);
    heif_big.insert(heif_big.end(), base.begin(), base.end());
    heif_big.resize(100000, 0xAA);
    const auto jpeg_exif = hdrbridge::detail::jpeg_exif_from_heif(heif_big, 4000, 3000);
    CHECK(jpeg_exif.size() > 6 && jpeg_exif.size() <= 65533);
    CHECK(std::memcmp(jpeg_exif.data(), "Exif\0\0", 6) == 0);
    CHECK(std::search(jpeg_exif.begin(), jpeg_exif.end(),
                      reinterpret_cast<const uint8_t*>("Xiaomi"),
                      reinterpret_cast<const uint8_t*>("Xiaomi") + 6) != jpeg_exif.end());
  }
}
