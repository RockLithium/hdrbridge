#include "codecs/heif.h"
#include "codecs/heif_helpers.h"
#include "codecs/hsp.h"
#include "codecs/gainmap/heif.h"
#include "color/gamut.h"
#include "color/luminance_mapping.h"
#include "color/pq.h"
#include "color/signaling.h"
#include "color/sdr_input.h"
#include "image/orientation.h"
#include "codecs/heif_geometry.h"
#include "infrastructure/files.h"
#include "infrastructure/big_endian.h"
#include "infrastructure/timing.h"
#include "infrastructure/progress.h"
#include "infrastructure/pixel_workers.h"
#include "metadata/source_metadata.h"
#include <libheif/heif_properties.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace hdrbridge::detail {

void require_heif(const heif_error& e, const char* operation) {
  if (e.code != heif_error_Ok) {
    throw std::runtime_error(std::string(operation) + ": " + (e.message ? e.message : "libheif error"));
  }
}

struct VuiNclx {
  bool present = false;
  uint16_t primaries = 2;
  uint16_t transfer = 2;
  uint16_t matrix = 2;
  bool full_range = false;
  bool range_known = false;
};

struct BitReader {
  const uint8_t* data = nullptr;
  size_t size = 0;
  size_t bit_pos = 0;
  bool ok() const { return bit_pos <= size * 8u; }
  uint32_t read(int bits) {
    if (bits <= 0) return 0;
    if (bit_pos + static_cast<size_t>(bits) > size * 8u) { bit_pos = size * 8u + 1u; return 0; }
    uint32_t v = 0;
    for (int i = 0; i < bits; ++i) {
      const size_t byte_idx = bit_pos >> 3u;
      const int shift = 7 - static_cast<int>(bit_pos & 7u);
      v = (v << 1u) | ((data[byte_idx] >> shift) & 1u);
      ++bit_pos;
    }
    return v;
  }
  uint32_t uvlc() {
    int leading = 0;
    while (ok() && read(1) == 0 && leading < 32) ++leading;
    if (!ok() || leading >= 32) return 0;
    return (1u << leading) - 1u + read(leading);
  }
};

// Parse AV1 Sequence Header OBU color_config() directly from av1C configOBUs (zero decode cost).
static VuiNclx parse_av1_config_vui(const uint8_t* config_obus, size_t len) {
  VuiNclx out;
  size_t off = 0;
  while (off < len) {
    const uint8_t hdr = config_obus[off++];
    const uint8_t obu_type = (hdr >> 3u) & 0x0fu;
    const bool has_ext = (hdr & 0x04u) != 0;
    const bool has_size = (hdr & 0x02u) != 0;
    if (has_ext) {
      if (off >= len) break;
      ++off;
    }
    size_t obu_size = len - off;
    if (has_size) {
      obu_size = 0;
      int shift = 0;
      while (off < len && shift <= 28) {
        const uint8_t b = config_obus[off++];
        obu_size |= static_cast<size_t>(b & 0x7fu) << shift;
        if (!(b & 0x80u)) break;
        shift += 7;
      }
    }
    if (obu_size > len - off) break;
    if (obu_type == 1 && obu_size > 2) {  // OBU_SEQUENCE_HEADER
      BitReader br{config_obus + off, obu_size};
      const uint32_t seq_profile = br.read(3);
      br.read(1);  // still_picture
      const bool reduced = br.read(1) != 0;
      if (reduced) {
        br.read(5);  // seq_level_idx[0]
      } else {
        const bool timing = br.read(1) != 0;
        bool decoder_model_info = false;
        uint32_t buffer_delay_length = 0;
        if (timing) {
          br.read(32);  // num_units_in_display_tick
          br.read(32);  // time_scale
          if (br.read(1)) br.uvlc();  // equal_picture_interval -> num_ticks_per_picture_minus_1
          decoder_model_info = br.read(1) != 0;
          if (decoder_model_info) {
            buffer_delay_length = br.read(5) + 1u;  // buffer_delay_length_minus_1
            br.read(32);  // num_units_in_decoding_tick
            br.read(5);   // buffer_removal_time_length_minus_1
            br.read(5);   // frame_presentation_time_length_minus_1
          }
        }
        const bool initial_display_delay = br.read(1) != 0;
        const int op_cnt = static_cast<int>(br.read(5)) + 1;
        for (int i = 0; i < op_cnt; ++i) {
          br.read(12);  // operating_point_idc[i]
          const uint32_t lvl = br.read(5);  // seq_level_idx[i]
          if (lvl > 7) br.read(1);  // seq_tier[i]
          if (decoder_model_info && br.read(1)) {  // decoder_model_present_for_this_op[i]
            br.read(static_cast<int>(buffer_delay_length));  // decoder_buffer_delay
            br.read(static_cast<int>(buffer_delay_length));  // encoder_buffer_delay
            br.read(1);  // low_delay_mode_flag
          }
          if (initial_display_delay && br.read(1)) {  // initial_display_delay_present_for_this_op[i]
            br.read(4);  // initial_display_delay_minus_1[i]
          }
        }
      }
      const uint32_t fw_bits = br.read(4) + 1;
      const uint32_t fh_bits = br.read(4) + 1;
      br.read(static_cast<int>(fw_bits));
      br.read(static_cast<int>(fh_bits));
      if (!reduced && br.read(1)) {  // frame_id_numbers_present_flag
        br.read(4);  // delta_frame_id_length_minus_2
        br.read(3);  // additional_frame_id_length_minus_1
      }
      br.read(1);  // use_128x128_superblock
      br.read(1);  // enable_filter_intra
      br.read(1);  // enable_intra_edge_filter
      if (!reduced) {
        br.read(4);  // interintra, masked, warped, dual_filter
        const bool order_hint = br.read(1) != 0;
        if (order_hint) br.read(2);  // enable_jnt_comp, enable_ref_frame_mvs
        const uint32_t force_screen_content = br.read(1) ? 2u : br.read(1);
        if (force_screen_content > 0 && !br.read(1)) {
          br.read(1);  // seq_force_integer_mv
        }
        if (order_hint) br.read(3);  // order_hint_bits_minus_1
      }
      br.read(3);  // enable_superres, cdef, restoration
      // color_config()
      const bool high_bd = br.read(1) != 0;
      uint32_t bd = 8;
      if (seq_profile == 2 && high_bd) bd = br.read(1) ? 12 : 10;
      else if (high_bd) bd = 10;
      const bool mono = (seq_profile != 1) ? (br.read(1) != 0) : false;
      const bool color_desc = br.read(1) != 0;
      if (color_desc) {
        out.primaries = static_cast<uint16_t>(br.read(8));
        out.transfer = static_cast<uint16_t>(br.read(8));
        out.matrix = static_cast<uint16_t>(br.read(8));
        out.present = true;
      }
      if (!mono) {
        if (out.primaries == 1 && out.transfer == 13 && out.matrix == 0) {
          out.full_range = true;
          out.range_known = true;
        } else {
          out.full_range = br.read(1) != 0;
          out.range_known = true;
        }
        out.present = true;
      } else {
        out.full_range = br.read(1) != 0;
        out.range_known = true;
        out.present = true;
      }
      (void)bd;
      if (!br.ok()) out.present = false;
      return out;
    }
    off += obu_size;
  }
  return out;
}

static bool isobmff_next_box(const uint8_t* data, size_t end, size_t& offset,
                             uint8_t type_out[4], size_t& payload_off, size_t& box_end) {
  if (offset + 8u > end) return false;
  uint64_t size = be32(data + offset);
  size_t hdr = 8u;
  std::memcpy(type_out, data + offset + 4u, 4u);
  if (size == 1u) {
    if (offset + 16u > end) return false;
    size = (static_cast<uint64_t>(be32(data + offset + 8u)) << 32u) |
           static_cast<uint64_t>(be32(data + offset + 12u));
    hdr = 16u;
  } else if (size == 0u) {
    size = end - offset;
  }
  if (size < hdr || size > end - offset) return false;
  payload_off = offset + hdr;
  box_end = offset + static_cast<size_t>(size);
  offset = box_end;
  return true;
}

static uint64_t read_be_uint(const uint8_t* ptr, uint8_t byte_count) {
  uint64_t v = 0;
  for (uint8_t i = 0; i < byte_count; ++i) v = (v << 8u) | ptr[i];
  return v;
}

struct IsoItemRange {
  size_t offset = 0;
  size_t length = 0;
};

struct PropEntry {
  std::array<uint8_t, 4> type{};
  IsoItemRange range{};
};

struct MetaPrimaryInfo {
  uint32_t pitm_id = 0;
  bool has_idat = false;
  size_t idat_off = 0;
  size_t idat_size = 0;
  std::vector<std::pair<uint32_t, std::vector<uint32_t>>> dimg_refs;
  std::vector<PropEntry> props;  // 0-based (ISOBMFF ipma is 1-based)
  std::vector<std::pair<uint32_t, std::vector<uint32_t>>> ipma;
  std::vector<uint8_t> iloc_payload;
};

