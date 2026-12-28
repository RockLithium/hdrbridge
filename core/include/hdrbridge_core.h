#pragma once
#include "input_color.h"

#include <atomic>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace hdrbridge {

enum class HdrTransfer : uint8_t {
  unknown = 0,
  pq_st2084,
  hlg_bt2100,
};

// Straight Rec.2020 linear RGB (cd/m²). Composite alpha after mapping.
std::array<double, 3> map_preview_rgb(const std::array<double, 3>& rgb,
                                      double reference, double target, double bias, double boost, bool fp32 = false);

struct SourceInfo {
  std::string interpretation;
  std::filesystem::path path;
  std::string format;
  // Inputs are non-HDR until a direct-HDR or gain-map representation has
  // been positively resolved from source signaling.
  std::string asset_kind = "non-HDR";
  bool gain_map_present = false;
  std::string gain_map_family;
  std::string gain_map_default_export_extension;
  uint32_t base_item_id = 0;
  uint32_t gain_map_item_id = 0;
  uint32_t tone_map_item_id = 0;
  uint32_t gain_map_width = 0;
  uint32_t gain_map_height = 0;
  uint32_t gain_map_channels = 0;
  double gain_map_scale_x = 0.0;
  double gain_map_scale_y = 0.0;
  double hdr_capacity_min = 0.0;
  double hdr_capacity_max = 0.0;
  uint32_t base_width = 0;
  uint32_t base_height = 0;
  uint32_t base_bit_depth = 0;
  uint32_t base_channels = 0;
  std::string base_codec;
  std::string base_color_space;
  std::string base_transfer;
  std::string reconstructed_color_space = "BT.2020";
  std::string reconstructed_transfer = "Linear HDR";
  std::string reconstructed_precision = "high precision";
  double base_hdr_headroom = 0.0;
  double alternate_hdr_headroom = 0.0;
  std::array<double, 3> gain_map_min{};
  std::array<double, 3> gain_map_max{};
  std::array<double, 3> gain_map_gamma{};
  std::array<double, 3> base_offset{};
  std::array<double, 3> alternate_offset{};
  bool gain_map_uses_base_color_space = true;
  std::string auxiliary_type;
  uint8_t original_orientation = 1;
  bool orientation_normalized = false;
  uint32_t width = 0;
  uint32_t height = 0;
  std::string container_brand;
  bool is_grid = false;
  uint32_t grid_columns = 0;
  uint32_t grid_rows = 0;
  uint32_t tile_width = 0;
  uint32_t tile_height = 0;
  std::string codec;
  std::string profile;
  // Description of how the source container signals color. This is kept
  // separate from the canonical working representation.
  std::string color_signal_kind = "CICP / NCLX";
  // Container-native and ICC signaling are retained independently. The
  // legacy primaries/transfer/matrix fields below are the resolved result.
  bool native_color_present = false;
  uint16_t native_primaries = 0;
  uint16_t native_transfer = 0;
  uint16_t native_matrix = 0;
  bool native_full_range = false;
  bool native_range_known = false;
  std::string native_color_description = "Absent / Unspecified";
  uint16_t icc_primaries = 0;
  uint16_t icc_transfer = 0;
  uint16_t icc_matrix = 0;
  bool icc_full_range = false;
  bool icc_cicp_present = false;
  std::string icc_description;
  std::string icc_version;
  std::string icc_transfer_interpretation = "Unknown";
  std::string resolved_signaling_source = "Unknown";
  bool color_signaling_conflict = false;
  std::string color_model;
  bool is_float = false;
  bool has_alpha = false;
  std::string signal_warning;
  std::string pixel_format;
  uint32_t bit_depth = 0;
  std::string chroma;
  uint16_t primaries = 0;
  uint16_t transfer = 0;
  HdrTransfer transfer_kind = HdrTransfer::unknown;
  uint16_t matrix = 0;
  bool full_range = false;
  bool range_known = false;
  bool exif_present = false;
  bool xmp_present = false;
  bool icc_present = false;
  // Values are "present", "absent", "unsupported", or "read-error".
  std::string exif_status = "unsupported";
  std::string xmp_status = "unsupported";
  std::string icc_status = "unsupported";
  std::string orientation_status = "unsupported";
};

