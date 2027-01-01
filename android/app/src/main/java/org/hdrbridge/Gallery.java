package org.hdrbridge;

import android.Manifest;
import android.app.*;
import android.content.*;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.*;
import android.database.ContentObserver;
import android.provider.MediaStore;
import android.net.Uri;
import android.os.*;
import android.provider.DocumentsContract;
import android.view.*;
import android.widget.*;
import java.util.*;
import java.util.concurrent.*;
import org.hdrbridge.PickerFiles.Item;

final class Gallery extends ContextWrapper {
  final Activity owner;
  final MainActivity home;
  final GalleryActions actions;
  final boolean external;
  private boolean singleExternal;
  void read(Runnable query) { if (!reader.isShutdown()) reader.execute(query); }
  private String restoreViewer;
  private TextView taskCount;
  private static final int PHOTOS = 0, ALBUMS = 1, FOLDERS = 2, SYSTEM = 3;
  private static final int TRASH_TOOLBAR = 4;
  private static final int MEDIA_REQUEST = 51, TREE_REQUEST = 52, DOCUMENT_REQUEST = 53;
  private static final String[] TABS = {"Photos", "Albums", "Folders"};
  private static final String[] SORT = {"Date taken", "Date modified"};
  private static final String SORT_RECENT = "sort_recent";
  private static final int WRAP = -2, MATCH = -1;
  private final LinkedHashMap<Uri, Item> chosen;
  private final Map<Uri,Integer> ranks = new HashMap<>();
  private static final String SCREENSHOTS = "@screenshots", TRASH = "@trash";
  private LinearLayout selectionBar, searchBar;
  private TextView selectionCount, selectAll;
  private GalleryDock dock;
  private EditText query;
  private boolean searching;
  private String filter = "";
  private Page sourcePage;
  private final Runnable filterChanged = this::filterChanged;
  private final ArrayList<Uri> documents = new ArrayList<>(), path = new ArrayList<>();
  private final List<Item> files = new ArrayList<>();
  private final List<Group> groups = new ArrayList<>();
  private final ExecutorService reader = Executors.newSingleThreadExecutor();
  private final Handler ui = new Handler(Looper.getMainLooper());
  private CancellationSignal signal;
  private SharedPreferences prefs;
  private int tab, systemParent = PHOTOS;
  private boolean recent;
  private final MediaCollection collection;
  private int collectionOrder;
  private static final String SHOW_DATES = "gallery_show_dates";
  private static final String GRID_COLUMNS = "grid_columns";
  private int gridColumns;
  private java.text.DateFormat dates;
  private boolean showDates, hdr, loading, resumed, restoring, selectDocuments;
  private boolean rebuildBrowser, dataChanged, refreshAccess, watching, viewingSelection;
  private boolean mediaDirty = true, observingMedia;
  private int toolbarTab = -1;
  private final Runnable reload = () -> refresh(false);
  private final ContentObserver observer = new ContentObserver(ui) {
    @Override public void onChange(boolean selfChange) {
      mediaDirty = true;
      if (!watching) return;
      ui.removeCallbacks(reload);
      ui.postDelayed(reload, 350);
    }
  };
  private String rememberedAlbum;
  private String displayedPage;
  private final ArrayList<Uri> rememberedFolder = new ArrayList<>();
  private record Position(int index, int y, String anchor) {}
  private final Map<String, Position> positions = new HashMap<>();
  private record Bin(Item cover,int count) {
    static Bin read(ContentResolver resolver, CancellationSignal cancel, boolean recent) {
      try {
        List<Item> images = PickerFiles.media(resolver,cancel,true);
        Item cover = null;
        for (Item image : images)
          if (cover == null || image.time(recent) > cover.time(recent)) cover = image;
        return new Bin(cover,images.size());
      } catch (Exception ex) {
        cancel.throwIfCanceled();
        return new Bin(null,-1);
      }
    }
    boolean matches(Bin next) {
      return next != null && count == next.count &&
          Objects.equals(cover == null ? null : cover.revision, next.cover == null ? null : next.cover.revision);
    }
  }
  private record Page(List<Item> items, List<Group> albums, String title, Bin bin) {
    Page(List<Item> items, List<Group> albums, String title) { this(items,albums,title,null); }
  }
  private final android.util.LruCache<String, Page> pages = new android.util.LruCache<>(10);
  private List<Item> media;
  private String album, location = "", error;
  private FrameLayout root;
  private final Rect safe = new Rect();
  private int systemFlags, statusColor, navigationColor;
  private LinearLayout browser, tabs, toolbar, footer, header, secondary;
  private FrameLayout headerClip;
  private View shade, statusFill;
  private View up;
  private HorizontalScrollView pathStrip;
  private final Map<Uri, String> folderNames = new HashMap<>();
  private TextView caption, action, selectedPreview, confirm, pageTitle, pageCount;
  private FrameLayout content;
  private GalleryGrid grid;
  private PopupMenu popup;
  private PickerViewer viewer;
  PickerThumbnails thumbnails;
  private final Adapter adapter = new Adapter();
  private int top, offset;

  static final class Group {
    Item cover;
    final List<Item> members = new ArrayList<>();
    int count;
    void include(Item file) {
      members.add(file);
      if (cover == null) cover = file; // Members are already sorted newest first.
      ++count;
    }
  }

  Gallery(Activity activity, Bundle saved) {
    super(activity);
    owner = activity;
    home = activity instanceof MainActivity main ? main : null;
    external = activity instanceof OpenImageActivity;
    actions = home == null ? null : activity.getLastNonConfigurationInstance() instanceof GalleryActions savedActions
        ? savedActions : new GalleryActions(home);
    chosen = actions == null ? new LinkedHashMap<>() : actions.selection;
    if (actions != null) actions.attach(this);
    prefs = getSharedPreferences("picker", MODE_PRIVATE);
    collection = new MediaCollection(prefs.getString(MediaCollection.PREF,"[]"));
    collectionOrder = prefs.getInt(MediaCollection.ORDER,0);
    recent = prefs.getBoolean(SORT_RECENT,false);
    gridColumns = prefs.getInt(GRID_COLUMNS, prefs.getBoolean("dense", false) ? 5 : 3);
    tab = PHOTOS;
    if (external && saved == null) {
      documents.addAll(((OpenImageActivity)owner).incoming());
      tab = SYSTEM;
      singleExternal = documents.size() == 1;
      selectDocuments = !singleExternal;
      if (singleExternal) restoreViewer = documents.get(0).toString();
    }
    if (saved != null) {
      singleExternal = saved.getBoolean("singleExternal");
      tab = saved.getInt("tab");
      systemParent = saved.getInt("systemParent", PHOTOS);
      album = saved.getString("album");
      path.addAll(saved.<Uri>getParcelableArrayList("path"));
      ArrayList<String> labels = saved.getStringArrayList("folderNames");
      if (labels != null) {
        for (int i = 0; i < path.size(); i++)
          if (labels.get(i) != null) folderNames.put(path.get(i), labels.get(i));
      }
      documents.addAll(saved.<Uri>getParcelableArrayList("docs"));
      selectDocuments = saved.getBoolean("selectDocuments");
      if (home == null) {
        ArrayList<String> names = saved.getStringArrayList("names");
        int n = 0;
        for (Uri u : saved.<Uri>getParcelableArrayList("chosen"))
          chosen.put(u, new Item(u, names.get(n++), false, 0, 0, null, null));
      }
      searching = saved.containsKey("query");
      filter = saved.getString("query","");
      top = saved.getInt("top");
      offset = saved.getInt("offset");
      positions.put(pageKey(), new Position(top, offset, saved.getString("anchor")));
      restoring = true;
      restoreViewer = saved.getString("viewer");
      viewingSelection = saved.getBoolean("selectedOnly");
    }
    hdr = Build.VERSION.SDK_INT >= 34 && getDisplay() != null && getDisplay().isHdr();
    if (hdr) owner.getWindow().setColorMode(ActivityInfo.COLOR_MODE_HDR);
    thumbnails = new PickerThumbnails(this, hdr, PickerCache.limit(this) != 0);
    root = new FrameLayout(this);
    root.setBackgroundColor(getColor(R.color.list_surface));
    Window window = owner.getWindow();
    View decor = window.getDecorView();
    statusColor = window.getStatusBarColor();
    navigationColor = window.getNavigationBarColor();
    if (Build.VERSION.SDK_INT >= 30) window.setDecorFitsSystemWindows(false);
    else decor.setSystemUiVisibility(decor.getSystemUiVisibility() | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    systemFlags = decor.getSystemUiVisibility();
    root.setOnApplyWindowInsetsListener((v, i) -> {
      if (Build.VERSION.SDK_INT >= 30) {
        android.graphics.Insets bars = i.getInsetsIgnoringVisibility(
            WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
        safe.set(bars.left,bars.top,bars.right,bars.bottom);
      } else {
        safe.set(i.getStableInsetLeft(),i.getStableInsetTop(),i.getStableInsetRight(),i.getStableInsetBottom());
      }
      applyInsets();
      if (viewer != null) viewer.insets(safe);
      return i;
    });
    owner.setContentView(root);
    build();
    if (Build.VERSION.SDK_INT >= 33)
      owner.getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
          android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::back);
  }

  void save(Bundle out) {
    if (viewer != null) {
      out.putString("viewer", viewer.uri().toString());
      out.putBoolean("selectedOnly", viewingSelection);
    }
    rememberScroll();
    out.putInt("tab", tab);
    out.putInt("systemParent", systemParent);
    out.putBoolean("singleExternal", singleExternal);
    out.putString("album", album);
    out.putParcelableArrayList("path", path);
    ArrayList<String> labels = new ArrayList<>();
    for (Uri dir : path) labels.add(folderNames.get(dir));
    out.putStringArrayList("folderNames", labels);
    out.putParcelableArrayList("docs", documents);
    out.putBoolean("selectDocuments",selectDocuments);
    if (home == null) {
      out.putParcelableArrayList("chosen", new ArrayList<>(chosen.keySet()));
      ArrayList<String> names = new ArrayList<>();
      for (Item i : chosen.values()) names.add(i.name);
      out.putStringArrayList("names", names);
    }
    if (searching) out.putString("query",filter);
    out.putInt("top", top);
    out.putInt("offset", offset);
    Position position = positions.get(pageKey());
    if (position != null) {
      out.putString("anchor", position.anchor);
    }
  }

  void resume() {
    if (viewer != null && (!partialPhotos() || tab >= FOLDERS)) viewer.suspend(false);
    if (viewer != null && partialPhotos() && tab < FOLDERS) viewer.setVisibility(View.INVISIBLE);
    watching = true;
    boolean permissionsChanged = refreshAccess || partialPhotos() || !canReadPhotos();
    refreshAccess = false;
    if (resumed) {
      if (permissionsChanged && tab < FOLDERS && !canReadPhotos()) {
        if (viewer != null) removeViewer();
        chosen.keySet().removeIf(Gallery::mediaUri);
        displayedPage = null;
      }
      if (tab >= FOLDERS || mediaDirty || !observingMedia || permissionsChanged)
        refresh(permissionsChanged && tab < FOLDERS);
    } else load(restoring);
    restoring = false;
    resumed = true;
  }

  void pause() {
    rememberScroll();
    if (viewer != null) viewer.suspend(true);
    watching = false;
    ui.removeCallbacks(reload);
  }

  void releaseDetail() { if (viewer != null) viewer.releaseDetail(); }

  void destroy() {
    ui.removeCallbacks(filterChanged);
    getContentResolver().unregisterContentObserver(observer);
    if (popup != null) popup.dismiss();
    if (signal != null) signal.cancel();
    if (actions != null) actions.detach(this);
    reader.shutdownNow();
    thumbnails.close();
    ui.removeCallbacksAndMessages(null);
  }

  void configure() {
    rememberScroll();
    if (viewer != null) {
      rebuildBrowser = true;
      viewer.layoutChanged();
    } else if (home != null) {
      int height = dp(wide() ? 46 : 56);
      for (View bar : new View[]{toolbar,selectionBar,searchBar}) {
        bar.getLayoutParams().height = height;
        bar.requestLayout();
      }
      secondary.getLayoutParams().height = dp(wide() ? 34 : 42);
      secondary.requestLayout();
      FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams)dock.getLayoutParams();
      lp.height = GalleryDock.height(this);
      lp.bottomMargin = GalleryDock.margin(this);
      dock.requestLayout();
      applyInsets();
    } else {
      if (popup != null) popup.dismiss();
      build();
      render();
    }
  }

