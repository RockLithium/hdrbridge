package org.hdrbridge;

import static org.junit.Assert.*;

import org.junit.Test;

public class PickerViewerTest {
  @Test public void interruptedReversalKeepsTheVisiblePairUntilCrossingZero() {
    for (int direction : new int[]{-1, 1}) {
      int page = 2, target = page + direction;
      assertFalse(PickerViewer.destinationVisible(page, target, direction * 0.5f));
      assertTrue(PickerViewer.destinationVisible(page, target, 0));
      assertTrue(PickerViewer.destinationVisible(page, target, -direction * 0.5f));
    }
  }
}