struct ConversionOptions {
  DecodeOptions decode;
  std::string mode = "jxl-pq16";
  // Photo-frame output and typography. Empty captions select EXIF-derived text.
  int frame_style = 0;       // outer, inset, bar, overlay
  int frame_background = 0;  // blur, white, charcoal, light blur, dark blur
  bool frame_camera = true, frame_parameters = true;
  std::string frame_format = "jpeg";
  std::string frame_font_path;
  std::string frame_logo_path;
  std::string frame_caption1;
  std::string frame_caption2;
  bool lossless = true;
  float image_quality = 1.0f;
  int effort = 7;
  int avif_speed = 6;
  int base_quality = 95;
  int gainmap_quality = 95;
  int gainmap_scale = 1;
  bool multi_channel_gainmap = true;
  // Direct video/NLE outputs default to Rec.2020/PQ. "p3" is optional.
  std::string output_gamut = "rec2020";
  // JPEG XL and AVIF can additionally carry an ISO gain-map representation.
  std::string output_representation = "direct";
  // Direct HDR outputs default to PQ.
  std::string output_transfer = "pq";
  // PNG A/B validation keeps this true for preset A and disables it only for
  // the explicit cICP-only B artifact.
  bool embed_hdr_icc = true;
  // Optional PNG-only ICC identification/description override. The profile
  // primaries, PQ curves and pixel data remain unchanged.
  std::string png_icc_name_override;
  int png_compression_level = 4;
  int tiff_compression_level = 6;
  // Direct HDR TIFF defaults to Adobe Deflate without a horizontal predictor.
  // When false, the same single-strip RGB16 raster is written uncompressed.
  bool exr_float = false;
  bool exr_compressed = true;
  int exr_compression_level = 4;
  bool tiff_compressed = true;
  // Regression-only path used to prove that an input is classified from an
  // actual embedded ICC profile. It is deliberately not exposed by the GUI.
  bool diagnostic_icc_only = false;
  // Local interoperability experiments only; never surfaced in product UI.
  std::string diagnostic_icc_profile_path;
  std::string diagnostic_tiff_metadata_source;
  bool diagnostic_windows_compatible_icc = false;
  bool copy_exif = true;
  bool copy_xmp = true;
  bool overwrite = false;
  // Gain-map inspection/export only: original, png, tiff, or jpeg.
  std::string gainmap_export_format = "original";
  bool photo_frame = false;
  // mode: "identity" | "nits" | "mult"
  std::string luma_mode = "identity";
  double luma_target_nits = 1000.0;
  double luma_multiplier = 1.0;
  double luma_midtone_follow = 0.50;
  double luma_color_boost = 0.0;
};

struct TimingDiagnostics {
  double inspect_ms = 0.0;
  double decode_ms = 0.0;
  double base_decode_ms = 0.0;
  double gain_map_decode_ms = 0.0;
  double gain_map_upsample_ms = 0.0;
  double gain_apply_ms = 0.0;
  double gain_map_color_conversion_ms = 0.0;
  double orientation_ms = 0.0;
  double color_conversion_ms = 0.0;
  double gain_map_ms = 0.0;
  double encode_ms = 0.0;
  double verification_ms = 0.0;
  double total_ms = 0.0;
  bool canonical_cache_hit = false;
};

