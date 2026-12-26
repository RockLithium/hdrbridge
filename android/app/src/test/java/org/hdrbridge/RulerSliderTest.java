package org.hdrbridge;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNull;

import org.junit.Test;

public class RulerSliderTest {
  @Test public void typedValuesAllowTheFullRangeAndZero() {
    assertEquals("500000", AdjustmentInput.NITS.format(500000));
    assertEquals("999999", AdjustmentInput.NITS.format(999999));
    assertEquals("1E+06", AdjustmentInput.NITS.format(1e6));
    assertEquals("3.4E+38", AdjustmentInput.NITS.format(Float.MAX_VALUE));
    assertEquals(10000, AdjustmentInput.NITS.parse(" 10000 "), 0);
    assertEquals(0, AdjustmentInput.NITS.parse("0"), 0);
    assertEquals(50, AdjustmentInput.MULTIPLIER.parse("50.00"), 0);
    assertEquals(0, AdjustmentInput.MULTIPLIER.parse("0"), 0);
    assertEquals(.01, AdjustmentInput.MULTIPLIER.parse("0,01"), 0);
    assertEquals(.05, AdjustmentInput.MIDTONE.parse(".05"), 0);
    assertEquals(.95, AdjustmentInput.MIDTONE.parse("0.95"), 0);
    assertEquals(100, AdjustmentInput.BOOST.parse("100"), 0);
  }

  @Test public void typedValuesClampThenRoundHalfUp() {
    assertEquals(0, AdjustmentInput.NITS.parse("-10"), 0);
    assertEquals(201, AdjustmentInput.NITS.parse("201.2"), 0);
    assertEquals(202, AdjustmentInput.NITS.parse("201.5"), 0);
    assertEquals(201, AdjustmentInput.NITS.parse("201.49999999999999999"), 0);
    assertEquals(201, AdjustmentInput.NITS.parse("201.0"), 0);
    assertEquals(10000, AdjustmentInput.NITS.parse("12000"), 0);
    assertEquals(10000, AdjustmentInput.NITS.parse("9999999999999999999999"), 0);
    assertEquals(0, AdjustmentInput.MULTIPLIER.parse("−1"), 0);
    assertEquals(1.24, AdjustmentInput.MULTIPLIER.parse("+1,236"), 0);
    assertEquals(1.01, AdjustmentInput.MULTIPLIER.parse("1.005"), 0);
    assertEquals(50, AdjustmentInput.MULTIPLIER.parse("55"), 0);
    assertEquals(0.05, AdjustmentInput.MIDTONE.parse("0.001"), 0);
    assertEquals(0.54, AdjustmentInput.MIDTONE.parse(".535"), 0);
    assertEquals(0.95, AdjustmentInput.MIDTONE.parse("0.96"), 0);
    assertEquals(38, AdjustmentInput.BOOST.parse("37.5"), 0);
    assertEquals(100, AdjustmentInput.BOOST.parse("123"), 0);
  }

  @Test public void invalidDraftsDoNotProduceAValue() {
    for (String s : new String[]{"", ".", "-", "+.", "--2", "NaN", "1e1", "2,5.0", "1×", "-10x", "999999999999999.12345x"})
      assertNull(AdjustmentInput.MULTIPLIER.parse(s));
  }

  @Test public void smallMovementsAccumulateWithoutRoundingTheRawPosition() {
    RulerSliderView.Drag drag = new RulerSliderView.Drag();
    drag.begin(.50);
    for (int i = 0; i < 4; ++i) assertEquals(.50, drag.move(.001, .05, .95, .01), 1e-9);
    assertEquals(.51, drag.move(.002, .05, .95, .01), 1e-9);
    assertEquals(.50, drag.move(-.002, .05, .95, .01), 1e-9);
  }

  @Test public void onlyUserMotionSnapsToTheEditingGrid() {
    RulerSliderView.Drag drag = new RulerSliderView.Drag();
    drag.begin(357.68);
    assertEquals(358, drag.move(.1, 0, 4000, 1), 0);
    drag.begin(1);
    assertEquals(1, drag.move(.0037, 0, 8, .01), 1e-9);
    assertEquals(0, drag.move(-3, 0, 8, .01), 0);
    assertEquals(.01, drag.move(.01, 0, 8, .01), 1e-9);
    drag.begin(49);
    assertEquals(50, drag.move(.637, 0, 100, 1), 0);
  }

  @Test public void multiplierSurvivesTaskAndNativeSerialization() throws Exception {
    Options options = Options.defaults(1);
    options.lumaMode = "mult";
    for (double m : new double[]{0, .01, 1.23, 8, 12.34, 50}) {
      options.lumaMultiplier = m;
      options.lumaTargetNits = Math.min(10000, 357.68 * m);
      Options copy = options.copy();
      assertEquals("mult", copy.json().getString("luma_mode"));
      assertEquals(m, copy.json().getDouble("luma_multiplier"), 0);
      assertEquals(options.lumaTargetNits, copy.json().getDouble("luma_target_nits"), 0);
    }
  }
}
