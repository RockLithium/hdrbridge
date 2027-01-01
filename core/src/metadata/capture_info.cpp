#include "metadata/capture_info.h"
#include "canonical/input.h"
#include "codecs/exr.h"
#include "codecs/heif_helpers.h"
#include "codecs/jpeg_probe.h"
#include "codecs/jxl_metadata_boxes.h"
#include "metadata/tiff_input_exif.h"
#include "photo_frame/frame_exif.h"

#include <zlib.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <string_view>

namespace hdrbridge {
namespace {
using Bytes = std::vector<uint8_t>;
constexpr size_t limit = 16u * 1024 * 1024;

void read_jxl(std::ifstream& in, Bytes& exif, Bytes& xmp) {
  std::unique_ptr<JxlDecoder, decltype(&JxlDecoderDestroy)> decoder(JxlDecoderCreate(nullptr), JxlDecoderDestroy);
  auto* dec = decoder.get();
  if (!dec || JxlDecoderSetDecompressBoxes(dec, JXL_TRUE) != JXL_DEC_SUCCESS ||
      JxlDecoderSubscribeEvents(dec, JXL_DEC_BOX) != JXL_DEC_SUCCESS) return;
  JxlMetadataBoxes boxes(dec, exif, xmp, limit);
  std::array<uint8_t, 65536> buf;
  size_t used = 0;
  for (;;) {
    switch (JxlDecoderProcessInput(dec)) {
      case JXL_DEC_NEED_MORE_INPUT: {
        const size_t left = JxlDecoderReleaseInput(dec);
        if (left > used || left == buf.size() || in.eof()) return;
        std::memmove(buf.data(), buf.data() + used - left, left);
        in.read(reinterpret_cast<char*>(buf.data() + left), buf.size() - left);
        used = left + size_t(in.gcount());
        if (in.bad() || JxlDecoderSetInput(dec, buf.data(), used) != JXL_DEC_SUCCESS) return;
        if (in.eof()) JxlDecoderCloseInput(dec);
        break;
      }
      case JXL_DEC_BOX: boxes.start_box(); break;
      case JXL_DEC_BOX_NEED_MORE_OUTPUT: boxes.continue_box(); break;
      case JXL_DEC_SUCCESS: boxes.finish_box(); return;
      default: return;
    }
  }
}

void png_text(std::string_view tag, const Bytes& data, Bytes& xmp) {
  std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
  auto field = [&] {
    const auto end = text.find('\0');
    if (end == text.npos) { text = {}; return std::string_view{}; }
    auto part = text.substr(0, end);
    text.remove_prefix(end + 1);
    return part;
  };
  if (field() != "XML:com.adobe.xmp") return;
  bool compressed = tag == "zTXt";
  if (tag == "iTXt") {
    if (text.size() < 2 || (text[0] != 0 && text[0] != 1) || text[1]) return;
    compressed = text[0] == 1;
    text.remove_prefix(2);
    field(); field();
  } else if (compressed) {
    if (text.empty() || text[0]) return;
    text.remove_prefix(1);
  }
  if (text.empty()) return;
  if (!compressed) { xmp.assign(text.begin(), text.end()); return; }
  for (size_t size = 65536; size <= limit; size *= 2) {
    Bytes bytes(size);
    uLongf length = static_cast<uLongf>(size);
    const int status = uncompress(bytes.data(), &length, reinterpret_cast<const Bytef*>(text.data()),
                                  static_cast<uLong>(text.size()));
    if (status == Z_BUF_ERROR) continue;
    if (status == Z_OK) { bytes.resize(length); xmp = std::move(bytes); }
    break;
  }
}

// Skip compressed image data, including PNG IDATs before trailing metadata.
void read_chunks(std::ifstream& in, bool png, Bytes& exif, Bytes& xmp) {
  in.seekg(0, std::ios::end);
  const auto end = std::streamoff(in.tellg());
  in.seekg(png ? 8 : 12);
  size_t budget = limit;
  uint8_t head[8];
  while (in.read(reinterpret_cast<char*>(head), 8)) {
    const std::string_view tag(reinterpret_cast<const char*>(head) + (png ? 4 : 0), 4);
    if (png && tag == "IEND") break;
    uint32_t n = 0;
    for (int i = 0; i < 4; ++i) n = (n << 8) | head[png ? i : 7 - i];
    const auto next = std::streamoff(in.tellg()) + n + (png ? 4 : n % 2);
    if (next > end) break;
    const bool camera = tag == (png ? "eXIf" : "EXIF");
    const bool text = png ? (tag == "iTXt" || tag == "tEXt" || tag == "zTXt") : tag == "XMP ";
    if (n && n <= budget && ((camera && exif.empty()) || (text && xmp.empty()))) {
      Bytes bytes(n);
      budget -= n;
      if (!in.read(reinterpret_cast<char*>(bytes.data()), n)) break;
      if (camera) exif = std::move(bytes);
      else if (png) png_text(tag, bytes, xmp);
      else xmp = std::move(bytes);
      if (!exif.empty() && !xmp.empty()) break;
    }
    in.seekg(next);
  }
}
} // namespace

nlohmann::json capture_info(const std::filesystem::path& path) {
  auto result = nlohmann::json::object();
  const auto fmt = detail::sniff_input_format(path);
  Bytes exif, xmp;
  if (fmt == "heif" || fmt == "avif") {
    detail::ContextPtr context(heif_context_alloc());
    if (!context) return result;
    const auto name = path.u8string();
    detail::require_heif(heif_context_read_from_file(context.get(), reinterpret_cast<const char*>(name.c_str()), nullptr), "open");
    heif_image_handle* handle = nullptr;
    detail::require_heif(heif_context_get_primary_image_handle(context.get(), &handle), "primary");
    detail::HandlePtr primary(handle);
    SourceInfo info;
    detail::load_heif_metadata(primary.get(), info, &exif, &xmp);
  } else if (fmt == "tiff" || fmt == "hsp") {
    // HSP can omit raster fields required by TIFFOpen. Read its camera
    // directories directly. Pixel dimensions are not part of the returned tags.
    exif = read_camera_ifds(path, 0, 0, &xmp);
  } else if (fmt == "exr") {
    auto header = detail::read_exr(path, {}, nullptr, true);
    exif = std::move(header.exif);
    xmp = std::move(header.xmp);
  } else {
    std::ifstream input(path, std::ios::binary);
    if (fmt == "jpeg") {
      std::vector<char> head(1024 * 1024);
      input.read(head.data(), head.size());
      auto meta = jpeg::inspect(head.data(), input.gcount(), jpeg::ordinary_xmp);
      exif = std::move(meta.exif);
      xmp = std::move(meta.xmp);
    } else if (fmt == "jxl") read_jxl(input, exif, xmp);
    else if (fmt == "webp" || fmt == "png") read_chunks(input, fmt == "png", exif, xmp);
    else return result;
  }
  const auto fields = frame_exif::caption_fields(exif, xmp);
  for (const char* key : {"Make","Model","LensModel","DateTimeOriginal","FocalLength",
                          "FocalLengthIn35mmFormat","FNumber","ISO","ExposureTime"}) {
    auto it = fields.find(key);
    if (it != fields.end() && it->is_string() && it->get_ref<const std::string&>().size() <= 512)
      result[key] = *it;
  }
  return result;
}
} // namespace hdrbridge
