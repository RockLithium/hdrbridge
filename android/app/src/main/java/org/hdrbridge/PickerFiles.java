package org.hdrbridge;

import android.content.ContentResolver;
import android.content.Context;
import android.content.ContentUris;
import android.database.Cursor;
import android.net.Uri;
import android.os.CancellationSignal;
import android.os.Build;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import java.io.IOException;
import java.io.InputStream;
import java.util.*;

final class PickerFiles {
  static final String TREE = "picker_roots";
  private static final Set<String> SUPPORTED = new HashSet<>(Arrays.asList(
      "hif", "heif", "heic", "avif", "hsp", "jxl", "jxr", "wdp", "hdp", "exr",
      "png", "tif", "tiff", "jpeg", "jpg", "jpe", "jfif", "gif", "webp", "bmp"));

  static final class Item {
    final Uri uri;
    final String name, ext, album, bucket;
    final long modified, size;
    long taken, added;
    final boolean directory, camera;
    final long pixels, generation;
    final String revision;
    String folder, volume;
    boolean trashed;
    Item(Uri uri, String name, boolean directory, long size, long modified,
         String bucket, String album) {
      this(uri, name, directory, size, modified, bucket, album, 0, 0, false);
    }
    Item(Uri uri, String name, boolean directory, long size, long modified,
         String bucket, String album, long pixels, long generation, boolean camera) {
      this.uri = uri;
      this.name = name == null || name.isEmpty() ? "image" : name;
      this.directory = directory;
      int dot = this.name.lastIndexOf('.');
      ext = dot < 0 ? "" : this.name.substring(dot + 1).toLowerCase(Locale.ROOT);
      this.size = size;
      this.modified = modified;
      this.camera = camera;
      this.bucket = bucket == null ? "" : bucket;
      this.album = album == null ? "" : album;
      this.pixels = pixels;
      this.generation = generation;
      this.revision = modified + ":" + size + ":" + generation + ":" + uri;
    }
    boolean screenshot() {
      String path = folder == null ? album : folder;
      String leaf = path.endsWith("/") ? path.substring(0,path.length()-1) : path;
      leaf = leaf.substring(leaf.lastIndexOf('/')+1);
      return "Screenshots".equalsIgnoreCase(leaf) || "Screenshot".equalsIgnoreCase(leaf)
          || "截屏".equals(leaf) || "截图".equals(leaf) || "スクリーンショット".equals(leaf);
    }
    boolean supported() { return SUPPORTED.contains(ext); }
    String label() { return supported() ? ext.toUpperCase(Locale.ROOT) : ""; }
    long time(boolean recent) {
      if (!recent && taken > 0) return taken;
      // A copied file can retain an older mtime. Android exposes no portable
      // creation timestamp, so use the earliest known date for undated photos.
      if (!recent && added > 0 && modified > 0) return Math.min(added,modified);
      return Math.max(0,Math.max(added,modified));
    }
    void mediaDates(long takenMillis, long addedSeconds) {
      taken = takenMillis;
      added = addedSeconds * 1000L;
    }
  }

  static List<Item> media(ContentResolver resolver, CancellationSignal cancel) throws IOException {
    return media(resolver,cancel,false);
  }