struct Verification {
  bool passed = false;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t bit_depth = 0;
  std::string pixel_format;
  std::string color_encoding;
  bool exact_roundtrip = false;
  bool finite = true;
  bool range_measured = false;
  double min_value = 0.0;
  double max_value = 0.0;
  bool hdr_stats_measured = false;
  bool transfer_measured = false;
  bool channel_difference_measured = false;
  std::string reconstruction_space;
  double max_channel_nits = 0.0;
  double max_luminance_nits = 0.0;
  double percentile_99_9_nits = 0.0;
  double percentile_99_99_nits = 0.0;
  double chosen_target_peak_nits = 0.0;
  double above_capacity_fraction = 0.0;
  double reconstruction_rmse = 0.0;
  double reconstruction_max_abs_error = 0.0;
  double transfer_conversion_rmse = 0.0;
  double transfer_conversion_max_abs_error = 0.0;
  double source_to_canonical_rmse = 0.0;
  double source_to_canonical_max_abs_error = 0.0;
  double hdr_capacity_max = 0.0;
  uint32_t gain_map_width = 0;
  uint32_t gain_map_height = 0;
  uint32_t gain_map_channels = 0;
  double gain_map_channel_difference_max = 0.0;
  std::string peak_choice_reason;
  bool input_gain_map_formula_checked = false;
  double input_gain_map_formula_max_error = 0.0;
  std::vector<std::string> checks;
};

struct ConversionResult {
  bool success = false;
  std::filesystem::path output_path;
  uint64_t output_bytes = 0;
  std::string mode;
  std::string sha256;
  Verification verification;
  TimingDiagnostics timings;
};

// Preview payload produced from the same canonical HDR master used by output
// encoders. rgba_fp16 is linear scRGB (1.0 = 80 cd/m²), packed RGBA half-floats.
struct PreviewImage {
  bool linear_fp32 = false;
  SourceInfo info;
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint16_t> rgba_fp16;
  // FP32 uses linear Rec.2020 at 128 nit per unit to leave headroom for filter sums.
  std::vector<float> rgba_fp32;
  double peak_p9995_nits = 0.0;
  double reference_nits = 0.0;  // SDR white, HDR percentile, or sparse-highlight maximum
  bool is_sdr = false;
  std::string frame_caption1;
  std::string frame_caption2;
  bool frame_has_logo = false;
  std::vector<uint8_t> exif;
  std::vector<uint8_t> xmp;
  TimingDiagnostics timings;
};

struct PreviewFrameOverlay {
  uint32_t width = 0;
  uint32_t height = 0;
  float ox_norm = 0.0f;
  float oy_norm = 0.0f;
  float w_norm = 1.0f;
  float h_norm = 1.0f;
  float radius_norm = 0.0f;
  float shadow_sigma_norm = 0.0f;
  std::vector<uint8_t> text_alpha;  // RG8: caption coverage, photo darkening
};

using ProgressCallback = std::function<void(int, const std::string&)>;

SourceInfo inspect(const std::filesystem::path& path, DecodeOptions options = {});
// Release the cached raster and prevent an in-flight decode from refilling it.
void clear_input_cache();
// Invalidate this source only, including any in-flight cache fill.
void discard_cached_input(const std::filesystem::path& path);
ConversionResult convert(const std::filesystem::path& input,
                         const std::filesystem::path& output,
                         const ConversionOptions& options,
                         ProgressCallback progress = {},
                         std::atomic_bool* cancel = nullptr);
PreviewImage decode_preview(const std::filesystem::path& input,
                            uint32_t max_dimension = 1920,
                            ProgressCallback progress = {},
                            std::atomic_bool* cancel = nullptr,
                            DecodeOptions decode = {});
PreviewFrameOverlay render_preview_frame_overlay(
    uint32_t src_w, uint32_t src_h,
    const std::vector<uint8_t>& exif,
    const std::vector<uint8_t>& xmp,
    const std::string& font_path,
    const std::string& logo_dir,
    uint32_t max_edge = 1024, const ConversionOptions& options = {});
struct VerificationRequirements {
  std::string representation;
  int gainmap_scale = 0;
  enum class PngIcc { automatic, required, absent } png_icc = PngIcc::automatic;
};

Verification verify(const std::filesystem::path& output,
                    const std::string& mode,
                    const VerificationRequirements& requirements = {});
std::string to_json(const SourceInfo& info);
std::string to_json(const Verification& verification);
std::string to_json(const ConversionResult& result);

}  // namespace hdrbridge
