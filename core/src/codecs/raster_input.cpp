#include "codecs/raster_input.h"

#include "color/sdr_input.h"
#include "color/limited_hdr.h"
#include "color/signaling.h"
#include "image/orientation.h"
#include "infrastructure/files.h"
#include <gif_lib.h>
#include <webp/decode.h>
#include <webp/demux.h>
#include <algorithm>
#include <bit>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>

namespace hdrbridge::detail {
namespace {

using Bytes = std::span<const uint8_t>;

void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

void allocate(DecodedImage& out, uint32_t w, uint32_t h, bool alpha) {
  // Check the logical canvas before allocating, even for a tiny first frame.
  require(w && h && uint64_t(w) * h <= 134217728, "Invalid or oversized image canvas");
  out.info.width = w;
  out.info.height = h;
  out.info.has_alpha = alpha;
  out.info.color_model = "RGB";
  out.info.bit_depth = 8;
  out.info.chroma = alpha ? "4:4:4 RGBA" : "4:4:4 RGB";
  out.info.pixel_format = alpha ? "8-bit RGBA" : "8-bit RGB";
  out.rgb.resize(size_t(w) * h * 3);
  if (alpha) out.alpha.resize(size_t(w) * h);
}

void rgb8(DecodedImage& out, size_t p, uint8_t r, uint8_t g, uint8_t b) {
  out.rgb[p * 3] = r * 257;
  out.rgb[p * 3 + 1] = g * 257;
  out.rgb[p * 3 + 2] = b * 257;
}

void webp(DecodedImage& out, Bytes data, std::vector<uint8_t>& icc) {
  const WebPData source{data.data(), data.size()};
  std::unique_ptr<WebPDemuxer, decltype(&WebPDemuxDelete)> dm(WebPDemux(&source), WebPDemuxDelete);
  require(dm != nullptr, "Invalid WebP container");
  const auto chunk = [&](const char* tag, std::vector<uint8_t>& dst) {
    WebPChunkIterator it{};
    if (!WebPDemuxGetChunk(dm.get(), tag, 1, &it)) return;
    const auto bytes = it.chunk;
    WebPDemuxReleaseChunkIterator(&it);
    if (bytes.size) dst.assign(bytes.bytes, bytes.bytes + bytes.size);
  };
  chunk("ICCP", icc);
  chunk("EXIF", out.exif);
  chunk("XMP ", out.xmp);
  if (out.exif.size() >= 6 && !std::memcmp(out.exif.data(), "Exif\0\0", 6))
    out.exif.erase(out.exif.begin(), out.exif.begin() + 6);

  const uint32_t w = WebPDemuxGetI(dm.get(), WEBP_FF_CANVAS_WIDTH);
  const uint32_t h = WebPDemuxGetI(dm.get(), WEBP_FF_CANVAS_HEIGHT);
  WebPIterator f{};
  require(WebPDemuxGetFrame(dm.get(), 1, &f) != 0, "Missing WebP frame");
  std::unique_ptr<WebPIterator, decltype(&WebPDemuxReleaseIterator)> guard(&f, WebPDemuxReleaseIterator);
  require(f.complete && f.width > 0 && f.height > 0 && f.x_offset >= 0 && f.y_offset >= 0 &&
          uint64_t(f.x_offset) + f.width <= w && uint64_t(f.y_offset) + f.height <= h,
          "Invalid WebP frame bounds");
  allocate(out, w, h, f.has_alpha || uint32_t(f.width) != w || uint32_t(f.height) != h);
  out.info.format = out.info.container_brand = "WebP";
  out.info.codec = "WebP";
  std::vector<uint8_t> rgba(size_t(f.width) * f.height * 4);
  require(WebPDecodeRGBAInto(f.fragment.bytes, f.fragment.size, rgba.data(),
                             rgba.size(), f.width * 4) != nullptr, "Invalid WebP image");
  for (int y = 0; y < f.height; ++y) {
    for (int x = 0; x < f.width; ++x) {
      const size_t p = size_t(y + f.y_offset) * w + x + f.x_offset;
      const auto* pixel = rgba.data() + (size_t(y) * f.width + x) * 4;
      rgb8(out, p, pixel[0], pixel[1], pixel[2]);
      if (!out.alpha.empty()) out.alpha[p] = pixel[3] * 257;
    }
  }
}

void gif(DecodedImage& out, Bytes data, std::vector<uint8_t>& icc) {
  const auto read = [](GifFileType* file, GifByteType* dest, int len) -> int {
    auto& src = *static_cast<Bytes*>(file->UserData);
    if (len <= 0 || size_t(len) > src.size()) return 0;
    std::memcpy(dest, src.data(), len);
    src = src.subspan(len);
    return len;
  };
  const auto close = [](GifFileType* f) { DGifCloseFile(f, nullptr); };
  int error = 0;
  std::unique_ptr<GifFileType, decltype(close)> file(DGifOpen(&data, read, &error), close);
  require(file != nullptr, "Invalid GIF header");
  auto* g = file.get();
  int transparent = -1;
  for (;;) {
    GifRecordType type{};
    require(DGifGetRecordType(g, &type) == GIF_OK, "Invalid GIF record");
    if (type == IMAGE_DESC_RECORD_TYPE) break;
    require(type == EXTENSION_RECORD_TYPE, "Missing GIF image");
    GifByteType* block = nullptr;
    int code = 0;
    require(DGifGetExtension(g, &code, &block) == GIF_OK, "Invalid GIF extension");
    if (code == GRAPHICS_EXT_FUNC_CODE && block && block[0] == 4)
      transparent = (block[1] & 1) ? block[4] : -1;
    const bool profile = code == APPLICATION_EXT_FUNC_CODE && block && block[0] == 11 &&
                         !std::memcmp(block + 1, "ICCRGBG1012", 11);
    while (block) {
      require(DGifGetExtensionNext(g, &block) == GIF_OK, "Truncated GIF extension");
      if (profile && block) icc.insert(icc.end(), block + 1, block + 1 + block[0]);
    }
  }
  require(DGifGetImageDesc(g) == GIF_OK, "Invalid GIF image");
  const auto& f = g->Image;
  const auto* palette = f.ColorMap ? f.ColorMap : g->SColorMap;
  require(palette && f.Width > 0 && f.Height > 0 && f.Left + f.Width <= g->SWidth &&
          f.Top + f.Height <= g->SHeight, "Invalid GIF palette or bounds");
  allocate(out, g->SWidth, g->SHeight, transparent >= 0);
  out.info.format = out.info.container_brand = "GIF";
  out.info.codec = "GIF/LZW";
  out.info.pixel_format = "Indexed";
  out.info.bit_depth = palette->BitsPerPixel;
  if (transparent < 0 && g->SColorMap && g->SBackGroundColor < g->SColorMap->ColorCount &&
      (f.Width != g->SWidth || f.Height != g->SHeight)) {
    const auto bg = g->SColorMap->Colors[g->SBackGroundColor];
    for (size_t p = 0; p < out.rgb.size() / 3; ++p) rgb8(out, p, bg.Red, bg.Green, bg.Blue);
  }
  std::vector<GifPixelType> row(f.Width);
  const auto pass = [&](int start, int step) {
    for (int y = start; y < f.Height; y += step) {
      require(DGifGetLine(g, row.data(), f.Width) == GIF_OK, "Truncated GIF pixels");
      for (int x = 0; x < f.Width; ++x) {
        if (row[x] == transparent) continue;
        require(row[x] < palette->ColorCount, "Invalid GIF palette index");
        const auto color = palette->Colors[row[x]];
        const size_t p = size_t(y + f.Top) * g->SWidth + x + f.Left;
        rgb8(out, p, color.Red, color.Green, color.Blue);
        if (!out.alpha.empty()) out.alpha[p] = 65535;
      }
    }
  };
  if (f.Interlace) {
    pass(0, 8);
    pass(4, 8);
    pass(2, 4);
    pass(1, 2);
  } else pass(0, 1);
}

void bmp(DecodedImage& out, Bytes data, std::vector<uint8_t>& icc, std::array<int, 3>& depths) {
  const auto le = [](const uint8_t* p, unsigned n) {
    uint32_t value = 0;
    for (unsigned i = 0; i < n; ++i) value |= uint32_t(p[i]) << (8 * i);
    return value;
  };
  const auto u32 = [&](size_t pos) { return le(data.data() + pos, 4); };
  const auto u16 = [&](size_t pos) { return le(data.data() + pos, 2); };
  require(data.size() >= 54, "Truncated BMP header");
  const size_t offset = u32(10), dib = u32(14);
  require((dib == 40 || dib == 52 || dib == 56 || dib == 108 || dib == 124) &&
          14 + dib <= offset && offset <= data.size(), "Invalid or unsupported BMP header");
  const auto w = u32(18), raw_h = u32(22), bits = u16(28), compression = u32(30);
  const bool top_down = raw_h > INT32_MAX;
  const uint32_t h = top_down ? 0u - raw_h : raw_h;
  const bool fields = compression == 3 || compression == 6;
  require(w && h && w <= INT32_MAX && h <= INT32_MAX && u16(26) == 1 &&
          ((compression == 0 && (bits == 1 || bits == 4 || bits == 8 || bits == 16 ||
                                 bits == 24 || bits == 32)) ||
           (fields && (bits == 16 || bits == 32))), "Unsupported BMP pixel layout");
  const size_t stride = ((size_t(w) * bits + 31) / 32) * 4;
  require(h <= (data.size() - offset) / stride, "Truncated BMP pixels");
  const size_t palette = 14 + dib;
  const uint32_t colors = bits <= 8 ? (u32(46) ? u32(46) : 1u << bits) : 0;
  if (bits <= 8)
    require(colors <= (1u << bits) && palette + colors * 4 <= offset, "Invalid BMP palette");

  // BI_RGB uses RGB555 or BGRX. Only an explicit alpha mask makes X meaningful.
  uint32_t masks[] = {0x7c00, 0x03e0, 0x001f, 0};
  if (fields) {
    const unsigned channels = dib >= 56 || compression == 6 ? 4 : 3;
    require(54 + channels * 4 <= offset, "Missing BMP masks");
    uint32_t used = 0;
    for (unsigned c = 0; c < channels; ++c) {
      const uint32_t m = u32(54 + 4 * c);
      if (!m && c == 3 && compression != 6) continue;
      require(m && !(used & m) && (bits == 32 || m <= 65535), "Invalid BMP masks");
      const auto max = m >> std::countr_zero(m);
      require(!(max & (max + 1)), "Non-contiguous BMP mask");
      used |= m;
      masks[c] = m;
    }
  }
  if (dib == 124 && u32(70) == 0x4d424544) {
    const size_t pos = 14ull + u32(126), len = u32(130);
    require(pos >= palette + colors * 4 && pos <= data.size() && len <= data.size() - pos &&
            (pos + len <= offset || pos >= offset + h * stride), "Invalid BMP ICC bounds");
    icc.assign(data.data() + pos, data.data() + pos + len);
  }
  allocate(out, w, h, masks[3] != 0);
  out.info.format = out.info.container_brand = "BMP";
  out.info.codec = fields ? "BI_BITFIELDS" : "BI_RGB";
  out.info.pixel_format = std::to_string(bits) + "-bit BMP";
  if (bits <= 8) out.info.bit_depth = bits;
  if (fields || bits == 16) {
    for (size_t c = 0; c < 3; ++c) depths[c] = std::popcount(masks[c]);
    out.info.bit_depth = *std::max_element(depths.begin(), depths.end());
  }
  const auto channel = [](uint32_t value, uint32_t mask) {
    const unsigned shift = std::countr_zero(mask);
    const uint32_t max = mask >> shift;
    return static_cast<uint16_t>((uint64_t((value & mask) >> shift) * 65535 + max / 2) / max);
  };
  for (uint32_t y = 0; y < h; ++y) {
    const auto* row = data.data() + offset + (top_down ? y : h - y - 1) * stride;
    for (size_t x = 0; x < w; ++x) {
      const size_t p = size_t(y) * w + x;
      if (bits <= 8) {
        const unsigned shift = 8 - bits - unsigned(x * bits % 8);
        const auto index = (row[x * bits / 8] >> shift) & ((1u << bits) - 1);
        require(index < colors, "Invalid BMP palette index");
        const auto* bgr = data.data() + palette + index * 4;
        rgb8(out, p, bgr[2], bgr[1], bgr[0]);
      } else if (fields || bits == 16) {
        const auto value = le(row + x * (bits / 8), bits / 8);
        for (unsigned c = 0; c < 3; ++c) out.rgb[3 * p + c] = channel(value, masks[c]);
        if (masks[3]) out.alpha[p] = channel(value, masks[3]);
      } else {
        const auto* bgr = row + x * (bits / 8);
        rgb8(out, p, bgr[2], bgr[1], bgr[0]);
      }
    }
  }
}

}  // namespace

DecodedImage decode_raster_input(const std::filesystem::path& path, std::string_view format, hdrbridge::DecodeOptions options) {
  DecodedImage out;
  out.info.path = path;
  std::vector<uint8_t> icc;
  std::array<int, 3> depths{8, 8, 8};
  {
    const auto data = read_file(path);
    if (format == "gif") gif(out, data, icc);
    else if (format == "bmp") bmp(out, data, icc, depths);
    else if (format == "webp") webp(out, data, icc);
    else throw std::runtime_error("Unsupported raster format");
  }
  auto& info = out.info;
  info.exif_present = !out.exif.empty();
  info.exif_status = info.exif_present ? "present" : "absent";
  info.xmp_present = !out.xmp.empty();
  info.xmp_status = info.xmp_present ? "present" : "absent";
  info.original_orientation = orientation::read_exif_orientation(out.exif);
  info.orientation_status = orientation::has_exif_orientation(out.exif) ? "present" : "absent";
  const auto profile = parse_icc_signal(icc.data(), icc.size());
  store_icc_signal(info, profile);
  const auto color = sdr_input_color(info, icc);
  if (profile.valid && hdr_transfer(profile.transfer)) {
    if (options != DecodeOptions{}) {
      info.asset_kind = "direct-hdr";
      info.transfer_kind = public_transfer_kind(profile.transfer);
      auto source = color;
      source.transfer = profile.transfer;
      source.icc = icc;
      interpret_rgb(out, options, source, {}, profile.cicp_present && !profile.full_range
          ? depths : std::array<int, 3>{});
      return out;
    }
    if (profile.cicp_present && !profile.full_range) {
      std::array<double, 9> matrix{};
      std::array<double, 3> weights{};
      require(icc_rgb_to_rec2020_and_luma(icc, matrix, weights), "Unsupported HDR ICC profile");
      info.transfer = profile.transfer;
      info.range_known = true;
      info.full_range = false;
      decode_limited_hdr(out, depths, matrix, weights);
    } else {
      require(convert_hdr_with_icc_to_rec2020_pq(out, icc, profile.transfer), "Unsupported HDR ICC profile");
    }
    info.asset_kind = "direct-hdr";
    info.transfer_kind = public_transfer_kind(profile.transfer);
  } else {
    decode_sdr_rgb(out, options, color);
  }
  return out;
}

}  // namespace hdrbridge::detail
