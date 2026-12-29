package org.hdrbridge;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.Typeface;

/** Synchronous path-based interface. Run inspection and conversion off the UI thread. */
public final class NativeBridge {
  static {
    System.loadLibrary("hdrbridge_jni");
  }
  private NativeBridge() {}

  // Called by the shared compositor only for characters missing from the frame font.
  private static int[] captionGlyph(int codepoint, float em) {
    String text = new String(Character.toChars(codepoint));
    Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
    paint.setTypeface(Typeface.DEFAULT_BOLD);
    paint.setTextSize(em);
    paint.setHinting(Paint.HINTING_OFF);
    if (!paint.hasGlyph(text)) return null;
    Rect box = new Rect();
    paint.getTextBounds(text, 0, text.length(), box);
    if (box.isEmpty() && codepoint != 0x3000) return null;
    box.inset(-1, -1);
    int w = box.width(), h = box.height();
    int[] data = new int[5 + w * h];
    data[0] = Math.round(paint.measureText(text) * 64);
    data[1] = box.left;
    data[2] = box.top;
    data[3] = w;
    data[4] = h;
    Bitmap bitmap = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
    new Canvas(bitmap).drawText(text, -box.left, -box.top, paint);
    bitmap.getPixels(data, 5, w, 0, 0, w, h);
    bitmap.recycle();
    return data;
  }

  public interface Progress {
    void onProgress(int percent, String message);
  }
  public static native String nativeVersion();
  static native String[] inputPresets();
  static native String[] inputGamuts();
  static native String[] inputTransfers();
  static native int[] inputPresetCodes();
  public static String inspect(String path) { return inspectWithColor(path, 0); }
  static native String inspectWithColor(String path, int decode);
  public static native String convert(
      String source, String output, String optionsJson, Progress callback);
  public static native void resetCancel();
  public static native void cancel();
  public static native void clearCache();
  public static native int previewMaxTextureSize();
  public static native long previewDecode(String path, int maxDimension, int decode);
  public static native float[] previewStats(long handle);
  public static native void previewSetLuma(long handle, int mode, float targetNits, float mult, float bias, float colorBoost, int bypass);
  public static native void previewProbe(long handle, int x, int y, float[] output);
  public static native boolean previewScope(long handle, int resolution, boolean wave, int[] output);
  public static native String[] previewCaptions(long handle);
  public static native float previewFrameOptions(long handle, String options);
  public static native void previewSetFrame(long handle, int enabled);
  public static native void previewSetFrameAssets(long handle, String fontPath, String logoDir);
  public static native int previewAttachSurface(long handle, android.view.Surface surface);
  public static native int previewRender(long handle, int width, int height, float scale, float x, float y, float displayHeadroom,
      int px, int py, float lensX, float lensY, float radius,
      float density, float markerOpacity, int clipTop, int clipRight, int clipBottom);
  public static native void previewDetachSurface(long handle);
  public static native void previewDestroy(long handle);
}
