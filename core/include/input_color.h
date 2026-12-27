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

enum class InputGamut { automatic, rec2020, aces, acescg, adobe, dwg, dci_p3, p3_d65, prophoto, rec709 };
enum class InputTransfer {
  automatic, st2084, hlg, acescc, acescct, adobe, intermediate, gamma18,
  gamma22, gamma24, gamma26, linear80, linear203, prophoto, rec709, rec2020, srgb
};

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
  std::string_view name;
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
    {"DaVinci Wide Gamut / DaVinci Intermediate", {InputGamut::dwg, InputTransfer::intermediate}},
    {"DaVinci Wide Gamut / Linear", {InputGamut::dwg, InputTransfer::linear203}},
    {"DCI-P3", {InputGamut::dci_p3, InputTransfer::gamma26}},
    {"Display P3", {InputGamut::p3_d65, InputTransfer::srgb}},
    {"P3-D65 Gamma 2.4", {InputGamut::p3_d65, InputTransfer::gamma24}},
    {"P3-D65 Gamma 2.6", {InputGamut::p3_d65, InputTransfer::gamma26}},
    {"P3-D65 ST2084", {InputGamut::p3_d65, InputTransfer::st2084}},
    {"ProPhoto RGB", {InputGamut::prophoto, InputTransfer::prophoto}},
    {"Rec.709 (OETF)", {InputGamut::rec709, InputTransfer::rec709}},
    {"Rec.709 Gamma 2.2", {InputGamut::rec709, InputTransfer::gamma22}},
    {"Rec.709 Gamma 2.4", {InputGamut::rec709, InputTransfer::gamma24}},
    {"Rec.2020 (OETF)", {InputGamut::rec2020, InputTransfer::rec2020}},
    {"Rec.2020 Gamma 2.4", {InputGamut::rec2020, InputTransfer::gamma24}},
    {"scRGB", {InputGamut::rec709, InputTransfer::linear80}},
    {"sRGB", {InputGamut::rec709, InputTransfer::srgb}},
};

constexpr const InputPreset* input_preset(InputColor color) {
  for (const auto& preset : input_presets)
    if (preset.color == color) return &preset;
  return nullptr;
}

inline std::string input_color_name(InputColor color) {
  if (auto* preset = input_preset(color)) return std::string(preset->name);
  static constexpr const char* gamuts[]{"Auto", "Rec.2020", "ACES", "ACEScg", "Adobe RGB (1998)",
                                        "DaVinci Wide Gamut", "DCI-P3", "P3-D65", "ProPhoto RGB", "sRGB / Rec.709"};
  static constexpr const char* curves[]{"Auto", "ST2084", "HLG", "ACEScc", "ACEScct", "Adobe RGB (1998)",
      "DaVinci Intermediate", "Gamma 1.8", "Gamma 2.2", "Gamma 2.4", "Gamma 2.6",
      "Linear (80 nit)", "Linear (203 nit)", "ProPhoto RGB", "Rec.709 (OETF)", "Rec.2020 (OETF)", "sRGB"};
  return std::string(gamuts[static_cast<int>(color.gamut)]) + " / " + curves[static_cast<int>(color.transfer)];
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
