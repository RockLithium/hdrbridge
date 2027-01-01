#include "infrastructure/pixel_workers.h"
#include "finite_float.h"
#include "codecs/gainmap/heif.h"
#include "codecs/gainmap/bmff_items.h"
#include "codecs/gainmap/icc_description.h"
#include "codecs/gainmap/iso_metadata.h"
#include "codecs/gainmap/decode_support.h"
#include "codecs/gainmap/extract_support.h"
#include "codecs/gainmap/reconstruction_math.h"
#include "color/pq.h"
#include "codecs/jpeg_probe.h"
#include "color/icc_rgb_primaries.h"
#include "color/signaling.h"
#include "image/orientation.h"
#include "codecs/heif_geometry.h"
#include <libheif/heif_items.h>
#include <libheif/heif_properties.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <thread>

namespace hdrbridge::gainmap {

using namespace detail;

namespace {

struct GainMapAsset {
  SourceInfo info;
  hdrbridge::detail::Aperture crop{};
  uint32_t storage_width = 0;
  uint32_t storage_height = 0;
  uint32_t map_storage_width = 0;
  uint32_t map_storage_height = 0;
  uint16_t base_primaries = 12;
  uint16_t base_transfer = 13;
  uint16_t application_primaries = 12;
  std::vector<uint16_t> base_rgb16;
  std::vector<uint16_t> gain_map_rgb16;
  std::vector<uint8_t> base_icc;
  std::vector<uint8_t> exif;
  std::vector<uint8_t> xmp;
  double container_parse_ms = 0.0;
  double base_decode_ms = 0.0;
  double gain_map_decode_ms = 0.0;
  double reference_white_nits = 203.0;
};

struct OppoJxrsInfo {
  size_t gainmap_offset = 0;
  size_t gainmap_length = 0;
  uint32_t gainmap_width = 0;
  uint32_t gainmap_height = 0;
  uint32_t gainmap_bit_depth = 8;
  uint32_t gainmap_channels = 0;
  IsoGainMapMetadata metadata;
};

struct ResolvedHeifBaseColor {
  uint16_t primaries = 0;
  uint16_t transfer = 0;
  uint16_t matrix = 0;
  bool full_range = false;
  bool range_known = false;
  bool native_present = false;
  uint16_t native_primaries = 0;
  uint16_t native_transfer = 0;
  uint16_t native_matrix = 0;
  bool native_full_range = false;
  bool native_range_known = false;
  std::string description = "Unspecified";
  std::string transfer_name = "Unspecified";
  std::string signal_kind = "Absent / Unspecified";
  bool icc_present = false;
  std::vector<uint8_t> icc;
  std::string error;
};

uint16_t read_be16_at(const uint8_t* data) {
  return static_cast<uint16_t>((static_cast<uint16_t>(data[0]) << 8) | data[1]);
}

uint32_t read_be32_at(const uint8_t* data) {
  return (static_cast<uint32_t>(data[0]) << 24) |
         (static_cast<uint32_t>(data[1]) << 16) |
         (static_cast<uint32_t>(data[2]) << 8) |
         static_cast<uint32_t>(data[3]);
}

uint64_t read_be64_at(const uint8_t* data) {
  return (static_cast<uint64_t>(read_be32_at(data)) << 32) |
         static_cast<uint64_t>(read_be32_at(data + 4));
}

uint32_t read_le32_at(const uint8_t* data) {
  return static_cast<uint32_t>(data[0]) |
         (static_cast<uint32_t>(data[1]) << 8) |
         (static_cast<uint32_t>(data[2]) << 16) |
         (static_cast<uint32_t>(data[3]) << 24);
}

float read_le_f32_at(const uint8_t* data) {
  const uint32_t bits = read_le32_at(data);
  float value = 0.0f;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

bool contains_ascii(const std::vector<uint8_t>& bytes, const char* text) {
  const size_t length = std::strlen(text);
  return length > 0 && std::search(bytes.begin(), bytes.end(), text, text + length) != bytes.end();
}

std::vector<uint8_t> item_data(const heif_context* context, heif_item_id item) {
  uint8_t* raw = nullptr;
  size_t size = 0;
  require_heif(heif_item_get_item_data(context, item, nullptr, &raw, &size),
               "read HEIF metadata item");
  std::vector<uint8_t> result;
  if (raw && size) result.assign(raw, raw + size);
  heif_release_item_data(context, &raw);
  return result;
}

std::string read_auxiliary_type(const heif_image_handle* handle) {
  const char* type = nullptr;
  if (heif_image_handle_get_auxiliary_type(handle, &type).code != heif_error_Ok || !type) {
    return {};
  }
  std::string result(type);
  heif_image_handle_release_auxiliary_type(handle, &type);
  return result;
}

IsoGainMapMetadata parse_heif_tmap_metadata(const std::vector<uint8_t>& raw_metadata) {
  // ISO 21496-1 HEIF tmap item payloads normally start with a 1-byte uint8
  // version (= 0) before GainMapMetadata. Some writers (e.g. Hasselblad X2D II)
  // omit that leading byte and start directly with minimum_version (= 0).
  if (raw_metadata.size() >= 2 && raw_metadata[0] == 0) {
    try {
      return parse_iso_gain_map_metadata(
          raw_metadata.data() + 1, raw_metadata.size() - 1);
    } catch (const std::exception&) {
      // Fall through to check a versionless GainMapMetadata payload.
    }
  }
  if (!raw_metadata.empty()) {
    return parse_iso_gain_map_metadata(raw_metadata.data(), raw_metadata.size());
  }
  throw std::runtime_error("HEIC tmap item-data is empty");
}

std::string primaries_name(uint16_t primaries) {
  switch (primaries) {
    case 1: return "BT.709 / sRGB primaries";
    case 9: return "BT.2020";
    case 12: return "Display P3";
    default: return "Display P3";
  }
}

uint16_t identify_icc_primaries(const void* icc_data, size_t icc_size,
                                std::string* out_description = nullptr) {
  CmsProfilePtr profile(cmsOpenProfileFromMem(
      icc_data, static_cast<cmsUInt32Number>(icc_size)));
  if (!profile) return 0;
  const std::string description = profile_description(profile.get());
  if (out_description) *out_description = description;
  if (uint16_t detected = hdrbridge::icc::identify_rgb_primaries(profile.get())) {
    return detected;
  }
  if (description.find("P3") != std::string::npos) return 12;
  if (description.find("2020") != std::string::npos ||
      description.find("2100") != std::string::npos) return 9;
  if (description.find("sRGB") != std::string::npos ||
      description.find("709") != std::string::npos) return 1;
  return 0;
}

void read_optional_nclx_signal(const heif_image_handle* primary, ResolvedHeifBaseColor& color) {
  heif_color_profile_nclx* raw_nclx = nullptr;
  if (heif_image_handle_get_nclx_color_profile(primary, &raw_nclx).code != heif_error_Ok ||
      !raw_nclx) {
    return;
  }
  struct NclxGuard {
    heif_color_profile_nclx* value;
    ~NclxGuard() { if (value) heif_nclx_color_profile_free(value); }
  } nclx{raw_nclx};
  color.native_present = true;
  color.native_primaries = static_cast<uint16_t>(raw_nclx->color_primaries);
  color.native_transfer = static_cast<uint16_t>(raw_nclx->transfer_characteristics);
  color.native_matrix = static_cast<uint16_t>(raw_nclx->matrix_coefficients);
  color.native_full_range = raw_nclx->full_range_flag != 0;
  color.native_range_known = true;
}

ResolvedHeifBaseColor read_heif_base_color_optional(const heif_image_handle* primary) {
  ResolvedHeifBaseColor color;
  read_optional_nclx_signal(primary, color);
  const size_t icc_size = heif_image_handle_get_raw_color_profile_size(primary);
  if (icc_size > 0) {
    color.icc.resize(icc_size);
    if (heif_image_handle_get_raw_color_profile(primary, color.icc.data()).code != heif_error_Ok) {
      color.error = "read HEIC SDR base ICC profile";
      return color;
    }
    color.icc_present = true;
    if (is_adaptive_hdr_icc(color.icc.data(), color.icc.size())) {
      color.description = "Adaptive HDR ICC";
      color.error = "HEIC base resolved to an Adaptive HDR ICC instead of the SDR base ICC";
      return color;
    }
    CmsProfilePtr profile(cmsOpenProfileFromMem(
        color.icc.data(), static_cast<cmsUInt32Number>(color.icc.size())));
    if (!profile) {
      color.description = "Unreadable ICC";
      color.error = "cannot parse HEIC SDR base ICC profile";
      return color;
    }
    color.description = profile_description(profile.get());
    color.primaries = identify_icc_primaries(color.icc.data(), color.icc.size());
    if (color.primaries == 0) {
      color.error = "HEIC SDR base ICC primaries are unsupported: " + color.description;
      return color;
    }
    const std::array<cmsToneCurve*, 3> curves{
        static_cast<cmsToneCurve*>(cmsReadTag(profile.get(), cmsSigRedTRCTag)),
        static_cast<cmsToneCurve*>(cmsReadTag(profile.get(), cmsSigGreenTRCTag)),
        static_cast<cmsToneCurve*>(cmsReadTag(profile.get(), cmsSigBlueTRCTag))};
    if (const auto* cicp = static_cast<const cmsVideoSignalType*>(
            cmsReadTag(profile.get(), cmsSigcicpTag))) {
      if (cicp->TransferCharacteristics == 16 || cicp->TransferCharacteristics == 18) {
        color.transfer = cicp->TransferCharacteristics;
        color.transfer_name = color.transfer == 16 ? "PQ / ST 2084" : "HLG / BT.2100";
        color.error = "HEIC base ICC has non-SDR transfer characteristics: " +
            std::to_string(color.transfer);
        return color;
      }
      if (cicp->TransferCharacteristics == 8) {
        color.transfer = 8;
        color.transfer_name = "Linear";
        const bool primaries_match =
            cicp->ColourPrimaries == 0 || cicp->ColourPrimaries == 2 ||
            cicp->ColourPrimaries == color.primaries;
        auto is_linear_trc = [](const cmsToneCurve* curve) -> bool {
          if (!curve) return false;
          for (float sample : {0.0f, 0.05f, 0.25f, 0.5f, 0.75f, 0.9f, 1.0f}) {
            if (std::abs(static_cast<double>(cmsEvalToneCurveFloat(curve, sample)) - sample) >
                0.002) {
              return false;
            }
          }
          return true;
        };
        if (!primaries_match || !is_linear_trc(curves[0]) || !is_linear_trc(curves[1]) ||
            !is_linear_trc(curves[2])) {
          color.error =
              "HEIC base ICC CICP linear transfer conflicts with profile colorimetry or TRC";
          return color;
        }
        color.full_range = true;
        color.range_known = true;
        color.signal_kind = "HEIF ICC / tmap metadata";
        return color;
      }
    }
    if (!curves[0] || !curves[1] || !curves[2]) {
      color.transfer = 0;
      color.transfer_name = "Unspecified";
      color.signal_kind = "HEIF ICC / tmap metadata";
      color.error = "HEIC SDR base ICC has no RGB transfer curves";
      return color;
    }
    const uint16_t sdr_trc = hdrbridge::icc::identify_sdr_transfer(profile.get());
    color.transfer = sdr_trc;
    color.full_range = true;
    color.range_known = true;
    color.transfer_name = color.transfer == 13 ? "sRGB" :
                          color.transfer == 14 ? "BT.2020 SDR" :
                          color.transfer == 1 ? "BT.709" :
                          "ICC RGB transfer curve";
    color.signal_kind = "HEIF ICC / tmap metadata";
    return color;
  }

  if (color.native_present) {
    const uint16_t cp = color.native_primaries;
    const uint16_t tc = color.native_transfer;
    const bool supported_sdr_transfer =
        tc == 1u || tc == 6u || tc == 13u || tc == 14u || tc == 15u;
    color.primaries = cp;
    color.transfer = tc;
    color.matrix = color.native_matrix;
    color.full_range = color.native_full_range;
    color.range_known = color.native_range_known;
    color.transfer_name = tc == 13u ? "sRGB" :
                          tc == 16u ? "PQ / ST 2084" :
                          tc == 18u ? "HLG / BT.2100" :
                          tc == 8u ? "Linear" :
                          supported_sdr_transfer ? "BT.709 / SDR" :
                          "Unsupported (" + std::to_string(tc) + ")";
    color.signal_kind = "HEIF NCLX / tmap metadata";
    const bool supported_primaries = cp == 1u || cp == 9u || cp == 12u;
    color.description = supported_primaries
        ? primaries_name(cp)
        : "Unsupported NCLX primaries (" + std::to_string(cp) + ")";
    if (!supported_primaries) {
      color.error = "HEIC SDR base color profile primaries are unsupported: " + std::to_string(cp);
    } else if (!supported_sdr_transfer) {
      color.error = "HEIC SDR base transfer characteristics are unsupported: " + std::to_string(tc);
    }
    return color;
  }

  color.description = "Unspecified";
  color.transfer_name = "Unspecified";
  color.signal_kind = "Absent / Unspecified";
  color.error = "HEIC SDR base color profile is missing";
  return color;
}

void validate_heif_hdr_base_color(const ResolvedHeifBaseColor& color) {
  if (!color.error.empty()) {
    throw std::runtime_error(color.error);
  }
}

struct HeifColrBox {
  uint16_t nclx_primaries = 0;
  std::vector<uint8_t> icc;
};

template <typename Callback>
void iterate_bmff_boxes(const uint8_t* data, size_t start, size_t end, Callback&& on_box) {
  size_t pos = start;
  while (pos + 8u <= end) {
    const uint32_t size32 = read_be32_at(data + pos);
    const uint8_t* type = data + pos + 4u;
    size_t hdr = 8u;
    size_t box_end = end;
    if (size32 == 1u) {
      if (pos + 16u > end) break;
      const uint64_t size64 = read_be64_at(data + pos + 8u);
      hdr = 16u;
      if (size64 < hdr || size64 > static_cast<uint64_t>(end - pos)) break;
      box_end = pos + static_cast<size_t>(size64);
    } else if (size32 != 0u) {
      if (size32 < hdr || size32 > end - pos) break;
      box_end = pos + size32;
    }
    on_box(type, pos + hdr, box_end);
    if (box_end <= pos) break;
    pos = box_end;
  }
}

template <typename Callback>
void iterate_heif_item_properties(const std::vector<uint8_t>& bytes,
                                  heif_item_id target_item,
                                  Callback&& on_property) {
  if (target_item == 0u) return;
  struct RawBoxSlice {
    std::array<uint8_t, 4> type{};
    size_t payload_start = 0;
    size_t payload_end = 0;
  };
  iterate_bmff_boxes(bytes.data(), 0u, bytes.size(),
      [&](const uint8_t* type, size_t meta_hdr, size_t meta_end) {
        if (std::memcmp(type, "meta", 4u) != 0 || meta_hdr + 4u > meta_end) return;
        iterate_bmff_boxes(bytes.data(), meta_hdr + 4u, meta_end,
            [&](const uint8_t* mtype, size_t iprp_hdr, size_t iprp_end) {
              if (std::memcmp(mtype, "iprp", 4u) != 0) return;
              std::vector<RawBoxSlice> ipco_props;
              iterate_bmff_boxes(bytes.data(), iprp_hdr, iprp_end,
                  [&](const uint8_t* ptype, size_t ipco_hdr, size_t ipco_end) {
                    if (std::memcmp(ptype, "ipco", 4u) != 0) return;
                    iterate_bmff_boxes(bytes.data(), ipco_hdr, ipco_end,
                        [&](const uint8_t* ctype, size_t prop_hdr, size_t prop_end) {
                          RawBoxSlice slice;
                          std::memcpy(slice.type.data(), ctype, 4u);
                          slice.payload_start = prop_hdr;
                          slice.payload_end = prop_end;
                          ipco_props.push_back(slice);
                        });
                  });
              if (ipco_props.empty()) return;
              iterate_bmff_boxes(bytes.data(), iprp_hdr, iprp_end,
                  [&](const uint8_t* ptype, size_t ipma_hdr, size_t ipma_end) {
                    if (std::memcmp(ptype, "ipma", 4u) != 0 || ipma_hdr + 8u > ipma_end) return;
                    const uint8_t version = bytes[ipma_hdr];
                    const uint32_t flags = (static_cast<uint32_t>(bytes[ipma_hdr + 1u]) << 16u) |
                                           (static_cast<uint32_t>(bytes[ipma_hdr + 2u]) << 8u) |
                                           static_cast<uint32_t>(bytes[ipma_hdr + 3u]);
                    const uint32_t entry_count = read_be32_at(bytes.data() + ipma_hdr + 4u);
                    size_t cursor = ipma_hdr + 8u;
                    for (uint32_t e = 0; e < entry_count; ++e) {
                      const size_t id_bytes = version >= 1u ? 4u : 2u;
                      if (cursor + id_bytes + 1u > ipma_end) return;
                      const uint32_t iid = version >= 1u
                          ? read_be32_at(bytes.data() + cursor)
                          : read_be16_at(bytes.data() + cursor);
                      cursor += id_bytes;
                      const uint8_t assoc_count = bytes[cursor++];
                      const size_t prop_bytes = (flags & 1u) ? 2u : 1u;
                      if (cursor + static_cast<size_t>(assoc_count) * prop_bytes > ipma_end) return;
                      if (iid == target_item) {
                        for (uint8_t a = 0; a < assoc_count; ++a) {
                          const uint16_t prop_idx = (flags & 1u)
                              ? static_cast<uint16_t>(read_be16_at(bytes.data() + cursor) & 0x7FFFu)
                              : static_cast<uint16_t>(bytes[cursor] & 0x7Fu);
                          cursor += prop_bytes;
                          if (prop_idx == 0u || prop_idx > ipco_props.size()) continue;
                          const auto& prop = ipco_props[prop_idx - 1u];
                          on_property(prop.type.data(),
                                      bytes.data() + prop.payload_start,
                                      prop.payload_end - prop.payload_start);
                        }
                      } else {
                        cursor += static_cast<size_t>(assoc_count) * prop_bytes;
                      }
                    }
                  });
            });
      });
}

std::vector<HeifColrBox> read_heif_item_colr_boxes(const std::vector<uint8_t>& bytes,
                                                   heif_item_id target_item) {
  std::vector<HeifColrBox> result;
  iterate_heif_item_properties(bytes, target_item,
      [&](const uint8_t* type, const uint8_t* payload, size_t size) {
        if (std::memcmp(type, "colr", 4u) != 0 || size < 4u) return;
        HeifColrBox parsed;
        if ((std::memcmp(payload, "rICC", 4u) == 0 ||
             std::memcmp(payload, "prof", 4u) == 0) &&
            size > 4u) {
          parsed.icc.assign(payload + 4u, payload + size);
          result.push_back(std::move(parsed));
        } else if (std::memcmp(payload, "nclx", 4u) == 0 && size >= 10u) {
          parsed.nclx_primaries = read_be16_at(payload + 4u);
          result.push_back(std::move(parsed));
        }
      });
  return result;
}

std::optional<uint8_t> read_heif_item_pixi_channels(const std::vector<uint8_t>& bytes,
                                                    heif_item_id target_item) {
  std::optional<uint8_t> channels;
  iterate_heif_item_properties(bytes, target_item,
      [&](const uint8_t* type, const uint8_t* payload, size_t size) {
        if (channels || std::memcmp(type, "pixi", 4u) != 0 || size < 5u) return;
        const uint8_t num_channels = payload[4];
        if (num_channels > 0u && size >= 5u + num_channels) {
          channels = num_channels;
        }
      });
  return channels;
}

std::optional<OppoJxrsInfo> parse_oppo_jxrs_heic(const std::vector<uint8_t>& bytes) {
  if (bytes.size() < 16u ||
      std::memcmp(bytes.data() + bytes.size() - 8u, "jxrs", 4u) != 0) {
    return std::nullopt;
  }
  const uint32_t tail_len = read_le32_at(bytes.data() + bytes.size() - 4u);
  if (tail_len <= 8u || tail_len > bytes.size()) return std::nullopt;
  const size_t json_start = bytes.size() - tail_len;
  size_t json_end = bytes.size() - 8u;
  while (json_end > json_start && bytes[json_end - 1u] == 0u) --json_end;
  if (json_end <= json_start) return std::nullopt;

  const auto index = nlohmann::json::parse(
      bytes.data() + json_start, bytes.data() + json_end, nullptr, false);
  if (index.is_discarded() || !index.is_array()) return std::nullopt;

  size_t info_offset = 0;
  size_t info_length = 0;
  bool has_info = false;
  size_t data_offset = 0;
  size_t data_length = 0;
  bool has_data = false;

  for (const auto& entry : index) {
    if (!entry.is_object() ||
        !entry.contains("name") || !entry["name"].is_string() ||
        !entry.contains("offset") || !entry["offset"].is_number_unsigned() ||
        !entry.contains("length") || !entry["length"].is_number_unsigned() ||
        !entry.contains("version") || !entry["version"].is_number_unsigned() ||
        entry["version"].get<uint64_t>() != 1u) {
      return std::nullopt;
    }
    const uint64_t offset = entry["offset"].get<uint64_t>();
    const uint64_t length = entry["length"].get<uint64_t>();
    if (offset > json_start || length > offset) return std::nullopt;
    const size_t abs_start = json_start - static_cast<size_t>(offset);
    const size_t abs_length = static_cast<size_t>(length);
    const std::string& name = entry["name"].get_ref<const std::string&>();
    if (name == "local.uhdr.gainmap.info") {
      info_offset = abs_start;
      info_length = abs_length;
      has_info = true;
    } else if (name == "local.uhdr.gainmap.data") {
      data_offset = abs_start;
      data_length = abs_length;
      has_data = true;
    }
  }
  if (!has_info || info_length != 80u || !has_data || data_length < 4u) {
    return std::nullopt;
  }

  OppoJxrsInfo result;
  result.gainmap_offset = data_offset;
  result.gainmap_length = data_length;
  try {
    const auto gm_probe = jpeg::inspect(bytes.data() + data_offset, data_length);
    if (!gm_probe.width || !gm_probe.height ||
        (gm_probe.channels != 1u && gm_probe.channels != 3u)) {
      return std::nullopt;
    }
    result.gainmap_width = gm_probe.width;
    result.gainmap_height = gm_probe.height;
    result.gainmap_bit_depth = gm_probe.bit_depth ? gm_probe.bit_depth : 8u;
    result.gainmap_channels = gm_probe.channels;
  } catch (...) {
    return std::nullopt;
  }

  std::array<float, 20> vals{};
  for (size_t i = 0; i < vals.size(); ++i) {
    vals[i] = read_le_f32_at(bytes.data() + info_offset + i * 4u);
    if (!std::isfinite(vals[i])) return std::nullopt;
  }
  for (size_t c = 0; c < 3u; ++c) {
    if (vals[1u + c] <= 0.0f || vals[4u + c] <= 0.0f ||
        vals[4u + c] < vals[1u + c] || vals[7u + c] <= 0.0f ||
        vals[10u + c] < 0.0f || vals[13u + c] < 0.0f) {
      return std::nullopt;
    }
  }
  if (vals[16] <= 0.0f || vals[17] <= vals[16]) return std::nullopt;

  result.metadata.use_base_color_space = true;
  for (size_t c = 0; c < 3u; ++c) {
    result.metadata.minimum[c] = std::log2(static_cast<double>(vals[1u + c]));
    result.metadata.maximum[c] = std::log2(static_cast<double>(vals[4u + c]));
    result.metadata.gamma[c] = static_cast<double>(vals[7u + c]);
    result.metadata.base_offset[c] = static_cast<double>(vals[10u + c]);
    result.metadata.alternate_offset[c] = static_cast<double>(vals[13u + c]);
  }
  result.metadata.base_hdr_headroom = std::log2(static_cast<double>(vals[16]));
  result.metadata.alternate_hdr_headroom = std::log2(static_cast<double>(vals[17]));
  result.metadata.multichannel =
      result.metadata.minimum[0] != result.metadata.minimum[1] ||
      result.metadata.minimum[0] != result.metadata.minimum[2] ||
      result.metadata.maximum[0] != result.metadata.maximum[1] ||
      result.metadata.maximum[0] != result.metadata.maximum[2] ||
      result.metadata.gamma[0] != result.metadata.gamma[1] ||
      result.metadata.gamma[0] != result.metadata.gamma[2] ||
      result.metadata.base_offset[0] != result.metadata.base_offset[1] ||
      result.metadata.base_offset[0] != result.metadata.base_offset[2] ||
      result.metadata.alternate_offset[0] != result.metadata.alternate_offset[1] ||
      result.metadata.alternate_offset[0] != result.metadata.alternate_offset[2];
  return result;
}

uint16_t resolve_tmap_application_primaries(const std::vector<uint8_t>& bytes,
                                            heif_item_id tone_map_item,
                                            const IsoGainMapMetadata& metadata,
                                            uint16_t base_primaries) {
  if (metadata.use_base_color_space) return base_primaries;
  if (tone_map_item == 0u) {
    throw std::runtime_error("HEIC tmap item is missing for alternate color space");
  }
  const auto colr_boxes = read_heif_item_colr_boxes(bytes, tone_map_item);
  std::optional<std::string> unsupported_reason;
  for (const auto& box : colr_boxes) {
    if (!box.icc.empty()) {
      if (is_adaptive_hdr_icc(box.icc.data(), box.icc.size())) continue;
      std::string desc;
      if (const uint16_t cp = identify_icc_primaries(box.icc.data(), box.icc.size(), &desc)) {
        return cp;
      }
      unsupported_reason = "HEIC tmap ICC primaries are unsupported" +
          (desc.empty() ? std::string{} : ": " + desc);
    }
  }
  for (const auto& box : colr_boxes) {
    if (box.nclx_primaries == 1u || box.nclx_primaries == 9u || box.nclx_primaries == 12u) {
      return box.nclx_primaries;
    }
    if (box.nclx_primaries != 0u) {
      unsupported_reason = "HEIC tmap NCLX primaries are unsupported: " +
          std::to_string(box.nclx_primaries);
    }
  }
  throw std::runtime_error(unsupported_reason.value_or(
      "HEIC tmap alternate color profile is missing when useBaseColorSpace=false"));
}

std::optional<double> resolve_heif_reference_white_nits(
    const std::vector<uint8_t>& bytes,
    const ItemGraph& graph,
    const ResolvedHeifBaseColor& base_color) {
  std::optional<double> found;
  const auto check_icc = [&](const std::vector<uint8_t>& icc) {
    if (icc.empty()) return;
    if (const auto nits = adaptive_hdr_icc_reference_white_nits(
            icc.data(), icc.size(), /*allow_lumi=*/true)) {
      if (found && std::abs(*found - *nits) > 1e-6) {
        throw std::runtime_error(
            "Adaptive HDR ICC contains conflicting reference-white luminance tags");
      }
      found = *nits;
    }
  };
  for (const auto& box : read_heif_item_colr_boxes(bytes, graph.tone_map)) {
    check_icc(box.icc);
  }
  check_icc(base_color.icc);
  for (const auto& box : read_heif_item_colr_boxes(bytes, graph.gain)) {
    check_icc(box.icc);
  }
  return found;
}

std::array<double, 3> convert_gainmap_base_primaries(const std::array<double, 3>& rgb,
                                                     uint16_t from_primaries,
                                                     uint16_t to_primaries) {
  if (from_primaries == to_primaries) return rgb;
  const auto rec2020 = rec2020_from_gainmap_base(rgb, from_primaries);
  if (to_primaries == 12) {
    return hdrbridge::detail::apply_gamut_matrix(
        hdrbridge::detail::kRec2020ToP3, rec2020[0], rec2020[1], rec2020[2]);
  }
  if (to_primaries == 1) {
    return hdrbridge::detail::apply_gamut_matrix(
        hdrbridge::detail::kRec2020ToRec709, rec2020[0], rec2020[1], rec2020[2]);
  }
  return rec2020;
}

double inverse_bt709_sdr(double value) {
  constexpr double alpha = 1.09929682680944;
  constexpr double beta = 0.018053968510807;
  return value < 4.5 * beta ? value / 4.5
                            : std::pow((value + alpha - 1.0) / alpha, 1.0 / 0.45);
}

std::array<std::vector<double>, 3> build_base_inverse_trc(const ResolvedHeifBaseColor& color) {
  std::array<std::vector<double>, 3> inverse_trc;
  if (!color.icc.empty()) {
    CmsProfilePtr profile(cmsOpenProfileFromMem(
        color.icc.data(), static_cast<cmsUInt32Number>(color.icc.size())));
    if (!profile) throw std::runtime_error("cannot parse HEIC SDR base ICC profile");
    std::array<cmsToneCurve*, 3> curves{
        static_cast<cmsToneCurve*>(cmsReadTag(profile.get(), cmsSigRedTRCTag)),
        static_cast<cmsToneCurve*>(cmsReadTag(profile.get(), cmsSigGreenTRCTag)),
        static_cast<cmsToneCurve*>(cmsReadTag(profile.get(), cmsSigBlueTRCTag))};
    if (!curves[0] || !curves[1] || !curves[2]) {
      throw std::runtime_error("HEIC SDR base ICC has no RGB transfer curves");
    }
    for (size_t channel = 0; channel < 3; ++channel) {
      inverse_trc[channel].resize(65536u);
      for (size_t code = 0; code < 65536u; ++code) {
        inverse_trc[channel][code] = cmsEvalToneCurveFloat(
            curves[channel], static_cast<float>(code / 65535.0));
      }
    }
    return inverse_trc;
  }
  const bool bt709 = color.transfer == 1 || color.transfer == 6 ||
                     color.transfer == 14 || color.transfer == 15;
  inverse_trc[0].resize(65536u);
  for (size_t code = 0; code < 65536u; ++code) {
    const double v = code / 65535.0;
    inverse_trc[0][code] = color.transfer == 8 ? v :
                           (bt709 ? inverse_bt709_sdr(v) : inverse_srgb(v));
  }
  inverse_trc[1] = inverse_trc[0];
  inverse_trc[2] = inverse_trc[0];
  return inverse_trc;
}

void load_heif_gainmap_metadata(const heif_context* context,
                                const heif_image_handle* primary,
                                std::vector<uint8_t>& exif,
                                std::vector<uint8_t>& xmp) {
  const int metadata_count = heif_image_handle_get_number_of_metadata_blocks(primary, nullptr);
  std::vector<heif_item_id> metadata_ids(static_cast<size_t>(std::max(metadata_count, 0)));
  const int got = metadata_ids.empty() ? 0 : heif_image_handle_get_list_of_metadata_block_IDs(
      primary, nullptr, metadata_ids.data(), metadata_count);
  for (int index = 0; index < got; ++index) {
    const heif_item_id id = metadata_ids[static_cast<size_t>(index)];
    const char* type = heif_image_handle_get_metadata_type(primary, id);
    const char* content = heif_image_handle_get_metadata_content_type(primary, id);
    const bool is_exif = type && std::strcmp(type, "Exif") == 0;
    const bool is_xmp = type && std::strcmp(type, "mime") == 0 && content &&
                        (std::strstr(content, "rdf") || std::strstr(content, "xml"));
    auto* target = is_exif ? &exif : is_xmp ? &xmp : nullptr;
    if (!target || !target->empty()) continue;
    target->resize(heif_image_handle_get_metadata_size(primary, id));
    if (!target->empty()) {
      require_heif(heif_image_handle_get_metadata(primary, id, target->data()),
                   "read HEIF metadata");
    }
  }
  // Apple attaches HDR gain-map XMP to the auxiliary item instead of the
  // primary image. Preserve it by scanning only MIME metadata items.
  const int item_count = heif_context_get_number_of_items(context);
  std::vector<heif_item_id> ids(static_cast<size_t>(std::max(item_count, 0)));
  const int item_got = ids.empty() ? 0 : heif_context_get_list_of_item_IDs(
      context, ids.data(), static_cast<int>(ids.size()));
  for (int index = 0; index < item_got && xmp.empty(); ++index) {
    const heif_item_id id = ids[static_cast<size_t>(index)];
    if (heif_item_get_item_type(context, id) != heif_item_type_mime) continue;
    const char* content = heif_item_get_mime_item_content_type(context, id);
    if (!content || (!std::strstr(content, "rdf") && !std::strstr(content, "xml"))) continue;
    auto candidate = item_data(context, id);
    if (contains_ascii(candidate, "HDRGainMapVersion") ||
        contains_ascii(candidate, kAppleHdrGainMapUrn)) {
      xmp = std::move(candidate);
    }
  }
}

void populate_heif_gainmap_info(SourceInfo& info,
                                const std::filesystem::path& path,
                                const GainMapAuxiliaryProbe& probe,
                                heif_item_id primary_id,
                                const ItemGraph& graph,
                                bool is_oppo_jxrs,
                                const IsoGainMapMetadata& metadata,
                                uint32_t gain_channels,
                                const ResolvedHeifBaseColor& base_color,
                                const heif_context* context,
                                const heif_image_handle* primary,
                                uint32_t storage_width,
                                uint32_t storage_height,
                                uint32_t map_width,
                                uint32_t map_height, bool own_aperture,
                                const std::vector<uint8_t>& exif,
                                const std::vector<uint8_t>& xmp) {
  info.path = path;
  info.format = probe.is_apple ? "Apple HDR HEIC" : "HEIF/HEIC";
  info.container_brand = is_oppo_jxrs ? "HEIF/HEIC + jxrs" : "HEIF/HEIC + tmap";
  info.asset_kind = "gain-map-hdr";
  info.gain_map_present = true;
  info.gain_map_default_export_extension = is_oppo_jxrs ? ".jpg" : ".png";
  info.gain_map_family = is_oppo_jxrs
      ? "oppo-jxrs-heic"
      : (probe.is_apple ? "apple-auxiliary-tmap" : "iso-heif-tmap");
  info.base_item_id = is_oppo_jxrs ? primary_id : graph.base;
  info.gain_map_item_id = is_oppo_jxrs ? 0u : graph.gain;
  info.tone_map_item_id = is_oppo_jxrs ? 0u : graph.tone_map;
  info.auxiliary_type = probe.auxiliary_type;
  info.codec = is_oppo_jxrs
      ? "HEVC SDR base + trailing jxrs JPEG gain map"
      : (probe.is_apple
             ? "HEVC SDR base + Apple auxiliary HEVC gain map + ISO tmap metadata"
             : "HEVC SDR base + HEVC gain map + ISO tmap metadata");
  hdrbridge::detail::read_heif_tiling(primary, info);
  info.color_signal_kind = base_color.signal_kind;
  const uint32_t clamped_channels = gain_channels == 3u ? 3u : 1u;
  info.pixel_format = clamped_channels == 3u
      ? "HEVC SDR base + RGB gain map"
      : (probe.is_apple ? "HEVC SDR base + monochrome auxiliary gain map"
                        : "HEVC SDR base + monochrome gain map");
  info.bit_depth = static_cast<uint32_t>(std::max(
      heif_image_handle_get_luma_bits_per_pixel(primary), 0));
  info.chroma = clamped_channels == 3u
      ? "SDR RGB base + RGB gain map"
      : "SDR RGB base + monochrome gain map";
  const auto geometry = hdrbridge::detail::heif_geometry(context, primary, storage_width, storage_height);
  info.original_orientation = geometry.orientation;
  if (!own_aperture && map_width && map_height) {
    auto map = geometry.crop.scaled(storage_width, storage_height, map_width, map_height);
    map_width = map.width;
    map_height = map.height;
  }
  storage_width = geometry.crop.width;
  storage_height = geometry.crop.height;
  if (info.original_orientation == 1 && orientation::has_exif_orientation(exif)) {
    info.original_orientation = orientation::read_exif_orientation(exif);
  }
  info.orientation_normalized = true;
  info.width = info.original_orientation >= 5 ? storage_height : storage_width;
  info.height = info.original_orientation >= 5 ? storage_width : storage_height;
  info.base_width = info.width;
  info.base_height = info.height;
  info.base_bit_depth = info.bit_depth;
  info.base_channels = 3;
  info.base_codec = "HEVC";
  info.base_color_space = base_color.description;
  info.base_transfer = base_color.transfer_name;
  info.primaries = base_color.primaries;
  info.transfer = base_color.transfer;
  info.matrix = base_color.matrix;
  info.full_range = base_color.full_range;
  info.range_known = base_color.range_known;
  if (info.original_orientation >= 5) std::swap(map_width, map_height);
  info.gain_map_width = map_width;
  info.gain_map_height = map_height;
  info.gain_map_channels = clamped_channels;
  if (map_width) info.gain_map_scale_x = info.base_width / static_cast<double>(map_width);
  if (map_height) info.gain_map_scale_y = info.base_height / static_cast<double>(map_height);
  info.base_hdr_headroom = metadata.base_hdr_headroom;
  info.alternate_hdr_headroom = metadata.alternate_hdr_headroom;
  info.hdr_capacity_min = std::exp2(info.base_hdr_headroom);
  info.hdr_capacity_max = std::exp2(info.alternate_hdr_headroom);
  info.gain_map_min = metadata.minimum;
  info.gain_map_max = metadata.maximum;
  info.gain_map_gamma = metadata.gamma;
  info.base_offset = metadata.base_offset;
  info.alternate_offset = metadata.alternate_offset;
  info.gain_map_uses_base_color_space = metadata.use_base_color_space;
  info.icc_present = base_color.icc_present;
  if (base_color.native_present) {
    info.native_color_present = true;
    info.native_color_description = "CICP / NCLX";
    info.native_primaries = base_color.native_primaries;
    info.native_transfer = base_color.native_transfer;
    info.native_matrix = base_color.native_matrix;
    info.native_full_range = base_color.native_full_range;
    info.native_range_known = base_color.native_range_known;
  } else {
    info.native_color_present = false;
    info.native_color_description = "Absent / Unspecified";
    info.native_range_known = false;
  }
  if (base_color.icc_present && !base_color.icc.empty()) {
    hdrbridge::detail::store_icc_signal(info, hdrbridge::detail::parse_icc_signal(
        base_color.icc.data(), base_color.icc.size()));
    info.resolved_signaling_source = "ICC";
  } else if (base_color.native_present) {
    info.resolved_signaling_source = "Native";
  } else {
    info.resolved_signaling_source = "Unknown";
  }
  if (base_color.icc_present) {
    info.profile = base_color.description + (is_oppo_jxrs
        ? " SDR base + OPPO jxrs HDR gain map"
        : (probe.is_apple
               ? " SDR base + Apple HDR gain map"
               : " SDR base + ISO tmap gain map"));
  } else {
    info.profile = base_color.description +
        (is_oppo_jxrs ? " SDR base + OPPO jxrs HDR gain map" : " SDR base + ISO tmap gain map");
  }
  info.exif_present = !exif.empty();
  info.xmp_present = !xmp.empty();
}

HeifHandlePtr open_gain_map_handle(const heif_context* context,
                                  const heif_image_handle* primary,
                                  heif_item_id gain_item_id) {
  heif_image_handle* raw_gain = nullptr;
  if (heif_context_get_image_handle(const_cast<heif_context*>(context), gain_item_id,
                                    &raw_gain).code == heif_error_Ok &&
      raw_gain) {
    return HeifHandlePtr(raw_gain);
  }
  require_heif(heif_image_handle_get_auxiliary_image_handle(
                   primary, gain_item_id, &raw_gain),
               "extract HEIC gain-map image handle");
  return HeifHandlePtr(raw_gain);
}

}  // namespace

GainMapAuxiliaryProbe probe_heif_gainmap(const std::filesystem::path& path) {
  GainMapAuxiliaryProbe probe;
  probe.container = "HEIF/HEIC";
  const auto bytes = read_file(path);
  HeifContextPtr context(heif_context_alloc());
  if (!context) throw std::bad_alloc();
  const heif_error read = heif_context_read_from_memory_without_copy(
      context.get(), bytes.data(), bytes.size(), nullptr);
  if (read.code != heif_error_Ok) return probe;
  heif_image_handle* raw_primary = nullptr;
  if (heif_context_get_primary_image_handle(context.get(), &raw_primary).code != heif_error_Ok) {
    return probe;
  }
  HeifHandlePtr primary(raw_primary);
  const heif_item_id primary_id = heif_image_handle_get_item_id(primary.get());

  const int filter = LIBHEIF_AUX_IMAGE_FILTER_OMIT_ALPHA | LIBHEIF_AUX_IMAGE_FILTER_OMIT_DEPTH;
  const int count = heif_image_handle_get_number_of_auxiliary_images(primary.get(), filter);
  std::vector<heif_item_id> ids(static_cast<size_t>(std::max(count, 0)));
  const int got = ids.empty() ? 0 : heif_image_handle_get_list_of_auxiliary_image_IDs(
      primary.get(), filter, ids.data(), static_cast<int>(ids.size()));
  for (int i = 0; i < got; ++i) {
    heif_image_handle* raw_auxiliary = nullptr;
    if (heif_image_handle_get_auxiliary_image_handle(
            primary.get(), ids[static_cast<size_t>(i)], &raw_auxiliary).code != heif_error_Ok) {
      continue;
    }
    HeifHandlePtr auxiliary(raw_auxiliary);
    const std::string auxiliary_type = read_auxiliary_type(auxiliary.get());
    if (auxiliary_type == kAppleHdrGainMapUrn) {
      probe.detected = true;
      probe.is_apple = true;
      probe.auxiliary_type = auxiliary_type;
      probe.item_id = ids[static_cast<size_t>(i)];
      probe.width = static_cast<uint32_t>(heif_image_handle_get_ispe_width(auxiliary.get()));
      probe.height = static_cast<uint32_t>(heif_image_handle_get_ispe_height(auxiliary.get()));
      probe.bit_depth = static_cast<uint32_t>(std::max(
          heif_image_handle_get_luma_bits_per_pixel(auxiliary.get()), 0));
      probe.extraction_supported = true;
      return probe;
    }
  }

  const ItemGraph graph = read_item_graph(context.get());
  if (graph.tone_map && graph.base == primary_id && graph.gain) {
    heif_image_handle* raw_gain = nullptr;
    if (heif_context_get_image_handle(context.get(), graph.gain, &raw_gain).code == heif_error_Ok &&
        raw_gain) {
      HeifHandlePtr gain(raw_gain);
      const std::string auxiliary_type = read_auxiliary_type(gain.get());
      probe.detected = true;
      probe.is_apple = auxiliary_type == kAppleHdrGainMapUrn;
      probe.auxiliary_type = auxiliary_type.empty() ? "tmap" : auxiliary_type;
      probe.item_id = graph.gain;
      probe.width = static_cast<uint32_t>(heif_image_handle_get_ispe_width(gain.get()));
      probe.height = static_cast<uint32_t>(heif_image_handle_get_ispe_height(gain.get()));
      probe.bit_depth = static_cast<uint32_t>(std::max(
          heif_image_handle_get_luma_bits_per_pixel(gain.get()), 0));
      probe.extraction_supported = true;
      return probe;
    }
  }

  if (const auto oppo = parse_oppo_jxrs_heic(bytes)) {
    probe.detected = true;
    probe.is_apple = false;
    probe.auxiliary_type = "local.uhdr.gainmap.data";
    probe.item_id = 0u;
    probe.width = oppo->gainmap_width;
    probe.height = oppo->gainmap_height;
    probe.bit_depth = oppo->gainmap_bit_depth;
    probe.extraction_supported = true;
  }
  return probe;
}

HeifOptionsPtr make_heif_decode_options(const heif_image_handle* handle,
                                        std::atomic_bool* cancel) {
  HeifOptionsPtr options(heif_decoding_options_alloc());
  if (!options) throw std::bad_alloc();
  options->convert_hdr_to_8bit = 0;
  options->ignore_transformations = 1;
  options->output_image_nclx_profile_passthrough = 1;
  heif_image_tiling tiling{};
  tiling.version = 1;
  const bool tiled = heif_image_handle_get_image_tiling(handle, 0, &tiling).code == heif_error_Ok &&
      (tiling.num_columns > 1 || tiling.num_rows > 1);
  options->num_codec_threads = tiled ? 1 : static_cast<int>(codec_worker_count());
  options->progress_user_data = cancel;
  options->cancel_decoding = [](void* user) -> int {
    return user && static_cast<std::atomic_bool*>(user)->load() ? 1 : 0;
  };
  return options;
}

uint32_t resolve_heif_gainmap_raster_channels(const std::vector<uint8_t>& bytes,
                                              heif_item_id gain_item_id,
                                              const heif_image_handle* gain_handle,
                                              const IsoGainMapMetadata& metadata) {
  if (metadata.multichannel) return 3u;
  if (const auto pixi_channels = read_heif_item_pixi_channels(bytes, gain_item_id)) {
    return *pixi_channels == 1u ? 1u : 3u;
  }
  heif_colorspace preferred_cs = heif_colorspace_undefined;
  heif_chroma preferred_chroma = heif_chroma_undefined;
  if (heif_image_handle_get_preferred_decoding_colorspace(
          gain_handle, &preferred_cs, &preferred_chroma).code == heif_error_Ok) {
    return preferred_cs == heif_colorspace_monochrome ? 1u : 3u;
  }
  return 1u;
}

struct LoadedHeifContainer {
  GainMapAuxiliaryProbe probe;
  std::optional<hdrbridge::detail::Aperture> map_crop;
  std::vector<uint8_t> bytes;
  HeifContextPtr context;
  HeifHandlePtr primary;
  HeifHandlePtr gain_handle;
  std::optional<OppoJxrsInfo> oppo_jxrs;
  ItemGraph graph;
  IsoGainMapMetadata metadata;
  uint32_t raster_channels = 1u;
  ResolvedHeifBaseColor base_color;
  SourceInfo info;
  uint32_t storage_width = 0;
  uint32_t storage_height = 0;
  double parse_ms = 0.0;
};

LoadedHeifContainer open_heif_gainmap_container(const std::filesystem::path& path,
                                                std::atomic_bool* cancel) {
  if (cancel && cancel->load()) throw std::runtime_error("conversion cancelled");
  const auto parse_start = Clock::now();
  LoadedHeifContainer container;
  container.probe = probe_heif_gainmap(path);
  if (!container.probe.detected) {
    throw std::runtime_error("HEIC HDR gain map was not found");
  }
  container.bytes = read_file(path);
  container.context.reset(heif_context_alloc());
  if (!container.context) throw std::bad_alloc();
  heif_context_set_max_decoding_threads(container.context.get(), codec_background_workers());
  require_heif(heif_context_read_from_memory_without_copy(
                   container.context.get(), container.bytes.data(), container.bytes.size(), nullptr),
               "read HDR gain-map HEIC");
  heif_image_handle* raw_primary = nullptr;
  require_heif(heif_context_get_primary_image_handle(container.context.get(), &raw_primary),
               "get HDR gain-map HEIC primary image");
  container.primary.reset(raw_primary);
  const heif_item_id primary_id = heif_image_handle_get_item_id(container.primary.get());

  container.graph = read_item_graph(container.context.get());
  if (container.probe.item_id != 0u &&
      container.graph.tone_map &&
      container.graph.base == primary_id &&
      container.graph.gain == container.probe.item_id) {
    container.gain_handle = open_gain_map_handle(
        container.context.get(), container.primary.get(), container.probe.item_id);
    const auto raw_metadata = item_data(container.context.get(), container.graph.tone_map);
    container.metadata = parse_heif_tmap_metadata(raw_metadata);
    container.raster_channels = resolve_heif_gainmap_raster_channels(
        container.bytes, container.graph.gain, container.gain_handle.get(),
        container.metadata);
  } else if (auto oppo = parse_oppo_jxrs_heic(container.bytes)) {
    container.oppo_jxrs = std::move(oppo);
    container.metadata = container.oppo_jxrs->metadata;
    container.raster_channels = container.oppo_jxrs->gainmap_channels == 3u ? 3u : 1u;
  } else {
    throw std::runtime_error("HEIC tmap/base/gain item relationship is inconsistent");
  }

  container.base_color = read_heif_base_color_optional(container.primary.get());
  hdrbridge::detail::heif_storage_size(container.context.get(), container.primary.get(),
                                      container.storage_width, container.storage_height);
  std::vector<uint8_t> exif;
  std::vector<uint8_t> xmp;
  load_heif_gainmap_metadata(container.context.get(), container.primary.get(), exif, xmp);
  // Independently encoded HEVC images can have different CTU padding.
  // Apply each clean aperture before resampling, not a scaled base crop.
  if (container.gain_handle && container.probe.width && container.probe.height) {
    auto crop = hdrbridge::detail::heif_geometry(container.context.get(), container.gain_handle.get(),
        container.probe.width, container.probe.height).crop;
    if (crop.width != container.probe.width || crop.height != container.probe.height)
      container.map_crop = crop;
  }
  populate_heif_gainmap_info(container.info, path, container.probe, primary_id, container.graph,
                             container.oppo_jxrs.has_value(),
                             container.metadata, container.raster_channels,
                             container.base_color,
                             container.context.get(), container.primary.get(),
                             container.storage_width, container.storage_height,
                             container.map_crop ? container.map_crop->width : container.probe.width,
                             container.map_crop ? container.map_crop->height : container.probe.height,
                             container.map_crop.has_value(), exif, xmp);
  container.info.exif_present = !exif.empty();
  container.info.xmp_present = !xmp.empty();
  container.parse_ms = elapsed_ms(parse_start);
  return container;
}

void update_gainmap_geometry(SourceInfo& info, uint32_t out_width, uint32_t out_height,
                             uint32_t map_channels) {
  info.gain_map_channels = map_channels;
  info.gain_map_width = info.original_orientation >= 5 ? out_height : out_width;
  info.gain_map_height = info.original_orientation >= 5 ? out_width : out_height;
  if (info.gain_map_width) {
    info.gain_map_scale_x = info.base_width / static_cast<double>(info.gain_map_width);
  }
  if (info.gain_map_height) {
    info.gain_map_scale_y = info.base_height / static_cast<double>(info.gain_map_height);
  }
}

// Convert the decoded plane in disjoint pixel ranges. libheif may pad the
// source stride. A mono gain map decoded as RGB uses its first component.
template<class T>
void expand_plane(const uint8_t* plane, size_t stride, size_t width, size_t channels,
                  size_t source_channels, uint32_t maximum, std::vector<uint16_t>& pixels,
                  std::atomic_bool* cancel) {
  hdrbridge::detail::parallel_pixel_blocks(pixels.size() / channels, [&](size_t begin, size_t end) {
    while (begin < end) {
      check_gainmap_cancel(cancel);
      const size_t x = begin % width;
      const size_t count = std::min(width - x, end - begin);
      const auto* src = reinterpret_cast<const T*>(plane + (begin / width) * stride) + x * source_channels;
      auto* dst = pixels.data() + begin * channels;
      const auto expand = [maximum](uint32_t v) {
        return static_cast<uint16_t>((std::min(v, maximum) * 65535u + maximum / 2u) / maximum);
      };
      if (source_channels == channels) {
        if (maximum == 65535u) std::copy_n(src, count * channels, dst);
        else std::transform(src, src + count * channels, dst, expand);
      } else {
        for (size_t i = 0; i < count; ++i) dst[i] = expand(src[i * source_channels]);
      }
      begin += count;
    }
  });
}

void decode_heif_gainmap_planes(const heif_image_handle* gain_handle,
                                bool rgb_map,
                                std::atomic_bool* cancel,
                                SourceInfo& info,
                                uint32_t& out_width,
                                uint32_t& out_height,
                                std::vector<uint16_t>& out_pixels) {
  auto options = make_heif_decode_options(gain_handle, cancel);
  heif_image* raw_map = nullptr;
  heif_channel map_channel = heif_channel_interleaved;
  if (rgb_map) {
    require_heif(heif_decode_image(gain_handle, &raw_map, heif_colorspace_RGB,
                                   heif_chroma_interleaved_RRGGBB_LE, options.get()),
                 "decode HEIC RGB gain map");
  } else {
    const heif_error mono_err = heif_decode_image(
        gain_handle, &raw_map, heif_colorspace_monochrome,
        heif_chroma_monochrome, options.get());
    if (mono_err.code != heif_error_Ok || !raw_map) {
      if (raw_map) {
        heif_image_release(raw_map);
        raw_map = nullptr;
      }
      const heif_error native_err = heif_decode_image(
          gain_handle, &raw_map, heif_colorspace_undefined,
          heif_chroma_undefined, options.get());
      if (native_err.code == heif_error_Ok && raw_map &&
          heif_image_has_channel(raw_map, heif_channel_Y)) {
        map_channel = heif_channel_Y;
      } else if (native_err.code == heif_error_Ok && raw_map &&
                 heif_image_has_channel(raw_map, heif_channel_R)) {
        map_channel = heif_channel_R;
      } else {
        if (raw_map) {
          heif_image_release(raw_map);
          raw_map = nullptr;
        }
        require_heif(heif_decode_image(gain_handle, &raw_map, heif_colorspace_RGB,
                                       heif_chroma_interleaved_RRGGBB_LE, options.get()),
                     "decode HEIC monochrome gain map");
        map_channel = heif_channel_interleaved;
      }
    } else {
      map_channel = heif_channel_Y;
    }
  }
  HeifImagePtr map(raw_map);
  int map_stride = 0;
  const uint8_t* map_plane = heif_image_get_plane_readonly(map.get(), map_channel, &map_stride);
  out_width = static_cast<uint32_t>(heif_image_get_width(map.get(), map_channel));
  out_height = static_cast<uint32_t>(heif_image_get_height(map.get(), map_channel));
  const int map_bits = heif_image_get_bits_per_pixel_range(map.get(), map_channel);
  const int storage_bpp = heif_image_get_bits_per_pixel(map.get(), map_channel);
  const int source_channels = map_channel == heif_channel_interleaved ? 3 : 1;
  const bool storage_16bit = (storage_bpp / source_channels) > 8;
  const uint32_t map_channels = rgb_map ? 3u : 1u;
  if (!map_plane || !out_width || !out_height || map_bits < 1 || map_bits > 16 ||
      map_stride <= 0 || size_t(map_stride) < size_t(out_width) * source_channels * (storage_16bit ? 2u : 1u)) {
    throw std::runtime_error("HEIC gain-map decode plane is invalid");
  }
  const uint32_t map_max = (1u << map_bits) - 1u;
  out_pixels.resize(checked_gainmap_samples(out_width, out_height, map_channels));
  const auto expand = storage_16bit ? expand_plane<uint16_t> : expand_plane<uint8_t>;
  expand(map_plane, map_stride, out_width, map_channels, source_channels, map_max, out_pixels, cancel);
  update_gainmap_geometry(info, out_width, out_height, map_channels);
}

void decode_container_gainmap_pixels(const LoadedHeifContainer& container,
                                     std::atomic_bool* cancel,
                                     SourceInfo& info,
                                     uint32_t& out_width,
                                     uint32_t& out_height,
                                     std::vector<uint16_t>& out_pixels) {
  if (container.oppo_jxrs) {
    const OppoJxrsInfo& oppo = *container.oppo_jxrs;
    out_pixels = decode_jpeg_rgb16(
        container.bytes.data() + oppo.gainmap_offset, oppo.gainmap_length,
        out_width, out_height, cancel);
    const uint32_t map_channels = container.raster_channels == 3u ? 3u : 1u;
    if (map_channels == 1u) {
      std::vector<uint16_t> mono(static_cast<size_t>(out_width) * out_height);
      hdrbridge::detail::parallel_pixel_blocks(mono.size(), [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i) mono[i] = out_pixels[i * 3u];
      });
      out_pixels = std::move(mono);
    }
    update_gainmap_geometry(info, out_width, out_height, map_channels);
    return;
  }
  decode_heif_gainmap_planes(
      container.gain_handle.get(), container.raster_channels == 3u, cancel,
      info, out_width, out_height, out_pixels);
}

GainMapAsset extract_heif_gainmap_asset(
    const std::filesystem::path& path,
    std::atomic_bool* cancel, bool verify_heic, bool base_only) {
  auto container = open_heif_gainmap_container(path, cancel);
  if (verify_heic) {
    const auto& graph = container.graph;
    const auto* ctx = container.context.get();
    const auto hevc = heif_fourcc('h','v','c','1');
    auto is_hevc = [&](heif_item_id id) {
      const auto type = heif_item_get_item_type(ctx, id);
      if (type != heif_fourcc('g','r','i','d')) return type == hevc;
      for (int i = 0; ; ++i) {
        uint32_t ref = 0;
        heif_item_id* tiles = nullptr;
        const auto count = heif_context_get_item_references(ctx, id, i, &ref, &tiles);
        if (!count) return false;
        const bool images = ref == heif_fourcc('d','i','m','g');
        const bool valid = images && std::all_of(tiles, tiles + count, [&](auto tile) {
          return heif_item_get_item_type(ctx, tile) == hevc;
        });
        heif_release_item_references(ctx, &tiles);
        if (images) return valid;
      }
    };
    if (!graph.tone_map || !graph.base || !graph.gain || !is_hevc(graph.base) || !is_hevc(graph.gain))
      throw std::runtime_error("Expected an ISO tmap with two HEVC images");
  }
  validate_heif_hdr_base_color(container.base_color);

  GainMapAsset asset;
  asset.crop = hdrbridge::detail::heif_geometry(container.context.get(), container.primary.get(),
                             container.storage_width, container.storage_height).crop;
  asset.info = std::move(container.info);
  asset.storage_width = container.storage_width;
  asset.storage_height = container.storage_height;
  asset.base_primaries = container.base_color.primaries;
  asset.base_transfer = container.base_color.transfer;
  asset.base_icc = container.base_color.icc;
  asset.reference_white_nits =
      resolve_heif_reference_white_nits(container.bytes, container.graph, container.base_color)
          .value_or(203.0);
  asset.application_primaries = resolve_tmap_application_primaries(
      container.bytes, container.graph.tone_map, container.metadata, container.base_color.primaries);
  load_heif_gainmap_metadata(container.context.get(), container.primary.get(), asset.exif, asset.xmp);
  asset.container_parse_ms = container.parse_ms;

  const auto base_decode_start = Clock::now();
  const size_t base_samples = checked_gainmap_samples(asset.storage_width, asset.storage_height, 3u);
  auto base_options = make_heif_decode_options(container.primary.get(), cancel);
  heif_image* raw_base = nullptr;
  require_heif(heif_decode_image(container.primary.get(), &raw_base, heif_colorspace_RGB,
                                 heif_chroma_interleaved_RRGGBB_LE, base_options.get()),
               "decode HEIC SDR base");
  HeifImagePtr base(raw_base);
  int base_stride = 0;
  const uint8_t* base_plane = heif_image_get_plane_readonly(
      base.get(), heif_channel_interleaved, &base_stride);
  if (!base_plane || base_stride <= 0 || size_t(base_stride) < size_t(asset.storage_width) * 6 ||
      heif_image_get_width(base.get(), heif_channel_interleaved) != static_cast<int>(asset.storage_width) ||
      heif_image_get_height(base.get(), heif_channel_interleaved) != static_cast<int>(asset.storage_height)) {
    throw std::runtime_error("HEIC SDR base decode plane is invalid");
  }
  asset.base_rgb16.resize(base_samples);
  const int decoded_base_bits = heif_image_get_bits_per_pixel_range(
      base.get(), heif_channel_interleaved);
  if (decoded_base_bits <= 0 || decoded_base_bits > 16) {
    throw std::runtime_error("HEIC SDR base has an invalid decoded bit depth");
  }
  // The RGB conversion can promote an 8-bit base to 10 bits. Retain the encoded depth.
  const uint32_t source_max = decoded_base_bits < 16
      ? (1u << decoded_base_bits) - 1u : 65535u;
  expand_plane<uint16_t>(base_plane, base_stride, asset.storage_width, 3, 3,
                         source_max, asset.base_rgb16, cancel);
  base.reset();
  asset.base_decode_ms = elapsed_ms(base_decode_start);
  if (base_only) return asset;

  const auto map_decode_start = Clock::now();
  decode_container_gainmap_pixels(
      container, cancel, asset.info, asset.map_storage_width, asset.map_storage_height,
      asset.gain_map_rgb16);
  if (container.map_crop) {
    container.map_crop->apply(asset.gain_map_rgb16, asset.map_storage_width, asset.info.gain_map_channels);
    asset.map_storage_width = container.map_crop->width;
    asset.map_storage_height = container.map_crop->height;
    asset.crop.apply(asset.base_rgb16, asset.storage_width, 3);
    asset.storage_width = asset.crop.width;
    asset.storage_height = asset.crop.height;
    asset.crop = {0, 0, asset.storage_width, asset.storage_height};
  }
  asset.gain_map_decode_ms = elapsed_ms(map_decode_start);
  return asset;
}

SourceInfo inspect_heif_gainmap(const std::filesystem::path& path) {
  return open_heif_gainmap_container(path, nullptr).info;
}

ReconstructedHdr reconstruct_heif_gainmap(
    const std::filesystem::path& path, std::atomic_bool* cancel, bool fp32, bool verify_heic, bool base_only,
    hdrbridge::detail::ThumbnailTarget thumbnail) {
  const auto decode_start = Clock::now();
  GainMapAsset asset = extract_heif_gainmap_asset(path, cancel, verify_heic, base_only);
  ReconstructedHdr output;
  if (base_only) asset.reference_white_nits = 203.0;
  output.info = asset.info;
  output.exif = std::move(asset.exif);
  output.xmp = std::move(asset.xmp);
  if (contains_ascii(output.xmp, "HDRGainMapVersion") ||
      contains_ascii(output.xmp, kAppleHdrGainMapUrn)) {
    // This packet describes the source auxiliary relationship. Copying it to
    // a new direct-HDR container would leave stale gain-map signaling.
    output.xmp.clear();
  }
  output.decode_ms = elapsed_ms(decode_start);
  output.base_decode_ms = asset.base_decode_ms;
  output.gain_map_decode_ms = asset.gain_map_decode_ms;

  const auto inverse_trc = build_base_inverse_trc(ResolvedHeifBaseColor{
      .primaries = asset.base_primaries,
      .transfer = asset.base_transfer,
      .description = asset.info.base_color_space,
      .transfer_name = asset.info.base_transfer,
      .signal_kind = asset.info.color_signal_kind,
      .icc_present = !asset.base_icc.empty(),
      .icc = asset.base_icc});
  const auto reconstruction_start = Clock::now();
  const auto grid = thumbnail.grid(asset.storage_width, asset.storage_height);
  const uint32_t width = grid.width, height = grid.height;
  std::vector<uint32_t> columns;
  if (width != asset.storage_width || height != asset.storage_height) {
    asset.crop = asset.crop.scaled(asset.storage_width, asset.storage_height, width, height);
    columns.resize(width);
    for (uint32_t x = 0; x < width; ++x) columns[x] = grid.center(x, asset.storage_width, width);
  }
  const uint32_t map_channels = asset.info.gain_map_channels == 3u ? 3u : 1u;
  if (fp32) output.linear.resize(size_t(width) * height * 3);
  else output.rec2020_pq_rgb.resize(size_t(width) * height * 3);
  const double base_headroom = output.info.base_hdr_headroom;
  const double alternate_headroom = output.info.alternate_hdr_headroom;
  const double full_headroom = std::max(base_headroom, alternate_headroom);
  double weight = 0.0;
  if (alternate_headroom != base_headroom) {
    weight = std::clamp((full_headroom - base_headroom) /
                            (alternate_headroom - base_headroom), 0.0, 1.0);
    if (alternate_headroom < base_headroom) weight = -weight;
  }
  std::vector<BilinearAxisSample> x_samples(base_only ? 0 : width);
  for (uint32_t x = 0; x < x_samples.size(); ++x) {
    x_samples[x] = bilinear_axis_sample(columns.empty() ? x : columns[x], asset.map_storage_width, asset.storage_width);
  }
  const bool shared_gain = map_channels == 1u &&
      output.info.gain_map_min[0] == output.info.gain_map_min[1] &&
      output.info.gain_map_min[0] == output.info.gain_map_min[2] &&
      output.info.gain_map_max[0] == output.info.gain_map_max[1] &&
      output.info.gain_map_max[0] == output.info.gain_map_max[2] &&
      output.info.gain_map_gamma[0] == output.info.gain_map_gamma[1] &&
      output.info.gain_map_gamma[0] == output.info.gain_map_gamma[2];
  struct WorkerState {
    std::vector<std::array<double, 3>> map_row;
    std::vector<std::array<double, 3>> app_row;
    double maximum_linear = 0.0;
    long double sum_max_linear = 0.0;
    double upsample_cpu_ms = 0.0;
    double gain_cpu_ms = 0.0;
    double color_cpu_ms = 0.0;
  };
  const uint32_t worker_count = std::min<uint32_t>(codec_worker_count(), height);
  std::vector<WorkerState> states(worker_count);
  for (auto& state : states) {
    if (!base_only) state.map_row.resize(width);
    state.app_row.resize(width);
  }
  std::atomic<uint32_t> next_row{0};
  const auto process_rows = [&](uint32_t worker_index) {
    WorkerState& state = states[worker_index];
    while (true) {
      const uint32_t row_begin = next_row.fetch_add(4u);
      if (row_begin >= height) break;
      const uint32_t row_end = std::min(row_begin + 4u, height);
      for (uint32_t y = row_begin; y < row_end; ++y) {
        if (cancel && cancel->load()) return;
        const uint32_t source_y = grid.center(y, asset.storage_height, height);
        if (!base_only) {
          const auto upsample_start = Clock::now();
          const auto sy = bilinear_axis_sample(source_y, asset.map_storage_height, asset.storage_height);
          const auto* map0 = asset.gain_map_rgb16.data() +
              static_cast<size_t>(sy.lower) * asset.map_storage_width * map_channels;
          const auto* map1 = asset.gain_map_rgb16.data() +
              static_cast<size_t>(sy.upper) * asset.map_storage_width * map_channels;
          for (uint32_t x = 0; x < width; ++x) {
            const BilinearAxisSample& sx = x_samples[x];
            if (map_channels == 1u) {
              const double top = map0[sx.lower] * (1.0 - sx.fraction) +
                                 map0[sx.upper] * sx.fraction;
              const double bottom = map1[sx.lower] * (1.0 - sx.fraction) +
                                    map1[sx.upper] * sx.fraction;
              const double sample = (top * (1.0 - sy.fraction) + bottom * sy.fraction) / 65535.0;
              state.map_row[x] = {sample, sample, sample};
            } else {
              for (size_t channel = 0; channel < 3; ++channel) {
                const double top = map0[static_cast<size_t>(sx.lower) * 3u + channel] * (1.0 - sx.fraction) +
                                   map0[static_cast<size_t>(sx.upper) * 3u + channel] * sx.fraction;
                const double bottom = map1[static_cast<size_t>(sx.lower) * 3u + channel] * (1.0 - sx.fraction) +
                                      map1[static_cast<size_t>(sx.upper) * 3u + channel] * sx.fraction;
                state.map_row[x][channel] = (top * (1.0 - sy.fraction) + bottom * sy.fraction) / 65535.0;
              }
            }
          }
          state.upsample_cpu_ms += elapsed_ms(upsample_start);
        }

        const auto gain_start = Clock::now();
        const size_t row_pixel = static_cast<size_t>(y) * width;
        for (uint32_t x = 0; x < width; ++x) {
          const size_t pixel = columns.empty() ? row_pixel + x : size_t(source_y) * asset.storage_width + columns[x];
          std::array<double, 3> factors{};
          const auto compute_factor = [&](size_t channel) {
            const double log_gain = output.info.gain_map_min[channel] +
                (output.info.gain_map_max[channel] - output.info.gain_map_min[channel]) *
                    std::pow(state.map_row[x][channel], 1.0 / output.info.gain_map_gamma[channel]);
            return std::exp2(log_gain * weight);
          };
          if (base_only) {
            factors.fill(1.0);
          } else if (shared_gain) {
            factors.fill(compute_factor(0));
          } else {
            for (size_t channel = 0; channel < 3; ++channel) {
              factors[channel] = compute_factor(channel);
            }
          }
          const std::array<double, 3> base_linear{
              inverse_trc[0][asset.base_rgb16[pixel * 3u]],
              inverse_trc[1][asset.base_rgb16[pixel * 3u + 1u]],
              inverse_trc[2][asset.base_rgb16[pixel * 3u + 2u]]};
          const auto app_base = convert_gainmap_base_primaries(
              base_linear, asset.base_primaries, asset.application_primaries);
          for (size_t channel = 0; channel < 3; ++channel) {
            state.app_row[x][channel] = base_only ? app_base[channel] :
                (app_base[channel] + output.info.base_offset[channel]) *
                    factors[channel] - output.info.alternate_offset[channel];
          }
        }
        state.gain_cpu_ms += elapsed_ms(gain_start);

        const auto color_start = Clock::now();
        for (uint32_t x = 0; x < width; ++x) {
          const size_t pixel = row_pixel + x;
          const auto rec2020 = rec2020_from_gainmap_base(
              state.app_row[x], asset.application_primaries);
          const double pixel_max = std::max({rec2020[0], rec2020[1], rec2020[2], 0.0});
          state.maximum_linear = std::max(state.maximum_linear, pixel_max);
          state.sum_max_linear += pixel_max;
          for (size_t channel = 0; channel < 3; ++channel) {
            if (fp32) output.linear[pixel * 3u + channel] = finite_float(rec2020[channel] * asset.reference_white_nits);
            else output.rec2020_pq_rgb[pixel * 3u + channel] =
                hdrbridge::detail::quantize_pq16(rec2020[channel] * asset.reference_white_nits);
          }
        }
        state.color_cpu_ms += elapsed_ms(color_start);
      }
    }
  };
  std::vector<std::thread> workers;
  workers.reserve(worker_count > 0 ? worker_count - 1u : 0u);
  for (uint32_t worker = 1; worker < worker_count; ++worker) {
    workers.emplace_back(process_rows, worker);
  }
  process_rows(0);
  for (auto& worker : workers) worker.join();
  if (cancel && cancel->load()) throw std::runtime_error("conversion cancelled");
  double maximum_linear = 0.0;
  long double sum_max_linear = 0.0;
  double upsample_cpu_ms = 0.0;
  double gain_cpu_ms = 0.0;
  double color_cpu_ms = 0.0;
  for (const auto& state : states) {
    maximum_linear = std::max(maximum_linear, state.maximum_linear);
    sum_max_linear += state.sum_max_linear;
    upsample_cpu_ms += state.upsample_cpu_ms;
    gain_cpu_ms += state.gain_cpu_ms;
    color_cpu_ms += state.color_cpu_ms;
  }
  output.reconstruction_ms = elapsed_ms(reconstruction_start);
  const double profiled_cpu_ms = upsample_cpu_ms + gain_cpu_ms + color_cpu_ms;
  if (profiled_cpu_ms > 0.0) {
    output.gain_map_upsample_ms = output.reconstruction_ms * upsample_cpu_ms / profiled_cpu_ms;
    output.gain_apply_ms = output.reconstruction_ms * gain_cpu_ms / profiled_cpu_ms;
    output.color_conversion_ms = output.reconstruction_ms * color_cpu_ms / profiled_cpu_ms;
  }
  output.max_cll = static_cast<uint16_t>(std::clamp(
      std::llround(maximum_linear * asset.reference_white_nits), 0ll, 65535ll));
  output.max_pall = static_cast<uint16_t>(std::clamp(std::llround(
      static_cast<double>(sum_max_linear /
          static_cast<long double>(static_cast<uint64_t>(width) * height)) *
              asset.reference_white_nits),
      0ll, 65535ll));
  const auto orientation_start = Clock::now();
  if (fp32) asset.crop.apply(output.linear, width, 3);
  else asset.crop.apply(output.rec2020_pq_rgb, width, 3);
  if (!base_only) {
    const auto visible_map = asset.crop.scaled(width, height, asset.map_storage_width, asset.map_storage_height);
    update_gainmap_geometry(output.info, visible_map.width, visible_map.height, map_channels);
  }
  const auto transformed = fp32
      ? orientation::normalize_rgb_float(output.linear, asset.crop.width, asset.crop.height, output.info.original_orientation)
      : orientation::normalize_rgb16(output.rec2020_pq_rgb, asset.crop.width, asset.crop.height, output.info.original_orientation);
  output.info.width = transformed.width;
  output.info.height = transformed.height;
  output.info.orientation_normalized = true;
  orientation::set_exif_orientation_to_one(output.exif);
  orientation::set_xmp_orientation_to_one(output.xmp);
  output.orientation_ms = elapsed_ms(orientation_start);
  return output;
}

GainMapRaster extract_heif_gainmap(const std::filesystem::path& path,
                                   std::atomic_bool* cancel, bool decode_pixels) {
  const auto begin = Clock::now();
  auto container = open_heif_gainmap_container(path, cancel);
  if (!decode_pixels && container.oppo_jxrs) {
    check_gainmap_cancel(cancel);
    const auto& oppo = *container.oppo_jxrs;
    GainMapRaster result;
    result.info = std::move(container.info);
    result.width = oppo.gainmap_width;
    result.height = oppo.gainmap_height;
    result.channels = oppo.gainmap_channels;
    result.bit_depth = oppo.gainmap_bit_depth;
    result.encoding = "OPPO jxrs embedded JPEG gain-map image";
    const auto* bytes = container.bytes.data() + oppo.gainmap_offset;
    result.original_bytes.assign(bytes, bytes + oppo.gainmap_length);
    result.original_extension = result.info.gain_map_default_export_extension;
    result.decode_ms = elapsed_ms(begin);
    return result;
  }
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint16_t> map;
  decode_container_gainmap_pixels(
      container, cancel, container.info, width, height, map);
  const uint32_t channels = container.info.gain_map_channels == 3u ? 3u : 1u;
  const auto crop = container.map_crop ? *container.map_crop : hdrbridge::detail::heif_geometry(container.context.get(), container.primary.get(),
      container.storage_width, container.storage_height).crop.scaled(
          container.storage_width, container.storage_height, width, height);
  crop.apply(map, width, channels);
  width = crop.width;
  height = crop.height;
  update_gainmap_geometry(container.info, width, height, channels);
  auto info = std::move(container.info);
  const char* encoding = info.gain_map_family == "oppo-jxrs-heic"
      ? "OPPO jxrs embedded JPEG gain-map image"
      : (info.gain_map_family == "apple-auxiliary-tmap"
             ? "Apple auxiliary HDR gain-map image"
             : "HEIC ISO tmap gain-map image");
  auto result = make_raster(std::move(info), width, height, channels, std::move(map),
                            encoding, cancel);
  normalize_gainmap_orientation(result, result.info.original_orientation);
  result.decode_ms = elapsed_ms(begin);
  return result;
}

}  // namespace hdrbridge::gainmap
