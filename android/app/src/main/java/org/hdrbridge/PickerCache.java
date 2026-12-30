package org.hdrbridge;

import android.graphics.Bitmap;
import android.graphics.ColorSpace;
import android.graphics.Gainmap;
import android.os.Build;
import java.io.*;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.zip.*;

/** Private, disposable display pixels. Keep gain maps separate and avoid a second lossy encode. */
final class PickerCache {
  static final String SETTING = "thumbnail_cache_limit";
  static final String[] LABELS = {"Off", "256 MiB", "512 MiB", "1 GiB", "2 GiB", "4 GiB"};
  static final int DEFAULT = 3;
  static final java.util.concurrent.ExecutorService IO = PickerThumbnails.pool(1);
  private static PickerCache instance;
  static synchronized PickerCache get(android.content.Context context) {
    if (instance == null) {
      instance = new PickerCache(context.getCacheDir());
      instance.setLimit(limit(context));
    }
    return instance;
  }
  static int limit(android.content.Context context) {
    int value = context.getSharedPreferences(UiStrings.PREFERENCES, 0).getInt(SETTING, DEFAULT);
    return value < 0 || value >= LABELS.length ? DEFAULT : value;
  }
  private long limit = 1L << 30;
  void setLimit(int index) {
    IO.execute(() -> {
      limit = index == 0 ? 0 : (256L << 20) << (index - 1);
      index();
      trim();
    });
  }
  long usage() { index(); return bytes; }

  private void trim() {
    Iterator<Map.Entry<File, Long>> it = entries.entrySet().iterator();
    while (bytes > limit && it.hasNext()) {
      Map.Entry<File, Long> entry = it.next();
      entry.getKey().delete();
      bytes -= entry.getValue();
      it.remove();
    }
  }
  private final File dir;
  private final String prefix;
  private final Map<File, Long> entries = new LinkedHashMap<>(128, .75f, true);
  private long bytes;
  private boolean indexed;

  PickerCache(File cache) {
    dir = new File(cache, "picker");
    prefix = "3:" + Build.VERSION.SDK_INT + ":";
  }

  private File file(String key) {
    return new File(dir, UUID.nameUUIDFromBytes((prefix + key).getBytes(StandardCharsets.UTF_8)).toString());
  }

  private void index() {
    if (indexed) return;
    indexed = true;
    File[] files = dir.listFiles();
    if (files == null) return;
    Arrays.sort(files, Comparator.comparingLong(File::lastModified));
    for (File f : files) {
      if (f.getName().endsWith(".tmp")) { f.delete(); continue; }
      long length = f.length();
      bytes += length;
      entries.put(f, length);
    }
  }

  void clear() {
    index();
    for (File f : entries.keySet()) f.delete();
    entries.clear();
    bytes = 0;
  }

  record Tile(int edge, Bitmap bitmap) {}
  static final int MIN_EDGE = 256, MAX_EDGE = 1024, STEP = 64;
  private static String key(boolean hdr, int edge, String revision) {
    return hdr + ":" + edge + ":" + revision;
  }

  // Older picker builds stored a separate entry per size. Prefer the sharpest one.
  Tile readTile(boolean hdr, String revision) {
    index();
    for (int edge = MAX_EDGE; edge >= MIN_EDGE; edge -= STEP) {
      String key = key(hdr, edge, revision);
      if (!entries.containsKey(file(key))) continue;
      Bitmap image = read(key);
      if (image != null) return new Tile(edge, image);
    }
    return null;
  }

  void discard(String revision) {
    index();
    for (int size = MIN_EDGE; size <= MAX_EDGE; size += STEP) {
      for (int mode = 0; mode < 2; mode++) {
        File old = file(key(mode == 1, size, revision));
        if (entries.containsKey(old) && (old.delete() || !old.exists())) bytes -= entries.remove(old);
      }
    }
  }

  void writeTile(boolean hdr, String revision, int edge, Bitmap image) {
    if (limit == 0) return;
    index();
    for (int size = MAX_EDGE; size > edge; size -= STEP)
      if (entries.containsKey(file(key(hdr, size, revision)))) return;
    String key = key(hdr, edge, revision);
    write(key, image);
    if (!entries.containsKey(file(key))) return;
    for (int size = MIN_EDGE; size < edge; size += STEP) {
      File old = file(key(hdr, size, revision));
      if (entries.containsKey(old) && (old.delete() || !old.exists())) bytes -= entries.remove(old);
    }
  }