static bool parse_meta_box(const std::vector<uint8_t>& bytes, MetaPrimaryInfo& out) {
  size_t top_off = 0;
  size_t meta_payload = 0, meta_end = 0;
  uint8_t type[4]{};
  bool found = false;
  while (isobmff_next_box(bytes.data(), bytes.size(), top_off, type, meta_payload, meta_end)) {
    if (std::memcmp(type, "meta", 4) == 0 && meta_payload + 4u <= meta_end) {
      meta_payload += 4u;  // FullBox version + flags
      found = true;
      break;
    }
  }
  if (!found) return false;

  size_t off = meta_payload;
  size_t p_off = 0, b_end = 0;
  while (isobmff_next_box(bytes.data(), meta_end, off, type, p_off, b_end)) {
    if (std::memcmp(type, "pitm", 4) == 0 && p_off + 4u <= b_end) {
      const uint8_t ver = bytes[p_off];
      if (ver == 0 && p_off + 6u <= b_end) out.pitm_id = static_cast<uint32_t>(read_be_uint(bytes.data() + p_off + 4u, 2));
      else if (ver >= 1 && p_off + 8u <= b_end) out.pitm_id = be32(bytes.data() + p_off + 4u);
    } else if (std::memcmp(type, "idat", 4) == 0) {
      out.has_idat = true;
      out.idat_off = p_off;
      out.idat_size = b_end - p_off;
    } else if (std::memcmp(type, "iloc", 4) == 0 && p_off < b_end) {
      out.iloc_payload.assign(bytes.data() + p_off, bytes.data() + b_end);
    } else if (std::memcmp(type, "iref", 4) == 0 && p_off + 4u <= b_end) {
      const uint8_t ver = bytes[p_off];
      const uint8_t id_len = ver == 0 ? 2u : 4u;
      size_t roff = p_off + 4u;
      size_t rp = 0, re = 0;
      uint8_t rtype[4]{};
      while (isobmff_next_box(bytes.data(), b_end, roff, rtype, rp, re)) {
        if (std::memcmp(rtype, "dimg", 4) == 0 && rp + id_len + 2u <= re) {
          const uint32_t from_id = static_cast<uint32_t>(read_be_uint(bytes.data() + rp, id_len));
          const uint16_t count = static_cast<uint16_t>(read_be_uint(bytes.data() + rp + id_len, 2));
          size_t q = rp + id_len + 2u;
          std::vector<uint32_t> targets;
          for (uint16_t i = 0; i < count && q + id_len <= re; ++i, q += id_len) {
            targets.push_back(static_cast<uint32_t>(read_be_uint(bytes.data() + q, id_len)));
          }
          if (!targets.empty()) out.dimg_refs.emplace_back(from_id, std::move(targets));
        }
      }
    } else if (std::memcmp(type, "iprp", 4) == 0) {
      size_t ioff = p_off;
      size_t ip = 0, ie = 0;
      uint8_t itype[4]{};
      while (isobmff_next_box(bytes.data(), b_end, ioff, itype, ip, ie)) {
        if (std::memcmp(itype, "ipco", 4) == 0) {
          size_t coff = ip;
          size_t cp = 0, ce = 0;
          uint8_t ctype[4]{};
          while (isobmff_next_box(bytes.data(), ie, coff, ctype, cp, ce)) {
            PropEntry entry{};
            std::memcpy(entry.type.data(), ctype, 4u);
            entry.range = {cp, ce - cp};
            out.props.push_back(entry);
          }
        } else if (std::memcmp(itype, "ipma", 4) == 0 && ip + 8u <= ie) {
          const uint8_t ver = bytes[ip];
          const uint32_t flags = (static_cast<uint32_t>(bytes[ip + 1u]) << 16u) |
                                 (static_cast<uint32_t>(bytes[ip + 2u]) << 8u) |
                                 static_cast<uint32_t>(bytes[ip + 3u]);
          const uint8_t id_len = ver < 1 ? 2u : 4u;
          const uint8_t idx_len = (flags & 1u) ? 2u : 1u;
          const uint32_t entry_count = be32(bytes.data() + ip + 4u);
          size_t m = ip + 8u;
          for (uint32_t e = 0; e < entry_count && m + id_len + 1u <= ie; ++e) {
            const uint32_t item_id = static_cast<uint32_t>(read_be_uint(bytes.data() + m, id_len));
            m += id_len;
            const uint8_t assoc_count = bytes[m++];
            std::vector<uint32_t> indices;
            for (uint8_t a = 0; a < assoc_count && m + idx_len <= ie; ++a, m += idx_len) {
              const uint32_t raw = static_cast<uint32_t>(read_be_uint(bytes.data() + m, idx_len));
              const uint32_t idx = idx_len == 2u ? (raw & 0x7fffu) : (raw & 0x7fu);
              if (idx > 0u) indices.push_back(idx);
            }
            if (!indices.empty()) out.ipma.emplace_back(item_id, std::move(indices));
          }
        }
      }
    }
  }
  return true;
}

static bool extract_iloc_item_prefix(const std::vector<uint8_t>& bytes,
                                     const MetaPrimaryInfo& meta,
                                     uint32_t target_id,
                                     size_t max_bytes,
                                     std::vector<uint8_t>& out_prefix) {
  out_prefix.clear();
  const auto& p = meta.iloc_payload;
  if (p.size() < 8u) return false;
  const uint8_t ver = p[0];
  const uint8_t offset_size = (p[4] >> 4u) & 0x0fu;
  const uint8_t length_size = p[4] & 0x0fu;
  const uint8_t base_offset_size = (p[5] >> 4u) & 0x0fu;
  const uint8_t index_size = (ver == 1 || ver == 2) ? (p[5] & 0x0fu) : 0u;
  const auto valid_field_size = [](uint8_t s) { return s == 0 || s == 4 || s == 8; };
  if (!valid_field_size(offset_size) || !valid_field_size(length_size) ||
      !valid_field_size(base_offset_size) || !valid_field_size(index_size)) {
    return false;
  }
  size_t off = 6u;
  uint32_t item_count = 0;
  if (ver < 2) {
    if (off + 2u > p.size()) return false;
    item_count = static_cast<uint32_t>(read_be_uint(p.data() + off, 2u));
    off += 2u;
  } else {
    if (off + 4u > p.size()) return false;
    item_count = be32(p.data() + off);
    off += 4u;
  }
  const uint8_t id_len = ver < 2 ? 2u : 4u;
  for (uint32_t i = 0; i < item_count; ++i) {
    if (off + id_len > p.size()) return false;
    const uint32_t item_id = static_cast<uint32_t>(read_be_uint(p.data() + off, id_len));
    off += id_len;
    uint8_t construction_method = 0;
    if (ver == 1 || ver == 2) {
      if (off + 2u > p.size()) return false;
      construction_method = p[off + 1u] & 0x0fu;
      off += 2u;
    }
    if (off + 2u + base_offset_size + 2u > p.size()) return false;
    off += 2u;  // data_reference_index
    const uint64_t base_offset = read_be_uint(p.data() + off, base_offset_size);
    off += base_offset_size;
    const uint16_t extent_count = static_cast<uint16_t>(read_be_uint(p.data() + off, 2u));
    off += 2u;
    const size_t ext_size = static_cast<size_t>(index_size) + offset_size + length_size;
    if (ext_size > 0 && extent_count > (p.size() - off) / ext_size) return false;
    if (item_id == target_id) {
      for (uint16_t e = 0; e < extent_count && out_prefix.size() < max_bytes; ++e) {
        size_t q = off + static_cast<size_t>(e) * ext_size + index_size;
        const uint64_t ext_offset = read_be_uint(p.data() + q, offset_size);
        const uint64_t ext_length = read_be_uint(p.data() + q + offset_size, length_size);
        uint64_t abs_off = 0;
        size_t region_end = bytes.size();
        if (construction_method == 0) {
          if (base_offset > std::numeric_limits<uint64_t>::max() - ext_offset) return false;
          abs_off = base_offset + ext_offset;
        } else if (construction_method == 1 && meta.has_idat) {
          if (base_offset > std::numeric_limits<uint64_t>::max() - ext_offset) return false;
          const uint64_t rel = base_offset + ext_offset;
          if (rel > meta.idat_size) return false;
          abs_off = meta.idat_off + rel;
          region_end = meta.idat_off + meta.idat_size;
        } else {
          return false;
        }
        if (abs_off >= region_end) return false;
        const size_t avail = region_end - static_cast<size_t>(abs_off);
        const size_t take = length_size == 0 ? avail : static_cast<size_t>(std::min<uint64_t>(ext_length, avail));
        const size_t want = std::min(take, max_bytes - out_prefix.size());
        out_prefix.insert(out_prefix.end(), bytes.data() + static_cast<size_t>(abs_off),
                          bytes.data() + static_cast<size_t>(abs_off) + want);
      }
      return !out_prefix.empty();
    }
    off += static_cast<size_t>(extent_count) * ext_size;
  }
  return false;
}

