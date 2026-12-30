package org.hdrbridge;

import android.app.*;
import android.content.*;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.*;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.provider.MediaStore;
import android.view.*;
import android.widget.*;
import java.util.*;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.hdrbridge.PickerFiles.Item;
import org.hdrbridge.GalleryTransfer.Target;
import static android.Manifest.permission.ACCESS_MEDIA_LOCATION;

final class GalleryActions {
  private static final int DESTINATION = 61, WRITE = 62, REMOVE = 63, LOCATION = 64;
  private static final String LOCATION_REQUIRED = "Allow access to photo locations to preserve the original files.";
  private static final ExecutorService IO = Executors.newSingleThreadExecutor();
  private final AppModel model;
  private final Context app;
  private final ContentResolver resolver;
  private final Handler main = new Handler(Looper.getMainLooper());
  private Gallery gallery;
  private MainActivity host;
  private PopupMenu popup;
  private Dialog dialog;
  private Batch pending;
  private Runnable deferred;
  private boolean disposed;

  // A select-all can exceed the saved state transaction limit. Retain only across activity recreation.
  final LinkedHashMap<Uri, Item> selection = new LinkedHashMap<>();
  private enum Action { COPY, MOVE, TRASH, DELETE, RESTORE }
  private static final class Entry {
    final Item item;
    final Uri media;
    final List<AppModel.Source> sources = new ArrayList<>();
    final List<Item> aliases = new ArrayList<>();
    Uri parent;
    int flags;
    boolean writable;
    Entry(Item item, Uri media) {
      this.item = item;
      this.media = media;
      aliases.add(item);
    }
  }
  private static final class Batch {
    final Action action;
    final List<Entry> entries;
    Target target;
    boolean locked;
    boolean running;
    boolean confirmingDelete;
    Batch(Action action,List<Entry> entries) { this.action=action; this.entries=entries; }
    boolean removalRequest() { return action == Action.TRASH || action == Action.DELETE || action == Action.RESTORE; }
    Uri mediaFor(Entry e) {
      // A writable SAF document can also resolve to a generic MediaStore file.
      // Keep folder-to-folder moves on the original document grant.
      if (action == Action.MOVE && !target.local() && e.writable &&
          ((e.flags & Document.FLAG_SUPPORTS_DELETE) != 0 || (e.parent != null &&
              target.tree().getAuthority().equals(e.item.uri.getAuthority())))) return null;
      return e.media;
    }
  }

  GalleryActions(MainActivity owner) {
    model = owner.model;
    app = owner.getApplicationContext();
    resolver = app.getContentResolver();
  }
  void track(Dialog shown) { dialog = shown; }
  void attach(Gallery g) {
    gallery = g;
    host = g.home;
    if (deferred != null) { main.post(deferred); deferred = null; }
  }
  void detach(Gallery g) {
    if (gallery != g) return;
    disposed = !host.isChangingConfigurations();
    if (popup != null) popup.dismiss();
    if (dialog != null) dialog.dismiss();
    dialog = null;
    gallery = null;
    host = null;
    // System requests survive rotation, but a dismissed local confirmation has no result to resume.
    if (pending != null && !pending.running && (disposed || pending.confirmingDelete)) finish();
  }
  private void post(Runnable callback) {
    main.post(() -> {
      if (disposed) { finish(); return; }
      if (host == null) deferred = callback;
      else callback.run();
    });
  }

  void collectDocuments(Set<Uri> uris) {
    IO.execute(() -> {
      List<MediaCollection.Ref> refs = new ArrayList<>();
      for (Uri uri : uris) {
        Item doc = PickerFiles.document(resolver,uri,false,null);
        if (!PickerFiles.pickedImage(resolver,doc,true)) continue;
        try { resolver.takePersistableUriPermission(uri,Intent.FLAG_GRANT_READ_URI_PERMISSION); }
        catch (RuntimeException ignored) {}
        Uri media = PickerFiles.mediaUri(app,uri);
        Item index = media != null && !media.equals(uri) ? PickerFiles.document(resolver,media,false,null) : doc;
        refs.add(MediaCollection.reference(uri,media,index == null ? 0 : index.taken,index == null ? 0 : index.added));
      }
      post(() -> {
        gallery.reportSkipped(uris.size()-refs.size());
        if (!refs.isEmpty()) gallery.collect(refs,true);
      });
    });
  }

