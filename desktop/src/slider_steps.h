#pragma once

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>

namespace hdrbridge::desktop {

struct SliderScale {
  double min_v, max_v, fine_step, step, major_step;
  double input_max = max_v;

  // Parse the whole draft, independent of the system decimal separator.
  std::optional<double> parse_input(std::wstring_view text) const {
    const auto start = text.find_first_not_of(L" \t\r\n");
    if (start == text.npos) return std::nullopt;
    text = text.substr(start, text.find_last_not_of(L" \t\r\n") - start + 1);
    const bool negative = text.front() == L'-' || text.front() == L'−';
    if (negative || text.front() == L'+') text.remove_prefix(1);

    // Keep one guard digit for exact decimal rounding (e.g. 1.005 -> 1.01).
    // All input ranges are nonnegative and end on a whole or hundredth mark.
    const int scale = fine_step < 1.0 ? 100 : 1;
    const int precision = scale * 10;
    const int upper = static_cast<int>(std::lround(input_max * precision));
    int digits = 0;
    int divisor = 1;
    bool decimal = false, has_digit = false;
    for (wchar_t c : text) {
      if ((c == L'.' || c == L',') && !decimal) {
        decimal = true;
        continue;
      }
      if (c < L'0' || c > L'9') return std::nullopt;
      has_digit = true;
      if (divisor == precision) continue;
      if (decimal) divisor *= 10;
      digits = std::min(upper, digits * 10 + (c - L'0'));
    }
    if (!has_digit) return std::nullopt;
    if (negative) return min_v;
    const int lower = static_cast<int>(std::lround(min_v * precision));
    const int bounded = std::clamp(digits * (precision / divisor), lower, upper);
    return ((bounded + 5) / 10) / static_cast<double>(scale);
  }

  double snap(double value) const {
    return std::clamp(std::round(value / fine_step) * fine_step, min_v, max_v);
  }

  // Move to the adjacent grid mark even when the current value was derived
  // from another slider. Epsilon only compensates for roundoff at a mark.
  double advance(double value, bool increase, double increment) const {
    const double index = increase ? std::floor(value / increment + 1e-9) + 1.0
                                  : std::ceil(value / increment - 1e-9) - 1.0;
    return snap(index * increment);
  }

  std::optional<double> key_value(double value, WPARAM key, bool shift) const {
    switch (key) {
      case VK_LEFT: case VK_DOWN: return advance(value, false, shift ? step : fine_step);
      case VK_RIGHT: case VK_UP: return advance(value, true, shift ? step : fine_step);
      case VK_NEXT: return advance(value, false, major_step);
      case VK_PRIOR: return advance(value, true, major_step);
      case VK_HOME: return min_v;
      case VK_END: return max_v;
      default: return std::nullopt;
    }
  }
};

inline constexpr SliderScale kNitsScale{0, 4000, 1, 100, 400, 10000};
inline constexpr SliderScale kMultiplierScale{0, 8, .01, .25, 1, 50};
inline constexpr SliderScale kMidtoneScale{.05, .95, .01, .05, .10};
inline constexpr SliderScale kBoostScale{0, 100, 1, 5, 10};
inline constexpr SliderScale kQualityScale{1, 100, 1, 5, 10};
inline constexpr SliderScale kCompressionScale{1, 9, 1, 1, 1};

}  // namespace hdrbridge::desktop