  private boolean canReadPhotos() {
    return Build.VERSION.SDK_INT < 33 ? granted(Manifest.permission.READ_EXTERNAL_STORAGE)
        : granted(Manifest.permission.READ_MEDIA_IMAGES) || partialPhotos();
  }
  private boolean partialPhotos() {
    return Build.VERSION.SDK_INT >= 34 && !granted(Manifest.permission.READ_MEDIA_IMAGES)
        && granted(Manifest.permission.READ_MEDIA_VISUAL_USER_SELECTED);
  }
  private boolean granted(String name) { return checkSelfPermission(name) == PackageManager.PERMISSION_GRANTED; }
  private void requestPhotos() {
    refreshAccess = true;
    String[] permissions;
    if (Build.VERSION.SDK_INT >= 34) permissions = new String[]{
        Manifest.permission.READ_MEDIA_IMAGES, Manifest.permission.READ_MEDIA_VISUAL_USER_SELECTED};
    else permissions = new String[]{Build.VERSION.SDK_INT >= 33 ?
        Manifest.permission.READ_MEDIA_IMAGES : Manifest.permission.READ_EXTERNAL_STORAGE};
    owner.requestPermissions(permissions, MEDIA_REQUEST);
  }
  void permissionResult(int code, String[] permissions, int[] grants) {
    if (actions != null && actions.permissionResult(code)) return;
    if (code == MEDIA_REQUEST && !canReadPhotos() && grants.length > 0 &&
        !owner.shouldShowRequestPermissionRationale(permissions[0])) {
      render();
    }
  }

