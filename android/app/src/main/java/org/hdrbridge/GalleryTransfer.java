package org.hdrbridge;

import android.content.*;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.provider.DocumentsContract;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import android.webkit.MimeTypeMap;
import java.io.*;
import java.security.MessageDigest;
import java.util.*;
import org.hdrbridge.PickerFiles.Item;

/** Copy originals only. No preview pixels or conversion options participate. */
final class GalleryTransfer {
  record Target(String volume, String folder, Uri tree) {
    static Target album(Item cover) {
      return new Target(cover.volume == null ? "external_primary" : cover.volume, cover.folder, null);
    }
    boolean local() { return tree == null; }
    Uri collection() { return MediaStore.Images.Media.getContentUri(volume); }
  }
  record Result(Uri uri, String name) {}
  private final AppModel model;
  private final ContentResolver resolver;
  private final Target target;
  private final Set<String> names = new HashSet<>();

  // MediaProvider may append a second extension if its MIME mapping differs
  // from the codec's (for example, .hif + image/heic becomes .hif.heic).
  static String albumMime(Item file) {
    String mime = MimeTypeMap.getSingleton().getMimeTypeFromExtension(file.ext);
    return mime != null && mime.startsWith("image/") ? mime : null;
  }

  static boolean needsMediaStream(boolean move, String destinationVolume, String sourceVolume) {
    return !move || destinationVolume == null || !destinationVolume.equals(sourceVolume);
  }

  // Check the actual original, since app-owned media can be read without
  // ACCESS_MEDIA_LOCATION. Do this before changing any file in the batch.
  static boolean needsLocation(ContentResolver resolver, Item file, Target target, boolean move) {
    if (Build.VERSION.SDK_INT < 29 || !needsMediaStream(move,target.volume,file.volume)) return false;
    try (var ignored = resolver.openFileDescriptor(MediaStore.setRequireOriginal(file.uri),"r")) {
      return false;
    } catch (UnsupportedOperationException | SecurityException denied) {
      return true;
    } catch (IOException | RuntimeException unavailable) {
      return false; // Let transfer report unrelated provider and file errors.
    }
  }

  GalleryTransfer(AppModel model, Target target) throws IOException {
    this.model = model;
    this.resolver = model.context.getContentResolver();
    this.target = target;
    if (target.local()) {
      try (Cursor c = resolver.query(target.collection(), new String[]{OpenableColumns.DISPLAY_NAME},
          "relative_path = ?",new String[]{target.folder},null)) {
        if (c == null) throw new IOException();
        while (c.moveToNext()) if (!c.isNull(0)) names.add(c.getString(0).toLowerCase(Locale.ROOT));
      }
    }
  }
  static String availableName(Set<String> names, String name) {
    int dot = name.lastIndexOf('.');
    String base = dot <= 0 ? name : name.substring(0,dot);
    String ext = dot <= 0 ? "" : name.substring(dot);
    String next = name;
    for (int n=2; !names.add(next.toLowerCase(Locale.ROOT)); n++) next = base+" ("+n+")"+ext;
    return next;
  }
  static boolean keepsExtension(String name, String ext) {
    if (name.isEmpty()) return false; // The provider did not return a published name.
    if (ext.isEmpty()) return true;
    int dot = name.lastIndexOf('.');
    return dot >= 0 && name.substring(dot+1).equalsIgnoreCase(ext);
  }
  private Result lookup(Uri uri, String fallback) {
    try (Cursor c = resolver.query(uri,new String[]{OpenableColumns.DISPLAY_NAME},null,null,null)) {
      if (c != null && c.moveToFirst() && !c.isNull(0)) return new Result(uri,c.getString(0));
    } catch (RuntimeException ignored) {}
    return new Result(uri,fallback);
  }
  private ContentValues location(String name) {
    ContentValues values = new ContentValues();
    values.put(MediaStore.MediaColumns.DISPLAY_NAME,name);
    values.put(MediaStore.MediaColumns.RELATIVE_PATH,target.folder);
    return values;
  }