  static List<Item> media(ContentResolver resolver, CancellationSignal cancel, boolean trash) throws IOException {
    Uri base = MediaStore.Images.Media.EXTERNAL_CONTENT_URI;
    String[] projection = {"_id", "_display_name", "_size", "date_modified",
        Build.VERSION.SDK_INT >= 29 ? MediaStore.MediaColumns.RELATIVE_PATH : MediaStore.MediaColumns.DATA,
        "bucket_id", "bucket_display_name", "width", "height", "datetaken", "date_added"};
    if (Build.VERSION.SDK_INT >= 30) {
      projection = Arrays.copyOf(projection, 13);
      projection[12] = MediaStore.MediaColumns.VOLUME_NAME;
      projection[11] = MediaStore.MediaColumns.GENERATION_MODIFIED;
    }
    List<Item> items = new ArrayList<>();
    android.os.Bundle args = new android.os.Bundle();
    args.putString(ContentResolver.QUERY_ARG_SQL_SORT_ORDER, "_id DESC");
    if (trash) {
      if (Build.VERSION.SDK_INT < 30) throw new IOException();
      args.putInt(MediaStore.QUERY_ARG_MATCH_TRASHED, MediaStore.MATCH_ONLY);
      args.putString(ContentResolver.QUERY_ARG_SQL_SORT_ORDER, "date_expires DESC, date_modified DESC, _id DESC");
      args.putString(ContentResolver.QUERY_ARG_SQL_SELECTION, MediaStore.MediaColumns.IS_TRASHED + "=1");
    }
    try (Cursor c = resolver.query(base, projection, args, cancel)) {
      if (c == null) throw new IOException();
      while (c.moveToNext()) {
        if (cancel != null) cancel.throwIfCanceled();
        String path = c.getString(4);
        boolean camera = path == null ? "Camera".equalsIgnoreCase(c.getString(6))
            : Build.VERSION.SDK_INT >= 29 ? "DCIM/Camera/".equalsIgnoreCase(path) || "DCIM/Camera".equalsIgnoreCase(path)
            : path.substring(0, path.lastIndexOf('/') + 1).toLowerCase(Locale.ROOT).endsWith("/dcim/camera/");
        Item item = new Item(ContentUris.withAppendedId(base, c.getLong(0)), c.getString(1),
            false, c.getLong(2), c.getLong(3) * 1000L, c.getString(5), c.getString(6),
            c.getLong(7) * c.getLong(8), Build.VERSION.SDK_INT >= 30 ? c.getLong(11) : 0, camera);
        item.mediaDates(c.getLong(9), c.getLong(10));
        item.trashed = trash;
        if (Build.VERSION.SDK_INT >= 29) item.folder = path;
        if (Build.VERSION.SDK_INT >= 30) item.volume = c.getString(12);
        if (item.supported()) items.add(item);
      }
    }
    return items;
  }

  static List<Item> children(ContentResolver resolver, Uri parent, CancellationSignal cancel)
      throws IOException {
    Uri query = DocumentsContract.buildChildDocumentsUriUsingTree(parent, DocumentsContract.getDocumentId(parent));
    String[] projection = {Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
        Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED};
    List<Item> items = new ArrayList<>();
    try (Cursor c = resolver.query(query, projection, null, null, null, cancel)) {
      if (c == null) throw new IOException();
      while (c.moveToNext()) {
        if (cancel != null) cancel.throwIfCanceled();
        boolean directory = Document.MIME_TYPE_DIR.equals(c.getString(2));
        Uri uri = DocumentsContract.buildDocumentUriUsingTree(parent, c.getString(0));
        Item item = new Item(uri, c.getString(1), directory, c.getLong(3), c.getLong(4), null, null);
        // Providers often return application/octet-stream for JXR and EXR.
        if (directory || item.supported()) items.add(item);
      }
    }
    if (Build.VERSION.SDK_INT >= 29 && !items.isEmpty()) folderDates(resolver,parent,items,cancel);
    return items;
  }

  // SAF only guarantees a document ID. For local storage, match the exact
  // volume and directory in a single MediaStore query without opening images.
  private static void folderDates(ContentResolver resolver, Uri parent, List<Item> items, CancellationSignal cancel) {
    if (!"com.android.externalstorage.documents".equals(parent.getAuthority())) return;
    String id = DocumentsContract.getDocumentId(parent);
    int colon = id.indexOf(':');
    if (colon <= 0 || colon == id.length()-1) return;
    String volume = id.substring(0,colon).toLowerCase(Locale.ROOT);
    if ("primary".equals(volume)) volume = "external_primary";
    String folder = id.substring(colon+1)+"/";
    Map<String,Item> names = new HashMap<>();
    for (Item file : items) if (!file.directory) names.put(file.name,file);
    if (names.isEmpty()) return;
    try (Cursor c = resolver.query(MediaStore.Images.Media.getContentUri(volume),
        new String[]{"_display_name","datetaken","date_added"}, "relative_path = ?",
        new String[]{folder},null,cancel)) {
      if (c == null) return;
      while (c.moveToNext()) {
        if (cancel != null) cancel.throwIfCanceled();
        Item file = names.get(c.getString(0));
        if (file != null) file.mediaDates(c.getLong(1),c.getLong(2));
      }
    } catch (RuntimeException unavailable) {
      if (cancel != null) cancel.throwIfCanceled();
      // Folder access need not include access to the media library.
    }
  }