  private Bitmap read(String key) {
    index();
    File f = file(key);
    Long size = entries.get(f);
    if (size == null) return null;
    Inflater inflater = new Inflater();
    try (DataInputStream in = new DataInputStream(new BufferedInputStream(
        new InflaterInputStream(new FileInputStream(f), inflater, 65536), 8192))) {
      Bitmap b = readPixels(in);
      if (in.readBoolean()) {
        if (Build.VERSION.SDK_INT < 34) throw new IOException();
        Gainmap g = new Gainmap(readPixels(in));
        g.setRatioMin(in.readFloat(), in.readFloat(), in.readFloat());
        g.setRatioMax(in.readFloat(), in.readFloat(), in.readFloat());
        g.setGamma(in.readFloat(), in.readFloat(), in.readFloat());
        g.setEpsilonSdr(in.readFloat(), in.readFloat(), in.readFloat());
        g.setEpsilonHdr(in.readFloat(), in.readFloat(), in.readFloat());
        g.setMinDisplayRatioForHdrTransition(in.readFloat());
        g.setDisplayRatioForFullHdr(in.readFloat());
        b.setGainmap(g);
      }
      if (in.read() != -1) throw new IOException();
      f.setLastModified(System.currentTimeMillis());
      return b;
    } catch (IOException | RuntimeException ignored) {
      entries.remove(f);
      bytes -= size;
      f.delete();
      return null;
    } finally { inflater.end(); }
  }

  private static Bitmap readPixels(DataInputStream in) throws IOException {
    int w = in.readInt(), h = in.readInt(), length = in.readInt();
    if (w < 1 || h < 1 || w > 1792 || h > 1792 || length < 1 || length > 8 * w * h + 8 * h)
      throw new IOException();
    Bitmap.Config config = Bitmap.Config.valueOf(in.readUTF());
    int space = in.readInt();
    boolean alpha = in.readBoolean();
    Bitmap b = config == Bitmap.Config.ALPHA_8 ? Bitmap.createBitmap(w, h, config)
        : Bitmap.createBitmap(w, h, config, alpha, ColorSpace.get(ColorSpace.Named.values()[space]));
    if (b.getByteCount() != length) throw new IOException();
    ByteBuffer pixels = ByteBuffer.allocate(length);
    in.readFully(pixels.array());
    b.copyPixelsFromBuffer(pixels);
    return b;
  }

  private void write(String key, Bitmap image) {
    if (limit == 0) return;
    index();
    if (!dir.isDirectory() && !dir.mkdirs()) return;
    File f = file(key), temp = new File(dir, f.getName() + ".tmp");
    try {
      Deflater deflater = new Deflater(Deflater.BEST_SPEED);
      try (DataOutputStream out = new DataOutputStream(new BufferedOutputStream(new DeflaterOutputStream(
          new FileOutputStream(temp), deflater, 65536), 8192))) {
        writePixels(out, image);
        boolean hdr = Build.VERSION.SDK_INT >= 34 && image.hasGainmap();
        out.writeBoolean(hdr);
        if (Build.VERSION.SDK_INT >= 34 && hdr) {
          Gainmap g = image.getGainmap();
          if (Build.VERSION.SDK_INT >= 36 && g.getAlternativeImagePrimaries() != null) return;
          if (Build.VERSION.SDK_INT >= 36 && g.getGainmapDirection() != Gainmap.GAINMAP_DIRECTION_SDR_TO_HDR) return;
          writePixels(out, g.getGainmapContents());
          for (float[] triple : new float[][]{g.getRatioMin(), g.getRatioMax(), g.getGamma(),
                                             g.getEpsilonSdr(), g.getEpsilonHdr()})
            for (float v : triple) out.writeFloat(v);
          out.writeFloat(g.getMinDisplayRatioForHdrTransition());
          out.writeFloat(g.getDisplayRatioForFullHdr());
        }
      } finally { deflater.end(); }
      if (!temp.renameTo(f)) return;
      long length = f.length();
      Long old = entries.put(f, length);
      bytes += length - (old == null ? 0L : old);
      trim();
    } catch (IOException | RuntimeException ignored) {
      // An unsupported bitmap or a full cache must never break the preview.
    } finally {
      temp.delete();
    }
  }

  private static void writePixels(DataOutputStream out, Bitmap b) throws IOException {
    ColorSpace color = b.getColorSpace();
    int id = color == null ? -1 : color.getId();
    if (b.getConfig() != Bitmap.Config.ALPHA_8 && (id < 0 || id >= ColorSpace.Named.values().length ||
        !color.equals(ColorSpace.get(ColorSpace.Named.values()[id])))) throw new IOException();
    out.writeInt(b.getWidth());
    out.writeInt(b.getHeight());
    out.writeInt(b.getByteCount());
    out.writeUTF(b.getConfig().name());
    out.writeInt(id);
    out.writeBoolean(b.hasAlpha());
    ByteBuffer buffer = ByteBuffer.allocate(b.getByteCount());
    b.copyPixelsToBuffer(buffer);
    out.write(buffer.array());
  }
}