static bool find_item_property(const MetaPrimaryInfo& meta, uint32_t item_id,
                               const char type4[4], IsoItemRange& out) {
  for (const auto& entry : meta.ipma) {
    if (entry.first != item_id) continue;
    for (const uint32_t idx1 : entry.second) {
      if (idx1 == 0 || idx1 > meta.props.size()) continue;
      const auto& prop = meta.props[idx1 - 1u];
      if (std::memcmp(prop.type.data(), type4, 4u) == 0) {
        out = prop.range;
        return true;
      }
    }
  }
  return false;
}

static void parse_av1c_box(const uint8_t* config, size_t config_len,
                           SourceInfo& info, VuiNclx& vui) {
  if (config_len < 4u) return;
  const uint8_t profile = static_cast<uint8_t>((config[1] >> 5) & 0x07);
  const uint8_t flags = config[2];
  const bool high_bitdepth = (flags & 0x40) != 0;
  const bool twelve_bit = (flags & 0x20) != 0;
  const bool monochrome = (flags & 0x10) != 0;
  const bool subsampling_x = (flags & 0x08) != 0;
  const bool subsampling_y = (flags & 0x04) != 0;
  info.codec = "AV1";
  info.profile = profile == 0 ? "AV1 Main" : profile == 1 ? "AV1 High" : "AV1 Professional";
  info.bit_depth = high_bitdepth ? (twelve_bit ? 12u : 10u) : 8u;
  info.chroma = monochrome ? "monochrome" :
                !subsampling_x && !subsampling_y ? "4:4:4" :
                subsampling_x && !subsampling_y ? "4:2:2" :
                !subsampling_x && subsampling_y ? "4:4:0" : "4:2:0";
  if (config_len > 4u) {
    vui = parse_av1_config_vui(config + 4u, config_len - 4u);
  }
}

static void parse_hvcc_box(const uint8_t* h, size_t h_len,
                           SourceInfo& info, VuiNclx& vui) {
  if (h_len < 22u) return;
  const uint8_t profile_idc = h[1] & 0x1f;
  info.profile = profile_idc == 4 ? "HEVC Range Extensions" : "HEVC profile " + std::to_string(profile_idc);
  const uint8_t chroma = h[16] & 0x03;
  info.chroma = chroma == 1 ? "4:2:0" : chroma == 2 ? "4:2:2" : chroma == 3 ? "4:4:4" : "monochrome";
  info.bit_depth = static_cast<uint32_t>(8 + (h[17] & 0x07));
  info.codec = "HEVC";
  // Parse SPS NAL inside hvcC (ISO/IEC 14496-15) to capture bitstream-only VUI before YUV->RGB.
  if (h_len > 23) {
    const uint8_t num_arrays = h[22];
    size_t p = 23;
    for (uint8_t a = 0; a < num_arrays && p + 3 <= h_len; ++a) {
      const uint8_t nal_type = h[p] & 0x3fu;
      const uint16_t num_nalus = static_cast<uint16_t>((h[p + 1] << 8u) | h[p + 2]);
      p += 3;
      for (uint16_t k = 0; k < num_nalus && p + 2 <= h_len; ++k) {
        const uint16_t nal_len = static_cast<uint16_t>((h[p] << 8u) | h[p + 1]);
        p += 2;
        if (p + nal_len > h_len) { p = h_len; break; }
        if (nal_type == 33 && !vui.present) {
          HevcVuiInfo hv{};
          if (try_parse_hevc_sps_vui(h + p, nal_len, hv)) {
            vui.present = true;
            if (hv.has_primaries) vui.primaries = hv.primaries;
            if (hv.has_transfer) vui.transfer = hv.transfer;
            if (hv.has_matrix) vui.matrix = hv.matrix;
            if (hv.has_range) { vui.full_range = hv.full_range; vui.range_known = true; }
          }
        }
        p += nal_len;
      }
    }
  }
}

static VuiNclx inspect_container_bits(const std::vector<uint8_t>& bytes, SourceInfo& info,
                                      uint32_t primary_item_id) {
  VuiNclx vui;
  if (bytes.size() >= 12 && std::memcmp(bytes.data() + 4, "ftyp", 4) == 0) {
    info.container_brand.assign(reinterpret_cast<const char*>(bytes.data() + 8), 4);
    const uint32_t size = be32(bytes.data());
    if (size >= 16 && size <= bytes.size()) {
      for (size_t offset = 16; offset + 4 <= size; offset += 4) {
        if (std::memcmp(bytes.data() + offset, "tmap", 4) == 0) {
          info.gain_map_present = true;
          info.asset_kind = "gain-map-hdr";
        }
      }
    }
  }

  MetaPrimaryInfo meta;
  if (parse_meta_box(bytes, meta)) {
    const uint32_t root_id = primary_item_id ? primary_item_id : meta.pitm_id;
    std::vector<uint32_t> candidates;
    if (root_id) {
      candidates.push_back(root_id);
      uint32_t cur = root_id;
      for (int depth = 0; depth < 8; ++depth) {
        uint32_t next = 0;
        for (const auto& ref : meta.dimg_refs) {
          if (ref.first == cur && !ref.second.empty()) {
            next = ref.second.front();
            break;
          }
        }
        if (next == 0 || std::find(candidates.begin(), candidates.end(), next) != candidates.end()) {
          break;
        }
        candidates.push_back(next);
        cur = next;
      }
    }
    IsoItemRange prop_range{};
    uint32_t matched_id = 0;
    for (const uint32_t cid : candidates) {
      if (find_item_property(meta, cid, "hvcC", prop_range)) {
        matched_id = cid;
        parse_hvcc_box(bytes.data() + prop_range.offset, prop_range.length, info, vui);
        break;
      }
      if (find_item_property(meta, cid, "av1C", prop_range)) {
        matched_id = cid;
        parse_av1c_box(bytes.data() + prop_range.offset, prop_range.length, info, vui);
        break;
      }
    }
    if (info.codec == "AV1" && !vui.present && matched_id != 0) {
      // Locate the primary item (or its first grid tile) strictly via iloc; never scan raw mdat.
      std::vector<uint8_t> item_prefix;
      if (extract_iloc_item_prefix(bytes, meta, matched_id, 65536u, item_prefix)) {
        auto candidate = parse_av1_config_vui(item_prefix.data(), item_prefix.size());
        if (candidate.present && candidate.primaries <= 22 &&
            candidate.transfer <= 22 && candidate.matrix <= 22) {
          vui = candidate;
        }
      }
    }
  }
  // Only a property bound to the primary item (or its grid tile) can
  // describe its VUI. A raw hvcC/av1C match can belong to a thumbnail.
  return vui;
}

OpenedHeif open_heif_bytes(std::vector<uint8_t> bytes) {
  ContextPtr context(heif_context_alloc());
  if (!context) throw std::bad_alloc();
  heif_context_set_max_decoding_threads(context.get(), codec_background_workers());
  require_heif(heif_context_read_from_memory_without_copy(
                   context.get(), bytes.data(), bytes.size(), nullptr),
               "read HEIF");
  heif_image_handle* raw = nullptr;
  require_heif(heif_context_get_primary_image_handle(context.get(), &raw), "get primary image");
  return {std::move(bytes), std::move(context), HandlePtr(raw)};
}

OpenedHeif open_heif(const std::filesystem::path& path) {
  return open_heif_bytes(read_file(path));
}

void load_heif_metadata(const heif_image_handle* handle, SourceInfo& info,
                        std::vector<uint8_t>* exif, std::vector<uint8_t>* xmp) {
  info.exif_status = "absent";
  info.xmp_status = "absent";
  const int count = heif_image_handle_get_number_of_metadata_blocks(handle, nullptr);
  std::vector<heif_item_id> ids(static_cast<size_t>(std::max(count, 0)));
  const int got = ids.empty() ? 0 : heif_image_handle_get_list_of_metadata_block_IDs(handle, nullptr, ids.data(), count);
  for (int i = 0; i < got; ++i) {
    const char* type = heif_image_handle_get_metadata_type(handle, ids[static_cast<size_t>(i)]);
    const char* content = heif_image_handle_get_metadata_content_type(handle, ids[static_cast<size_t>(i)]);
    const bool is_exif = type && std::strcmp(type, "Exif") == 0;
    const bool is_xmp = (type && std::strcmp(type, "mime") == 0 && content &&
                         (std::strstr(content, "rdf") || std::strstr(content, "xml")));
    info.exif_present = info.exif_present || is_exif;
    info.xmp_present = info.xmp_present || is_xmp;
    if (is_exif) info.exif_status = "present";
    if (is_xmp) info.xmp_status = "present";
    auto* target = is_exif ? exif : is_xmp ? xmp : nullptr;
    if (target && target->empty()) {
      target->resize(heif_image_handle_get_metadata_size(handle, ids[static_cast<size_t>(i)]));
      if (!target->empty()) {
        const heif_error error = heif_image_handle_get_metadata(
            handle, ids[static_cast<size_t>(i)], target->data());
        if (error.code != heif_error_Ok) {
          target->clear();
          if (is_exif) info.exif_status = "read-error";
          if (is_xmp) info.xmp_status = "read-error";
        }
      }
    }
  }
}

