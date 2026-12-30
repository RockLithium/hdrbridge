package org.hdrbridge;

import java.util.ArrayList;
import java.util.List;
import java.util.TimeZone;
import java.util.function.IntToLongFunction;

/** Rows include date headings. Selection, scroll anchors and the viewer always use file indices. */
final class GalleryRows {
  record Row(int first, int count, int top) {
    boolean heading() { return count == 0; }
    boolean shortcuts() { return count == -1; }
  }
  final List<Row> rows = new ArrayList<>();
  final int columns, side, imageHeight, height, rowHeight;
  final int gap, headingHeight;

  GalleryRows(int size, int columns, int width, int gap, int caption, int headingHeight,
              IntToLongFunction date) {
    this(size,columns,width,gap,caption,headingHeight,date,0);
  }

  GalleryRows(int size, int columns, int width, int gap, int caption, int headingHeight,
              IntToLongFunction date, int shortcutHeight) {
    this(size,columns,width,gap,caption,headingHeight,date,shortcutHeight,1f);
  }

  GalleryRows(int size, int columns, int width, int gap, int caption, int headingHeight,
              IntToLongFunction date, int shortcutHeight, float heightToWidth) {
    this.columns = columns;
    this.gap = gap;
    this.headingHeight = headingHeight;
    side = Math.max(1, (width + gap) / columns - gap);
    imageHeight = Math.max(1, Math.round(side * heightToWidth));
    rowHeight = imageHeight + caption + gap;
    int y = shortcutHeight, i = 0;
    if (y > 0) rows.add(new Row(0,-1,0));
    TimeZone zone = TimeZone.getDefault();
    while (i < size) {
      int end = size;
      if (date != null) {
        long day = day(date.applyAsLong(i), zone);
        end = i + 1;
        while (end < size && day(date.applyAsLong(end), zone) == day) ++end;
        rows.add(new Row(i, 0, y));
        y += headingHeight;
      }
      while (i < end) {
        int count = Math.min(columns, end - i);
        rows.add(new Row(i, count, y));
        i += count;
        y += rowHeight;
      }
    }
    height = y;
  }

  private static long day(long ms, TimeZone zone) {
    return ms <= 0 ? Long.MIN_VALUE : Math.floorDiv(ms + zone.getOffset(ms), 86_400_000L);
  }

  int dayEnd(int heading) {
    int i = heading + 1;
    while (i < rows.size() && !rows.get(i).heading()) ++i;
    Row last = rows.get(i - 1);
    return last.first() + last.count();
  }

  int atPixel(int y) { return find(y, true); }
  int atFile(int index) { return find(index, false); }

  // Keep the same file and relative height under the fingers across all steps,
  // even if its column changes or the list temporarily reaches a scroll limit.
  static final class Pinch {
    private final int file;
    private final float fraction, localY;
    private final boolean atTop;
    private float reference;

    Pinch(GalleryRows grid, int offset, float x, float y, int columns, float span) {
      localY = y;
      atTop = offset == 0;
      int index = grid.atPixel(offset + Math.round(y));
      if (grid.rows.get(index).heading()) ++index;
      Row row = grid.rows.get(index);
      int col = (int)(x / (grid.side + grid.gap));
      file = row.first() + Math.max(0, Math.min(row.count()-1, col));
      fraction = Math.min(1, Math.max(0, (offset + y - row.top()) / grid.imageHeight));
      reference = span * columns;
    }

    int columns(int current, float span) {
      if (span <= 0) return current;
      if (reference <= 0) reference = span * current;
      // Rebase at the limits so reversing never has to undo overshoot.
      reference = Math.max(3 * span, Math.min(reference, 5 * span));
      float desired = reference / span;
      // A small dead band either side of each half-step prevents flicker.
      if (desired >= current + .6f) return current + 1;
      if (desired <= current - .6f) return current - 1;
      return current;
    }

    int offset(GalleryRows grid) {
      if (atTop) return 0;
      int top = grid.rows.get(grid.atFile(file)).top();
      return Math.max(0, top + Math.round(fraction * grid.imageHeight - localY));
    }
  }

  // Upper bound so the file at the start of a day resolves to its tiles, not its heading.
  private int find(int value, boolean pixels) {
    int lo = 0, hi = rows.size();
    while (lo < hi) {
      int mid = (lo + hi) >>> 1;
      Row row = rows.get(mid);
      if ((pixels ? row.top : row.first) <= value) lo = mid + 1;
      else hi = mid;
    }
    return Math.max(0, lo - 1);
  }
}