  static Uri root(Uri tree) {
    return DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree));
  }

  static Uri mediaUri(Context context, Uri uri) {
    try {
      if (MediaStore.AUTHORITY.equals(uri.getAuthority())) {
        List<String> parts = uri.getPathSegments();
        if (parts.size() == 4 && parts.get(1).equals("images") && parts.get(2).equals("media")
            && ContentUris.parseId(uri) >= 0) return uri;
      } else if (Build.VERSION.SDK_INT >= 29 && DocumentsContract.isDocumentUri(context,uri)) {
        Uri resolved = MediaStore.getMediaUri(context,uri);
        if (resolved != null && MediaStore.AUTHORITY.equals(resolved.getAuthority())
            && ContentUris.parseId(resolved) >= 0) return resolved;
      }
    } catch (RuntimeException ignored) {}
    return null;
  }

  static String parentLabel(Context context, Uri uri) {
    if ("com.android.externalstorage.documents".equals(uri.getAuthority())) {
      try {
        String id = DocumentsContract.getDocumentId(uri);
        int colon = id.indexOf(':');
        int slash = id.lastIndexOf('/');
        if (slash > colon) return id.substring(colon + 1, slash + 1);
      } catch (RuntimeException ignored) {}
    }
    try {
      android.content.pm.PackageManager pm = context.getPackageManager();
      android.content.pm.ProviderInfo p = pm.resolveContentProvider(uri.getAuthority(),0);
      if (p != null) return p.loadLabel(pm).toString();
    } catch (RuntimeException ignored) {}
    return uri.getAuthority();
  }

  static Item document(ContentResolver resolver, Uri uri, boolean folder, CancellationSignal cancel) {
    String name = uri.getLastPathSegment();
    boolean media = MediaStore.AUTHORITY.equals(uri.getAuthority());
    String time = media ? MediaStore.MediaColumns.DATE_MODIFIED : Document.COLUMN_LAST_MODIFIED;
    String[] basic = {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE};
    String[] columns = media && Build.VERSION.SDK_INT >= 30
        ? new String[]{basic[0], basic[1], time, MediaStore.MediaColumns.GENERATION_MODIFIED}
        : new String[]{basic[0], basic[1], time};
    if (media) {
      columns = Arrays.copyOf(columns,columns.length+2);
      columns[columns.length-2] = "datetaken";
      columns[columns.length-1] = "date_added";
    }
    for (String[] projection : new String[][]{columns, basic}) {
      try (Cursor c = resolver.query(uri, projection, null, null, null, cancel)) {
        if (c == null) continue;
        if (!c.moveToFirst()) break;
        int n = c.getColumnIndex(basic[0]), size = c.getColumnIndex(basic[1]), date = c.getColumnIndex(time);
        int generation = media && Build.VERSION.SDK_INT >= 30 ? c.getColumnIndex(columns[3]) : -1;
        Item result = new Item(uri, n < 0 ? name : c.getString(n), folder, size < 0 ? 0 : c.getLong(size),
            date < 0 ? 0 : c.getLong(date) * (media ? 1000L : 1), null, null, 0,
            generation < 0 ? 0 : c.getLong(generation), false);
        if (media) {
          int taken = c.getColumnIndex("datetaken"), added = c.getColumnIndex("date_added");
          result.mediaDates(taken < 0 ? 0 : c.getLong(taken), added < 0 ? 0 : c.getLong(added));
        }
        return result;
      } catch (SecurityException ignored) { break; }
      catch (RuntimeException ignored) { if (cancel != null) cancel.throwIfCanceled(); }
      if (projection == basic) return new Item(uri, name, folder, 0, 0, null, null);
    }
    return folder ? new Item(uri, name, true, 0, 0, null, null) : null;
  }

  // The system picker must allow */* for formats such as HSP and JPEG XR.
  static boolean pickedImage(ContentResolver resolver, Item item, boolean importing) {
    if (item == null || item.directory || (!item.ext.isEmpty() && !item.supported())) return false;
    if (!importing && item.supported()) return true;
    try (InputStream in = resolver.openInputStream(item.uri)) {
      if (in == null) return false;
      byte[] header = new byte[256];
      int length = 0;
      while (length < header.length) {
        int n = in.read(header,length,header.length-length);
        if (n <= 0) break;
        length += n;
      }
      return NativeBridge.hasImageHeader(header,length);
    } catch (IOException | RuntimeException ignored) { return false; }
  }

  static void sort(List<Item> files, boolean recent) {
    Comparator<Item> dates = Comparator.comparingLong(i -> i.time(recent));
    files.sort(Comparator.comparing((Item i) -> !i.directory)
        .thenComparing(dates.reversed()));
  }
}