  void share(List<Item> files) {
    if (files.isEmpty()) return;
    ArrayList<Uri> uris = new ArrayList<>();
    String mime = AppModel.mime(files.get(0).name);
    ClipData clips = null;
    for (Item file : files) {
      if (!mime.equals(AppModel.mime(file.name))) mime = "image/*";
      uris.add(file.uri);
      if (clips == null) clips = ClipData.newRawUri("images",file.uri);
      else clips.addItem(new ClipData.Item(file.uri));
    }
    Intent send = new Intent(uris.size() == 1 ? Intent.ACTION_SEND : Intent.ACTION_SEND_MULTIPLE);
    send.setType(mime);
    if (uris.size() == 1) send.putExtra(Intent.EXTRA_STREAM,uris.get(0));
    else send.putParcelableArrayListExtra(Intent.EXTRA_STREAM,uris);
    send.setClipData(clips);
    send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
    try {
      host.startActivity(Intent.createChooser(send,null).putExtra(Intent.EXTRA_EXCLUDE_COMPONENTS,
          new ComponentName[]{new ComponentName(host,OpenImageActivity.class)}));
    } catch (RuntimeException e) { host.toast("Cannot share these files"); }
  }

  private static String key(Uri uri, Uri media) {
    if (media != null) return "media:" + ContentUris.parseId(media);
    try {
      if (DocumentsContract.isTreeUri(uri)) return uri.getAuthority()+":"+DocumentsContract.getDocumentId(uri);
    } catch (RuntimeException ignored) {}
    return uri.toString();
  }

  private Entry resolve(Item item) {
    Uri media = PickerFiles.mediaUri(app,item.uri);
    Entry e = new Entry(item,media);
    Uri uri = item.uri;
    if (DocumentsContract.isDocumentUri(app,uri)) {
      try (Cursor c = resolver.query(uri,new String[]{Document.COLUMN_FLAGS},null,null,null)) {
        if (c != null && c.moveToFirst()) e.flags = c.getInt(0);
        e.writable = app.checkUriPermission(uri,android.os.Process.myPid(),android.os.Process.myUid(),
            Intent.FLAG_GRANT_WRITE_URI_PERMISSION) == PackageManager.PERMISSION_GRANTED;
        if (e.writable && DocumentsContract.isTreeUri(uri) && (e.flags & Document.FLAG_SUPPORTS_MOVE) != 0) {
          DocumentsContract.Path path = DocumentsContract.findDocumentPath(resolver,uri);
          if (path != null && path.getPath().size() > 1)
            e.parent = DocumentsContract.buildDocumentUriUsingTree(uri,path.getPath().get(path.getPath().size()-2));
        }
      } catch (Exception ignored) {}
    }
    return e;
  }

  void delete(View anchor,List<Item> files) {
    if (gallery.external || gallery.inCollection()) return;
    if (gallery.inTrash()) trashAction(files,false);
    else prepare(anchor,files,true);
  }
  void menu(View anchor,List<Item> files) {
    prepare(anchor,files,false);
  }
  private void prepare(View anchor,List<Item> files,boolean remove) {
    if (files.isEmpty()) return;
    if (pending != null) { host.toast("File operation in progress"); return; }
    Gallery current = gallery;
    current.read(() -> {
      Map<String,Entry> groups = new LinkedHashMap<>();
      for (Item file : files) {
        Entry e = resolve(file);
        Entry previous = groups.putIfAbsent(key(file.uri,e.media),e);
        if (previous != null) previous.aliases.add(file);
      }
      main.post(() -> {
        if (current != gallery || !anchor.isShown() || pending != null) return;
        List<Entry> entries = new ArrayList<>(groups.values());
        if (!remove) showMenu(anchor,entries);
        else {
          boolean media = true, documents = true;
          for (Entry e : entries) {
            boolean device = e.media != null && Build.VERSION.SDK_INT >= 30;
            media &= device;
            documents &= !device && e.writable && (e.flags & Document.FLAG_SUPPORTS_DELETE) != 0;
          }
          if (!media && !documents) {
            host.toast("Cannot delete this selection");
            return;
          }
          pending = new Batch(media ? Action.TRASH : Action.DELETE,entries);
          begin(null);
        }
      });
    });
  }

