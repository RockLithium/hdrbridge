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
  static native boolean hasImageHeader(byte[] header, int length);
  static native String captureInfo(String path);
  public static String inspect(String path) { return inspectWithColor(path, 0); }
  static native String inspectWithColor(String path, int decode);
  public static native String convert(
      String source, String output, String optionsJson, Progress callback);
  public static native void resetCancel();
  public static native void cancel();
  public static native void clearCache();
  static native Bitmap pickerBitmap(String path, int edge, boolean hdr, boolean tile, long id);
  static native long pickerOpen(String path, int[] size, long id);
  static native Bitmap pickerRegion(long handle, boolean hdr, int x, int y, int width, int height,
                                    int ow, int oh, float peak, long id);
  static native void pickerClose(long handle);
  static native void cancelPicker(long id);
  private static Bitmap makePickerBitmap(int w, int h, float peak, java.nio.ByteBuffer rgba,
                                         java.nio.ByteBuffer gain) {
    Bitmap image = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888, false,
        android.graphics.ColorSpace.get(android.graphics.ColorSpace.Named.DISPLAY_P3));
    image.copyPixelsFromBuffer(rgba);
    if (android.os.Build.VERSION.SDK_INT >= 34 && gain != null) {
      Bitmap mask = Bitmap.createBitmap(w, h, Bitmap.Config.ALPHA_8);
      int pitch = (w + 3) & ~3;
      if (mask.getRowBytes() != pitch) {
        java.nio.ByteBuffer packed = java.nio.ByteBuffer.allocate(mask.getByteCount());
        for (int y = 0; y < h; ++y) {
          gain.limit(y * pitch + w).position(y * pitch);
          packed.position(y * mask.getRowBytes());
          packed.put(gain);
        }
        packed.rewind();
        gain = packed;
      }
      mask.copyPixelsFromBuffer(gain);
      android.graphics.Gainmap map = new android.graphics.Gainmap(mask);
      float ratio = 10000f / 203f;
      map.setRatioMin(1, 1, 1);
      map.setRatioMax(ratio, ratio, ratio);
      map.setGamma(1, 1, 1);
      map.setEpsilonSdr(0, 0, 0);
      map.setEpsilonHdr(0, 0, 0);
      map.setMinDisplayRatioForHdrTransition(1);
      map.setDisplayRatioForFullHdr(peak);
      image.setGainmap(map);
    }
    return image;
  }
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
