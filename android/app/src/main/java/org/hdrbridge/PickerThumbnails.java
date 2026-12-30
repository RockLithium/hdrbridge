package org.hdrbridge;

import android.app.ActivityManager;
import android.content.ContentResolver;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.ImageDecoder;
import android.net.Uri;
import android.os.*;
import android.util.LruCache;
import android.util.Size;
import android.widget.ImageView;
import java.io.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.AtomicLong;
import org.hdrbridge.PickerFiles.Item;

final class PickerThumbnails implements AutoCloseable {
  private static final int FILM = 360;
  private final int overviewEdge;
  static final AtomicLong sequence = new AtomicLong();
  private final Context context;
  private final boolean hdr;
  private final long largePixels;
  private final Handler ui = new Handler(Looper.getMainLooper());
  private final ExecutorService decoders = pool(3), drafts = pool(1), storage = PickerCache.IO;
  private final LinkedHashMap<ImageView, Request> pending = new LinkedHashMap<>();
  private final Map<String, Job> running = new HashMap<>();
  private final PickerCache disk;
  private boolean useDisk, reading, posted, scrolling, closed;
  private int generation, writes;
  private Job draft;
  private final LruCache<String, PickerCache.Tile> cache = new LruCache<String, PickerCache.Tile>(
      (int)Math.min(Runtime.getRuntime().maxMemory() / 6, 64L << 20)) {
    @Override protected int sizeOf(String key, PickerCache.Tile tile) {
      Bitmap b = tile.bitmap();
      int bytes = b.getAllocationByteCount();
      if (Build.VERSION.SDK_INT >= 34 && b.hasGainmap())
        bytes += b.getGainmap().getGainmapContents().getAllocationByteCount();
      return bytes;
    }
  };