static SourceInfo inspect_opened_impl(const std::filesystem::path& path, const OpenedHeif& opened,
                                      std::vector<uint8_t>* embedded_icc,
                                      IccSignal* out_icc_signal,
                                      SdrColorEncoding* out_sdr_color, Aperture& crop) {
  SourceInfo info;
  info.path = path;
  heif_storage_size(opened.context.get(), opened.handle.get(), info.width, info.height);
  info.bit_depth = static_cast<uint32_t>(std::max(heif_image_handle_get_luma_bits_per_pixel(opened.handle.get()), 0));

  read_heif_tiling(opened.handle.get(), info);

  heif_color_profile_nclx* raw_nclx = nullptr;
  const heif_error color_error = heif_image_handle_get_nclx_color_profile(opened.handle.get(), &raw_nclx);
  NclxPtr nclx(raw_nclx);
  if (color_error.code == heif_error_Ok && nclx) {
    info.native_color_present = true;
    info.native_primaries = static_cast<uint16_t>(nclx->color_primaries);
    info.native_transfer = static_cast<uint16_t>(nclx->transfer_characteristics);
    info.native_matrix = static_cast<uint16_t>(nclx->matrix_coefficients);
    info.native_full_range = nclx->full_range_flag != 0;
    info.native_range_known = true;
    info.native_color_description = "CICP / NCLX";
  }
  std::vector<uint8_t> source_exif;
  load_heif_metadata(opened.handle.get(), info, &source_exif, nullptr);
  const size_t raw_profile_size = heif_image_handle_get_raw_color_profile_size(opened.handle.get());
  std::vector<uint8_t> raw_profile(raw_profile_size);
  if (!raw_profile.empty()) {
    const heif_error raw_error = heif_image_handle_get_raw_color_profile(
        opened.handle.get(), raw_profile.data());
    if (raw_error.code != heif_error_Ok) raw_profile.clear();
  }
  const auto parsed_icc = parse_icc_signal(raw_profile.data(), raw_profile.size());
  store_icc_signal(info, parsed_icc);
  if (out_icc_signal) *out_icc_signal = parsed_icc;
  const auto geometry = heif_geometry(opened.context.get(), opened.handle.get(), info.width, info.height);
  info.original_orientation = geometry.orientation;
  crop = geometry.crop;
  const bool exif_orientation = orientation::has_exif_orientation(source_exif);
  if (info.original_orientation == 1 && exif_orientation) {
    info.original_orientation = orientation::read_exif_orientation(source_exif);
  }
  info.orientation_status = (info.original_orientation != 1 || exif_orientation)
      ? "present" : "absent";
  info.orientation_normalized = true;
  const heif_item_id primary_item_id = heif_image_handle_get_item_id(opened.handle.get());
  const VuiNclx vui = inspect_container_bits(opened.bytes, info, primary_item_id);
  info.has_alpha = heif_image_handle_has_alpha_channel(opened.handle.get()) != 0;
  if (vui.present) {
    if (!info.native_color_present) {
      info.native_color_present = (vui.primaries != 2 || vui.transfer != 2 || vui.matrix != 2);
      info.native_primaries = vui.primaries;
      info.native_transfer = vui.transfer;
      info.native_matrix = vui.matrix;
      if (vui.range_known) {
        info.native_full_range = vui.full_range;
        info.native_range_known = true;
      }
      info.native_color_description = "Bitstream VUI (AV1/HEVC)";
    } else {
      if (info.native_primaries == 2 && vui.primaries != 2) info.native_primaries = vui.primaries;
      if (info.native_transfer == 2 && vui.transfer != 2) info.native_transfer = vui.transfer;
      if (info.native_matrix == 2 && vui.matrix != 2) info.native_matrix = vui.matrix;
      if (!info.native_range_known && vui.range_known) {
        info.native_full_range = vui.full_range;
        info.native_range_known = true;
      }
    }
  }
  info.color_model = info.chroma == "monochrome" ? "Gray"
      : (info.native_color_present && info.native_matrix == 0) ? "RGB" : "YCbCr";
  info.format = info.container_brand == "avif" ? "AVIF" : "HEIF/HIF";
  resolve_color_signaling(info, false);
#if defined(_WIN32) || defined(__ANDROID__)
  if (info.asset_kind != "direct-hdr" && !info.gain_map_present && !raw_profile.empty()) {
    std::array<double, 9> test_m{};
    std::array<double, 3> test_w{};
    if (parsed_icc.valid && !parsed_icc.is_cmyk && hdr_transfer(parsed_icc.transfer) &&
        (parsed_icc.is_gray || icc_rgb_to_rec2020_and_luma(raw_profile, test_m, test_w))) {
      // Do not treat unspecified container primaries (0/2) or container range
      // without ICC CICP as a conflict against an embedded HDR matrix/TRC ICC.
      const bool primaries_conflict = info.native_primaries != 0 && info.native_primaries != 2 &&
          info.native_primaries != parsed_icc.primaries;
      const bool transfer_conflict = info.native_transfer != 0 && info.native_transfer != 2 &&
          info.native_transfer != parsed_icc.transfer;
      const bool range_conflict = info.native_range_known && parsed_icc.cicp_present &&
          info.native_full_range != parsed_icc.full_range;
      const bool native_conflict = info.native_color_present &&
          (primaries_conflict || transfer_conflict || range_conflict);
      info.asset_kind = "direct-hdr";
      info.transfer = parsed_icc.transfer;
      info.transfer_kind = public_transfer_kind(parsed_icc.transfer);
      info.primaries = parsed_icc.primaries;
      info.matrix = info.native_color_present ? info.native_matrix : info.matrix;
      info.full_range = info.native_range_known ? info.native_full_range : true;
      info.range_known = true;
      info.color_signaling_conflict = native_conflict;
      info.resolved_signaling_source = native_conflict ? "Conflict" : "ICC";
      if (native_conflict) {
        info.signal_warning = "Native container/VUI color signaling conflicts with embedded HDR ICC profile";
      }
    }
  }
  if (info.asset_kind == "non-HDR" && !info.gain_map_present && info.native_color_present &&
      hdr_transfer(info.native_transfer) && !specified_cicp(info.native_primaries)) {
    // A missing gamut is not evidence for SDR. Keep the transfer, and let
    // the decoded NCLX fill in the gamut only if it supplies a real value.
    info.primaries = info.native_primaries;
    info.transfer = info.native_transfer;
    info.transfer_kind = public_transfer_kind(info.transfer);
    info.resolved_signaling_source = "Native";
    info.asset_kind = "direct-hdr";
    info.signal_warning = "HDR transfer with unspecified color primaries; gamut conversion skipped";
  }
  if (info.asset_kind == "non-HDR") {
    const uint16_t stored_matrix = info.native_color_present && info.native_matrix != 2
        ? info.native_matrix : info.native_primaries == 9 ? 9 : 6;
    const auto sdr = sdr_input_color(info, raw_profile);
    if (out_sdr_color) *out_sdr_color = sdr;
    if (info.native_range_known) {
      info.full_range = info.native_full_range;
      info.range_known = true;
    }
    info.matrix = stored_matrix;
  }
#else
  (void)out_sdr_color;
#endif
  if (embedded_icc) *embedded_icc = std::move(raw_profile);
  info.color_signal_kind = info.resolved_signaling_source;
  info.pixel_format = info.chroma == "monochrome" ? "monochrome"
      : info.color_model == "RGB" ? ("RGB " + info.chroma)
      : ("YCbCr " + info.chroma);
  if (!info.icc_description.empty()) info.profile = info.icc_description;
  if (info.codec.empty()) info.codec = info.container_brand == "avif" ? "AV1" : "HEIF";
  if (info.profile.empty()) info.profile = "unknown";
  if (info.chroma.empty()) info.chroma = "unknown";
  return info;
}