  private void systemFiles() {
    owner.startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*")
        .addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION),
        DOCUMENT_REQUEST);
  }
  private void newFolder() {
    owner.startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
            | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION),
        TREE_REQUEST);
  }
  private Set<String> roots() {
    return new LinkedHashSet<>(prefs.getStringSet(PickerFiles.TREE, Collections.emptySet()));
  }
  void activityResult(int request, int result, Intent data) {
    if (actions != null && actions.result(request, result, data)) return;
    if (result != Activity.RESULT_OK || data == null) return;
    if (request == TREE_REQUEST && data.getData() != null) {
      Uri rootUri = data.getData();
      try {
        if ((data.getFlags() & Intent.FLAG_GRANT_WRITE_URI_PERMISSION) != 0)
          getContentResolver().takePersistableUriPermission(rootUri,
              Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
        else getContentResolver().takePersistableUriPermission(rootUri,Intent.FLAG_GRANT_READ_URI_PERMISSION);
        Set<String> current = roots();
        current.add(rootUri.toString());
        pages.remove(FOLDERS + ":");
        prefs.edit().putStringSet(PickerFiles.TREE, current).apply();
        path.clear();
        path.add(PickerFiles.root(rootUri));
        tab = FOLDERS;
        album = null;
        top = offset = 0;
      } catch (RuntimeException e) {
        Toast.makeText(this, t("Cannot read this folder"), Toast.LENGTH_SHORT).show();
      }
    } else if (request == DOCUMENT_REQUEST) {
      LinkedHashSet<Uri> next = new LinkedHashSet<>();
      ClipData clips = data.getClipData();
      if (clips != null) {
        for (int i = 0; i < clips.getItemCount(); i++) next.add(clips.getItemAt(i).getUri());
      } else next.add(data.getData());
      next.remove(null);
      if (next.isEmpty()) return;
      if (home != null && !external) {
        actions.collectDocuments(next);
        return;
      }
      rememberTab();
      documents.clear();
      documents.addAll(next);
      pages.remove(SYSTEM + ":");
      selectDocuments = true;
      if (tab != SYSTEM) systemParent = tab;
      tab = SYSTEM;
      album = null;
      path.clear();
      top = offset = 0;
    }
  }

  boolean inCollection() { return home != null && !external && tab == SYSTEM; }
  void reportSkipped(int count) {
    if (count > 0) Toast.makeText(owner,UiStrings.format(owner,
        "Unsupported or unreadable files skipped: %s",count),Toast.LENGTH_SHORT).show();
  }
  private boolean collectionShortcut() {
    return home != null && !external && tab == FOLDERS && path.isEmpty() && !searching;
  }

  void collect(List<MediaCollection.Ref> refs, boolean open) {
    int before = collection.size();
    for (MediaCollection.Ref ref : refs) collection.add(ref);
    collection.save(prefs);
    pages.remove(SYSTEM + ":");
    if (open) {
      closeSearch(false);
      if (inCollection()) load(true);
      else chooseTab(SYSTEM);
    } else {
      if (viewer == null) clearSelection();
      home.toast(collection.size() == before ? "Already in collection" : "Added to collection");
    }
  }

  void removeCollected(List<Item> items) {
    if (!inCollection()) return;
    Set<String> removed = new HashSet<>();
    for (Item item : items) removed.add(item.uri.toString());
    collection.remove(removed);
    collection.save(prefs);
    chosen.keySet().removeIf(uri -> removed.contains(uri.toString()));
    ranks.clear();
    // A selection can survive rotation while the new activity is still querying the page.
    if (sourcePage == null || loading) {
      pages.remove(pageKey());
      buttons();
      load(true);
      return;
    }
    if (signal != null) signal.cancel();
    List<Item> remaining = new ArrayList<>(sourcePage.items);
    remaining.removeIf(item -> removed.contains(item.uri.toString()));
    Page page = new Page(remaining,Collections.emptyList(),"");
    pages.put(pageKey(),page);
    show(page);
  }

  private void clearCollection() {
    new AlertDialog.Builder(owner).setTitle(t("Clear collection?"))
        .setMessage(t("Original files and queued tasks will be kept."))
        .setNegativeButton(t("Cancel"),null)
        .setPositiveButton(t("Clear"),(d,w) -> {
          collection.clear();
          collection.save(prefs);
          pages.remove(pageKey());
          load(false);
        }).show();
  }

  private void rememberTab() {
    if (tab == ALBUMS) rememberedAlbum = album;
    if (tab == FOLDERS) {
      rememberedFolder.clear();
      rememberedFolder.addAll(path);
    }
  }

  // A single tap inside an album/folder goes up. Wait for the second tap only there.
  private int activeTab() { return inCollection() ? FOLDERS : tab; }
  private int tappedTab = -1;
  private long lastTap;
  private final Runnable singleTab = () -> {
    if (viewer == null && activeTab() == tappedTab) chooseTab(tappedTab);
  };

  private void tapTab(int id) {
    long now = SystemClock.uptimeMillis();
    ui.removeCallbacks(singleTab);
    if (id == activeTab() && id == tappedTab && now - lastTap <= ViewConfiguration.getDoubleTapTimeout()) {
      tappedTab = -1;
      positions.remove(pageKey());
      grid.toTop(true);
      return;
    }
    if (id != activeTab()) chooseTab(id);
    else if (subPage()) ui.postDelayed(singleTab, ViewConfiguration.getDoubleTapTimeout());
    tappedTab = id;
    lastTap = now;
  }

  private void chooseTab(int target) {
    ui.removeCallbacks(singleTab);
    tappedTab = -1;
    if (target == tab && !subPage()) return;
    rememberScroll();
    rememberTab();
    if (target == SYSTEM && tab != SYSTEM) systemParent = tab;
    if (inCollection() && target == FOLDERS) rememberedFolder.clear();
    boolean returning = target != tab;
    boolean leavingAlbum = !returning && album != null;
    tab = target;
    path.clear();
    if (target == FOLDERS && returning) path.addAll(rememberedFolder);
    album = target == ALBUMS && returning ? rememberedAlbum : null;
    endAlbumZoom();
    load(false);
    if (leavingAlbum) zoomAlbum(false);
  }

  private float albumX = .5f, albumY = .5f;

  private void endAlbumZoom() {
    content.animate().cancel();
    content.setAlpha(1);
    content.setScaleX(1);
    content.setScaleY(1);
  }

  private void zoomAlbum(boolean entering) {
    if (!android.animation.ValueAnimator.areAnimatorsEnabled()) return;
    content.setPivotX(content.getWidth() * albumX);
    content.setPivotY(content.getHeight() * albumY);
    float scale = entering ? .72f : 1.22f;
    content.setScaleX(scale);
    content.setScaleY(scale);
    content.setAlpha(.18f);
    content.animate().scaleX(1).scaleY(1).alpha(1)
        .setDuration(entering ? 245 : 205)
        .setInterpolator(new android.view.animation.DecelerateInterpolator(1.8f)).start();
  }

  private String pageKey() {
    return tab + ":" + (album != null ? album : path.isEmpty() ? "" : path.get(path.size()-1));
  }

  private static boolean mediaUri(Uri uri) {
    return MediaStore.AUTHORITY.equals(uri.getAuthority());
  }

  private void watchPage() {
    if (!watching) return;
    ContentResolver resolver = getContentResolver();
    resolver.unregisterContentObserver(observer);
    try {
      observingMedia = false;
      if (!external && canReadPhotos()) {
        resolver.registerContentObserver(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, true, observer);
        observingMedia = true;
      }
      if (tab == FOLDERS && !path.isEmpty()) {
        Uri parent = path.get(path.size()-1);
        resolver.registerContentObserver(DocumentsContract.buildChildDocumentsUriUsingTree(
            parent, DocumentsContract.getDocumentId(parent)), true, observer);
      } else if (tab == SYSTEM) {
        for (Uri uri : documents) resolver.registerContentObserver(uri, false, observer);
      }
    } catch (RuntimeException ignored) { /* Some providers only support re-querying on resume. */ }
  }

  private void refresh(boolean force) {
    rememberScroll();
    pages.evictAll();
    media = null;
    if (force) thumbnails.clearMemory();
    load(true);
  }

  private void load(boolean keep) {
    watchPage();
    if (tab < FOLDERS) mediaDirty = false;
    if (signal != null) signal.cancel();
    CancellationSignal token = signal = new CancellationSignal();
    String key = pageKey();
    if (!keep) {
      scrollHeader(0,0);
      Position scroll = positions.get(key);
      top = scroll == null ? 0 : scroll.index;
      offset = scroll == null ? 0 : scroll.y;
    }
    Page cached = pages.get(key);
    if (cached != null && (tab >= FOLDERS || canReadPhotos())) {
      show(cached);
      if (tab < FOLDERS) return;
      // Folder providers need not notify us while a different folder is visible.
      keep = true;
    }
    int section = tab;
    String bucket = album;
    boolean trash = TRASH.equals(bucket), screenshots = SCREENSHOTS.equals(bucket);
    boolean pinScreenshots = home != null && section == ALBUMS && bucket == null;
    Uri parent = path.isEmpty() ? null : path.get(path.size() - 1);
    ArrayList<Uri> docs = new ArrayList<>(documents);
    boolean importing = selectDocuments && !external;
    List<MediaCollection.Ref> collected = inCollection() ? collection.snapshot() : null;
    Set<String> folders = roots();
    boolean sort = recent;
    List<Item> library = media;
    boolean updating = keep && key.equals(displayedPage);
    loading = section >= FOLDERS || canReadPhotos();
    if (!updating || !loading) {
      displayedPage = null;
      sourcePage = null;
      files.clear();
      groups.clear();
      location = "";
      error = null;
      render();
    }
    if (!loading) return;
    reader.execute(() -> {
      List<Item> list = new ArrayList<>();
      String title = "";
      List<Item> all = null;
      ContentResolver resolver = getContentResolver();
      try {
        if (trash) {
          list = PickerFiles.media(resolver,token,true);
          PickerFiles.sort(list,sort);
        } else if (section < FOLDERS) {
          list = library != null ? library : PickerFiles.media(resolver, token);
          if (library == null) PickerFiles.sort(list, sort);
          all = list;
          if (bucket != null) {
            list = new ArrayList<>(list);
            list.removeIf(item -> screenshots ? !item.screenshot() : !item.bucket.equals(bucket));
            if (!list.isEmpty()) title = list.get(0).album;
          }
        } else if (collected != null) {
          for (MediaCollection.Ref ref : collected) {
            token.throwIfCanceled();
            Item item = PickerFiles.document(resolver,Uri.parse(ref.uri()),false,token);
            if (!PickerFiles.pickedImage(resolver,item,false)) continue;
            if (item.taken <= 0) item.taken = ref.taken();
            if (item.added <= 0) item.added = ref.added();
            list.add(item);
          }
        } else if (section == SYSTEM) {
          for (Uri u : docs) {
            Item doc = PickerFiles.document(resolver, u, false, token);
            if (external ? doc != null : PickerFiles.pickedImage(resolver,doc,importing)) list.add(doc);
          }
        } else if (parent == null) {
          for (String folder : folders)
            list.add(PickerFiles.document(resolver, PickerFiles.root(Uri.parse(folder)), true, token));
        } else {
          title = PickerFiles.document(resolver, parent, true, token).name;
          list = PickerFiles.children(resolver, parent, token);
        }
        if (section == FOLDERS) PickerFiles.sort(list, sort);
        List<Group> albums = new ArrayList<>();
        if (section == ALBUMS && bucket == null) {
          Map<String, Group> byId = new LinkedHashMap<>();
          for (Item file : list) {
            if (pinScreenshots && file.screenshot()) continue;
            byId.computeIfAbsent(file.bucket, k -> new Group()).include(file);
          }
          albums.addAll(byId.values());
          albums.sort(Comparator.comparing((Group g) -> !g.cover.camera));
        }
        Bin bin = pinScreenshots && Build.VERSION.SDK_INT >= 30 ? Bin.read(resolver,token,sort) : null;
        List<Item> items = list, libraryResult = all;
        String heading = title;
        ui.post(() -> {
          if (token.isCanceled()) return;
          if (section < FOLDERS) {
            if (!trash) media = libraryResult;
            Set<Uri> missing = new HashSet<>(chosen.keySet());
            missing.removeIf(u -> !mediaUri(u));
            for (Item i : trash ? items : media) {
              if (missing.remove(i.uri)) chosen.put(i.uri, i);
            }
            for (Uri u : missing) chosen.remove(u);
          } else if (section == SYSTEM) {
            Set<Uri> removed = collected == null ? new HashSet<>(docs) : new HashSet<>(chosen.keySet());
            for (Item i : items) removed.remove(i.uri);
            documents.removeAll(removed);
            for (Uri u : removed) chosen.remove(u);
          } else if (updating && parent != null) {
            Set<Uri> removed = new HashSet<>();
            for (Item i : files) removed.add(i.uri);
            for (Item i : items) removed.remove(i.uri);
            for (Uri u : removed) chosen.remove(u);
          }
          Page page = new Page(items, albums, heading,bin);
          pages.put(key, page);
          if (section == SYSTEM && selectDocuments) {
            if (importing) reportSkipped(docs.size()-items.size());
            for (Item item : items) chosen.put(item.uri, item);
            selectDocuments = false;
          }
          if (external && items.isEmpty()) {
            home.toast("Cannot open image");
            owner.finish();
            return;
          }
          show(page);
        });
      } catch (Exception ex) {
        ui.post(() -> {
          if (token.isCanceled()) return;
          loading = false;
          if (viewer != null && viewer.getVisibility() != View.VISIBLE) removeViewer();
          error = t("Unable to read files");
          render();
        });
      }
    });
  }

  private void show(Page page) {
    boolean binChanged = page.bin != null && (sourcePage == null || !page.bin.matches(sourcePage.bin));
    sourcePage = page;
    if (inCollection() && collectionOrder != 0) {
      List<Item> sorted = new ArrayList<>(page.items);
      MediaCollection.sort(sorted,collectionOrder);
      page = new Page(sorted,page.albums,page.title);
    }
    if (searching && !filter.isEmpty()) page = filtered(page);
    boolean samePage = pageKey().equals(displayedPage);
    if (samePage && !binChanged && files.size() == page.items.size() && location.equals(page.title) && error == null) {
      int i = 0;
      for (; i < files.size(); ++i) {
        Item a = files.get(i), b = page.items.get(i);
        if (!a.revision.equals(b.revision) || !a.name.equals(b.name) || a.time(recent) != b.time(recent) ||
            !a.bucket.equals(b.bucket) || !a.album.equals(b.album) || (!a.directory && a.modified <= 0)) break;
      }
      if (i == files.size()) {
        loading = false;
        if (viewer != null && watching) {
          if (viewingSelection) viewer.refresh(new ArrayList<>(chosen.values()));
          if (viewer != null) {
            viewer.suspend(false);
            viewer.setVisibility(View.VISIBLE);
          }
        }
        buttons();
        return;
      }
    }
    if (samePage) rememberScroll();
    displayedPage = pageKey();
    loading = false;
    location = page.title;
    if (!path.isEmpty() && !location.isEmpty()) folderNames.put(path.get(path.size()-1), location);
    error = null;
    files.clear();
    files.addAll(page.items);
    groups.clear();
    groups.addAll(page.albums);
    for (Item i : files) if (chosen.containsKey(i.uri)) chosen.put(i.uri, i);
    Position saved = searching ? null : positions.get(displayedPage);
    if (saved != null && saved.anchor != null) {
      int index = 0;
      while (index < itemCount() && !anchor(index).equals(saved.anchor)) ++index;
      if (index == itemCount()) index = Math.min(saved.index, Math.max(0, index-1));
      if (index != saved.index) positions.put(displayedPage, new Position(index, saved.y, saved.anchor));
    }
    if (viewer != null) {
      dataChanged = true;
      List<Item> current = new ArrayList<>(viewingSelection ? chosen.values() : files);
      current.removeIf(i -> i.directory);
      viewer.refresh(current);
      if (viewer != null && watching) {
        viewer.suspend(false);
        viewer.setVisibility(View.VISIBLE);
      }
    } else {
      render();
      if (restoreViewer != null) {
        List<Item> images = new ArrayList<>(viewingSelection ? chosen.values() : files);
        images.removeIf(i -> i.directory);
        for (int i = 0; i < images.size(); ++i) {
          if (images.get(i).uri.toString().equals(restoreViewer)) {
            showViewer(images, i, viewingSelection);
            break;
          }
        }
        restoreViewer = null;
      }
    }
  }

  int rank(Item item) {
    if (!chosen.containsKey(item.uri)) return 0;
    if (ranks.size() != chosen.size()) {
      ranks.clear();
      for (Uri uri : chosen.keySet()) ranks.put(uri,ranks.size()+1);
    }
    return ranks.getOrDefault(item.uri,0);
  }
  private boolean selecting() { return home != null && !chosen.isEmpty(); }
  boolean inTrash() { return TRASH.equals(album); }
  boolean recentFirst() { return recent; }
  private boolean pinnedAlbums() {
    return albums() && home != null && canReadPhotos() && !searching && !loading && error == null;
  }

  private boolean allSelected(int start, int end) {
    boolean any = false;
    for (int i = start; i < end; i++) {
      Item item = files.get(i);
      if (item.directory) continue;
      any = true;
      if (!chosen.containsKey(item.uri)) return false;
    }
    return any;
  }

  private void selectRange(int start, int end) {
    boolean remove = allSelected(start,end);
    boolean entering = chosen.isEmpty();
    for (int i = start; i < end; i++) {
      Item item = files.get(i);
      if (item.directory) continue;
      if (remove) chosen.remove(item.uri);
      else chosen.put(item.uri,item);
    }
    selectionChanged(entering);
  }

  void toggle(Item file) {
    boolean entering = chosen.isEmpty();
    if (chosen.remove(file.uri) == null) chosen.put(file.uri, file);
    selectionChanged(entering);
  }

  private void selectionChanged(boolean entering) {
    ranks.clear();
    if (viewer != null) viewer.selectionChanged();
    else {
      if (entering && selecting()) hideKeyboard();
      updateTiles(false);
      buttons();
    }
  }
  boolean hdr() { return hdr; }
  int count() { return chosen.size(); }

  void finishPick(Item current) {
    if (chosen.isEmpty() && current != null) chosen.put(current.uri, current);
    if (chosen.isEmpty()) return;
    Intent data = new Intent();
    ClipData clips = null;
    ArrayList<String> names = new ArrayList<>();
    for (Item i : chosen.values()) {
      if (DocumentsContract.isDocumentUri(this, i.uri) && !DocumentsContract.isTreeUri(i.uri)) {
        try { getContentResolver().takePersistableUriPermission(i.uri, Intent.FLAG_GRANT_READ_URI_PERMISSION); }
        catch (SecurityException ignored) {}
      }
      if (clips == null) clips = ClipData.newRawUri("images", i.uri);
      else clips.addItem(new ClipData.Item(i.uri));
      names.add(i.name);
    }
    data.setClipData(clips);
    data.putStringArrayListExtra("names", names);
    owner.setResult(Activity.RESULT_OK, data);
    owner.finish();
  }
  String t(String s) { return UiStrings.get(owner, s); }
  int dp(int v) { return UiStyle.dp(root, v); }
  boolean wide() { return getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE; }

  LinearLayout row() {
    LinearLayout line = new LinearLayout(this);
    line.setGravity(Gravity.CENTER_VERTICAL);
    return line;
  }
  static LinearLayout.LayoutParams weight(int h) { return new LinearLayout.LayoutParams(0, h, 1); }
  TextView label(String text, int size, int color) {
    TextView v = new TextView(this);
    v.setText(text);
    v.setSingleLine();
    v.setTextColor(color);
    v.setGravity(Gravity.CENTER);
    v.setTextSize(size);
    v.setEllipsize(android.text.TextUtils.TruncateAt.END);
    return v;
  }
  TextView button(String text, Runnable click) {
    int accent = getColor(R.color.primary);
    TextView v = label(text, 14, accent);
    v.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
    v.setBackground(UiStyle.ripple(v, Color.TRANSPARENT, accent, 24));
    v.setPadding(dp(6), 0, dp(6), 0);
    v.setAutoSizeTextTypeUniformWithConfiguration(10, 14, 1, android.util.TypedValue.COMPLEX_UNIT_SP);
    v.setOnClickListener(b -> click.run());
    v.setFocusable(true);
    return v;
  }
  TextView primary(String text, Runnable click) {
    TextView v = button(text, click);
    v.setBackground(UiStyle.ripple(v, getColor(R.color.primary), getColor(R.color.app_background), 25));
    v.setTextColor(getColor(R.color.app_background));
    return v;
  }
  View icon(String type, String title, Runnable click, int color) {
    return icon(owner, type, title, click, color);
  }

  static View icon(Context context, String type, String title, Runnable click, int color) {
    Path folder = null;
    if (type.equals("system")) {
      folder = new Path();
      folder.moveTo(-10,6); folder.lineTo(-10,-6); folder.quadTo(-10,-8,-8,-8);
      folder.lineTo(-3,-8); folder.lineTo(0,-5); folder.lineTo(7,-5); folder.quadTo(9,-5,9,-3);
      folder.lineTo(9,-1); folder.moveTo(-10,6); folder.lineTo(-7,-1); folder.lineTo(11,-1);
      folder.lineTo(8,6); folder.quadTo(7.5f,7.5f,6,7.5f); folder.lineTo(-8,7.5f);
      folder.quadTo(-10,7.5f,-10,6);
    }
    final Path folderIcon = folder;
    View v = new View(context) {
      final Paint ink = new Paint(Paint.ANTI_ALIAS_FLAG);
      @Override protected void onDraw(Canvas c) {
        c.translate(getWidth()/2f, getHeight()/2f);
        float scale = getResources().getDisplayMetrics().density;
        c.scale(scale, scale);
        ink.setColor(color);
        ink.setStrokeWidth(1.9f);
        ink.setStrokeCap(Paint.Cap.ROUND);
        if (type.equals("add")) {
          c.drawLine(-8,0,8,0,ink);
          c.drawLine(0,-8,0,8,ink);
        } else if (type.equals("collection")) {
          ink.setStyle(Paint.Style.STROKE);
          c.drawRoundRect(-7,-10,10,6,2,2,ink);
          c.drawLine(-10,-5,-10,7,ink);
          c.drawLine(-8,10,5,10,ink);
          c.drawArc(-10,6,-6,10,90,90,false,ink);
          c.drawLine(-2,-2,5,-2,ink);
          c.drawLine(1.5f,-5.5f,1.5f,1.5f,ink);
        } else if (type.equals("trash")) {
          ink.setStyle(Paint.Style.STROKE);
          c.drawLine(-9,-7,9,-7,ink);
          c.drawLine(-3,-10,3,-10,ink);
          c.drawRoundRect(-7,-7,7,10,2,2,ink);
          c.drawLine(-2,-2,-2,5,ink);
          c.drawLine(2,-2,2,5,ink);
        } else if (type.equals("screenshots")) {
          ink.setStyle(Paint.Style.STROKE);
          c.drawRoundRect(-7,-11,7,11,2,2,ink);
          c.drawLine(-1,7,1,7,ink);
        } else if (type.equals("search")) {
          ink.setStyle(Paint.Style.STROKE);
          c.drawCircle(-2,-2,6.5f,ink);
          c.drawLine(3,3,8,8,ink);
        } else if (type.equals("more")) {
          for (int y = -6; y <= 6; y += 6) c.drawCircle(0, y, 1.65f, ink);
        } else if (type.equals("details")) {
          ink.setStyle(Paint.Style.STROKE);
          c.drawCircle(0, 0, 9, ink);
          c.drawLine(0, -.5f, 0, 4.3f, ink);
          ink.setStyle(Paint.Style.FILL);
          c.drawCircle(0, -4.1f, 1.25f, ink);
        } else if (type.equals("share")) {
          ink.setStyle(Paint.Style.STROKE);
          c.drawLine(-4.8f, -1.4f, 4.8f, -6.2f, ink);
          c.drawLine(-4.8f, 1.4f, 4.8f, 6.2f, ink);
          c.drawCircle(-7, 0, 2.6f, ink);
          c.drawCircle(7, -7.5f, 2.6f, ink);
          c.drawCircle(7, 7.5f, 2.6f, ink);
        } else if (folderIcon != null) {
          ink.setStyle(Paint.Style.STROKE);
          ink.setStrokeJoin(Paint.Join.ROUND);
          c.drawPath(folderIcon,ink);
        } else if (type.equals("tasks")) {
          for (int y = -6; y <= 6; y += 6) {
            c.drawLine(-3, y, 7, y, ink);
            c.drawCircle(-8, y, 1.25f, ink);
          }
        } else if (type.equals("parent")) {
          c.drawLine(3, -5, -2, 0, ink);
          c.drawLine(-2, 0, 3, 5, ink);
        } else if (type.equals("back")) {
          c.drawLine(-8, 0, 8, 0, ink);
          c.drawLine(-8, 0, -1, -7, ink);
          c.drawLine(-8, 0, -1, 7, ink);
        } else {
          c.drawLine(-6,-6,6,6,ink);
          c.drawLine(-6,6,6,-6,ink);
        }
      }
    };
    v.setBackground(UiStyle.ripple(v, Color.TRANSPARENT, color, 24));
    v.setContentDescription(UiStrings.get(context, title));
    if (type.equals("system") || type.equals("add")) v.setTooltipText(v.getContentDescription());
    v.setOnClickListener(b -> click.run());
    v.setFocusable(true);
    return v;
  }
  private int bottomSpace() { return home == null ? 0 : dp(wide() ? 66 : 80); }

  void dockAction(String key, View anchor) {
    if (viewer != null) return;
    switch (key) {
      case "Photos","Albums","Folders" -> {
        if (!selecting() && !searching) tapTab(Arrays.asList(TABS).indexOf(key));
      }
      case "Search" -> { if (!selecting()) startSearch(); }
      case "Share" -> actions.share(new ArrayList<>(chosen.values()));
      case "Preview" -> showViewer(new ArrayList<>(chosen.values()),0,true);
      case "Export" -> { if (!inTrash() && selecting()) home.exportGallery(new ArrayList<>(chosen.values())); }
      case "More" -> actions.menu(anchor,new ArrayList<>(chosen.values()));
      case "Restore" -> actions.trashAction(new ArrayList<>(chosen.values()),true);
      case "Remove" -> removeCollected(new ArrayList<>(chosen.values()));
      case "Delete" -> actions.delete(anchor,new ArrayList<>(chosen.values()));
    }
  }

  private void buildDock(FrameLayout body) {
    if (dock != null) body.removeView(dock);
    dock = new GalleryDock(this);
    FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(MATCH,GalleryDock.height(this),
        Gravity.CENTER_HORIZONTAL | Gravity.BOTTOM);
    lp.leftMargin = lp.rightMargin = dp(14);
    lp.bottomMargin = GalleryDock.margin(this);
    body.addView(dock,lp);
  }

  private int barHeight() {
    int height = dp(wide() ? 46 : 56);
    if (secondary != null && secondary.getVisibility() == View.VISIBLE)
      height += dp(wide() ? 34 : 42);
    return height;
  }
  private int headerHeight() { return safe.top + barHeight(); }

  private void applyInsets() {
    browser.setPadding(safe.left,0,safe.right,safe.bottom);
    int h = headerHeight();
    if (header.getPaddingTop() != safe.top || header.getLayoutParams().height != h) {
      header.setPadding(0,safe.top,0,0);
      header.getLayoutParams().height = h;
      header.requestLayout();
      if (home != null) for (View mode : new View[]{selectionBar,searchBar}) {
        ((FrameLayout.LayoutParams)mode.getLayoutParams()).topMargin = safe.top;
        mode.requestLayout();
      }
      syncShade();
    }
    if (grid.getPaddingTop() != h) grid.setPadding(grid.getPaddingLeft(),h,grid.getPaddingRight(),bottomSpace());
    if (statusFill.getLayoutParams().height != safe.top) {
      statusFill.getLayoutParams().height = safe.top;
      statusFill.requestLayout();
    }
    int shadeHeight = safe.top == 0 ? 0 : safe.top + dp(8);
    if (shade.getLayoutParams().height != shadeHeight) {
      shade.getLayoutParams().height = shadeHeight;
      shade.requestLayout();
    }
  }

  // The list occupies the whole area. Never remeasure it while the header collapses.
  void scrollHeader(int delta,int position) {
    if (header == null || viewer != null) return;
    header.animate().cancel();
    float hidden = Math.max(0, Math.min(Math.min(headerHeight(),position), delta-header.getTranslationY()));
    header.setTranslationY(-hidden);
    syncShade();
  }

  private void syncShade() {
    boolean fixed = selecting() || searching;
    float hidden = -header.getTranslationY();
    statusFill.setAlpha(fixed ? 1 : 0);
    shade.setAlpha(fixed ? 0 : Math.min(1, hidden / Math.max(1,barHeight())));
    for (int i=0; i<header.getChildCount(); i++) {
      View row = header.getChildAt(i);
      float height = row.getLayoutParams().height;
      float fade = 1 - hidden / (.65f * height);
      row.setAlpha(Math.min(1,Math.max(0,fade)));
      hidden -= height;
    }
  }

  void settleHeader(int position) {
    if (header == null) return;
    float dest = position >= headerHeight() && -header.getTranslationY() > headerHeight()*.5f ? -headerHeight() : 0;
    if (header.getTranslationY() != dest)
      header.animate().translationY(dest).setDuration(155).setUpdateListener(a -> syncShade())
          .setInterpolator(new android.view.animation.DecelerateInterpolator()).start();
  }

  private void build() {
    if (grid != null) {
      grid.stopTracking();
      grid.setAdapter(null);
    }
    loadDisplayPreferences();
    root.removeAllViews();
    browser = new LinearLayout(this);
    browser.setOrientation(LinearLayout.VERTICAL);
    root.addView(browser, MATCH, MATCH);
    FrameLayout body = new FrameLayout(this);
    browser.addView(body,new LinearLayout.LayoutParams(MATCH,0,1));
    content = new FrameLayout(this);
    body.addView(content,MATCH,MATCH);
    grid = new GalleryGrid(this);
    content.addView(grid,MATCH,MATCH);
    headerClip = new FrameLayout(this);
    body.addView(headerClip,MATCH,WRAP);
    header = new LinearLayout(this);
    header.setOrientation(LinearLayout.VERTICAL);
    header.setBackgroundColor(getColor(R.color.list_surface));
    header.setClickable(true);
    headerClip.addView(header,MATCH,0);
    int background = getColor(R.color.list_surface);
    shade = new View(this);
    shade.setBackground(new android.graphics.drawable.GradientDrawable(
        android.graphics.drawable.GradientDrawable.Orientation.TOP_BOTTOM,
        new int[]{background, (background & 0xffffff) | 0xe0000000, background & 0xffffff}));
    body.addView(shade,MATCH,0);
    statusFill = new View(this);
    statusFill.setBackgroundColor(background);
    body.addView(statusFill,MATCH,0);
    syncShade();
    toolbarTab = -1;
    toolbar = row();
    toolbar.setGravity(Gravity.CENTER);
    header.addView(toolbar, MATCH, dp(wide() ? 46 : 56));
    secondary = row();
    secondary.setPadding(0, 0, dp(7), 0);
    up = icon("parent", "Back", this::navigateUp, getColor(R.color.button_text));
    secondary.addView(up, dp(34), MATCH);
    caption = label("", 14, getColor(R.color.muted_text));
    caption.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
    secondary.addView(caption, weight(MATCH));
    pathStrip = new HorizontalScrollView(this);
    pathStrip.setHorizontalScrollBarEnabled(false);
    pathStrip.setHorizontalFadingEdgeEnabled(true);
    pathStrip.setFadingEdgeLength(dp(6));
    secondary.addView(pathStrip, weight(MATCH));
    action = button("＋ " + t("Folder"), () -> { if (tab == FOLDERS) newFolder(); else requestPhotos(); });
    action.setAutoSizeTextTypeWithDefaults(TextView.AUTO_SIZE_TEXT_TYPE_NONE);
    action.setTextSize(14);
    secondary.addView(action, WRAP, MATCH);
    if (home != null) secondary.setVisibility(View.GONE);
    header.addView(secondary, MATCH, dp(wide() ? 34 : 42));
    if (home != null) {
      buildModes();
      buildDock(body);
    }
    applyInsets();
    if (home == null) {
      footer = row();
      footer.setPadding(dp(5),0,dp(5),0);
      footer.addView(button(t("System picker"),this::systemFiles),weight(dp(42)));
      selectedPreview = button("",() -> showViewer(new ArrayList<>(chosen.values()),0,true));
      footer.addView(selectedPreview,weight(dp(42)));
      confirm = primary("",() -> finishPick(null));
      footer.addView(confirm,weight(dp(42)));
      browser.addView(footer,MATCH,dp(wide() ? 52 : 60));
    }
  }

  private void buildModes() {
    int ink = getColor(R.color.button_text);
    int h = dp(wide() ? 46 : 56);
    selectionBar = row();
    selectionBar.setClickable(true);
    selectionBar.setBackgroundColor(getColor(R.color.list_surface));
    selectionBar.addView(icon("close","Clear selection",this::clearSelection,ink),dp(48),MATCH);
    selectionCount = label("",16,ink);
    selectionCount.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
    selectionBar.addView(selectionCount,weight(MATCH));
    selectAll = button("",() -> selectRange(0,files.size()));
    selectAll.setMinWidth(dp(68));
    selectAll.setMaxWidth(dp(148));
    selectionBar.addView(selectAll,WRAP,MATCH);
    selectionBar.setPadding(0,0,dp(8),0);
    headerClip.addView(selectionBar,MATCH,h);
    searchBar = row();
    searchBar.setClickable(true);
    searchBar.setBackgroundColor(getColor(R.color.list_surface));
    searchBar.addView(icon("back","Back",() -> closeSearch(true),ink),dp(48),MATCH);
    query = new EditText(owner);
    query.setSingleLine();
    query.setTextColor(ink);
    query.setHintTextColor(getColor(R.color.muted_text));
    query.setTextSize(16);
    query.setBackground(null);
    query.setHint(t("Search"));
    query.setText(filter);
    query.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_SEARCH);
    query.setOnEditorActionListener((v,action,event) -> { hideKeyboard(); return true; });
    query.addTextChangedListener(new android.text.TextWatcher() {
      public void beforeTextChanged(CharSequence s,int at,int n,int after) {}
      public void onTextChanged(CharSequence s,int at,int before,int n) {}
      public void afterTextChanged(android.text.Editable s) {
        if (!searching) return;
        ui.removeCallbacks(filterChanged);
        ui.postDelayed(filterChanged,100);
      }
    });
    searchBar.addView(query,weight(MATCH));
    searchBar.addView(icon("close","Clear",() -> query.setText(""),ink),dp(48),MATCH);
    headerClip.addView(searchBar,MATCH,h);
    selectionBar.setVisibility(View.GONE);
    searchBar.setVisibility(View.GONE);
  }

  private void hideKeyboard() {
    if (query == null || !query.hasFocus()) return;
    query.clearFocus();
    getSystemService(android.view.inputmethod.InputMethodManager.class)
        .hideSoftInputFromWindow(query.getWindowToken(),0);
  }

  private void startSearch() {
    if (searching || (!loading && sourcePage == null)) return;
    rememberScroll();
    searching = true;
    scrollHeader(0,0);
    buttons();
    query.requestFocus();
    query.post(() -> getSystemService(android.view.inputmethod.InputMethodManager.class)
        .showSoftInput(query,android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT));
  }

  private void closeSearch(boolean refresh) {
    if (!searching) return;
    hideKeyboard();
    ui.removeCallbacks(filterChanged);
    searching = false;
    filter = "";
    query.setText("");
    if (refresh && sourcePage != null) {
      displayedPage = null;
      show(sourcePage);
    }
    buttons();
  }

  private void filterChanged() {
    if (!searching || viewer != null) return;
    filter = query.getText().toString().trim();
    if (sourcePage == null) return;
    displayedPage = null;
    scrollHeader(0,0);
    show(sourcePage);
    grid.toTop(false);
  }

  private Page filtered(Page page) {
    String key = filter.toLowerCase(Locale.ROOT);
    List<Item> items = new ArrayList<>();
    List<Group> found = new ArrayList<>();
    for (Item file : page.items) {
      if (file.album.toLowerCase(Locale.ROOT).contains(key) ||
          (!albums() && file.name.toLowerCase(Locale.ROOT).contains(key))) items.add(file);
    }
    if (albums()) for (Group group : page.albums)
      if (group.cover.album.toLowerCase(Locale.ROOT).contains(key)) found.add(group);
    return new Page(items,found,page.title);
  }

  private boolean albums() { return tab == ALBUMS && album == null; }
  private boolean subPage() { return album != null || !path.isEmpty() || tab == SYSTEM; }
  private View identity(int ink) {
    TextView version = label("",12,getColor(R.color.muted_text));
    version.setIncludeFontPadding(false);
    home.bindVersion(version);
    TextView brand = label("HDR Bridge",21,ink);
    brand.setTag("settings_toggle");
    brand.setContentDescription(t("Settings"));
    brand.setOnClickListener(home::showSettings);
    brand.setFocusable(true);
    brand.setTypeface(Typeface.create("sans-serif-medium",Typeface.NORMAL));
    brand.setHorizontallyScrolling(false);
    brand.setPadding(dp(4),dp(8),dp(8),dp(8));
    brand.setAutoSizeTextTypeUniformWithConfiguration(14,21,1,android.util.TypedValue.COMPLEX_UNIT_SP);
    LinearLayout title = new LinearLayout(this) {
      @Override protected void onMeasure(int width, int height) {
        if (MeasureSpec.getMode(width) != MeasureSpec.UNSPECIFIED) {
          int reserve = (int)Math.ceil(version.getPaint().measureText(home.shortVersion + " •"));
          int room = Math.max(0,MeasureSpec.getSize(width)-reserve);
          if (brand.getMaxWidth() != room) brand.setMaxWidth(room);
        }
        super.onMeasure(width,height);
      }
    };
    title.setGravity(Gravity.START | Gravity.BOTTOM);
    version.setPadding(0,dp(12),0,dp(11));
    title.addView(brand,WRAP,WRAP);
    title.addView(version,WRAP,WRAP);
    return title;
  }

  private void updateToolbar() {
    int mode = home == null || tab == SYSTEM ? tab : inTrash() ? TRASH_TOOLBAR : album != null ? ALBUMS : PHOTOS;
    if (toolbarTab == mode) return;
    int ink = getColor(R.color.button_text);
    if (home == null && toolbarTab >= 0 && toolbarTab != SYSTEM && tab != SYSTEM) {
      for (int i = 0; i < TABS.length; i++) {
        TextView b = (TextView)tabs.getChildAt(i);
        if (b.isSelected() == (i == tab)) continue;
        b.setTextColor(i == tab ? getColor(R.color.on_primary_container) : ink);
        b.setBackground(UiStyle.ripple(b, i == tab ? getColor(R.color.primary_container) : Color.TRANSPARENT, ink, 24));
        b.setSelected(i == tab);
      }
      toolbarTab = mode;
      return;
    }
    toolbarTab = mode;
    toolbar.removeAllViews();
    boolean named = tab == SYSTEM || (home != null && album != null);
    pageTitle = pageCount = null;
    if (home != null) {
      home.versionView = null;
      toolbar.setPadding(dp(named ? 0 : 12),0,dp(3),0);
    }
    if (named) toolbar.addView(icon("back", "Back", this::navigateUp, ink), dp(44), dp(44));
    else if (home == null) toolbar.addView(icon("close", "Close", this::leavePicker, ink), dp(44), dp(44));
    if (home != null && named) {
      pageTitle = label("",17,ink);
      pageTitle.setTypeface(Typeface.create("sans-serif-medium",Typeface.NORMAL));
      pageTitle.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
      pageCount = label("",13,getColor(R.color.muted_text));
      pageCount.setPadding(dp(5),0,dp(6),0);
      toolbar.addView(pageTitle,weight(MATCH));
      toolbar.addView(pageCount,WRAP,MATCH);
    } else if (tab == SYSTEM) {
      toolbar.addView(label(t("System picker"), 17, ink), weight(MATCH));
    } else if (home != null) {
      toolbar.addView(identity(ink),weight(WRAP));
    } else {
      tabs = row();
      tabs.setPadding(dp(3), dp(3), dp(3), dp(3));
      tabs.setBackground(UiStyle.shape(tabs, getColor(R.color.app_background), 24));
      for (int i = 0; i < TABS.length; ++i) {
        int id = i;
        TextView b = button(t(TABS[i]), () -> tapTab(id));
        b.setTextColor(i == tab ? getColor(R.color.on_primary_container) : ink);
        if (i == tab) b.setBackground(UiStyle.ripple(b, getColor(R.color.primary_container), ink, 24));
        b.setSelected(i == tab);
        tabs.addView(b, weight(MATCH));
      }
      toolbar.addView(tabs, wide() ? new LinearLayout.LayoutParams(dp(310), dp(40)) : weight(dp(40)));
    }
    if (home != null && !external) {
      if (inCollection()) toolbar.addView(icon("add","Add files",this::systemFiles,ink),dp(44),dp(44));
      else if (!inTrash()) toolbar.addView(icon("system","System picker",this::systemFiles,ink),dp(44),dp(44));
      FrameLayout tasks = new FrameLayout(owner);
      View taskButton = icon("tasks", "TASKS", home::showTasks, ink);
      taskButton.setTag("open_tasks");
      tasks.addView(taskButton, MATCH, MATCH);
      taskCount = label("", 10, getColor(R.color.on_primary_container));
      taskCount.setBackground(UiStyle.shape(taskCount, getColor(R.color.primary_container), 12));
      taskCount.setPadding(dp(4), 0, dp(4), 0);
      taskCount.setMinWidth(dp(17));
      tasks.addView(taskCount, new FrameLayout.LayoutParams(WRAP, dp(17), Gravity.END | Gravity.TOP));
      toolbar.addView(tasks, dp(46), dp(44));
      updateTasks();
    }
    View more = icon("more", "More", () -> menu(toolbar.getChildAt(toolbar.getChildCount()-1)), ink);
    toolbar.addView(more, dp(44), dp(44));
  }

  private void render() {
    if (viewer != null || owner.isFinishing()) return;
    updateToolbar();
    boolean nested = album != null || !path.isEmpty();
    up.setVisibility(nested ? View.VISIBLE : View.GONE);
    caption.setPadding(nested ? 0 : dp(14), 0, 0, 0);
    int images = files.size();
    if (tab == FOLDERS) for (Item item : files) if (item.directory) --images;
    String title = location.isEmpty() ? t(tab == SYSTEM ? (external ? "Selected files" : "System picker") : TABS[tab]) : location;
    if (inCollection()) title = t("Collection");
    if (inTrash()) title = t("Trash");
    if (SCREENSHOTS.equals(album)) title = t("Screenshots");
    String count = images == 0 ? "" : "  ·  " + images;
    if (pageTitle != null) {
      pageTitle.setText(title);
      pageCount.setText(images == 0 ? "" : Integer.toString(images));
    }
    boolean limited = tab < FOLDERS && partialPhotos();
    caption.setText(home == null ? title + count : t("Limited photo access"));
    showPath(count);
    action.setVisibility((home == null && tab == FOLDERS && path.isEmpty()) || limited ? View.VISIBLE : View.GONE);
    action.setText(tab == FOLDERS ? "＋ " + t("Folder") : t("Manage access"));
    action.setMaxWidth(dp(185));
    updateSecondary();
    while (content.getChildCount() > 1) content.removeViewAt(1);
    int inset = dp(albums() ? 16 : inCollection() ? 12 : 5);
    grid.setPadding(inset, headerHeight(), inset, bottomSpace());
    if (grid.getWidth() != 0) layoutGrid(grid.getWidth());
    if (itemCount() == 0 && !pinnedAlbums()) {
      LinearLayout message = new LinearLayout(this);
      message.setOrientation(LinearLayout.VERTICAL);
      message.setGravity(Gravity.CENTER);
      message.setPadding(dp(22), 0, dp(22), 0);
      boolean denied = tab < FOLDERS && !canReadPhotos();
      boolean emptyRoots = tab == FOLDERS && path.isEmpty() && filter.isEmpty();
      boolean emptyCollection = inCollection() && !searching;
      String prompt = loading ? t("Loading…") : error != null ? error : denied ?
          t("Choose which photos HDR Bridge can browse, or use the system picker.") :
          emptyCollection ? t("Add files here or choose Add to collection from More.") :
          emptyRoots ? t("Choose a folder to browse all supported formats, including JXR and EXR.") : t("No images");
      TextView info = label(prompt, 15, getColor(R.color.muted_text));
      info.setSingleLine(false);
      info.setPadding(0, 0, 0, dp(15));
      message.addView(info, MATCH, WRAP);
      if (!loading && (denied || emptyRoots || emptyCollection || error != null)) {
        TextView b = primary(t(denied ? "Choose photos" : emptyRoots ? "Add folder" : emptyCollection ? "Add files" : "Refresh"),
            () -> { if (denied) requestPhotos(); else if (emptyRoots) newFolder(); else if (emptyCollection) systemFiles(); else load(true); });
        b.setAutoSizeTextTypeWithDefaults(TextView.AUTO_SIZE_TEXT_TYPE_NONE);
        b.setTextSize(14);
        b.setPadding(dp(22), 0, dp(22), 0);
        message.addView(b, WRAP, dp(44));
      }
      content.addView(message, MATCH, MATCH);
    }
    buttons();
  }
  private void showPath(String count) {
    boolean folder = tab == FOLDERS && !path.isEmpty();
    caption.setVisibility(folder ? View.GONE : View.VISIBLE);
    pathStrip.setVisibility(folder ? View.VISIBLE : View.GONE);
    if (!folder) return;
    LinearLayout trail = row();
    for (int i = 0; i < path.size(); ++i) {
      if (i != 0) trail.addView(label("/", 14, getColor(R.color.muted_text)), dp(10), MATCH);
      int depth = i + 1;
      String name = folderNames.getOrDefault(path.get(i), t("Loading…"));
      boolean current = depth == path.size();
      TextView part = label(name + (current ? count : ""), 14,
          getColor(current ? R.color.button_text : R.color.primary));
      part.setPadding(dp(5), 0, dp(5), 0);
      if (!current) {
        part.setBackground(UiStyle.ripple(part, Color.TRANSPARENT, getColor(R.color.primary), 10));
        part.setOnClickListener(v -> {
          rememberScroll();
          path.subList(depth, path.size()).clear();
          load(false);
        });
      }
      trail.addView(part, WRAP, MATCH);
    }
    pathStrip.removeAllViews();
    pathStrip.addView(trail, WRAP, MATCH);
    trail.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
      if (v.getParent() == pathStrip) pathStrip.scrollTo(Math.max(0, r-l-pathStrip.getWidth()), 0);
    });
  }

  void updateTasks() {
    if (taskCount == null || home == null) return;
    int count = home.model.tasks.size();
    taskCount.setVisibility(count == 0 ? View.GONE : View.VISIBLE);
    taskCount.setText(count < 100 ? String.valueOf(count) : "99+");
  }

  private void loadDisplayPreferences() {
    showDates = getSharedPreferences(UiStrings.PREFERENCES, MODE_PRIVATE).getBoolean(SHOW_DATES, true);
    Locale locale = Locale.forLanguageTag(UiStrings.language(owner));
    dates = new java.text.SimpleDateFormat(
        android.text.format.DateFormat.getBestDateTimePattern(locale, "yMMMd"), locale);
  }

  void settingsChanged(boolean languageChanged) {
    thumbnails.setDisk(PickerCache.limit(owner) > 0);
    if (!languageChanged) return;
    loadDisplayPreferences();
    if (viewer == null) {
      rememberScroll();
      if (home != null) {
        toolbarTab = -1;
        buildDock((FrameLayout)content.getParent());
        up.setContentDescription(t("Back"));
        selectionBar.getChildAt(0).setContentDescription(t("Clear selection"));
        searchBar.getChildAt(0).setContentDescription(t("Back"));
        searchBar.getChildAt(2).setContentDescription(t("Clear"));
        query.setHint(t("Search"));
      }
      render();
    }
  }

  void filesChanged(Set<Uri> removed, Set<Uri> done, Map<String,MediaCollection.Ref> changes) {
    if (!changes.isEmpty()) {
      collection.changed(changes);
      collection.save(prefs);
    }
    chosen.keySet().removeAll(done);
    documents.removeAll(removed);
    if (external && documents.isEmpty()) { owner.finish(); return; }
    ranks.clear();
    if (viewer == null) {
      updateTiles(false);
      buttons();
    }
    refresh(false);
  }

  private void clearSelection() {
    chosen.clear();
    selectionChanged(false);
  }

  private void updateSecondary() {
    if (home == null) return;
    boolean needed = !path.isEmpty() || (tab < FOLDERS && album == null && partialPhotos());
    int visibility = needed && !selecting() && !searching ? View.VISIBLE : View.GONE;
    if (secondary.getVisibility() == visibility) return;
    secondary.setVisibility(visibility);
    applyInsets();
  }

  private void buttons() {
    if (home != null) {
      boolean active = selecting();
      selectionBar.setVisibility(active ? View.VISIBLE : View.GONE);
      toolbar.setVisibility(active || searching ? View.INVISIBLE : View.VISIBLE);
      searchBar.setVisibility(searching && !active ? View.VISIBLE : View.GONE);
      dock.update(activeTab(),active,inTrash(),searching || external);
      updateSecondary();
      syncShade();
      if (!active) return;
      selectionCount.setText(home.tf("Selected %s",chosen.size()));
      selectAll.setText(t(allSelected(0,files.size()) ? "Clear selection" : "Select all"));
      return;
    }
    String suffix = chosen.isEmpty() ? "" : " (" + chosen.size() + ")";
    selectedPreview.setText(t("Preview") + suffix);
    confirm.setText(t("Add") + suffix);
    for (TextView b : new TextView[]{confirm, selectedPreview}) {
      b.setEnabled(!chosen.isEmpty());
      b.setAlpha(chosen.isEmpty() ? .45f : 1f);
    }
  }

  PopupMenu popup(View anchor, int gravity) {
    return new PopupMenu(new ContextThemeWrapper(owner, R.style.GalleryMenu), anchor, gravity);
  }

  private void menu(View anchor) {
    popup = popup(anchor, Gravity.END);
    Menu m = popup.getMenu();
    if (inCollection()) {
      for (int i=0; i<MediaCollection.SORT.length; ++i)
        m.add(1,20+i,i,t(MediaCollection.SORT[i]));
      m.setGroupCheckable(1,true,true);
      m.findItem(20+collectionOrder).setChecked(true);
      if (collection.size() > 0) m.add(0,4,8,t("Clear collection"));
    } else if (tab != SYSTEM) {
      for (int i = 0; i < SORT.length; i++) m.add(1, 10+i, i, t(SORT[i]));
      m.setGroupCheckable(1, true, true);
      m.findItem(recent ? 11 : 10).setChecked(true);
    }
    if (dateGrid()) m.add(4, 7, 5, t("Show dates"))
        .setCheckable(true).setChecked(showDates);
    if (Build.VERSION.SDK_INT >= 28) m.setGroupDividerEnabled(true);
    if (home != null && !external) m.add(3, 8, 11, t("Settings"));
    m.add(2, 2, 6, t("Refresh"));
    if (!chosen.isEmpty()) m.add(0, 3, 7, t("Clear selection"));
    if (tab == FOLDERS && !path.isEmpty()) m.add(0, 9, 8, t("Add folder"));
    if (tab == FOLDERS && path.size() == 1) m.add(0, 5, 9, t("Remove from folders"));
    if (tab < FOLDERS && !canReadPhotos()) m.add(0, 6, 10, t("App settings"));
    popup.setOnMenuItemClickListener(entry -> {
      int id = entry.getItemId();
      rememberScroll();
      if (id >= 20) {
        collectionOrder = id-20;
        prefs.edit().putInt(MediaCollection.ORDER,collectionOrder).apply();
        if (sourcePage != null) {
          positions.remove(pageKey());
          displayedPage = null;
          show(sourcePage);
          grid.toTop(false);
        }
      } else if (id >= 10) {
        if (recent == (id == 11)) return true;
        recent = id == 11;
        prefs.edit().putBoolean(SORT_RECENT,recent).apply();
        media = null;
        positions.clear();
        pages.evictAll();
        load(false);
      } else if (id == 2) {
        refresh(true);
      } else if (id == 3) {
        clearSelection();
      } else if (id == 4) clearCollection();
      else if (id == 5) {
        removeFolder(path.get(0));
      } else if (id == 6) {
        refreshAccess = true;
        startActivity(new Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
            Uri.fromParts("package", getPackageName(), null)));
      } else if (id == 7) {
        showDates = !showDates;
        getSharedPreferences(UiStrings.PREFERENCES, MODE_PRIVATE).edit().putBoolean(SHOW_DATES,showDates).apply();
        if (grid.getWidth() > 0) layoutGrid(grid.getWidth());
      } else if (id == 8 && home != null) {
        home.showSettings(anchor);
      } else if (id == 9) newFolder();
      return true;
    });
    popup.show();
  }

  private boolean folderMenu(View tile, Item item) {
    if (tab != FOLDERS || !path.isEmpty() || item == null || !item.directory) return false;
    popup = popup(tile, Gravity.START);
    popup.getMenu().add(t("Remove from folders")).setOnMenuItemClickListener(entry -> {
      removeFolder(item.uri);
      return true;
    });
    popup.show();
    return true;
  }

  private void removeFolder(Uri folder) {
    rememberScroll();
    Set<String> saved = roots();
    saved.removeIf(s -> PickerFiles.root(Uri.parse(s)).equals(folder));
    prefs.edit().putStringSet(PickerFiles.TREE, saved).apply();
    // A queued conversion or the output directory may still use the same tree grant.
    pages.remove(FOLDERS + ":");
    path.clear();
    rememberedFolder.clear();
    load(false);
  }

  private boolean folderShortcut() {
    return home != null && tab == FOLDERS && path.isEmpty() && (!files.isEmpty() || collectionShortcut()) && filter.isEmpty();
  }
  private int itemCount() { return albums() ? groups.size() : files.size() + (folderShortcut() ? 1 : 0); }
  private Item itemAt(int i) {
    if (albums()) return groups.get(i).cover;
    if (folderShortcut()) --i;
    return i < 0 ? null : files.get(i);
  }
  private String anchor(int i) {
    Item f = itemAt(i);
    return f == null ? "" : albums() ? f.bucket : f.uri.toString();
  }
  boolean zoomable() { return !albums() && !(tab == FOLDERS && path.isEmpty()); }

  private boolean dateGrid() { return tab == PHOTOS || album != null; }
  private String date(int file) {
    long ms = files.get(file).time(recent);
    return ms <= 0 ? t("Unknown date") : dates.format(new Date(ms));
  }
  String scrollLabel(int file) {
    return dateGrid() && file < files.size() ? date(file) : null;
  }

  void measureGrid(GalleryGrid view, int width) {
    if (view != grid || viewer != null) return;
    if (grid.model != null) rememberScroll();
    layoutGrid(width);
  }

  private int collectionCaption() {
    return Math.max(dp(24), (int)Math.ceil(android.util.TypedValue.applyDimension(
        android.util.TypedValue.COMPLEX_UNIT_SP,16,getResources().getDisplayMetrics())) + dp(6));
  }

  private GalleryRows rows(int measuredWidth) {
    int columns = (albums() ? 2 : zoomable() ? gridColumns : 3) * (wide() ? 2 : 1);
    int width = measuredWidth - grid.getPaddingLeft() - grid.getPaddingRight();
    int captionHeight = albums() ? dp(44) : inCollection() ? collectionCaption() : 0;
    return new GalleryRows(itemCount(), columns, width, dp(albums() || inCollection() ? 10 : 4), captionHeight,
        dp(wide() ? 34 : 40),
        dateGrid() && showDates ? i -> files.get(i).time(recent) : null,
        (pinnedAlbums() || collectionShortcut()) ? shortcutHeight() : 0, inCollection() ? 8f/9f : 1f);
  }

  private void layoutGrid(int width) {
    GalleryRows next = rows(width);
    Position saved = searching ? null : positions.get(pageKey());
    int y = 0;
    if (saved != null && saved.anchor != null && !next.rows.isEmpty()) {
      int row = next.atFile(saved.index);
      y = Math.max(0, next.rows.get(row).top() - Math.max(1 - next.rowHeight, saved.y));
    }
    grid.display(next, adapter, y);
  }

  GalleryRows.Pinch beginZoom(float x, float y, float span) {
    if (!zoomable() || grid.model == null || grid.model.rows.isEmpty()) return null;
    return new GalleryRows.Pinch(grid.model, grid.offset(), x - grid.getPaddingLeft(),
        y - grid.getPaddingTop(), gridColumns, span);
  }

  void zoom(GalleryRows.Pinch pinch, float span) {
    int next = pinch.columns(gridColumns, span);
    if (gridColumns == next || !zoomable() || grid.model.rows.isEmpty()) return;
    gridColumns = next;
    prefs.edit().putInt(GRID_COLUMNS, next).remove("dense").apply();
    GalleryRows after = rows(grid.getWidth());
    grid.reflow(after, adapter, pinch.offset(after));
  }

  private void rememberScroll() {
    if (!searching && viewer == null && grid != null && grid.getChildCount() > 0 && pageKey().equals(displayedPage)) {
      int y = grid.offset();
      if (grid.model == null || grid.model.rows.isEmpty()) return;
      int first = grid.model.atPixel(y);
      if (grid.model.rows.get(first).shortcuts()) {
        positions.put(displayedPage,new Position(0,0,null));
        return;
      }
      if (grid.model.rows.get(first).heading()) ++first;
      GalleryRows.Row row = grid.model.rows.get(first);
      top = row.first();
      offset = row.top() - y;
      positions.put(displayedPage, new Position(top, offset, y == 0 ? null : anchor(top)));
    }
  }
  private void open(Tile tile) {
    ui.removeCallbacks(singleTab);
    tappedTab = -1;
    Item f = tile.item;
    if (f == null) return;
    rememberScroll();
    if (albums()) {
      openAlbum(f.bucket,tile);
    } else if (f.directory) {
      if (selecting()) return;
      closeSearch(false);
      folderNames.put(f.uri, f.name);
      path.add(f.uri);
      load(false);
    } else if (selecting()) {
      toggle(f);
    } else {
      List<Item> images = new ArrayList<>();
      for (Item file : files) if (!file.directory) images.add(file);
      showViewer(images, images.indexOf(f), false);
    }
  }
  private void showViewer(List<Item> images, int index, boolean selection) {
    hideKeyboard();
    viewingSelection = selection;
    if (index < 0 || index >= images.size()) return;
    rememberScroll();
    grid.stopTracking();
    endAlbumZoom();
    viewer = new PickerViewer(this, images, index);
    viewer.insets(safe);
    root.addView(viewer, MATCH, MATCH);
    bars(true);
    if (restoreViewer != null) browser.setVisibility(View.INVISIBLE);
    else viewer.enter(origin(), () -> browser.setVisibility(View.INVISIBLE));
  }

  void bars(boolean visible) {
    Window window = owner.getWindow();
    boolean viewing = viewer != null;
    window.setStatusBarColor(viewing ? Color.TRANSPARENT : statusColor);
    window.setNavigationBarColor(viewing ? Color.TRANSPARENT : navigationColor);
    if (Build.VERSION.SDK_INT >= 30) {
      WindowInsetsController controller = window.getInsetsController();
      if (controller == null) return;
      int mask = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS |
          WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
      boolean light = (getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
          == Configuration.UI_MODE_NIGHT_NO;
      controller.setSystemBarsAppearance(!viewing && light ? mask : 0,mask);
      controller.setSystemBarsBehavior(viewing ? WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
          : WindowInsetsController.BEHAVIOR_DEFAULT);
      if (visible) controller.show(WindowInsets.Type.systemBars());
      else controller.hide(WindowInsets.Type.systemBars());
    } else {
      int flags = systemFlags;
      if (viewing) flags &= ~(View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
      if (!visible) flags |= View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN
          | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION;
      window.getDecorView().setSystemUiVisibility(flags);
    }
  }

  private PickerViewer.Origin origin() {
    if (albums()) return null;
    for (int i = 0; i < grid.getChildCount(); ++i) {
      if (!(grid.getChildAt(i) instanceof LinearLayout row)) continue;
      for (int j = 0; j < row.getChildCount(); ++j) {
        Tile tile = (Tile)row.getChildAt(j);
        if (tile.item == null || !tile.item.uri.equals(viewer.uri())) continue;
        int visibleTop = Math.max(selecting() || searching ? safe.top + toolbar.getLayoutParams().height : 0,
            headerHeight() + Math.round(header.getTranslationY()));
        return PickerViewer.Origin.from(tile.photo, root, visibleTop);
      }
    }
    return null;
  }

  void closeViewer() {
    if (viewer == null || viewer.leaving()) return;
    if (singleExternal) { owner.finish(); return; }
    if (rebuildBrowser || dataChanged || grid.model == null || !viewer.isShown()) {
      removeViewer();
      return;
    }
    browser.setVisibility(View.VISIBLE);
    updateTiles(true);
    buttons();
    viewer.exit(origin(), this::removeViewer);
  }

  private void removeViewer() {
    root.removeView(viewer);
    viewer = null;
    bars(true);
    if (rebuildBrowser) build();
    browser.setVisibility(View.VISIBLE);
    if (rebuildBrowser || dataChanged || grid.model == null) render();
    else buttons();
    rebuildBrowser = dataChanged = false;
    thumbnails.schedule();
  }
  void back() {
    if (viewer != null) { closeViewer(); return; }
    if (selecting()) { clearSelection(); return; }
    if (searching) { closeSearch(true); return; }
    navigateUp();
  }

  private void navigateUp() {
    ui.removeCallbacks(singleTab);
    tappedTab = -1;
    rememberScroll();
    if (external) { owner.finish(); return; }
    if (tab == SYSTEM) { positions.remove(pageKey()); chooseTab(systemParent); return; }
    if (!path.isEmpty()) { path.remove(path.size()-1); load(false); return; }
    if (album != null) { chooseTab(ALBUMS); return; }
    leavePicker();
  }
  private void leavePicker() {
    if (chosen.isEmpty()) {
      if (home != null && !external && owner.isTaskRoot() && owner.moveTaskToBack(false)) return;
      owner.finish();
      return;
    }
    if (home != null) { clearSelection(); return; }
    new AlertDialog.Builder(owner).setMessage(t("Discard this selection?"))
        .setNegativeButton(t("Cancel"), null).setPositiveButton(t("Discard"), (d, w) -> owner.finish()).show();
  }
  private void updateTiles(boolean request) {
    for (int i = 0; i < grid.getChildCount(); ++i) {
      if (grid.getChildAt(i) instanceof DayHeading day && day.end <= files.size()) day.update();
      if (!(grid.getChildAt(i) instanceof LinearLayout row)) continue;
      for (int j = 0; j < row.getChildCount(); ++j) {
        Tile cell = (Tile)row.getChildAt(j);
        if (cell.getVisibility() != View.VISIBLE || cell.item == null) continue;
        cell.updateCheck();
        if (request) cell.requestPhoto();
      }
    }
  }

  private final class DayHeading extends FrameLayout {
    final TextView title = label("",14,getColor(R.color.button_text));
    final Check check = new Check(Gallery.this);
    int start, end;
    DayHeading() {
      super(Gallery.this);
      title.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
      title.setPadding(dp(7),0,dp(6),0);
      title.setTypeface(Typeface.create("sans-serif-medium",Typeface.NORMAL));
      if (Build.VERSION.SDK_INT >= 28) title.setAccessibilityHeading(true);
      addView(title,MATCH,MATCH);
      check.setContentDescription(t("Select all"));
      check.setOnClickListener(v -> selectRange(start,end));
      addView(check,new LayoutParams(dp(44),MATCH,Gravity.END));
    }
    void bind(int first,int last) {
      start = first;
      end = last;
      setTag(first);
      title.setText(date(first));
      setLayoutParams(new AbsListView.LayoutParams(MATCH,grid.model.headingHeight));
      update();
    }
    void update() {
      check.setVisibility(chosen.isEmpty() ? GONE : VISIBLE);
      if (chosen.isEmpty()) return;
      boolean all = allSelected(start,end);
      check.number(all ? -1 : 0);
      check.setContentDescription(t(all ? "Clear selection" : "Select all") + " · " + title.getText());
    }
  }

  private void openAlbum(String key, View tile) {
    if (selecting()) return;
    rememberScroll();
    closeSearch(false);
    Rect rect = new Rect();
    tile.getDrawingRect(rect);
    content.offsetDescendantRectToMyCoords(tile,rect);
    albumX = rect.exactCenterX()/Math.max(1,content.getWidth());
    albumY = Math.max(0,Math.min(1,rect.exactCenterY()/Math.max(1,content.getHeight())));
    album = key;
    for (Group group : groups) {
      if (!group.cover.bucket.equals(key)) continue;
      pages.put(pageKey(),new Page(group.members,Collections.emptyList(),group.cover.album));
      break;
    }
    endAlbumZoom();
    load(false);
    zoomAlbum(true);
  }

  private View shortcuts() {
    FrameLayout slot = new FrameLayout(this);
    slot.setLayoutParams(new AbsListView.LayoutParams(MATCH,shortcutHeight()));
    LinearLayout line = row();
    slot.addView(line,MATCH,shortcutHeight()-dp(12));
    if (collectionShortcut()) {
      Page loaded = pages.get(SYSTEM + ":");
      int count = loaded == null ? collection.size() : loaded.items.size();
      line.addView(shortcut("collection",null,Integer.toString(count)),weight(MATCH));
      return slot;
    }
    Item cover = null;
    int count = 0;
    for (Item item : files) if (item.screenshot()) {
      if (cover == null) cover = item;
      count++;
    }
    line.addView(shortcut(SCREENSHOTS,cover,Integer.toString(count)),weight(MATCH));
    if (Build.VERSION.SDK_INT >= 30) {
      line.addView(new View(this),dp(10),1);
      Bin bin = sourcePage == null ? null : sourcePage.bin;
      line.addView(shortcut(TRASH,bin == null ? null : bin.cover,
          bin == null || bin.count < 0 ? "—" : Integer.toString(bin.count)),weight(MATCH));
    }
    return slot;
  }

  private int shortcutHeight() { return dp(78); }
  private View shortcut(String key, Item cover, String count) {
    boolean bin = TRASH.equals(key);
    boolean collected = "collection".equals(key);
    String text = t(collected ? "Collection" : bin ? "Trash" : "Screenshots");
    LinearLayout card = row();
    card.setBackground(UiStyle.ripple(card,getColor(R.color.card_surface),getColor(R.color.button_text),16));
    card.setPadding(dp(6),dp(6),dp(6),dp(6));
    card.setOnClickListener(v -> {
      if (collected) chooseTab(SYSTEM);
      else openAlbum(key,v);
    });
    card.setContentDescription(text);
    if (cover != null) {
      ImageView photo = new ImageView(this);
      photo.setBackground(UiStyle.shape(photo,getColor(R.color.app_background),11));
      photo.setClipToOutline(true);
      photo.setScaleType(ImageView.ScaleType.CENTER_CROP);
      card.addView(photo,dp(54),dp(54));
      thumbnails.bindTile(photo,cover,dp(54),() -> photo.setImageResource(android.R.drawable.ic_menu_gallery));
    } else {
      View icon = icon(collected ? "collection" : bin ? "trash" : "screenshots",collected ? "Collection" : bin ? "Trash" : "Screenshots",
          () -> {},getColor(R.color.primary));
      icon.setClickable(false);
      icon.setFocusable(false);
      icon.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
      icon.setBackground(UiStyle.shape(icon,getColor(R.color.app_background),11));
      card.addView(icon,dp(54),dp(54));
    }
    LinearLayout labels = new LinearLayout(this);
    labels.setOrientation(LinearLayout.VERTICAL);
    labels.setPadding(dp(9),0,0,0);
    TextView name = label(text,14,getColor(R.color.button_text));
    name.setGravity(Gravity.CENTER_VERTICAL|Gravity.START);
    name.setAutoSizeTextTypeUniformWithConfiguration(10,14,1,android.util.TypedValue.COMPLEX_UNIT_SP);
    labels.addView(name,MATCH,dp(23));
    TextView value = label(count,12,getColor(R.color.muted_text));
    value.setGravity(Gravity.CENTER_VERTICAL|Gravity.START);
    labels.addView(value,MATCH,dp(19));
    card.addView(labels,weight(WRAP));
    return card;
  }

  private final class Adapter extends BaseAdapter {
    @Override public int getCount() { return grid.model.rows.size(); }
    @Override public GalleryRows.Row getItem(int i) { return grid.model.rows.get(i); }
    @Override public long getItemId(int i) { return i; }
    @Override public int getViewTypeCount() { return 3; }
    @Override public int getItemViewType(int i) { return getItem(i).shortcuts() ? 2 : getItem(i).heading() ? 1 : 0; }
    @Override public boolean areAllItemsEnabled() { return false; }
    @Override public boolean isEnabled(int position) { return false; }
    @Override public View getView(int index, View reuse, ViewGroup parent) {
      GalleryRows.Row entries = getItem(index);
      GalleryRows model = grid.model;
      if (entries.shortcuts()) return shortcuts();
      if (entries.heading()) {
        DayHeading day = reuse instanceof DayHeading old ? old : new DayHeading();
        day.bind(entries.first(),model.dayEnd(index));
        return day;
      }
      LinearLayout line;
      if (reuse instanceof LinearLayout existing) line = existing;
      else {
        line = row();
        line.setClipChildren(false);
        line.setClipToPadding(false);
        line.setPadding(0, 0, 0, model.gap);
        line.setLayoutParams(new AbsListView.LayoutParams(MATCH, model.rowHeight));
      }
      for (int col = 0; col < Math.max(entries.count(), line.getChildCount()); ++col) {
        Tile cell = (Tile)line.getChildAt(col);
        if (cell == null) {
          cell = new Tile();
          LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(model.side, model.rowHeight - model.gap);
          if (col != 0) lp.leftMargin = model.gap;
          line.addView(cell, lp);
        }
        if (col >= entries.count()) {
          cell.setVisibility(View.GONE);
          thumbnails.unbind(cell.photo);
          cell.item = null;
        } else {
          cell.setVisibility(View.VISIBLE);
          int i = entries.first() + col;
          cell.bind(itemAt(i), albums() ? groups.get(i).count : 0);
        }
      }
      return line;
    }
  }

  private final class Tile extends FrameLayout {
    final ImageView photo;
    final TextView title, warning, amount;
    final Check check;
    final boolean named = inCollection();
    Item item;
    Tile() {
      super(Gallery.this);
      setBackground(UiStyle.shape(this, getColor(named ? R.color.list_surface : R.color.card_surface), albums() ? 22 : 8));
      setClipToOutline(!named);
      photo = new ImageView(getContext());
      photo.setScaleType(ImageView.ScaleType.CENTER_CROP);
      if (albums()) {
        int gap = dp(11);
        LayoutParams image = new LayoutParams(MATCH, MATCH);
        image.setMargins(gap, gap, gap, gap+dp(44));
        photo.setBackground(UiStyle.shape(photo, getColor(R.color.app_background), 15));
        photo.setClipToOutline(true);
        addView(photo, image);
      } else if (named) {
        LayoutParams image = new LayoutParams(MATCH,MATCH);
        image.bottomMargin = collectionCaption();
        photo.setBackground(UiStyle.shape(photo,getColor(R.color.card_surface),6));
        photo.setDuplicateParentStateEnabled(true);
        photo.setClipToOutline(true);
        addView(photo,image);
      } else addView(photo, MATCH, MATCH);
      warning = label("", 12, getColor(R.color.muted_text));
      warning.setSingleLine(false);
      warning.setMaxLines(3);
      warning.setPadding(dp(4), 0, dp(4), 0);
      addView(warning, MATCH, MATCH);
      if (albums()) {
        title = label("", 14, getColor(R.color.button_text));
        title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        title.setPadding(dp(10), 0, dp(10), 0);
        title.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        LayoutParams name = new LayoutParams(MATCH, dp(22), Gravity.BOTTOM);
        name.bottomMargin = dp(28);
        addView(title, name);
        amount = label("", 12, getColor(R.color.muted_text));
        LayoutParams count = new LayoutParams(MATCH, dp(19), Gravity.BOTTOM);
        count.bottomMargin = dp(8);
        addView(amount, count);
      } else if (named) {
        amount = null;
        title = label("",12,getColor(R.color.button_text));
        title.setIncludeFontPadding(false);
        title.setPadding(0,dp(3),0,0);
        title.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
        addView(title,new LayoutParams(MATCH,collectionCaption(),Gravity.BOTTOM));
        ((LayoutParams)warning.getLayoutParams()).bottomMargin = collectionCaption();
      } else {
        amount = null;
        title = label("", 11, Color.WHITE);
        title.setGravity(Gravity.BOTTOM | Gravity.START);
        title.setPadding(dp(7), 0, dp(5), dp(5));
        title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        title.setShadowLayer(dp(2), 0, 1, Color.BLACK);
        title.setBackground(new android.graphics.drawable.GradientDrawable(
            android.graphics.drawable.GradientDrawable.Orientation.TOP_BOTTOM,
            new int[]{0, 0x93000000}));
        addView(title, new LayoutParams(MATCH, dp(38), Gravity.BOTTOM));
      }
      setOnClickListener(v -> {
        if (item != null) open(this);
        else if (folderShortcut() && !selecting()) newFolder();
      });
      setOnLongClickListener(v -> {
        if (item == null) return false;
        if (item.directory) return folderMenu(v, item);
        if (home == null || amount != null) return false;
        toggle(item);
        return true;
      });
      check = new Check(Gallery.this);
      if (home == null) {
        check.setOnClickListener(v -> toggle(item));
      } else {
        check.setFocusable(false);
        check.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
      }
      addView(check, new LayoutParams(dp(44), dp(44), Gravity.TOP | Gravity.END));
    }
    void bind(Item file, int count) {
      item = file;
      boolean folder = file == null || file.directory;
      String name = file == null ? t("Add folder") : count > 0 ? file.album : file.name;
      setTag(file == null ? null : file.uri);
      warning.setText("");
      title.setVisibility(folder ? GONE : VISIBLE);
      if (folder) {
        thumbnails.unbind(photo);
        photo.setImageResource(file == null ? R.drawable.picker_add_folder : R.drawable.picker_folder);
        photo.setScaleType(ImageView.ScaleType.CENTER);
        photo.setTranslationY(-dp(17));
        warning.setGravity(Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        warning.setMaxLines(2);
        warning.setPadding(dp(4), 0, dp(4), dp(9));
        warning.setText(name);
      } else {
        photo.setTranslationY(0);
        photo.setScaleType(named ? ImageView.ScaleType.FIT_CENTER : ImageView.ScaleType.CENTER_CROP);
        warning.setGravity(Gravity.CENTER);
        warning.setPadding(dp(6), 0, dp(6), 0);
        title.setText(named ? file.name : count > 0 ? file.album : file.label());
        if (amount != null) amount.setText(Integer.toString(count));
        requestPhoto();
      }
      setContentDescription(name);
      setLongClickable(file != null && (folder ? tab == FOLDERS && path.isEmpty() : count == 0 && home != null));
      updateCheck();
    }
    void requestPhoto() {
      if (item == null || item.directory) return;
      int width = grid.model.side - (amount == null ? 0 : 2 * dp(11));
      if (width <= 0) return;
      thumbnails.bindTile(photo, item, width, () -> warning.setText(named ? t("Preview unavailable") : item.name));
    }
    @Override protected void onAttachedToWindow() {
      super.onAttachedToWindow();
      requestPhoto();
    }
    void updateCheck() {
      boolean visible = amount == null && item != null && !item.directory && (home == null || selecting());
      check.setVisibility(visible ? VISIBLE : GONE);
      check.number(visible ? rank(item) : 0);
      if (home != null) setSelected(check.value > 0);
      View target = named ? photo : this;
      int radius = named ? 6 : amount == null ? 8 : 22;
      target.setForeground(check.value > 0 ? outline(radius) :
          UiStyle.ripple(this, Color.TRANSPARENT, Color.WHITE, radius));
    }
    private android.graphics.drawable.Drawable outline(int radius) {
      android.graphics.drawable.GradientDrawable shape = UiStyle.shape(this, 0x201a588f, radius);
      shape.setStroke(dp(2), getColor(R.color.primary));
      return shape;
    }
  }

  static final class Check extends View {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    int value;
    Check(Gallery host) {
      super(host);
      setFocusable(true);
      setContentDescription(host.t("Select"));
      paint.setTextAlign(Paint.Align.CENTER);
      paint.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
    }
    void number(int n) {
      value = n;
      setSelected(n != 0);
      invalidate();
    }
    @Override protected void onDraw(Canvas c) {
      float d = getResources().getDisplayMetrics().density;
      float x = getWidth()*.5f, y = getHeight()*.5f;
      paint.setStyle(Paint.Style.FILL);
      paint.setColor(value != 0 ? 0xffa2cbfa : 0x65000000);
      c.drawCircle(x,y,d*10.8f,paint);
      if (value == -1 || value > 9999) {
        paint.setColor(0xff102f48);
        paint.setStrokeWidth(d*1.8f);
        paint.setStrokeCap(Paint.Cap.ROUND);
        c.drawLine(x-4*d,y,x-d,y+3*d,paint);
        c.drawLine(x-d,y+3*d,x+4*d,y-3*d,paint);
      } else if (value > 0) {
        paint.setColor(0xff102f48);
        paint.setTextSize(d * (value > 999 ? 8 : value > 99 ? 10 : 13));
        c.drawText(Integer.toString(value), x, y - (paint.ascent()+paint.descent())*.5f, paint);
      } else {
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(1.5f*d);
        paint.setColor(Color.WHITE);
        c.drawCircle(x,y,d*10,paint);
      }
    }
  }
}
