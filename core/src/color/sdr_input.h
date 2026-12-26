#pragma once

#include "canonical/decoded_image.h"
#include <array>
#include <span>
#include <functional>
#include <utility>

namespace hdrbridge::detail {

// Borrow packed samples or read a codec's native layout without repacking the image.
class FloatSamples {
 public:
  FloatSamples() = default;
  FloatSamples(const std::vector<float>& pixels) : data_(pixels.data()), size_(pixels.size()) {}
  FloatSamples(size_t size, std::function<float(size_t)> read)
      : size_(size), read_(std::move(read)) {}

  size_t size() const { return size_; }
  bool empty() const { return !size_; }
  float operator[](size_t i) const { return data_ ? data_[i] : read_(i); }

 private:
  const float* data_ = nullptr;
  size_t size_ = 0;
  std::function<float(size_t)> read_;
};

struct SdrColorEncoding {
  uint16_t primaries = 1;
  uint16_t transfer = 13;
  double gamma = 0.0;  // Encoded-to-linear exponent for gAMA / custom gamma.
  double signal_offset = 0.0;
  double signal_scale = 1.0;
  std::array<double, 8> xy{};  // White, red, green, blue, in that order.
  std::array<std::span<const uint16_t>, 3> curves{};
  std::span<const uint8_t> icc;
};

// Raw RGB is still in source primaries and transfer. Range expansion stays codec-specific.
void interpret_rgb(DecodedImage& image, DecodeOptions options, const SdrColorEncoding& source,
                   const FloatSamples& samples = {}, const std::array<int, 3>& limited_depths = {});
void decode_sdr_rgb(DecodedImage& image, DecodeOptions options, const SdrColorEncoding& source,
                    const FloatSamples& samples = {});

bool specified_cicp(uint16_t code);
bool supported_sdr_cicp(uint16_t primaries, uint16_t transfer);
SdrColorEncoding sdr_input_color(SourceInfo& info, std::span<const uint8_t> icc,
                                 bool prefer_native = false);
void convert_sdr_input(DecodedImage& image, const SdrColorEncoding& color,
                       const FloatSamples& floating_rgb = {});
inline void require_auto_cmyk(DecodeOptions options) {
  if (options.color != InputColor{}) throw UnsupportedInterpretation("Cannot reinterpret CMYK input");
}

// Convert normalized [0, 1] CMYK ink coverage using an explicit CMYK ICC profile.
// Throws if ICC is missing, non-CMYK, or conflicts with an HDR transfer tag.
void convert_cmyk_input(DecodedImage& image, const FloatSamples& cmyk_ink_01,
                        std::span<const uint8_t> icc, DecodeOptions options = {});
// Extract RGB -> Rec.2020 matrix (D50 PCS -> D65 Rec.2020 via Bradford) and luminance weights
// from a matrix/TRC ICC profile. Returns false if the profile lacks RGB colorant tags.
bool icc_rgb_to_rec2020_and_luma(std::span<const uint8_t> icc,
                                 std::array<double, 9>& out_matrix,
                                 std::array<double, 3>& out_luma_weights);
// Convert PQ/HLG image with an RGB ICC profile (including Adobe RGB, ProPhoto, custom primaries)
// to canonical Rec.2020/PQ RGB16.
bool convert_hdr_with_icc_to_rec2020_pq(DecodedImage& image, std::span<const uint8_t> icc,
                                        uint16_t transfer, const FloatSamples& floating_rgb = {});

}  // namespace hdrbridge::detail