  static ExecutorService pool(int size) {
    return Executors.newFixedThreadPool(size, task -> new Thread(() -> {
      android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND);
      task.run();
    }, "picker-loader"));
  }

  private final class Request {
    final Item item;
    final int edge, epoch = generation;
    final boolean tile, persistent, heavy;
    final String key;
    final Runnable failed;
    boolean checkedDisk, triedDraft, platform;
    Request(Item i, int edge, boolean tile, Runnable failed) {
      item = i;
      this.edge = edge;
      this.tile = tile;
      this.failed = failed;
      key = hdr + ":" + edge + ":" + i.revision;
      persistent = tile && !i.trashed && (i.modified > 0 || i.generation > 0);
      checkedDisk = !useDisk || !persistent;
      heavy = i.pixels > largePixels || (i.pixels == 0 && i.size > largePixels / 3);
      platform = Build.VERSION.SDK_INT >= 28 && switch (i.ext) {
        case "jpg", "jpeg", "jpe", "jfif", "webp", "gif", "bmp", "png" -> true;
        default -> false;
      };
    }
  }

  private static final class Job {
    final long id = sequence.incrementAndGet();
    final Request request;
    final CancellationSignal stop = new CancellationSignal();
    Job(Request request) { this.request = request; }
  }

  PickerThumbnails(Context context, boolean hdr, boolean useDisk) {
    this.context = context.getApplicationContext();
    this.hdr = hdr;
    android.util.DisplayMetrics metrics = context.getResources().getDisplayMetrics();
    overviewEdge = Math.min(4096, Math.max(1920, Math.max(metrics.widthPixels, metrics.heightPixels)));
    this.useDisk = useDisk;
    disk = PickerCache.get(context);
    ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
    context.getSystemService(ActivityManager.class).getMemoryInfo(memory);
    largePixels = Math.min(80_000_000, Math.min(memory.totalMem / 160, memory.availMem / 48));
  }

  void bind(ImageView view, Item item, boolean large, Runnable failed) {
    request(view, new Request(item, large ? overviewEdge : FILM, false, failed));
  }

  boolean loading(ImageView view) { return pending.containsKey(view); }
  boolean platformOverview(ImageView view) {
    return view.getTag() instanceof Request r && r.edge == overviewEdge && r.platform;
  }

  void showCached(ImageView view, Item item) {
    unbind(view);
    PickerCache.Tile cached = cache.get(item.revision);
    if (cached != null) view.setImageBitmap(cached.bitmap());
  }

  void bindTile(ImageView view, Item item, int width, Runnable failed) {
    int edge = Math.min(PickerCache.MAX_EDGE, Math.max(PickerCache.MIN_EDGE,
        (int)Math.ceil(width * 1.1 / PickerCache.STEP) * PickerCache.STEP));
    request(view, new Request(item, edge, true, failed));
  }

  void scrolling(boolean moving) {
    scrolling = moving;
    schedule();
  }

  private void request(ImageView view, Request r) {
    Request old = (Request)view.getTag();
    if (old != null && old.epoch == generation && old.key.equals(r.key)) return;
    pending.remove(view);
    view.setTag(r);
    PickerCache.Tile cached = cache.get(r.item.revision);
    if (cached != null && (r.edge == FILM || r.tile && cached.edge() >= r.edge)) {
      view.setImageBitmap(cached.bitmap());
      return;
    }
    if (old == null || old.epoch != generation || !old.item.revision.equals(r.item.revision) ||
        view.getDrawable() == null) view.setImageBitmap(cached == null ? null : cached.bitmap());
    if (cached != null && cached.edge() > 0) r.checkedDisk = true;
    pending.put(view, r);
    schedule();
  }

  void unbind(ImageView view) {
    pending.remove(view);
    view.setTag(null);
    view.setImageDrawable(null);
    schedule();
  }

  void schedule() {
    if (closed || posted) return;
    posted = true;
    ui.post(this::pump);
  }

  private boolean wanted(Job job) {
    for (Request r : pending.values())
      if (r.item.revision.equals(job.request.item.revision)) return true;
    return false;
  }

  // The UI owns the queue. Workers only see a single job, never the scroll backlog.
  private void pump() {
    posted = false;
    if (closed) return;
    Iterator<Map.Entry<ImageView, Request>> it = pending.entrySet().iterator();
    while (it.hasNext()) {
      ImageView v = it.next().getKey();
      if (!v.isAttachedToWindow() || !v.isShown()) {
        v.setTag(null);
        it.remove();
      }
    }
    int nativeJobs = 0, platformJobs = 0;
    boolean heavy = false;
    for (Job job : running.values()) {
      if (!wanted(job)) job.stop.cancel();
      if (job.request.platform) ++platformJobs;
      else {
        ++nativeJobs;
        heavy |= job.request.heavy;
      }
    }
    if (draft != null && !wanted(draft)) draft.stop.cancel();
    ArrayList<Request> requests = new ArrayList<>(pending.values());
    requests.sort(Comparator.comparingInt(r -> r.edge == overviewEdge ? 0 : r.edge == FILM ? 2 : 1));
    for (Request r : requests) {
      if (!r.checkedDisk) {
        if (!reading) readDisk(r);
        continue;
      }
      if (running.size() == 3 || scrolling || running.containsKey(r.item.revision)) continue;
      // Reserve capacity for the other decoder. A slow PNG can coexist with a
      // sampled JPEG, and neither waits behind two HEVC/AV1 images.
      if (r.platform) {
        if (platformJobs == 2) continue;
        ++platformJobs;
      } else {
        if (nativeJobs == 2 || (heavy && r.heavy)) continue;
        ++nativeJobs;
        heavy |= r.heavy;
      }
      Job job = new Job(r);
      running.put(r.item.revision, job);
      decoders.execute(() -> decodeJob(job));
    }
    if (Build.VERSION.SDK_INT < 29 || draft != null) return;
    Request first = null;
    for (Map.Entry<ImageView, Request> entry : pending.entrySet()) {
      Request r = entry.getValue();
      if (r.triedDraft || !r.checkedDisk || entry.getKey().getDrawable() != null) continue;
      if (!scrolling && r.edge != overviewEdge && !r.heavy && r.item.size < (2 << 20) &&
          running.containsKey(r.item.revision)) continue;
      if (first == null || r.edge == overviewEdge) first = r;
      if (r.edge == overviewEdge) break;
    }
    if (first != null) {
      first.triedDraft = true;
      Job job = draft = new Job(first);
      drafts.execute(() -> loadDraft(job));
    }
  }

  @android.annotation.TargetApi(29)
  private void loadDraft(Job job) {
    Bitmap b = null;
    try {
      b = context.getContentResolver().loadThumbnail(job.request.item.uri, new Size(256, 256), job.stop);
    } catch (IOException | RuntimeException | OutOfMemoryError ignored) {}
    Bitmap result = b;
    ui.post(() -> {
      if (closed) return;
      draft = null;
      if (result != null && !job.stop.isCanceled()) {
        for (Map.Entry<ImageView, Request> entry : pending.entrySet()) {
          if (entry.getValue().item.revision.equals(job.request.item.revision)
              && entry.getKey().getDrawable() == null) entry.getKey().setImageBitmap(result);
        }
      }
      schedule();
    });
  }

  private void readDisk(Request r) {
    reading = true;
    storage.execute(() -> {
      PickerCache.Tile tile = null;
      try { tile = disk.readTile(hdr, r.item.revision); }
      catch (OutOfMemoryError ignored) {}
      PickerCache.Tile result = tile;
      ui.post(() -> {
        if (closed) return;
        reading = false;
        if (r.epoch == generation && useDisk) {
          for (Request waiter : pending.values())
            if (waiter.tile && waiter.item.revision.equals(r.item.revision)) waiter.checkedDisk = true;
          if (result != null)
            deliver(new Request(r.item, result.edge(), true, null), result.bitmap());
        }
        schedule();
      });
    });
  }

  private void decodeJob(Job job) {
    Request r = job.request;
    Bitmap b = null;
    try {
      job.stop.throwIfCanceled();
      b = r.platform ? platformDecode(r) : decode(job);
      if (b != null && r.edge == overviewEdge && !job.stop.isCanceled()) b.prepareToDraw();
    } catch (OutOfMemoryError ignored) {
      cache.evictAll();
    } catch (Exception ignored) {}
    Bitmap result = b;
    ui.post(() -> {
      if (closed) return;
      running.remove(r.item.revision);
      if (r.epoch == generation && !job.stop.isCanceled()) {
        if (r.platform && result == null) {
          for (Request waiter : pending.values())
            if (waiter.item.revision.equals(r.item.revision)) waiter.platform = false;
          schedule();
          return;
        }
        deliver(r, result);
        if (useDisk && result != null && r.persistent && writes < 6) {
          ++writes;
          storage.execute(() -> {
            try { disk.writeTile(hdr, r.item.revision, r.edge, result); }
            catch (OutOfMemoryError ignored) {}
            finally { ui.post(() -> --writes); }
          });
        }
      }
      schedule();
    });
  }

  private void deliver(Request r, Bitmap result) {
    if (result != null && r.edge != overviewEdge) {
      PickerCache.Tile old = cache.get(r.item.revision);
      int edge = r.tile ? r.edge : 0;
      if (old == null || edge >= old.edge()) cache.put(r.item.revision, new PickerCache.Tile(edge, result));
    }
    Iterator<Map.Entry<ImageView, Request>> it = pending.entrySet().iterator();
    while (it.hasNext()) {
      Map.Entry<ImageView, Request> entry = it.next();
      ImageView v = entry.getKey();
      Request next = entry.getValue();
      if (!next.item.revision.equals(r.item.revision)) continue;
      // Reused strip cells must not retain a screen-sized bitmap after a page change.
      if (r.edge == overviewEdge && next.edge != overviewEdge) continue;
      if (r.key.equals(next.key) || (result != null &&
          (next.edge == FILM || r.tile && next.tile && r.edge >= next.edge))) {
        it.remove();
        if (result != null) v.setImageBitmap(result);
        else if (next.failed != null && v.getDrawable() == null) next.failed.run();
        else v.invalidate();
      } else if (result != null && v.getDrawable() == null) v.setImageBitmap(result);
    }
  }

  private Bitmap platformDecode(Request r) throws IOException {
    Item item = r.item;
    if (Build.VERSION.SDK_INT < 28 || ("png".equals(item.ext) && !plainPng(item))) return null;
    Bitmap b = platform(context.getContentResolver(), item.uri, r.edge, r.tile);
    if (hdr && Build.VERSION.SDK_INT >= 34 && !b.hasGainmap() && hasSecondaryJpeg(item)) return null;
    return b;
  }

  private Bitmap decode(Job job) throws IOException {
    return withFile(context, job.request.item, job.stop, path -> nativeDecode(job, path));
  }

  interface FileReader<T> { T read(String path); }
  static <T> T withFile(Context context, Item item, CancellationSignal stop, FileReader<T> reader) throws IOException {
    ContentResolver resolver = context.getContentResolver();
    stop.throwIfCanceled();
    // Reopen a seekable, readable provider descriptor in the file-based codecs.
    // Cloud providers and pipes may only support streaming into a temporary file.
    try (ParcelFileDescriptor fd = resolver.openFileDescriptor(item.uri, "r", stop)) {
      if (fd == null) throw new FileNotFoundException();
      String path = "/proc/self/fd/" + fd.getFd();
      if (fd.getStatSize() > 0 && new File(path).canRead()) {
        try (FileInputStream probe = new FileInputStream(path)) {
          if (probe.getChannel().size() > 0) return reader.read(path);
        } catch (IOException ignored) {}
      }
      String suffix = item.supported() ? "." + item.ext : ".img";
      File temp = File.createTempFile("hb_picker_", suffix, context.getCacheDir());
      try {
        try (InputStream in = new ParcelFileDescriptor.AutoCloseInputStream(fd);
             OutputStream out = new FileOutputStream(temp)) {
          byte[] block = new byte[65536];
          for (int n; (n = in.read(block)) != -1;) {
            stop.throwIfCanceled();
            out.write(block, 0, n);
          }
        }
        return reader.read(temp.getAbsolutePath());
      } finally {
        temp.delete();
      }
    }
  }

  private Bitmap nativeDecode(Job job, String path) {
    job.stop.setOnCancelListener(() -> NativeBridge.cancelPicker(job.id));
    try {
      job.stop.throwIfCanceled();
      Request r = job.request;
      return NativeBridge.pickerBitmap(path, r.edge, hdr, r.tile, job.id);
    } finally {
      job.stop.setOnCancelListener(null);
    }
  }

  @android.annotation.TargetApi(28)
  private static Bitmap platform(ContentResolver resolver, Uri uri, int edge, boolean tile) throws IOException {
    return ImageDecoder.decodeBitmap(ImageDecoder.createSource(resolver, uri), (decoder, info, src) -> {
      int w = info.getSize().getWidth(), h = info.getSize().getHeight();
      double scale = tile ? Math.min(1., Math.min((double)edge / Math.min(w, h), 1792. / Math.max(w, h)))
                          : Math.min(1., (double)edge / Math.max(w, h));
      decoder.setTargetSize(Math.max(1, (int)Math.round(w * scale)), Math.max(1, (int)Math.round(h * scale)));
      decoder.setAllocator(ImageDecoder.ALLOCATOR_SOFTWARE);
    });
  }

  private boolean hasSecondaryJpeg(Item item) throws IOException {
    if (!item.ext.startsWith("jp") && !"jfif".equals(item.ext)) return false;
    try (InputStream in = context.getContentResolver().openInputStream(item.uri)) {
      if (in == null) return false;
      byte[] header = new byte[65536];
      int length = 0;
      while (length < header.length) {
        int n = in.read(header, length, header.length - length);
        if (n <= 0) break;
        length += n;
      }
      String data = new String(header, 0, length, java.nio.charset.StandardCharsets.ISO_8859_1);
      return data.contains("MPF\0") || data.contains("hdrgm:") || data.contains("iso:ts:21496");
    }
  }

  private boolean plainPng(Item item) throws IOException {
    try (InputStream stream = context.getContentResolver().openInputStream(item.uri)) {
      if (stream == null) return false;
      DataInputStream in = new DataInputStream(new BufferedInputStream(stream));
      if (in.readLong() != 0x89504E470D0A1A0AL) return false;
      for (int left = 1024 * 1024; left > 0;) {
        int n = in.readInt(), type = in.readInt();
        if (type == 0x49444154) return true;
        if (type == 0x63494350 || type == 0x69434350 || n < 0 || n > left) return false;
        if (type == 0x49484452) {
          if (n != 13 || in.skipBytes(8) != 8 || in.readUnsignedByte() > 8) return false;
          n -= 9;
        }
        left -= n + 12;
        if (in.skipBytes(n + 4) != n + 4) return false;
      }
      return false;
    }
  }

  void setDisk(boolean enabled) {
    if (enabled == useDisk) return;
    clearMemory();
    useDisk = enabled;
  }

  void clearMemory() {
    ++generation;
    if (draft != null) draft.stop.cancel();
    for (Job job : running.values()) job.stop.cancel();
    pending.clear();
    cache.evictAll();
  }

  @Override public void close() {
    closed = true;
    clearMemory();
    decoders.shutdownNow();
    drafts.shutdownNow();
    ui.removeCallbacksAndMessages(null);
  }
}
