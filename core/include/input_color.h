#pragma once

#include <array>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace hdrbridge {

class UnsupportedInterpretation : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

enum class InputGamut {
  automatic, rec2020, aces, acescg, adobe, apple_wg, awg3, awg4, blackmagic, cinema, dwg,
  dci_p3, dgamut, p3_d65, prophoto, rwg, sgamut3, sgamut3_cine, rec709, vgamut, count
};
enum class InputTransfer {
  automatic, st2084, hlg, acescc, acescct, adobe, apple_log, logc3, logc4, film_gen5,
  canon_log2, canon_log3, intermediate, dlog, flog, flog2, gamma18, gamma22, gamma24,
  gamma26, linear80, linear203, llog, log3g10, nlog, prophoto, rec709, rec2020, slog3, srgb, vlog, count
};

struct InputChoice {
  const char* name;
  std::string_view key;
};

inline constexpr InputChoice input_gamuts[] = {
    {"Auto", "auto"}, {"Rec.2020", "rec2020"}, {"ACES AP0", "aces"}, {"ACES AP1", "acescg"},
    {"Adobe RGB (1998)", "adobe"}, {"Apple Wide Gamut", "apple-wg"},
    {"ARRI Wide Gamut 3", "awg3"}, {"ARRI Wide Gamut 4", "awg4"},
    {"Blackmagic Wide Gamut", "blackmagic"}, {"Canon Cinema Gamut", "cinema"},
    {"DaVinci Wide Gamut", "dwg"}, {"DCI-P3", "dci-p3"}, {"DJI D-Gamut", "d-gamut"},
    {"P3-D65", "p3-d65"}, {"ProPhoto RGB", "prophoto"}, {"REDWideGamutRGB", "rwg"},
    {"S-Gamut3", "s-gamut3"}, {"S-Gamut3.Cine", "s-gamut3-cine"}, {"sRGB / Rec.709", "rec709"},
    {"V-Gamut", "v-gamut"},
};
inline constexpr InputChoice input_transfers[] = {
    {"Auto", "auto"}, {"ST2084", "st2084"}, {"HLG", "hlg"}, {"ACEScc", "acescc"},
    {"ACEScct", "acescct"}, {"Adobe RGB (1998)", "adobe"}, {"Apple Log", "apple-log"},
    {"ARRI LogC3 (EI 800)", "logc3"}, {"ARRI LogC4", "logc4"}, {"Blackmagic Film Gen 5", "film-gen5"},
    {"Canon Log 2", "clog2"}, {"Canon Log 3", "clog3"}, {"DaVinci Intermediate", "intermediate"},
    {"D-Log", "d-log"}, {"F-Log", "f-log"}, {"F-Log2", "f-log2"},
    {"Gamma 1.8", "gamma18"}, {"Gamma 2.2", "gamma22"}, {"Gamma 2.4", "gamma24"},
    {"Gamma 2.6", "gamma26"}, {"Linear (80 nit)", "linear80"}, {"Linear (203 nit)", "linear203"},
    {"L-Log", "l-log"}, {"Log3G10", "log3g10"}, {"N-Log", "n-log"}, {"ProPhoto RGB", "prophoto"},
    {"Rec.709 (OETF)", "rec709"}, {"Rec.2020 (OETF)", "rec2020"}, {"S-Log3", "s-log3"},
    {"sRGB", "srgb"}, {"V-Log", "v-log"},
};
static_assert(std::size(input_gamuts) == static_cast<size_t>(InputGamut::count));
static_assert(std::size(input_transfers) == static_cast<size_t>(InputTransfer::count));

struct InputColor {
  InputGamut gamut = InputGamut::automatic;
  InputTransfer transfer = InputTransfer::automatic;
  constexpr bool operator==(const InputColor&) const = default;
};

enum class WorkingFormat { pq16, linear_fp32 };

struct DecodeOptions {
  InputColor color;
  WorkingFormat working = WorkingFormat::pq16;
  constexpr bool operator==(const DecodeOptions&) const = default;
};

struct InputPreset {
  const char* name;
  InputColor color;
};