SourceInfo inspect_opened(const std::filesystem::path& path, const OpenedHeif& opened,
                          std::vector<uint8_t>* embedded_icc) {
  Aperture crop{};
  auto info = inspect_opened_impl(path, opened, embedded_icc, nullptr, nullptr, crop);
  info.width = crop.width;
  info.height = crop.height;
  return info;
}

static bool supported_ycbcr_matrix(uint16_t matrix) {
  switch (matrix) {
    case 0: case 1: case 2: case 4: case 5: case 6: case 7: case 8: case 9:
      return true;
    default:
      return false;
  }
}

// libheif defaults unspecified container matrices (MC=2 or absent nclx) to BT.601
// and can mis-decode YCgCo (MC=8) or clip signed xvYCC/BT.1361 RGB to [0, 1].
// Decode raw YCbCr planes and apply the exact H.273 matrix/range here.
static void read_ycbcr_to_rgb16(heif_image* image, DecodedImage& result,
                                uint16_t matrix, bool full_range, bool keep_alpha,
                                std::vector<float>* floating_rgb,
                                std::atomic_bool* cancel, ThumbnailTarget::Grid grid) {
  if (!supported_ycbcr_matrix(matrix)) {
    throw std::runtime_error("unsupported YCbCr matrix coefficients: " + std::to_string(matrix));
  }
  struct Plane {
    const uint8_t* data = nullptr;
    int stride = 0;
    uint32_t width = 0, height = 0, bits = 0;
    uint16_t sample(uint32_t x, uint32_t y) const {
      const auto* row = data + static_cast<size_t>(y) * stride;
      uint16_t value = 0;
      if (bits > 8) std::memcpy(&value, row + x * 2u, sizeof(value));
      else value = row[x];
      return value;
    }
  };
  const auto plane = [image](heif_channel channel) {
    Plane plane_data;
    plane_data.data = heif_image_get_plane_readonly(image, channel, &plane_data.stride);
    plane_data.width = static_cast<uint32_t>(std::max(0, heif_image_get_width(image, channel)));
    plane_data.height = static_cast<uint32_t>(std::max(0, heif_image_get_height(image, channel)));
    plane_data.bits = static_cast<uint32_t>(std::max(0, heif_image_get_bits_per_pixel_range(image, channel)));
    return plane_data;
  };
  const auto y = plane(heif_channel_Y), cb = plane(heif_channel_Cb), cr = plane(heif_channel_Cr);
  const auto alpha = plane(heif_channel_Alpha);
  const uint32_t w = result.info.width, h = result.info.height;
  const auto valid_plane = [](const Plane& pl, uint32_t expected_w, uint32_t expected_h) {
    if (!pl.data || pl.stride <= 0 || pl.width != expected_w || pl.height != expected_h ||
        pl.bits < 8 || pl.bits > 16) return false;
    const size_t row_bytes = static_cast<size_t>(pl.width) * (pl.bits > 8 ? 2u : 1u);
    return static_cast<size_t>(pl.stride) >= row_bytes;
  };
  if (!valid_plane(y, w, h) || !cb.width || !cb.height ||
      cb.width != cr.width || cb.height != cr.height ||
      !valid_plane(cb, cb.width, cb.height) || !valid_plane(cr, cr.width, cr.height) ||
      cb.bits != y.bits || cr.bits != y.bits ||
      ((keep_alpha || alpha.data) && !valid_plane(alpha, w, h))) {
    throw std::runtime_error("invalid YCbCr plane");
  }
  const uint32_t sx = cb.width == w ? 1u : 2u, sy = cb.height == h ? 1u : 2u;
  if (cb.width != (w + sx - 1u) / sx || cb.height != (h + sy - 1u) / sy) {
    throw std::runtime_error("unsupported YCbCr subsampling");
  }
  const double scale = 1u << (y.bits - 8u);
  const double full_max = (1u << y.bits) - 1u;
  const double y_offset = full_range ? 0.0 : 16.0 * scale;
  const double y_span = full_range ? full_max : 219.0 * scale;
  const double c_offset = 128.0 * scale;
  const double c_span = full_range ? full_max : 224.0 * scale;
  double kr = 0.299, kb = 0.114;  // BT.601 default for unspecified MC=2
  switch (matrix) {
    case 1: kr = 0.2126; kb = 0.0722; break;  // BT.709
    case 4: kr = 0.3000; kb = 0.1100; break;  // FCC
    case 5:
    case 6: kr = 0.2990; kb = 0.1140; break;  // BT.470BG / SMPTE 170M
    case 7: kr = 0.2120; kb = 0.0870; break;  // SMPTE 240M
    case 9: kr = 0.2627; kb = 0.0593; break;  // BT.2020 NCL
    case 2:
      if (result.info.primaries == 9) { kr = 0.2627; kb = 0.0593; }
      break;
    default:
      break;
  }
  const double kg = 1.0 - kr - kb;
  const double cr_to_r = 2.0 * (1.0 - kr);
  const double cb_to_b = 2.0 * (1.0 - kb);
  const bool identity_gbr = (matrix == 0);
  const bool is_ycgco = (matrix == 8);
  const bool associated = heif_image_is_premultiplied_alpha(image) != 0;
  const auto code16 = [](double x) {
    return static_cast<uint16_t>(std::lround(std::clamp(x, 0.0, 1.0) * 65535.0));
  };
  const size_t pixels = size_t(grid.width) * grid.height;
  if (floating_rgb) floating_rgb->resize(pixels * 3u);
  else result.rgb.resize(pixels * 3u);
  const bool store_alpha = keep_alpha && alpha.data != nullptr;
  if (store_alpha) result.alpha.resize(pixels);
  std::vector<uint32_t> columns;
  if (grid.width != w) {
    columns.resize(grid.width);
    for (uint32_t x = 0; x < grid.width; ++x) columns[x] = grid.center(x, w, grid.width);
  }
  const bool direct_chroma = (sx == 1u && sy == 1u);
  std::vector<uint32_t> x0_lut, x1_lut;
  std::vector<double> tx_lut;
  if (!direct_chroma) {
    x0_lut.resize(w);
    x1_lut.resize(w);
    tx_lut.resize(w);
    const double max_cx = static_cast<double>(cb.width - 1u);
    for (uint32_t col = 0; col < w; ++col) {
      const double fx = sx == 1u ? static_cast<double>(col) : (static_cast<double>(col) + 0.5) / sx - 0.5;
      const double cx = std::clamp(fx, 0.0, max_cx);
      const uint32_t x0 = static_cast<uint32_t>(std::floor(cx));
      x0_lut[col] = x0;
      x1_lut[col] = std::min(x0 + 1u, cb.width - 1u);
      tx_lut[col] = cx - x0;
    }
  }
  const auto sample_bilinear = [](const Plane& pl, uint32_t x0, uint32_t x1, double tx,
                                  uint32_t y0, uint32_t y1, double ty) -> double {
    const double v00 = pl.sample(x0, y0);
    const double v10 = pl.sample(x1, y0);
    const double v01 = pl.sample(x0, y1);
    const double v11 = pl.sample(x1, y1);
    const double top = v00 * (1.0 - tx) + v10 * tx;
    const double bot = v01 * (1.0 - tx) + v11 * tx;
    return top * (1.0 - ty) + bot * ty;
  };
  const double max_cy = static_cast<double>(cb.height - 1u);
  parallel_row_blocks(grid.height, grid.width,
                      [&](size_t row_begin, size_t row_end) {
    for (size_t row_idx = row_begin; row_idx < row_end; ++row_idx) {
      if ((row_idx & 31u) == 0u && cancel && cancel->load()) return;
      const uint32_t row = grid.center(static_cast<uint32_t>(row_idx), h, grid.height);
      uint32_t y0 = row, y1 = row;
      double ty = 0.0;
      if (!direct_chroma) {
        const double fy = sy == 1u ? static_cast<double>(row) : (static_cast<double>(row) + 0.5) / sy - 0.5;
        const double cy = std::clamp(fy, 0.0, max_cy);
        y0 = static_cast<uint32_t>(std::floor(cy));
        y1 = std::min(y0 + 1u, cb.height - 1u);
        ty = cy - y0;
      }
      for (uint32_t x = 0; x < grid.width; ++x) {
        const uint32_t col = columns.empty() ? x : columns[x];
        const auto p = row_idx * grid.width + x;
        double cb_val = 0.0, cr_val = 0.0;
        if (direct_chroma) {
          cb_val = cb.sample(col, row);
          cr_val = cr.sample(col, row);
        } else {
          const uint32_t x0 = x0_lut[col];
          const uint32_t x1 = x1_lut[col];
          const double tx = tx_lut[col];
          cb_val = sample_bilinear(cb, x0, x1, tx, y0, y1, ty);
          cr_val = sample_bilinear(cr, x0, x1, tx, y0, y1, ty);
        }
        double red = 0.0, green = 0.0, blue = 0.0;
        if (identity_gbr) {
          green = (y.sample(col, row) - y_offset) / y_span;
          blue = (cb_val - y_offset) / y_span;
          red = (cr_val - y_offset) / y_span;
        } else if (is_ycgco) {
          // ITU-T H.273 YCgCo inverse: t = Y - Cg; R = t + Co; G = Y + Cg; B = t - Co.
          const double luma = (y.sample(col, row) - y_offset) / y_span;
          const double cg = (cb_val - c_offset) / c_span;
          const double co = (cr_val - c_offset) / c_span;
          const double t = luma - cg;
          red = t + co;
          green = luma + cg;
          blue = t - co;
        } else {
          const double luma = (y.sample(col, row) - y_offset) / y_span;
          const double blue_diff = (cb_val - c_offset) / c_span;
          const double red_diff = (cr_val - c_offset) / c_span;
          red = luma + cr_to_r * red_diff;
          blue = luma + cb_to_b * blue_diff;
          green = (luma - kr * red - kb * blue) / kg;
        }
        const double a = alpha.data ? alpha.sample(col, row) / static_cast<double>((1u << alpha.bits) - 1u) : 1.0;
        const double unassociate = associated ? (a > 1e-6 ? 1.0 / a : 0.0) : 1.0;
        if (floating_rgb) {
          double r_out = red * unassociate;
          double g_out = green * unassociate;
          double b_out = blue * unassociate;
          if (associated) {
            r_out = std::clamp(r_out, -2.0, 2.0);
            g_out = std::clamp(g_out, -2.0, 2.0);
            b_out = std::clamp(b_out, -2.0, 2.0);
          }
          (*floating_rgb)[p * 3u] = static_cast<float>(r_out);
          (*floating_rgb)[p * 3u + 1u] = static_cast<float>(g_out);
          (*floating_rgb)[p * 3u + 2u] = static_cast<float>(b_out);
        } else {
          result.rgb[p * 3u] = code16(red * unassociate);
          result.rgb[p * 3u + 1u] = code16(green * unassociate);
          result.rgb[p * 3u + 2u] = code16(blue * unassociate);
        }
        if (store_alpha) result.alpha[p] = code16(a);
      }
    }
  });
  check_cancel(cancel);
}

