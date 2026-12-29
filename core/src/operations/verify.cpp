#include "codecs/gainmap/heif.h"
#include "codecs/avif.h"
#include "codecs/jxl.h"
#include "codecs/gainmap/avif.h"
#include "codecs/gainmap/jxl.h"
#include "codecs/gainmap/verification.h"
#include "codecs/jxr.h"
#include "codecs/exr.h"
#include "codecs/png.h"
#include "codecs/tiff.h"
#include "codecs/ultrahdr.h"
#include "infrastructure/files.h"
#include <stdexcept>

namespace hdrbridge {

using namespace detail;

Verification verify(const std::filesystem::path& output, const std::string& mode,
                    const VerificationRequirements& requirements) {
  using Icc = VerificationRequirements::PngIcc;
  if (requirements.png_icc != Icc::automatic && mode != "png-pq16")
    throw std::runtime_error("ICC requirement only applies to PNG");
  const bool hevc = mode == "heif-pq10";
  const bool avif = mode == "avif-pq10";
  const bool jxl = mode == "jxl-pq16";
  const bool map = (hevc && gainmap::probe_heif_gainmap(output).detected) ||
                   (jxl && gainmap::is_iso_gainmap_jxl(output)) ||
                   (avif && gainmap::is_adobe_tmap_avif(output));
  if (!requirements.representation.empty() &&
      requirements.representation != (map || mode == "ultrahdr" ? "gainmap" : "direct"))
    throw std::runtime_error("unexpected HDR representation");
  if (mode == "ultrahdr") {
    auto result = decode_ultrahdr(read_file(output));
    if (requirements.gainmap_scale) check_ultrahdr_scale(result, requirements.gainmap_scale);
    return result;
  }
  if (requirements.gainmap_scale && !map)
    throw std::runtime_error("scale requirement needs Ultra HDR JPEG, gain-map JXL or gain-map AVIF/HEIC");
  if (map) {
    const auto reconstructed = hevc ? gainmap::reconstruct_heif_gainmap(output, nullptr, false, true) : avif ? gainmap::reconstruct_adobe_tmap_avif(output, nullptr)
                                    : gainmap::reconstruct_iso_gainmap_jxl(output, nullptr);
    return verify_rgb_gainmap(reconstructed, nullptr, requirements.gainmap_scale, avif, hevc);
  }
  if (mode == "jxl-pq16") return decode_jxl(read_file(output), nullptr);
#if defined(_WIN32) || defined(__ANDROID__)
  if (mode == "exr") return verify_exr(output, nullptr);
#endif
  if (mode == "jxr-scrgb-fp16") return decode_jxr(output, nullptr);
  if (mode == "png-pq16") {
    const auto bytes = read_file(output);
    std::optional<bool> expected;
    if (requirements.png_icc != Icc::automatic) expected = requirements.png_icc == Icc::required;
    return decode_png(bytes, nullptr, expected);
  }
  if (mode == "tiff-pq16") return decode_tiff(output);
  if (avif || hevc) return decode_avif(output, nullptr, false, hevc);
  throw std::runtime_error("verification mode not implemented: " + mode);
}

}  // namespace hdrbridge
