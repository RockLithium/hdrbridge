package org.hdrbridge;

import android.content.Context;
import android.graphics.*;
import android.os.*;
import java.io.IOException;
import java.util.concurrent.ExecutorService;
import java.util.function.Consumer;
import org.hdrbridge.PickerFiles.Item;

/** One source and one display region for the active page. All handle access is serialized. */
final class PickerDetail implements AutoCloseable {
  private final Context context;
  private final boolean hdr;
  private final Consumer<Bitmap> redraw;
  private final Handler ui = new Handler(Looper.getMainLooper());
  private final ExecutorService worker = PickerThumbnails.pool(1);
  private final Paint filter = new Paint(Paint.FILTER_BITMAP_FLAG);
  private Item source;
  private CancellationSignal stop;
  private long handle;
  private int width, height;
  private boolean busy, closed;
  private Bitmap detail, pendingOverview;
  private int overviewWidth, overviewHeight;
  private float displayPeak;
  private Rect area;
  private int reduction;
  private final Runnable settle = this::render;
  private record Viewport(float l, float t, float r, float b, float width, float height) {}
  private Viewport view;

  PickerDetail(Context context, boolean hdr, Consumer<Bitmap> redraw) {
    this.context = context.getApplicationContext();
    this.hdr = hdr;
    this.redraw = redraw;
  }

  void reset() {
    source = null;
    release();
  }

  private void release() {
    ui.removeCallbacks(open);
    ui.removeCallbacks(settle);
    if (stop != null) {
      stop.cancel();
      stop = null;
      worker.execute(() -> {
        if (handle != 0) NativeBridge.pickerClose(handle);
        handle = 0;
      });
    }
    view = null;
    area = null;
    detail = pendingOverview = null;
    overviewWidth = overviewHeight = 0;
    width = height = 0;
    busy = false;
  }

  @Override public void close() {
    reset();
    closed = true;
    worker.shutdown();
  }

  void draw(Canvas canvas, Item item, Bitmap preview, boolean platform, RectF bounds, RectF clip, boolean zoomed) {
    if (closed) return;
    if (source != item) {
      reset();
      if (!zoomed) return;
      source = item;
      displayPeak = 1;
      if (hdr && Build.VERSION.SDK_INT >= 34 && preview.hasGainmap()) {
        displayPeak = preview.getGainmap().getDisplayRatioForFullHdr();
        if (platform) {
          overviewWidth = preview.getWidth();
          overviewHeight = preview.getHeight();
        }
      }
      ui.postDelayed(open, 90);
    }
    Viewport updated = new Viewport(Math.max(0, (clip.left-bounds.left)/bounds.width()),
        Math.max(0, (clip.top-bounds.top)/bounds.height()),
        Math.min(1, (clip.right-bounds.left)/bounds.width()),
        Math.min(1, (clip.bottom-bounds.top)/bounds.height()), bounds.width(), bounds.height());
    boolean changed = !updated.equals(view);
    view = updated;
    if (width <= 0) return;
    if (detail != null && (zoomed || (area.width() == width && area.height() == height))) {
      canvas.drawBitmap(detail, null, new RectF(
          bounds.left + area.left * bounds.width()/width, bounds.top + area.top * bounds.height()/height,
          bounds.left + area.right * bounds.width()/width, bounds.top + area.bottom * bounds.height()/height), filter);
    }
    if (!busy && changed) {
      ui.removeCallbacks(settle);
      ui.postDelayed(settle, 60);
    }
  }

  private final Runnable open = this::openSource;
  private void openSource() {
    Item item = source;
    if (closed || item == null) return;
    int ow = overviewWidth, oh = overviewHeight;
    float peak = displayPeak;
    CancellationSignal token = stop = new CancellationSignal();
    long id = PickerThumbnails.sequence.incrementAndGet();
    token.setOnCancelListener(() -> NativeBridge.cancelPicker(id));
    worker.execute(() -> {
      int[] size = new int[2];
      Bitmap overview = null;
      try {
        PickerThumbnails.withFile(context, item, token, path -> {
          token.throwIfCanceled();
          handle = NativeBridge.pickerOpen(path, size, id);
          return null;
        });
        // The platform may use the original SDR base. Match both layers at every
        // display ratio by rendering the overview from the same decoded pixels.
        if (handle != 0 && ow > 0 && !token.isCanceled())
          overview = NativeBridge.pickerRegion(handle, hdr, 0, 0, size[0], size[1], ow, oh, peak, id);
      } catch (IOException | RuntimeException | OutOfMemoryError ignored) {}
      Bitmap replacement = overview;
      boolean ok = handle != 0 && (ow == 0 || replacement != null);
      ui.post(() -> {
        if (stop != token) return;
        if (!ok) { release(); return; }
        pendingOverview = replacement;
        if (replacement != null && Build.VERSION.SDK_INT >= 34 && replacement.hasGainmap())
          displayPeak = replacement.getGainmap().getDisplayRatioForFullHdr();
        width = size[0];
        height = size[1];
        render();
      });
    });
  }

  private void render() {
    if (busy || view == null || view.r <= view.l || view.b <= view.t) return;
    Rect visible = new Rect((int)(width*view.l), (int)(height*view.t),
        Math.min(width, (int)Math.ceil(width*view.r)), Math.min(height, (int)Math.ceil(height*view.b)));
    if (visible.isEmpty()) return;
    float scale = Math.min(1, Math.max(view.width/width, view.height/height));
    // Align the sample grid to source pixels. At 100% and above each texel
    // is an original pixel. Below that, filter integer blocks in linear light.
    int step = 1;
    while (2 * step * scale <= 1f || visible.width() > 4096L * step ||
        visible.height() > 4096L * step || (long)visible.width()*visible.height() > 8_000_000L*step*step)
      step *= 2;
    if (area != null && area.contains(visible) && reduction == step) return;
    Rect region = new Rect(visible);
    int mx = Math.max(0, Math.min(visible.width()/12, (4096*step-visible.width())/2 - step));
    int my = Math.max(0, Math.min(visible.height()/12, (4096*step-visible.height())/2 - step));
    region.inset(-mx, -my);
    if (!region.intersect(0, 0, width, height)) return;
    region.left -= region.left % step;
    region.top -= region.top % step;
    region.right = Math.min(width, ((region.right+step-1)/step)*step);
    region.bottom = Math.min(height, ((region.bottom+step-1)/step)*step);
    int w = Math.min(4096, Math.max(1, Math.round((float)region.width()/step)));
    int h = Math.min(4096, Math.max(1, Math.round((float)region.height()/step)));
    int level = step;
    float peak = displayPeak;
    CancellationSignal token = stop;
    long id = PickerThumbnails.sequence.incrementAndGet();
    token.setOnCancelListener(() -> NativeBridge.cancelPicker(id));
    busy = true;
    worker.execute(() -> {
      Bitmap result = null;
      try {
        if (!token.isCanceled()) result = NativeBridge.pickerRegion(handle, hdr, region.left, region.top,
            region.width(), region.height(), w, h, peak, id);
      } catch (RuntimeException | OutOfMemoryError ignored) {}
      Bitmap bitmap = result;
      ui.post(() -> {
        if (stop != token) return;
        busy = false;
        if (view == null) return;
        if (bitmap == null) { release(); return; }
        detail = bitmap;
        area = region;
        reduction = level;
        ui.removeCallbacks(settle);
        ui.postDelayed(settle, 60);
        redraw.accept(pendingOverview);
        pendingOverview = null;
      });
    });
  }
}