static void read_heif_interleaved(heif_image* image, DecodedImage& result,
                                  int source_bits, bool with_alpha, std::atomic_bool* cancel) {
  const uint32_t channels = with_alpha ? 4u : 3u;
  if (source_bits < 1 || source_bits > 16 ||
      heif_image_get_width(image, heif_channel_interleaved) != static_cast<int>(result.info.width) ||
      heif_image_get_height(image, heif_channel_interleaved) != static_cast<int>(result.info.height))
    throw std::runtime_error("invalid HEIF RGB plane precision or dimensions");
  const uint32_t max_code = (1u << source_bits) - 1u;
  int stride = 0;
  const auto* plane = heif_image_get_plane_readonly(image, heif_channel_interleaved, &stride);
  if (!plane || stride <= 0 || size_t(stride) < size_t(result.info.width) * channels * 2u) {
    throw std::runtime_error("invalid RGB16 decode plane");
  }
  const bool associated = with_alpha && heif_image_is_premultiplied_alpha(image);
  if (with_alpha) result.alpha.resize(static_cast<size_t>(result.info.width) * result.info.height);
  const size_t row_samples = static_cast<size_t>(result.info.width) * 3u;
  parallel_row_blocks(static_cast<size_t>(result.info.height), static_cast<size_t>(result.info.width),
                      [&](size_t row_begin, size_t row_end) {
    for (size_t y = row_begin; y < row_end; ++y) {
      if ((y & 31u) == 0u && cancel && cancel->load()) return;
      const auto* source = reinterpret_cast<const uint16_t*>(plane + y * stride);
      auto* target = result.rgb.data() + y * row_samples;
      if (with_alpha) {
        auto* alpha = result.alpha.data() + y * result.info.width;
        for (uint32_t x = 0; x < result.info.width; ++x) {
          const uint32_t a = std::min<uint32_t>(source[x * 4u + 3u], max_code);
          alpha[x] = static_cast<uint16_t>((a * 65535u + max_code / 2u) / max_code);
          const uint32_t divisor = associated ? a : max_code;
          for (size_t c = 0; c < 3; ++c) {
            const uint32_t value = std::min<uint32_t>(source[x * 4u + c], divisor);
            target[x * 3u + c] = divisor ? static_cast<uint16_t>((value * 65535u + divisor / 2u) / divisor) : 0u;
          }
        }
      } else if (max_code < 65535u) {
        for (size_t i = 0; i < row_samples; ++i) {
          target[i] = static_cast<uint16_t>((std::min<uint32_t>(source[i], max_code) * 65535u + max_code / 2u) / max_code);
        }
      } else {
        std::memcpy(target, source, row_samples * sizeof(uint16_t));
      }
    }
  });
  check_cancel(cancel);
}

