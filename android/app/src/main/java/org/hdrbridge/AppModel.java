package org.hdrbridge;

import android.content.*;
import android.database.Cursor;
import android.net.Uri;
import android.provider.*;
import java.io.*;
import java.security.*;
import java.util.*;
import java.util.concurrent.*;
import org.json.*;

/** Process-retained state; work uses application context only. All native calls are serialized. */
final class AppModel {
  static AppModel instance;
  static synchronized AppModel get(Context c) {
    if (instance == null)
      instance = new AppModel(c.getApplicationContext());
    return instance;
  }
  final Context context;
  final ExecutorService executor = Executors.newSingleThreadExecutor();
  final ArrayList<Source> sources = new ArrayList<>();
  final ArrayList<Task> tasks = new ArrayList<>();
  volatile boolean fp32;
  static final String[] WORKING_FORMATS = {"Rec.2020 PQ16", "Rec.2020 Linear FP32"};
  synchronized boolean setWorkingFormat(boolean linear) {
    if (fp32 == linear) return true;
    if (running) return false;
    fp32 = linear;
    context.getSharedPreferences(UiStrings.PREFERENCES, 0).edit().putBoolean("linear_fp32", linear).apply();
    return true;
  }

  volatile boolean running, cancelled, updateInstalling;
  boolean changingFiles;
  synchronized boolean acquireFiles() {
    if (changingFiles || running || updateInstalling) return false;
    changingFiles = true;
    return true;
  }
  synchronized void releaseFiles() { changingFiles = false; }

  synchronized List<Source> fileSources() {
    Set<Source> all = new LinkedHashSet<>(sources);
    for (Task task : tasks) all.add(task.source);
    return new ArrayList<>(all);
  }

  synchronized boolean canChange(Source source, boolean delete) {
    if (source.inspecting || source.previewReaders != 0) return false;
    if (delete) for (Task task : tasks)
      if (task.source == source && ("Ready".equals(task.status) || "Running".equals(task.status))) return false;
    return true;
  }

  synchronized void changedFile(Source source, Uri replacement, String name) {
    source.releaseCache();
    if (replacement == null) sources.remove(source);
    else {
      source.uri = replacement;
      source.name = name;
    }
  }
  volatile Runnable listener;
  interface OpenSource { InputStream open() throws IOException; }
  static final class Revision {
    static final Revision UNKNOWN = new Revision(-1, -1);
    final long size, modified, generation;
    Revision(long size, long modified) { this(size, modified, 0); }
    Revision(long size, long modified, long generation) {
      this.generation = generation;
      this.size = size;
      this.modified = modified;
    }
    boolean differsFrom(Revision previous) {
      return (generation > 0 && generation != previous.generation) || (size >= 0 && size != previous.size) || (modified > 0 && modified != previous.modified);
    }
  }
  static final class Snapshot implements AutoCloseable {
    final File file;
    final Revision revision;
    JSONObject info;
    int decode;
    private int readers;
    private boolean retired;
    Snapshot(File file, Revision revision) {
      this.file = file;
      this.revision = revision;
    }
    synchronized Snapshot acquire() {
      ++readers;
      return this;
    }
    synchronized void retire() {
      retired = true;
      if (readers == 0) file.delete();
    }
    @Override public synchronized void close() {
      if (--readers == 0 && retired) file.delete();
    }
  }
  static final class Inspection implements AutoCloseable {
    private final Snapshot snapshot;
    final File file;
    final JSONObject info;
    final int decode;
    final long version;

    Inspection(Snapshot snapshot, long version) {
      this.snapshot = snapshot;
      this.file = snapshot.file;
      this.info = snapshot.info;
      this.decode = snapshot.decode;
      this.version = version;
    }
    @Override public void close() { snapshot.close(); }
  }

  static final class Interpretation {
    final long version;
    final int color;
    Interpretation(long version, int color) {
      this.version = version;
      this.color = color;
    }
    int forSource(Source s) { return version == s.version ? color : 0; }
  }

  static class Source {
    volatile Uri uri;
    volatile String name;
    boolean temporaryGrant;
    final String id = UUID.randomUUID().toString();
    int previewReaders;
    boolean fromGallery;
    // UI cleanup must not wait for a provider read or native inspection on this source.
    private final Object cacheLock = new Object();
    private Snapshot cached;
    volatile int color;
    volatile long version;
    private Revision lastKnown = Revision.UNKNOWN;

