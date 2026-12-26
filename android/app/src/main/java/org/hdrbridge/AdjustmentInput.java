package org.hdrbridge;

import java.math.BigDecimal;
import java.math.RoundingMode;
import java.util.Locale;

enum AdjustmentInput {
  NITS("Target peak", " nit", 0, 10000, false),
  MULTIPLIER("Multiplier", "×", 0, 50, true),
  MIDTONE("Midtone Follow", "", 0.05, 0.95, true),
  BOOST("Color Boost", "%", 0, 100, false);

  final String label, unit;
  final double min, max;
  final boolean decimal;

  AdjustmentInput(String label, String unit, double min, double max, boolean decimal) {
    this.label = label;
    this.unit = unit;
    this.min = min;
    this.max = max;
    this.decimal = decimal;
  }

  String format(double value) {
    if (value >= 1e6) {
      String s = String.format(Locale.ROOT, "%.2E", value);
      int exponent = s.indexOf('E');
      if (exponent < 0) return s;
      return new BigDecimal(s.substring(0, exponent)).stripTrailingZeros().toPlainString() + s.substring(exponent);
    }
    if (this == NITS && value > 0 && value < 1) return String.format(Locale.ROOT, "%.3g", value);
    return String.format(Locale.ROOT, decimal ? "%.2f" : "%.0f", value);
  }

  Double parse(String draft) {
    String s = draft.trim().replace(',', '.').replace('−', '-');
    if (!s.matches("[+-]?(?:[0-9]+(?:[.][0-9]*)?|[.][0-9]+)")) return null;
    BigDecimal value = new BigDecimal(s).max(BigDecimal.valueOf(min)).min(BigDecimal.valueOf(max));
    return value.setScale(decimal ? 2 : 0, RoundingMode.HALF_UP).doubleValue();
  }
}