static DecodedImage decode_direct_hdr_opened(const std::filesystem::path& path,
                                             OpenedHeif opened,
                                             const ProgressCallback& progress,
                                             std::atomic_bool* cancel, DecodeOptions decode = {},
                                             ThumbnailTarget thumbnail = {}) {
  const auto decode_start = Clock::now();
  DecodedImage result;
  std::vector<uint8_t> raw_profile;
  IccSignal parsed_icc;
  Aperture crop{};
#if defined(_WIN32) || defined(__ANDROID__)
  SdrColorEncoding sdr_color;
  result.info = inspect_opened_impl(path, opened, &raw_profile, &parsed_icc, &sdr_color, crop);
  if (!sdr_color.icc.empty()) sdr_color.icc = raw_profile;
#else
  result.info = inspect_opened_impl(path, opened, &raw_profile, &parsed_icc, nullptr, crop);
#endif
  if (result.info.gain_map_present) {
    throw std::runtime_error("gain-map HEIF/AVIF detected; direct primary-image decode would discard HDR intent");
  }
  const bool direct_pq = result.info.asset_kind == "direct-hdr" && result.info.transfer == 16;
  bool direct_hlg = result.info.asset_kind == "direct-hdr" && result.info.transfer == 18;
  bool is_sdr = !direct_pq && !direct_hlg;
#if !defined(_WIN32) && !defined(__ANDROID__)
  if (is_sdr) {
    return result;
  }
#endif
  // Check the raw container nclx before VUI merging: if container omits nclx
  // or leaves matrix unspecified (MC=2), libheif defaults YCbCr->RGB to BT.601
  // instead of using the bitstream VUI matrix/range we resolved in Inspector.
  bool container_nclx_present = false;
  uint16_t container_matrix = 2;
  {
    heif_color_profile_nclx* raw_container_nclx = nullptr;
    if (heif_image_handle_get_nclx_color_profile(opened.handle.get(), &raw_container_nclx).code == heif_error_Ok &&
        raw_container_nclx) {
      container_nclx_present = true;
      container_matrix = static_cast<uint16_t>(raw_container_nclx->matrix_coefficients);
      heif_nclx_color_profile_free(raw_container_nclx);
    }
  }
#if defined(_WIN32) || defined(__ANDROID__)
  const bool is_signed_sdr_transfer = is_sdr &&
      (sdr_color.transfer == 11 || sdr_color.transfer == 12);
  std::vector<float> floating_rgb;
#else
  const bool is_signed_sdr_transfer = false;
#endif
  const bool has_alpha = result.info.has_alpha;
  heif_colorspace preferred_cs = heif_colorspace_undefined;
  heif_chroma preferred_chroma = heif_chroma_undefined;
  const bool is_rgb_hint = result.info.color_model == "RGB" ||
      (heif_image_handle_get_preferred_decoding_colorspace(
           opened.handle.get(), &preferred_cs, &preferred_chroma).code == heif_error_Ok &&
       preferred_cs == heif_colorspace_RGB);
  const auto grid = thumbnail.grid(result.info.width, result.info.height);
  const bool subsample = grid.width < result.info.width || grid.height < result.info.height;
  const bool use_raw_ycbcr = result.info.chroma != "monochrome" &&
      (is_signed_sdr_transfer || (subsample && preferred_cs == heif_colorspace_YCbCr && !is_rgb_hint) ||
       (!is_rgb_hint &&
        (!container_nclx_present || container_matrix == 2 || container_matrix == 8 ||
         result.info.matrix == 8 || !supported_ycbcr_matrix(container_matrix) ||
         !supported_ycbcr_matrix(result.info.matrix))));
  if (!is_sdr && result.info.color_signaling_conflict) {
    report(progress, 7,
           "Color signaling conflict: preserving container/codec YUV decode while using the resolved HDR RGB interpretation");
  } else if (!is_sdr && result.info.resolved_signaling_source == "ICC") {
    report(progress, 7,
           "HDR transfer/gamut resolved from ICC; codec/VUI remains responsible for stored YUV-to-RGB decoding");
  } else if (result.info.resolved_signaling_source == "Native + ICC") {
    report(progress, 7, "Matching native and ICC HDR signaling resolved");
  }
  load_heif_metadata(opened.handle.get(), result.info, &result.exif, &result.xmp);
  check_cancel(cancel);

  OptionsPtr options(heif_decoding_options_alloc());
  if (!options) throw std::bad_alloc();
  options->convert_hdr_to_8bit = 0;
  // Decode storage raster exactly once, then apply the canonical transform to
  // RGB ourselves. This keeps base/gain/auxiliary planes on one policy and
  // prevents metadata-driven double rotation on output.
  options->ignore_transformations = 1;
  options->output_image_nclx_profile_passthrough = 1;
  // Tile workers share the budget; avoid starting another full pool per tile.
  options->num_codec_threads = result.info.is_grid ? 1 : default_worker_count();
#if defined(__EMSCRIPTEN_PTHREADS__)
  // Large AV1 frames leave less room for per-thread codec buffers in WASM.
  const uint64_t frame_pixels = static_cast<uint64_t>(result.info.width) * result.info.height;
  if (result.info.codec == "AV1" && frame_pixels > 141'000'000) {
    const int thread_limit = frame_pixels > 152'000'000 ? 4 : 8;
    options->num_codec_threads = std::min(options->num_codec_threads, thread_limit);
  }
#endif
  options->progress_user_data = cancel;
  options->cancel_decoding = [](void* user) -> int {
    return user && static_cast<std::atomic_bool*>(user)->load() ? 1 : 0;
  };

  heif_image* raw_image = nullptr;
  report(progress, 12, "Decoding " + result.info.codec + " image to RGB16");
  auto colorspace = heif_colorspace_RGB;
  auto chroma = heif_chroma_interleaved_RRGGBB_LE;
  if (has_alpha) chroma = heif_chroma_interleaved_RRGGBBAA_LE;
  if (use_raw_ycbcr) {
    colorspace = heif_colorspace_undefined;
    chroma = heif_chroma_undefined;
  }
  require_heif(heif_decode_image(opened.handle.get(), &raw_image, colorspace,
                                 chroma, options.get()), "decode HEIF RGB16");
  ImagePtr image(raw_image);
  check_cancel(cancel);

  const size_t storage_pixels = static_cast<size_t>(result.info.width) * result.info.height;
  // Always inspect decoded bitstream NCLX to fill missing/unspecified container fields
  // and preserve the real stored YUV matrix & range separately from RGB ICC interpretation.
  {
    heif_color_profile_nclx* raw = nullptr;
    const auto color_error = heif_image_get_nclx_color_profile(image.get(), &raw);
    const NclxPtr nclx(raw);
    if (color_error.code == heif_error_Ok && nclx) {
      const auto mc = static_cast<uint16_t>(nclx->matrix_coefficients);
      if (mc != 2 && (!result.info.native_color_present || result.info.native_matrix == 2)) {
        result.info.matrix = mc;
      }
      if (!result.info.native_range_known) {
        result.info.full_range = nclx->full_range_flag != 0;
        result.info.range_known = true;
      }
#if defined(_WIN32) || defined(__ANDROID__)
      const auto cp = static_cast<uint16_t>(nclx->color_primaries);
      const auto tc = static_cast<uint16_t>(nclx->transfer_characteristics);
      if (!is_sdr && !specified_cicp(result.info.primaries) && hdr_color(cp, result.info.transfer) &&
          result.info.resolved_signaling_source == "Native") {
        result.info.primaries = cp;
        result.info.signal_warning.clear();
        result.info.resolved_signaling_source = result.info.color_signal_kind = "Native + codec primaries";
      }
      if (is_sdr && sdr_color.icc.empty()) {
        const bool have_container_cp = result.info.native_color_present &&
            specified_cicp(result.info.native_primaries);
        const bool need_cp = !have_container_cp;
        const bool need_tc = !result.info.native_color_present ||
            !specified_cicp(result.info.native_transfer);
        const bool has_cp = need_cp && specified_cicp(cp);
        const bool has_tc = need_tc && specified_cicp(tc);
        if (has_cp) result.info.primaries = sdr_color.primaries = cp;
        if (has_tc) result.info.transfer = sdr_color.transfer = tc;
        if (hdr_color(result.info.primaries, result.info.transfer) ||
            (has_tc && hdr_transfer(tc) && !have_container_cp && !has_cp)) {
          if (!have_container_cp && !has_cp) {
            result.info.primaries = cp;  // Preserve unspecified cp (0/2); never keep SDR default BT.709.
            result.info.signal_warning =
                "Codec signaled HDR transfer with unspecified color primaries; gamut conversion skipped";
          }
          result.info.transfer_kind = public_transfer_kind(result.info.transfer);
          result.info.asset_kind = "direct-hdr";
          result.info.resolved_signaling_source = result.info.color_signal_kind =
              (!have_container_cp && !has_cp) ? "Codec color signaling (unspecified primaries)" : "Codec color signaling";
          direct_hlg = result.info.transfer == 18;
          is_sdr = false;
        } else if (has_cp || has_tc) {
          result.info.resolved_signaling_source = result.info.color_signal_kind =
              (has_cp && has_tc) ? "Codec color signaling" : "Codec color signaling + SDR defaults";
        }
      }
#endif
    }
  }
  if (use_raw_ycbcr && heif_image_get_colorspace(image.get()) == heif_colorspace_YCbCr) {
    const uint16_t decode_matrix = result.info.matrix != 2 ? result.info.matrix
        : (result.info.primaries == 9 ? 9u : 6u);
    if (!supported_ycbcr_matrix(decode_matrix)) {
      throw std::runtime_error("unsupported YCbCr matrix coefficients: " + std::to_string(decode_matrix));
    }
    const bool decode_full_range = result.info.range_known ? result.info.full_range : false;
#if defined(_WIN32) || defined(__ANDROID__)
    const bool keep_signed_float = is_sdr && (sdr_color.transfer == 11 || sdr_color.transfer == 12);
    read_ycbcr_to_rgb16(image.get(), result, decode_matrix, decode_full_range, has_alpha,
                        keep_signed_float ? &floating_rgb : nullptr, cancel, grid);
#else
    read_ycbcr_to_rgb16(image.get(), result, decode_matrix, decode_full_range, has_alpha, nullptr, cancel, grid);
#endif
    if (subsample) {
      crop = crop.scaled(result.info.width, result.info.height, grid.width, grid.height);
      result.info.width = grid.width;
      result.info.height = grid.height;
    }
  } else {
    if (use_raw_ycbcr) {
      image.reset();
      raw_image = nullptr;
      require_heif(heif_decode_image(opened.handle.get(), &raw_image, heif_colorspace_RGB,
          has_alpha ? heif_chroma_interleaved_RRGGBBAA_LE : heif_chroma_interleaved_RRGGBB_LE,
          options.get()), "decode HEIF RGB16");
      image.reset(raw_image);
    }
    result.rgb.resize(storage_pixels * 3u);
    const int plane_bits = heif_image_get_bits_per_pixel_range(image.get(), heif_channel_interleaved);
    read_heif_interleaved(image.get(), result, plane_bits, has_alpha, cancel);
  }
  result.timings.decode_ms = elapsed_ms(decode_start);
  // RGB and metadata are now owned by result. Release codec contexts before
  // starting the next parallel stage so their workers cannot retain the pool.
  image.reset();
  opened.handle.reset();
  opened.context.reset();
  const auto orientation_start = Clock::now();
  crop.apply(result.rgb, result.info.width, 3);
  crop.apply(result.alpha, result.info.width, 1);
#if defined(_WIN32) || defined(__ANDROID__)
  crop.apply(floating_rgb, result.info.width, 3);
#endif
  result.info.width = crop.width;
  result.info.height = crop.height;
  uint8_t canonical_transform = result.info.original_orientation;
  if (canonical_transform == 1) {
    canonical_transform = orientation::read_exif_orientation(result.exif);
    result.info.original_orientation = canonical_transform;
  }
  result.timings.orientation_ms = elapsed_ms(orientation_start);
  const auto color_start = Clock::now();
  if (is_sdr) {
#if defined(_WIN32) || defined(__ANDROID__)
    decode_sdr_rgb(result, decode, sdr_color, floating_rgb);
    std::vector<float>().swap(floating_rgb);
#endif
#if defined(_WIN32) || defined(__ANDROID__)
  } else if (decode != DecodeOptions{}) {
    SdrColorEncoding signal;
    signal.primaries = result.info.primaries;
    signal.transfer = result.info.transfer;
    if (!raw_profile.empty() && !hdr_color(signal.primaries, signal.transfer) && parsed_icc.valid)
      signal.icc = raw_profile;
    interpret_rgb(result, decode, signal);
#endif
  } else if (direct_hlg) {
    const auto hlg_weights = luminance_weights_for_primaries(result.info.primaries);
    const auto hlg_matrix = result.info.primaries == 12 ? kP3ToRec2020
        : result.info.primaries == 1 ? kRec709ToRec2020
        : rgb_to_rec2020_matrix(chromaticities_for_primaries(result.info.primaries));
    const bool need_matrix = result.info.primaries != 9 && result.info.primaries != 0 && result.info.primaries != 2;
    const auto hlg_inv_matrix = result.info.primaries == 12 ? kRec2020ToP3
        : result.info.primaries == 1 ? kRec2020ToRec709
        : need_matrix ? invert_gamut_matrix(hlg_matrix)
        : std::array<double, 9>{1, 0, 0, 0, 1, 0, 0, 0, 1};
    struct TransferErrors {
      long double squared = 0.0;
      double maximum = 0.0;
      long double pq_squared = 0.0;
      double pq_maximum = 0.0;
    };
    const auto& lut = pq_nits_lut();
    bool handled_by_icc = false;
#if defined(_WIN32) || defined(__ANDROID__)
    const bool use_hdr_icc = !raw_profile.empty() &&
        !hdr_color(result.info.primaries, result.info.transfer) &&
        parsed_icc.valid && !parsed_icc.is_cmyk && !parsed_icc.is_gray &&
        hdr_transfer(parsed_icc.transfer) &&
        (result.info.resolved_signaling_source == "ICC" ||
         result.info.resolved_signaling_source == "Conflict");
    if (use_hdr_icc) {
      handled_by_icc = convert_hdr_with_icc_to_rec2020_pq(result, raw_profile, 18);
    }
#endif
    if (!handled_by_icc) {
      const size_t pixel_count = result.rgb.size() / 3u;
      std::vector<TransferErrors> errors(default_worker_count());
      const size_t workers = parallel_indexed_blocks(pixel_count,
          [&](size_t worker, size_t begin, size_t end) {
        // Subsampled HLG commonly repeats exact RGB triples. Cache both conversions
        // and their per-channel errors, retaining the original accumulation order.
        struct Sample {
          uint64_t key = UINT64_MAX;
          std::array<uint16_t, 3> pq;
          std::array<double, 3> pq_error, error;
        };
        constexpr unsigned cache_bits = 12;
        std::vector<Sample> cache(1u << cache_bits);
        TransferErrors local;
        for (size_t p = begin; p < end; ++p) {
          if ((p & 16383u) == 0) check_cancel(cancel);
          auto* rgb = result.rgb.data() + p * 3;
          const uint64_t key = uint64_t(rgb[0]) | (uint64_t(rgb[1]) << 16) | (uint64_t(rgb[2]) << 32);
          auto& sample = cache[(key * 0x9e3779b97f4a7c15ULL) >> (64 - cache_bits)];
          if (sample.key != key) {
            sample.key = key;
            const std::array<double, 3> signal{rgb[0] / 65535.0, rgb[1] / 65535.0, rgb[2] / 65535.0};
            auto nits = transfer::hlg_to_linear_nits(signal, hlg_weights);
            if (need_matrix) nits = apply_gamut_matrix(hlg_matrix, nits[0], nits[1], nits[2]);
            for (size_t c = 0; c < 3; ++c) {
              const double ideal = transfer::nits_to_pq(nits[c]);
              sample.pq[c] = static_cast<uint16_t>(std::llround(ideal * 65535.0));
              sample.pq_error[c] = sample.pq[c] / 65535.0 - ideal;
              nits[c] = lut[sample.pq[c]];
            }
            if (need_matrix) nits = apply_gamut_matrix(hlg_inv_matrix, nits[0], nits[1], nits[2]);
            const auto reconstructed = transfer::linear_nits_to_hlg(nits, hlg_weights);
            for (size_t c = 0; c < 3; ++c) sample.error[c] = reconstructed[c] - signal[c];
          }
          for (size_t c = 0; c < 3; ++c) {
            rgb[c] = sample.pq[c];
            const double pq_error = sample.pq_error[c], error = sample.error[c];
            local.pq_squared += static_cast<long double>(pq_error) * pq_error;
            local.pq_maximum = std::max(local.pq_maximum, std::abs(pq_error));
            local.squared += static_cast<long double>(error) * error;
            local.maximum = std::max(local.maximum, std::abs(error));
          }
        }
        errors[worker] = local;
      });
      TransferErrors combined;
      for (size_t worker = 0; worker < workers; ++worker) {
        combined.squared += errors[worker].squared;
        combined.maximum = std::max(combined.maximum, errors[worker].maximum);
        combined.pq_squared += errors[worker].pq_squared;
        combined.pq_maximum = std::max(combined.pq_maximum, errors[worker].pq_maximum);
      }
      result.transfer_measured = true;
      result.transfer_conversion_rmse = std::sqrt(static_cast<double>(
          combined.squared / static_cast<long double>(pixel_count * 3u)));
      result.transfer_conversion_max_abs_error = combined.maximum;
      result.source_to_canonical_rmse = std::sqrt(static_cast<double>(
          combined.pq_squared / static_cast<long double>(pixel_count * 3u)));
      result.source_to_canonical_max_abs_error = combined.pq_maximum;
    }
  } else {
#if defined(_WIN32) || defined(__ANDROID__)
    const bool use_hdr_icc = !raw_profile.empty() &&
        !hdr_color(result.info.primaries, result.info.transfer) &&
        parsed_icc.valid && !parsed_icc.is_cmyk && !parsed_icc.is_gray &&
        hdr_transfer(parsed_icc.transfer) &&
        (result.info.resolved_signaling_source == "ICC" ||
         result.info.resolved_signaling_source == "Conflict");
    if (!use_hdr_icc || !convert_hdr_with_icc_to_rec2020_pq(result, raw_profile, 16))
#endif
    {
      convert_pq_to_rec2020_pq(result.rgb, result.info.primaries);
    }
  }
  result.timings.color_conversion_ms = elapsed_ms(color_start);
  const auto rotate_start = Clock::now();
  if (canonical_transform != 1) {
    const auto transformed = !result.linear.empty()
        ? orientation::normalize_rgb_float(result.linear, result.info.width, result.info.height, canonical_transform)
        : orientation::normalize_rgb16(
        result.rgb, result.info.width, result.info.height, canonical_transform);
    if (!result.alpha.empty())
      orientation::normalize_plane16(result.alpha, result.info.width, result.info.height, canonical_transform);
    result.info.width = transformed.width;
    result.info.height = transformed.height;
  }
  orientation::set_exif_orientation_to_one(result.exif);
  orientation::set_xmp_orientation_to_one(result.xmp);
  result.info.orientation_normalized = true;
  result.timings.orientation_ms += elapsed_ms(rotate_start);
  report(progress, 42, is_sdr
      ? "SDR decoded to canonical Rec.2020/PQ (BT.2408 203 nit)"
      : direct_hlg
      ? "BT.2100 HLG OETF/OOTF reconstructed to linear HDR (1000-nit reference)"
      : "High-precision Rec.2020/PQ RGB ready");
  return result;
}