    Interpretation interpretation() {
      synchronized (cacheLock) { return new Interpretation(version, color); }
    }
    boolean applyColor(long expectedVersion, int value) {
      synchronized (cacheLock) {
        if (expectedVersion != version) return false;
        JSONObject current = info;
        if (value != 0 && current != null &&
            (current.optBoolean("gainMapPresent") || "CMYK".equals(current.optString("colorModel"))))
          return false;
        color = value;
        return true;
      }
    }
    volatile JSONObject info;
    String gainMapExtension() {
      JSONObject current = info;
      return current == null ? "" : current.optString("gainMapDefaultExportExtension");
    }
    volatile String error = "";
    boolean selected = true;
    volatile boolean inspecting;
    Source(Uri u, String n) {
      uri = u;
      name = n;
    }
    synchronized Snapshot snapshot(File cache, Revision revision, OpenSource provider) throws Exception {
      synchronized (cacheLock) {
        if (cached != null && cached.file.isFile() && !revision.differsFrom(cached.revision))
          return cached.acquire();
      }
      String ext = "";
      int d = name.lastIndexOf('.');
      if (d >= 0)
        ext = name.substring(d).replaceAll("[^A-Za-z0-9.]", "");
      File staged = File.createTempFile("hdr_source_", ext, cache);
      try (InputStream in = provider.open();
          OutputStream out = new FileOutputStream(staged)) {
        if (in == null)
          throw new IOException("Cannot open source");
        copy(in, out);
      } catch (Exception e) {
        staged.delete();
        throw e;
      }
      synchronized (cacheLock) {
        if ((lastKnown.generation > 0 && revision.generation > 0 && lastKnown.generation != revision.generation) ||
            (lastKnown.size >= 0 && revision.size >= 0 && lastKnown.size != revision.size) ||
            (lastKnown.modified > 0 && revision.modified > 0 && lastKnown.modified != revision.modified)) {
          color = 0;
          version++;
        }
        lastKnown = new Revision(revision.size >= 0 ? revision.size : lastKnown.size,
                                 revision.modified > 0 ? revision.modified : lastKnown.modified,
                                 revision.generation > 0 ? revision.generation : lastKnown.generation);
        if (cached != null) cached.retire();
        cached = new Snapshot(staged, revision);
        return cached.acquire();
      }
    }
    void releaseCache() {
      synchronized (cacheLock) {
        if (cached != null) cached.retire();
        cached = null;
      }
    }
  }
  static class Task {
    final Source source;
    Interpretation interpretation;
    Options options;
    Uri folder, output;
    String customStem;
    String filename, status = "Ready", detail = "", hash = "";
    int progress;
    Task(Source s, Options o, Uri f) {
      source = s;
      interpretation = s.interpretation();
      options = o;
      folder = f;
      filename = o.filename(s.name, s.gainMapExtension());
    }
    void updateOptions(Options next) {
      options = next.copy();
      String generated = options.filename(source.name, source.gainMapExtension());
      filename = customStem == null ? generated : customStem + generated.substring(generated.lastIndexOf('.'));
      status = "Ready";
      progress = 0;
      detail = "";
      output = null;
      hash = "";
    }
  }
  AppModel(Context c) {
    context = c;
    fp32 = c.getSharedPreferences(UiStrings.PREFERENCES, 0).getBoolean("linear_fp32", false);
    try { ConversionWorkspace.cleanupAbandoned(c.getCacheDir()); }
    catch (IOException ignored) { /* Retry cleanup at a later launch. */ }
    File[] files = c.getCacheDir().listFiles();
    if (files != null)
      for (File f : files)
        if (f.getName().startsWith("hdr_source_") || f.getName().startsWith("hdr_output_"))
          f.delete();
  }
  void changed() {
    Runnable r = listener;
    if (r != null)
      r.run();
  }
  synchronized Source add(Uri uri, String name) {
    for (Source s : sources)
      if (s.uri.equals(uri)) {
        s.selected = true;
        return s;
      }
    for (Task task : tasks) {
      if (task.source.uri.equals(uri)) {
        task.source.selected = true;
        sources.add(task.source);
        return task.source;
      }
    }
    Source s = new Source(uri, name);
    sources.add(s);
    return s;
  }
  synchronized Source fromGallery(Uri uri, String name) {
    Source s = add(uri, name);
    s.fromGallery = true;
    return s;
  }
  void inspect(Source s) {
    synchronized (this) {
      if (s.inspecting || updateInstalling)
        return;
      s.inspecting = true;
    }
    changed();
    executor.execute(() -> {
      try {
        if (hasSourceReference(s)) inspectNow(s).close();
      } catch (Exception e) {
        s.error = message(e);
      } finally {
        synchronized (AppModel.this) {
          s.inspecting = false;
          release(s);
        }
        changed();
      }
    });
  }
  synchronized Source acquirePreview(String id) throws IOException {
    for (Source s : sources)
      if (s.id.equals(id)) { ++s.previewReaders; return s; }
    for (Task t : tasks)
      if (t.source.id.equals(id)) { ++t.source.previewReaders; return t.source; }
    throw new IOException("Source no longer available");
  }
  synchronized void releasePreview(Source s) {
    --s.previewReaders;
    release(s);
  }
  private Revision revision(Uri uri) {
    boolean media = MediaStore.AUTHORITY.equals(uri.getAuthority());
    String modified = media
        ? MediaStore.MediaColumns.DATE_MODIFIED : DocumentsContract.Document.COLUMN_LAST_MODIFIED;
    String[] columns = media && android.os.Build.VERSION.SDK_INT >= 30
        ? new String[]{OpenableColumns.SIZE, modified, MediaStore.MediaColumns.GENERATION_MODIFIED}
        : new String[]{OpenableColumns.SIZE, modified};
    try (Cursor c = context.getContentResolver().query(uri, columns, null, null, null)) {
      if (c != null && c.moveToFirst()) {
        int size = c.getColumnIndex(OpenableColumns.SIZE);
        int time = c.getColumnIndex(modified);
        int generation = columns.length > 2 ? c.getColumnIndex(columns[2]) : -1;
        return new Revision(size < 0 || c.isNull(size) ? -1 : c.getLong(size),
                            time < 0 || c.isNull(time) ? -1 : c.getLong(time) * (media ? 1000L : 1L),
                            generation < 0 || c.isNull(generation) ? 0 : c.getLong(generation));
      }
    } catch (RuntimeException ignored) {
      // A document provider can be unavailable while the cached copy remains usable.
    }
    return Revision.UNKNOWN;
  }
  Inspection inspectNow(Source s) throws Exception { return inspectNow(s, fp32, null); }
  Inspection inspectNow(Source s, boolean linear, Interpretation task) throws Exception {
    synchronized (s) {
      Snapshot snapshot = null;
      try {
        snapshot = s.snapshot(context.getCacheDir(), revision(s.uri),
            () -> context.getContentResolver().openInputStream(s.uri));
        int decode = (task == null ? s.color : task.forSource(s)) | (linear ? 65536 : 0);
        if (snapshot.info == null || snapshot.decode != decode) {
          snapshot.info = new JSONObject(NativeBridge.inspectWithColor(snapshot.file.getAbsolutePath(), decode));
          snapshot.decode = decode;
        }
        if (task == null || (decode & 65535) == s.color) {
          s.info = snapshot.info;
          s.error = "";
        }
        return new Inspection(snapshot, s.version);
      } catch (Exception | Error e) {
        if (snapshot != null) snapshot.close();
        if (task == null) {
          s.info = null;
          s.error = e.getMessage() == null ? e.toString() : e.getMessage();
        }
        throw e;
      }
    }
  }
  synchronized void addTasks(Options o, Uri folder) {
    for (Source s : sources)
      if (s.selected)
        tasks.add(new Task(s, o.copy(), folder));
    changed();
  }
  boolean start(Task only) {
    return startBatch(only == null ? null : Collections.singletonList(only));
  }
  static List<Task> readyBatch(List<Task> tasks, Collection<Task> requested) {
    Set<Task> selected = requested == null ? null : new HashSet<>(requested);
    List<Task> ready = new ArrayList<>();
    for (Task task : tasks)
      if ((selected == null || selected.contains(task)) && "Ready".equals(task.status)) ready.add(task);
    return ready;
  }
  boolean startBatch(Collection<Task> requested) {
    final List<Task> batch;
    synchronized (this) {
      if (running || updateInstalling || changingFiles) return false;
      batch = readyBatch(tasks, requested);
      if (batch.isEmpty()) return false;
      running = true;
      cancelled = false;
      NativeBridge.resetCancel();
    }
    try {
      context.startForegroundService(new Intent(context, ConversionService.class));
    } catch (RuntimeException e) {
      running = false;
      changed();
      throw e;
    }
    android.content.SharedPreferences settings = context.getSharedPreferences(UiStrings.PREFERENCES, 0);
    boolean preserve = settings.getBoolean("preserve_sdr_base", false);
    boolean reinhard = settings.getBoolean("reinhard_base", false);
    executor.execute(() -> {
      try {
        for (Task t : batch) {
          if (cancelled)
            break;
          if (t.status.equals("Ready")) {
            try { convert(t, preserve, reinhard); }
            finally { if (t.source.fromGallery) release(t.source); }
          }
        }
      } finally {
        running = false;
        context.stopService(new Intent(context, ConversionService.class));
        changed();
      }
    });
    changed();
    return true;
  }
  void cancel() {
    synchronized (this) {
      if (!running) return;
      cancelled = true;
    }
    NativeBridge.cancel();
    changed();
  }
  private void convert(Task t, boolean preserve, boolean reinhard) {
    t.status = "Running";
    t.progress = 0;
    t.detail = "Inspecting";
    changed();
    File output = null;
    ConversionWorkspace workspace = null;
    final Inspection lease;
    try {
      lease = inspectNow(t.source, fp32, t.interpretation);
    } catch (Exception | OutOfMemoryError e) {
      t.status = "Failed";
      t.detail = e.getMessage();
      changed();
      return;
    }
    try (Inspection input = lease) {
      if (cancelled)
        throw new InterruptedException("Cancelled");
      if (t.options.format == 6 && !input.info.optBoolean("gainMapPresent", false)) {
        t.status = "Skipped";
        t.detail = "No gain map";
        return;
      }
      int dot = t.filename.lastIndexOf('.');
      String originalExtension = input.info.optString("gainMapDefaultExportExtension");
      if (t.options.format == 6 && t.options.extraction == 0 && !originalExtension.isEmpty()) {
        t.filename = (dot < 0 ? t.filename : t.filename.substring(0, dot)) + originalExtension;
        dot = t.filename.lastIndexOf('.');
      }
      String extension = dot < 0 ? "" : t.filename.substring(dot);
      workspace = ConversionWorkspace.create(context.getCacheDir(), extension);
      output = workspace.output();
      JSONObject nativeOptions = t.options.json();
      nativeOptions.put("preserve_sdr_base", preserve);
      nativeOptions.put("reinhard_base", reinhard);
      if (t.options.format != 6) nativeOptions.put("decode", input.decode);
      if (t.options.photoFrame && t.options.format != 6) {
        File font = new File(context.getFilesDir(), "Roboto-Bold.ttf");
        try (InputStream in = context.getAssets().open("fonts/Roboto-Bold.ttf");
             OutputStream out = new FileOutputStream(font)) { copy(in, out); }
        nativeOptions.put("frame_font_path", font.getAbsolutePath());
        File logoDir = new File(context.getFilesDir(), "frame-logos");
        if (logoDir.exists() && !logoDir.isDirectory())
          throw new IOException("Frame logo path is not a directory");
        if (!logoDir.exists() && !logoDir.mkdirs())
          throw new IOException("Cannot create frame logo directory");
        String[] logoAssets = context.getAssets().list("frame-logos");
        if (logoAssets == null) throw new IOException("Cannot list frame logos");
        java.util.Set<String> copiedLogos = new java.util.HashSet<>();
        for (String name : logoAssets) {
          if (!name.endsWith(".svg")) continue;
          File logo = new File(logoDir, name);
          try (InputStream in = context.getAssets().open("frame-logos/" + name);
               OutputStream out = new FileOutputStream(logo)) { copy(in, out); }
          copiedLogos.add(name);
        }
        File[] staleLogos = logoDir.listFiles((dir, name) -> name.endsWith(".svg") && !copiedLogos.contains(name));
        if (staleLogos != null) for (File stale : staleLogos) stale.delete();
        nativeOptions.put("frame_logo_path", logoDir.getAbsolutePath());
      }
      String result = NativeBridge.convert(input.file.getAbsolutePath(),
          output.getAbsolutePath(), workspace.nativeOptions(nativeOptions).toString(), (p, m) -> {
            t.progress = p;
            t.detail = m;
            changed();
          });
      if (cancelled)
        throw new InterruptedException("Cancelled");
      JSONObject res = new JSONObject(result);
      if (!res.optBoolean("success", false))
        throw new IOException(
            "Native conversion did not succeed: " + res.optString("error", result));
      t.detail = "Saving";
      changed();
      if (t.options.format == 6 && t.options.extraction == 0)
        t.filename = actualExtension(output, t.filename);
      Uri dest = createUnique(t.folder, t.filename);
      if (dest.equals(t.source.uri))
        throw new IOException("Destination is the source document");
      try (InputStream in = new FileInputStream(output);
          OutputStream out = context.getContentResolver().openOutputStream(dest, "w")) {
        if (out == null)
          throw new IOException("Cannot open output");
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        try (DigestInputStream digest = new DigestInputStream(in, md)) {
          copyOutput(digest, out);
        }
        StringBuilder h = new StringBuilder();
        for (byte b : md.digest()) h.append(String.format(Locale.ROOT, "%02x", b & 255));
        t.hash = h.toString();
      } catch (Exception e) {
        boolean removed = false;
        try {
          removed = DocumentsContract.deleteDocument(context.getContentResolver(), dest);
        } catch (Exception ignored) {
        }
        if (!removed)
          throw new IOException(AppModel.message(e) + "; partial output could not be removed", e);
        throw e;
      }
      t.output = dest;
      t.progress = 100;
      t.status = "Completed";
      JSONObject verify = res.optJSONObject("verification");
      t.detail = verify == null
          ? "Saved"
          : ("Saved • " + verify.optInt("width") + " × " + verify.optInt("height") + " • "
                + verify.optInt("bitDepth") + " bit");
    } catch (Exception e) {
      t.status = cancelled ? "Cancelled" : "Failed";
      t.detail = message(e);
    } finally {
      if (workspace != null) {
        try { workspace.close(); }
        catch (IOException cleanupError) {
          t.detail += " • Temporary cache cleanup pending";
        }
      }
      changed();
    }
  }
  Uri createUnique(Uri folder, String name) throws Exception {
    return createUnique(folder, name, mime(name));
  }
  Uri createUnique(Uri folder, String name, String type) throws Exception {
    String id = DocumentsContract.getTreeDocumentId(folder);
    Uri parent = DocumentsContract.buildDocumentUriUsingTree(folder, id),
        children = DocumentsContract.buildChildDocumentsUriUsingTree(folder, id);
    Set<String> names = new HashSet<>();
    try (Cursor c = context.getContentResolver().query(children,
             new String[] {DocumentsContract.Document.COLUMN_DISPLAY_NAME}, null, null, null)) {
      if (c == null)
        throw new IOException("Cannot list output folder");
      while (c.moveToNext()) names.add(c.getString(0));
    }
    int d = name.lastIndexOf('.');
    String base = d < 0 ? name : name.substring(0, d), ext = d < 0 ? "" : name.substring(d),
           candidate = name;
    for (int n = 2; names.contains(candidate); n++) candidate = base + " (" + n + ")" + ext;
    Uri u = DocumentsContract.createDocument(
        context.getContentResolver(), parent, type, candidate);
    if (u == null)
      throw new IOException("Cannot create output document");
    return u;
  }
  synchronized void clearSources() {
    ArrayList<Source> removed = new ArrayList<>(sources);
    sources.clear();
    for (Source s : removed) release(s);
    executor.execute(NativeBridge::clearCache);
  }
  synchronized void removeSource(Source s) {
    if (!sources.remove(s)) return;
    release(s);
    executor.execute(NativeBridge::clearCache);
  }
  synchronized void removeTask(Task t) {
    if (running || "Running".equals(t.status)) return;
    tasks.remove(t);
    release(t.source);
  }
  synchronized void removeAllTasks() {
    if (running) return;
    ArrayList<Task> removed = new ArrayList<>();
    for (Task t : new ArrayList<>(tasks))
      if (!t.status.equals("Running")) {
        tasks.remove(t);
        removed.add(t);
      }
    for (Task t : removed) release(t.source);
  }
  synchronized boolean resetTask(Task t) {
    if (running || !tasks.contains(t) || "Running".equals(t.status)) return false;
    t.status = "Ready";
    t.progress = 0;
    t.detail = "";
    t.hash = "";
    t.output = null;
    changed();
    return true;
  }
  private synchronized boolean hasSourceReference(Source s) {
    if (sources.contains(s)) return true;
    for (Task t : tasks)
      if (t.source == s) return true;
    return false;
  }
  synchronized void release(Source s) {
    if (s.inspecting || s.previewReaders != 0 || (!s.fromGallery && hasSourceReference(s))) return;
    if (s.temporaryGrant) for (Task t : tasks) if (t.source == s) return;
    s.releaseCache();
  }