  private void showMenu(View anchor,List<Entry> entries) {
    popup = gallery.popup(anchor,Gravity.END);
    Menu menu = popup.getMenu();
    boolean canMove = true;
    for (Entry e : entries) {
      boolean device = e.media != null && Build.VERSION.SDK_INT >= 30;
      boolean document = e.writable && (e.flags & Document.FLAG_SUPPORTS_DELETE) != 0;
      canMove &= device || document || e.parent != null;
    }
    if (!gallery.external && !gallery.inCollection())
      menu.add(0,4,0,host.t("Add to collection"));
    menu.add(0,1,1,host.t("Copy to…"));
    if (!gallery.external && !gallery.inCollection() && canMove) menu.add(0,2,2,host.t("Move to…"));
    if (entries.size() == 1) menu.add(0,3,2,host.t("Open with"));
    popup.setOnMenuItemClickListener(item -> {
      int id = item.getItemId();
      if (id == 4) {
        List<MediaCollection.Ref> refs = new ArrayList<>();
        for (Entry e : entries)
          refs.add(MediaCollection.reference(e.item.uri,e.media,e.item.taken,e.item.added));
        gallery.collect(refs,false);
      } else if (id == 3) host.open(entries.get(0).item.uri);
      else {
        boolean albums = entries.stream().allMatch(e -> GalleryTransfer.albumMime(e.item) != null);
        GalleryDestination.show(gallery,id == 2,albums,target -> {
          pending = new Batch(id == 1 ? Action.COPY : Action.MOVE,entries);
          if (target == null) pickFolder();
          else begin(target);
        });
      }
      return true;
    });
    popup.show();
  }
  void trashAction(List<Item> items, boolean restore) {
    if (pending != null || items.isEmpty() || !gallery.inTrash()) return;
    ArrayList<Entry> entries = new ArrayList<>();
    for (Item item : items) {
      if (!MediaStore.AUTHORITY.equals(item.uri.getAuthority())) return;
      entries.add(new Entry(item,item.uri));
    }
    pending = new Batch(restore ? Action.RESTORE : Action.DELETE, entries);
    begin(null);
  }