DecodedImage decode_direct_hdr(const std::filesystem::path& path,
                               const ProgressCallback& progress,
                               std::atomic_bool* cancel, hdrbridge::DecodeOptions options, ThumbnailTarget thumbnail) {
  report(progress, 5, "Inspecting HEIF container");
  return decode_direct_hdr_opened(path, open_heif(path), progress, cancel, options, thumbnail);
}

DecodedImage decode_direct_hdr_bytes(const std::filesystem::path& path,
                                     std::vector<uint8_t> bytes,
                                     const ProgressCallback& progress,
                                     std::atomic_bool* cancel, DecodeOptions decode) {
  report(progress, 5, "Inspecting HEIF container");
  return decode_direct_hdr_opened(path, open_heif_bytes(std::move(bytes)), progress, cancel, decode);
}

SourceInfo inspect_heif_bytes(const std::filesystem::path& path, std::vector<uint8_t> bytes) {
  auto opened = open_heif_bytes(std::move(bytes));
  auto info = inspect_opened(path, opened);
  if (info.original_orientation >= 5) std::swap(info.width, info.height);
  return info;
}

SourceInfo inspect_heif_input(const std::filesystem::path& path) {
  const auto gainmap = gainmap::probe_heif_gainmap(path);
  if (gainmap.detected) {
    return gainmap::inspect_heif_gainmap(path);
  }
  auto opened = open_heif(path);
  auto info = inspect_opened(path, opened);
  if (info.original_orientation >= 5) std::swap(info.width, info.height);
  return info;
}

}  // namespace hdrbridge::detail
