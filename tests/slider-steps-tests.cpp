#include "slider_steps.h"

#include <stdexcept>

using namespace hdrbridge::desktop;

static void expect(double actual, double expected) {
  if (std::abs(actual - expected) > 1e-10) throw std::runtime_error("wrong slider position");
}

int main() {
  expect(kNitsScale.parse_input(L" 10000 ").value(), 10000);
  expect(kNitsScale.parse_input(L"0").value(), 0);
  expect(kMultiplierScale.parse_input(L"50.00").value(), 50);
  expect(kMultiplierScale.parse_input(L"0,01").value(), .01);
  expect(kMidtoneScale.parse_input(L".05").value(), .05);
  expect(kMidtoneScale.parse_input(L"0.95").value(), .95);
  expect(kBoostScale.parse_input(L"100").value(), 100);
  expect(kNitsScale.parse_input(L"-10").value(), 0);
  expect(kNitsScale.parse_input(L"201.2").value(), 201);
  expect(kNitsScale.parse_input(L"201.5").value(), 202);
  expect(kNitsScale.parse_input(L"201.49999999999999999").value(), 201);
  expect(kNitsScale.parse_input(L"201.0").value(), 201);
  expect(kNitsScale.parse_input(L"12000").value(), 10000);
  expect(kNitsScale.parse_input(L"9999999999999999999999").value(), 10000);
  expect(kMultiplierScale.parse_input(L"−1").value(), 0);
  expect(kMultiplierScale.parse_input(L"+1,236").value(), 1.24);
  expect(kMultiplierScale.parse_input(L"1.005").value(), 1.01);
  expect(kMultiplierScale.parse_input(L"55").value(), 50);
  expect(kMidtoneScale.parse_input(L"0.001").value(), 0.05);
  expect(kMidtoneScale.parse_input(L".535").value(), 0.54);
  expect(kMidtoneScale.parse_input(L"0.96").value(), 0.95);
  expect(kBoostScale.parse_input(L"37.5").value(), 38);
  expect(kBoostScale.parse_input(L"123").value(), 100);
  for (auto bad : {L"", L".", L"-", L"+.", L"--2", L"NaN", L"1e1", L"2,5.0", L"1×", L"-10x", L"999999999999999.12345x"}) {
    if (kMultiplierScale.parse_input(bad)) throw std::runtime_error("accepted invalid multiplier");
  }
  for (const auto scale : {kNitsScale, kMultiplierScale, kMidtoneScale, kBoostScale,
                           kQualityScale, kCompressionScale}) {
    for (double v = scale.min_v; v <= scale.max_v; v += scale.fine_step) {
      expect(scale.key_value(v, VK_LEFT, false).value(), std::max(scale.min_v, v - scale.fine_step));
      expect(scale.key_value(v, VK_UP, false).value(), std::min(scale.max_v, v + scale.fine_step));
      expect(scale.key_value(v, VK_DOWN, true).value(), scale.advance(v, false, scale.step));
      expect(scale.key_value(v, VK_RIGHT, true).value(), scale.advance(v, true, scale.step));
    }
    expect(scale.key_value(scale.max_v, VK_HOME, false).value(), scale.min_v);
    expect(scale.key_value(scale.min_v, VK_END, false).value(), scale.max_v);
    expect(scale.key_value(scale.max_v, VK_PRIOR, false).value(), scale.max_v);
    expect(scale.key_value(scale.min_v, VK_NEXT, false).value(), scale.min_v);
  }
  expect(kNitsScale.snap(357.68), 358);
  expect(kMultiplierScale.snap(1.0037), 1);
  expect(kMidtoneScale.snap(.486), .49);
  expect(kBoostScale.snap(49.637), 50);
  expect(kNitsScale.key_value(357.68, VK_DOWN, false).value(), 357);
  expect(kNitsScale.key_value(357.68, VK_RIGHT, true).value(), 400);
  expect(kNitsScale.key_value(357.68, VK_NEXT, false).value(), 0);
  expect(kMultiplierScale.key_value(.01, VK_LEFT, false).value(), 0);
  expect(kMultiplierScale.key_value(0, VK_UP, true).value(), .25);
  expect(kQualityScale.key_value(93, VK_DOWN, true).value(), 90);
  expect(kQualityScale.key_value(93, VK_RIGHT, true).value(), 95);
  expect(kQualityScale.key_value(90, VK_PRIOR, false).value(), 100);
  expect(kQualityScale.key_value(90, VK_NEXT, false).value(), 80);
  expect(kCompressionScale.key_value(6, VK_NEXT, true).value(), 5);
}