inline constexpr InputPreset input_presets[] = {
    {"Auto", {}},
    {"Rec.2020 ST2084", {InputGamut::rec2020, InputTransfer::st2084}},
    {"Rec.2020 HLG", {InputGamut::rec2020, InputTransfer::hlg}},
    {"ACES", {InputGamut::aces, InputTransfer::linear203}},
    {"ACEScc", {InputGamut::acescg, InputTransfer::acescc}},
    {"ACEScct", {InputGamut::acescg, InputTransfer::acescct}},
    {"ACEScg", {InputGamut::acescg, InputTransfer::linear203}},
    {"Adobe RGB (1998)", {InputGamut::adobe, InputTransfer::adobe}},
    {"Apple Log", {InputGamut::rec2020, InputTransfer::apple_log}},
    {"Apple Log 2", {InputGamut::apple_wg, InputTransfer::apple_log}},
    {"ARRI LogC3 (EI 800)", {InputGamut::awg3, InputTransfer::logc3}},
    {"ARRI LogC4", {InputGamut::awg4, InputTransfer::logc4}},
    {"Blackmagic Film Gen 5", {InputGamut::blackmagic, InputTransfer::film_gen5}},
    {"Canon Cinema Gamut / Canon Log 2", {InputGamut::cinema, InputTransfer::canon_log2}},
    {"Canon Cinema Gamut / Canon Log 3", {InputGamut::cinema, InputTransfer::canon_log3}},
    {"DaVinci Wide Gamut / DaVinci Intermediate", {InputGamut::dwg, InputTransfer::intermediate}},
    {"DaVinci Wide Gamut / Linear", {InputGamut::dwg, InputTransfer::linear203}},
    {"DCI-P3", {InputGamut::dci_p3, InputTransfer::gamma26}},
    {"Display P3", {InputGamut::p3_d65, InputTransfer::srgb}},
    {"DJI D-Gamut / D-Log", {InputGamut::dgamut, InputTransfer::dlog}},
    {"F-Log", {InputGamut::rec2020, InputTransfer::flog}},
    {"F-Log2", {InputGamut::rec2020, InputTransfer::flog2}},
    {"L-Log", {InputGamut::rec2020, InputTransfer::llog}},
    {"N-Log", {InputGamut::rec2020, InputTransfer::nlog}},
    {"P3-D65 Gamma 2.4", {InputGamut::p3_d65, InputTransfer::gamma24}},
    {"P3-D65 Gamma 2.6", {InputGamut::p3_d65, InputTransfer::gamma26}},
    {"P3-D65 ST2084", {InputGamut::p3_d65, InputTransfer::st2084}},
    {"ProPhoto RGB", {InputGamut::prophoto, InputTransfer::prophoto}},
    {"Rec.709 (OETF)", {InputGamut::rec709, InputTransfer::rec709}},
    {"Rec.709 Gamma 2.2", {InputGamut::rec709, InputTransfer::gamma22}},
    {"Rec.709 Gamma 2.4", {InputGamut::rec709, InputTransfer::gamma24}},
    {"Rec.2020 (OETF)", {InputGamut::rec2020, InputTransfer::rec2020}},
    {"Rec.2020 Gamma 2.4", {InputGamut::rec2020, InputTransfer::gamma24}},
    {"REDWideGamutRGB / Log3G10", {InputGamut::rwg, InputTransfer::log3g10}},
    {"scRGB", {InputGamut::rec709, InputTransfer::linear80}},
    {"S-Gamut3 / S-Log3", {InputGamut::sgamut3, InputTransfer::slog3}},
    {"S-Gamut3.Cine / S-Log3", {InputGamut::sgamut3_cine, InputTransfer::slog3}},
    {"sRGB", {InputGamut::rec709, InputTransfer::srgb}},
    {"V-Gamut / V-Log", {InputGamut::vgamut, InputTransfer::vlog}},
};

constexpr const InputPreset* input_preset(InputColor color) {
  for (const auto& preset : input_presets)
    if (preset.color == color) return &preset;
  return nullptr;
}

inline std::string input_color_name(InputColor color) {
  if (auto* preset = input_preset(color)) return std::string(preset->name);
  return std::string(input_gamuts[static_cast<int>(color.gamut)].name) + " / " +
         input_transfers[static_cast<int>(color.transfer)].name;
}

// Missing means mixed, distinct from an explicit Auto selection.
struct InputSelection {
  std::optional<InputGamut> gamut;
  std::optional<InputTransfer> transfer;

  static InputSelection read(std::span<const InputColor> colors) {
    if (colors.empty()) return {};
    InputSelection result{colors.front().gamut, colors.front().transfer};
    for (const auto color : colors) {
      if (result.gamut != color.gamut) result.gamut.reset();
      if (result.transfer != color.transfer) result.transfer.reset();
    }
    return result;
  }

  InputColor update(InputColor original) const {
    return {gamut.value_or(original.gamut), transfer.value_or(original.transfer)};
  }
};

}  // namespace hdrbridge