  void keepTemporary(Source s) {
    if (!s.temporaryGrant) return;
    executor.execute(() -> {
      if (!hasSourceReference(s)) return;
      try (Snapshot copy = s.snapshot(context.getCacheDir(), revision(s.uri),
          () -> context.getContentResolver().openInputStream(s.uri))) {
        // Retain the input while a task can outlive the sender's read grant.
      } catch (Exception e) { s.error = message(e); }
      finally { release(s); }
    });
  }
  void copyOutput(InputStream in, OutputStream out) throws IOException {
    byte[] b = new byte[65536];
    int n;
    while ((n = in.read(b)) != -1) {
      if (cancelled)
        throw new IOException("Cancelled");
      out.write(b, 0, n);
    }
    if (cancelled)
      throw new IOException("Cancelled");
  }
  static String mime(String n) {
    String s = n.toLowerCase(Locale.ROOT);
    if (s.endsWith(".jpg") || s.endsWith(".jpeg") || s.endsWith(".jpe") || s.endsWith(".jfif"))
      return "image/jpeg";
    if (s.endsWith(".webp"))
      return "image/webp";
    if (s.endsWith(".bmp"))
      return "image/bmp";
    if (s.endsWith(".exr")) return "image/x-exr";
    if (s.endsWith(".gif"))
      return "image/gif";
    if (s.endsWith(".png"))
      return "image/png";
    if (s.endsWith(".tif") || s.endsWith(".tiff"))
      return "image/tiff";
    if (s.endsWith(".heic") || s.endsWith(".hif")) return "image/heic";
    if (s.endsWith(".avif"))
      return "image/avif";
    if (s.endsWith(".jxl"))
      return "image/jxl";
    if (s.endsWith(".heif")) return "image/heif";
    if (s.endsWith(".jxr") || s.endsWith(".hdp") || s.endsWith(".wdp"))
      return "image/vnd.ms-photo";
    return "application/octet-stream";
  }
  static String actualExtension(File file, String name) throws IOException {
    byte[] b = new byte[12];
    int n;
    try (InputStream in = new FileInputStream(file)) {
      n = in.read(b);
    }
    String ext;
    if (n >= 2 && (b[0] & 255) == 255 && (b[1] & 255) == 216)
      ext = ".jpg";
    else if (n >= 2 && ((b[0] == 'I' && b[1] == 'I') || (b[0] == 'M' && b[1] == 'M')))
      ext = ".tif";
    else if (n >= 2 && (b[0] & 255) == 255 && (b[1] & 255) == 10
        || n >= 8 && b[4] == 'J' && b[5] == 'X' && b[6] == 'L')
      ext = ".jxl";
    else if (n >= 8 && (b[0] & 255) == 137 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G')
      ext = ".png";
    else
      throw new IOException("Unknown extracted gain map format");
    int dot = name.lastIndexOf('.');
    return (dot < 0 ? name : name.substring(0, dot)) + ext;
  }
  static void copy(InputStream in, OutputStream out) throws IOException {
    byte[] b = new byte[65536];
    int n;
    while ((n = in.read(b)) != -1) out.write(b, 0, n);
  }
  static String message(Exception e) {
    return e.getMessage() == null ? e.toString() : e.getMessage();
  }
}