  Result transfer(Item source, Uri media, boolean move, Uri parent, int flags) throws Exception {
    if (move && target.local() && media != null && Build.VERSION.SDK_INT >= 29) {
      try (Cursor c = resolver.query(media,new String[]{"volume_name","relative_path"},null,null,null)) {
        if (c == null || !c.moveToFirst()) throw new IOException();
        if (target.volume.equals(c.getString(0))) {
          if (target.folder.equalsIgnoreCase(c.getString(1))) return new Result(source.uri,source.name);
          String name = availableName(names,source.name);
          if (resolver.update(media,location(name),null,null) != 1) throw new IOException();
          return lookup(media,name);
        }
      }
    }
    if (move && target.tree != null && parent != null &&
        (flags & DocumentsContract.Document.FLAG_SUPPORTS_MOVE) != 0 &&
        target.tree.getAuthority().equals(source.uri.getAuthority())) {
      Uri destination = PickerFiles.root(target.tree);
      if (DocumentsContract.getDocumentId(parent).equals(DocumentsContract.getDocumentId(destination)))
        return new Result(source.uri,source.name);
      Uri moved = DocumentsContract.moveDocument(resolver,source.uri,parent,destination);
      if (moved == null) throw new IOException();
      // A returned URI may still carry the old tree's grant prefix.
      Uri scoped = DocumentsContract.buildDocumentUriUsingTree(target.tree, DocumentsContract.getDocumentId(moved));
      return lookup(scoped,source.name);
    }

    // Neither copy nor move should silently strip location metadata.
    Uri read = media != null && Build.VERSION.SDK_INT >= 29 && media.equals(source.uri)
        ? MediaStore.setRequireOriginal(media) : source.uri;
    Uri output = null;
    boolean committed = false;
    try (InputStream in = resolver.openInputStream(read)) {
      if (in == null) throw new IOException();
      String mime = albumMime(source);
      if (target.local()) {
        if (mime == null) throw new IOException();
        ContentValues values = location(availableName(names,source.name));
        values.put(MediaStore.MediaColumns.MIME_TYPE,mime);
        values.put(MediaStore.MediaColumns.IS_PENDING,1);
        output = resolver.insert(target.collection(),values);
      } else output = model.createUnique(target.tree,source.name,mime == null ? "application/octet-stream" : mime);
      if (output == null || output.equals(source.uri)) throw new IOException();
      MessageDigest digest = move ? MessageDigest.getInstance("SHA-256") : null;
      long length;
      try (OutputStream out = resolver.openOutputStream(output,"w")) {
        if (out == null) throw new IOException();
        length = stream(in,out,digest);
      }
      if (length == 0 || (source.size > 0 && length != source.size)) throw new IOException();
      if (move) {
        byte[] expected = digest.digest();
        try (InputStream verify = resolver.openInputStream(output)) {
          if (verify == null || stream(verify,null,digest) != length || !Arrays.equals(expected,digest.digest()))
            throw new IOException();
        }
      }
      if (target.local()) {
        ContentValues ready = new ContentValues();
        ready.put(MediaStore.MediaColumns.IS_PENDING,0);
        if (resolver.update(output,ready,null,null) != 1) throw new IOException();
      }
      Result result = lookup(output,"");
      if (!keepsExtension(result.name,source.ext)) throw new IOException();
      committed = true;
      if (move) {
        try {
          Item latest = PickerFiles.document(resolver,source.uri,false,null);
          if (latest == null || !latest.name.equals(source.name) ||
              (latest.modified > 0 && source.modified > 0 && latest.modified != source.modified) ||
              (latest.size > 0 && latest.size != length) ||
              (media != null ? resolver.delete(media,null,null) != 1 :
                  !DocumentsContract.deleteDocument(resolver,source.uri))) throw new IOException();
        } catch (Exception e) { throw new OriginalKept(); }
      }
      return result;
    } finally {
      if (!committed && output != null && !output.equals(source.uri)) {
        try {
          if (target.local()) resolver.delete(output,null,null);
          else DocumentsContract.deleteDocument(resolver,output);
        } catch (Exception ignored) {}
      }
    }
  }
  static final class OriginalKept extends IOException {}

  private static long stream(InputStream in, OutputStream out, MessageDigest hash) throws IOException {
    byte[] block = new byte[128 * 1024];
    long bytes = 0;
    for (int n; (n = in.read(block)) != -1;) {
      if (Thread.currentThread().isInterrupted()) throw new InterruptedIOException();
      if (out != null) out.write(block,0,n);
      if (hash != null) hash.update(block,0,n);
      bytes += n;
    }
    return bytes;
  }
}