  private void pickFolder() {
    try {
      host.startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
          .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
              | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION),DESTINATION);
    } catch (RuntimeException e) { fail("Cannot read this folder"); }
  }

  boolean result(int request,int result,Intent data) {
    if (request < DESTINATION || request > REMOVE) return false;
    if (pending == null) return true;
    if (result != Activity.RESULT_OK) { finish(); return true; }
    if (request == DESTINATION) {
      if (data == null || data.getData() == null ||
          (data.getFlags() & Intent.FLAG_GRANT_WRITE_URI_PERMISSION) == 0) {
        fail("Cannot write to this folder");
        return true;
      }
      Uri dir = data.getData();
      try { host.persistTree(dir,data.getFlags()); }
      catch (RuntimeException ignored) {}
      begin(new Target(null,null,dir));
    } else run(pending,request == REMOVE);
    return true;
  }

  private void begin(Target target) {
    Batch b = pending;
    b.target = target;
    if (target != null && Build.VERSION.SDK_INT >= 29 &&
        app.checkSelfPermission(ACCESS_MEDIA_LOCATION) != PackageManager.PERMISSION_GRANTED) {
      IO.execute(() -> {
        for (Entry e : b.entries) {
          if (e.item.uri.equals(e.media) && GalleryTransfer.needsLocation(resolver,e.item,target,b.action == Action.MOVE)) {
            post(() -> {
              if (pending != b) return;
              try { host.requestPermissions(new String[]{ACCESS_MEDIA_LOCATION},LOCATION); }
              catch (RuntimeException denied) { fail(LOCATION_REQUIRED); }
            });
            return;
          }
        }
        post(() -> proceed(b));
      });
    } else proceed(b);
  }

  boolean permissionResult(int code) {
    if (code != LOCATION || Build.VERSION.SDK_INT < 29) return false;
    if (pending != null) {
      if (app.checkSelfPermission(ACCESS_MEDIA_LOCATION) == PackageManager.PERMISSION_GRANTED) proceed(pending);
      else fail(LOCATION_REQUIRED);
    }
    return true;
  }

  private void proceed(Batch b) {
    if (pending != b) return;
    if (b.action == Action.COPY) { run(b,false); return; }
    if (!model.acquireFiles()) { fail("File operation unavailable while busy"); return; }
    b.locked = true;
    IO.execute(() -> {
      Map<String,Entry> byKey = new HashMap<>();
      for (Entry e : b.entries) byKey.put(key(e.item.uri,e.media),e);
      for (AppModel.Source s : model.fileSources()) {
        Entry e = byKey.get(key(s.uri,PickerFiles.mediaUri(app,s.uri)));
        if (e == null) continue;
        if (!model.canChange(s,b.removalRequest())) {
          post(() -> fail("A selected file is in use by a task or preview."));
          return;
        }
        e.sources.add(s);
      }
      post(() -> request(b));
    });
  }
  private void request(Batch b) {
    if (pending != b) return;
    ArrayList<Uri> uris = new ArrayList<>();
    for (Entry e : b.entries) {
      Uri media = b.mediaFor(e);
      if (media != null && Build.VERSION.SDK_INT >= 30) uris.add(media);
    }
    if (b.removalRequest() && uris.size() != b.entries.size()) {
      if (b.action == Action.RESTORE) { fail("Could not request file access"); return; }
      // Document providers have no portable trash action on our minimum SDK.
      if (!uris.isEmpty()) { fail("Select files from one storage provider"); return; }
      b.confirmingDelete = true;
      dialog = new AlertDialog.Builder(host).setTitle(host.t("Delete permanently"))
          .setMessage(host.tf("Permanently delete %s files?",b.entries.size()))
          .setNegativeButton(host.t("Cancel"),null)
          .setPositiveButton(host.t("Delete"),(d,w) -> {
            if (pending != b || !b.confirmingDelete) return;
            b.confirmingDelete = false;
            run(b,false);
          })
          .setOnDismissListener(d -> {
            if (pending == b && b.confirmingDelete) finish();
            if (dialog == d) dialog = null;
          }).show();
      return;
    }
    if (uris.isEmpty()) { run(b,false); return; }
    if (Build.VERSION.SDK_INT < 30 || uris.size() > 2000) { fail("Select up to 2,000 files"); return; }
    try {
      PendingIntent intent = b.action == Action.RESTORE || b.action == Action.TRASH
          ? MediaStore.createTrashRequest(resolver,uris,b.action == Action.TRASH)
          : b.action == Action.DELETE ? MediaStore.createDeleteRequest(resolver,uris)
          : MediaStore.createWriteRequest(resolver,uris);
      host.startIntentSenderForResult(intent.getIntentSender(),b.removalRequest()? REMOVE : WRITE,null,0,0,0);
    } catch (Exception e) { fail("Could not request file access"); }
  }

  private void run(Batch batch,boolean alreadyDeleted) {
    batch.running = true;
    IO.execute(() -> {
      Set<Uri> removed = new HashSet<>(), done = new HashSet<>();
      Map<String,MediaCollection.Ref> changes = new HashMap<>();
      List<String> revisions = new ArrayList<>();
      int failed = 0, kept = 0;
      try {
        GalleryTransfer transfer = batch.removalRequest() ? null : new GalleryTransfer(model,batch.target);
        for (Entry e : batch.entries) {
          try {
            GalleryTransfer.Result moved = null;
            if (batch.removalRequest()) {
              if (!alreadyDeleted && (batch.action != Action.DELETE || !DocumentsContract.deleteDocument(resolver,e.item.uri)))
                throw new java.io.IOException();
            } else moved = transfer.transfer(e.item,batch.mediaFor(e),batch.action == Action.MOVE,e.parent,e.flags);
            if (batch.action != Action.COPY && batch.action != Action.RESTORE) {
              for (AppModel.Source source : e.sources)
                model.changedFile(source,moved == null ? null : moved.uri(),moved == null ? "" : moved.name());
              MediaCollection.Ref replacement = moved == null ? null :
                  MediaCollection.reference(moved.uri(),PickerFiles.mediaUri(app,moved.uri()),0,0);
              for (Item item : e.aliases) {
                changes.put(MediaCollection.reference(item.uri,e.media,0,0).key(),replacement);
                removed.add(item.uri);
                revisions.add(item.revision);
              }
            }
            for (Item item : e.aliases) done.add(item.uri);
          } catch (GalleryTransfer.OriginalKept partial) { ++kept; }
          catch (Exception error) { ++failed; }
        }
      } catch (Exception error) { failed = batch.entries.size(); }
      int errors = failed, copies = kept;
      post(() -> {
        finish();
        if (!removed.isEmpty()) {
          gallery.thumbnails.clearMemory();
          PickerCache cache = PickerCache.get(app);
          PickerCache.IO.execute(() -> { for (String r : revisions) cache.discard(r); });
        }
        gallery.filesChanged(removed,done,changes);
        if (errors > 0 || copies > 0)
          host.toast(host.tf("Failed: %s · Copied with original retained: %s",errors,copies));
        else if (!batch.removalRequest())
          host.toast(host.tf(batch.action == Action.COPY ? "Copied %s files" : "Moved %s files",batch.entries.size()));
      });
    });
  }
  private void fail(String message) {
    finish();
    if (host != null) host.toast(message);
  }
  private void finish() {
    if (pending != null && pending.locked) model.releaseFiles();
    pending = null;
    model.changed();
  }
}
