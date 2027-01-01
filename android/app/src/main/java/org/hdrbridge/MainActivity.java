package org.hdrbridge;

import android.app.*;
import android.content.*;
import android.database.Cursor;
import android.graphics.Color;
import android.net.Uri;
import android.os.*;
import android.provider.OpenableColumns;
import android.view.*;
import android.widget.*;
import java.util.*;

public class MainActivity extends Activity {
  static final int PICK = 1, TREE = 2, NOTIFICATIONS = 3, LOOK_EDIT = 4;
  private static final String[] DIRECT_GAMUT_LABELS = {"Rec.2020", "Display P3"};
  private static final String[] DIRECT_GAMUT_CODES = {"rec2020", "p3"};
  private static final String[] GAIN_MAP_GAMUT_LABELS = {"Display P3", "Rec.2020"};
  private static final String[] GAIN_MAP_GAMUT_CODES = {"p3", "rec2020"};
  int pendingStart = -2;
  AppModel model;
  Gallery gallery;
  GalleryExport exportDialog;
  PhotoDetails photoDetails;
  Dialog tasksDialog;
  private int[] pendingBatch;
  private TextView taskHeading;
  android.content.SharedPreferences prefs;
  Uri folder;
  Options current;
  AppModel.Source activeSource;
  LinearLayout sourceList, taskList;
  TextView details, summary, folderLabel, lookSummaryText, exportSummaryText;
  LinearLayout filesPage, tasksPage, optionsPanel, optionsFooter, outputArea;
  Button filesTab, tasksTab, startButton, resetButton, addToQueueBtn;
  ScrollView filesScroll, tasksScroll;
  boolean tasksSelected;
  final Map<Uri, String> outputNames = new WeakHashMap<>();
  Handler handler = new Handler(Looper.getMainLooper());
  UpdateManager updates;
  TextView versionView;
  String fullVersion = "", shortVersion = "";
  AlertDialog updateDialog;
  boolean resumed;
  String t(String english) { return UiStrings.get(this, english); }
  String tf(String english, Object... args) { return UiStrings.format(this, english, args); }
  void text(TextView view, String english, Object... args) { UiStrings.bind(view, english, args); }
  void setLanguage(String language) {
    if (UiStrings.indexOf(language) < 0) return;
    if (language.equals(UiStrings.language(this))) return;
    getSharedPreferences(UiStrings.PREFERENCES, 0).edit().putString(UiStrings.LANGUAGE, language).apply();
    UiStrings.refresh(this);
    View title = getWindow().getDecorView().findViewWithTag("settings_toggle");
    if (title != null) title.setContentDescription(t("Settings"));
    refresh();
    refreshUpdate();
  }
  SettingsPage settingsDialog;
  void showSettings(View anchor) {
    if (settingsDialog != null && settingsDialog.isShowing()) return;
    settingsDialog = new SettingsPage(this, model.fp32, anchor != null);
    settingsDialog.show();
  }

  @Override protected void attachBaseContext(Context base) {
    super.attachBaseContext(base);
    UiStyle.applyAppearance(this, base);
  }

  @Override public void onTrimMemory(int level) {
    super.onTrimMemory(level);
    if (gallery != null && level >= TRIM_MEMORY_BACKGROUND) gallery.releaseDetail();
  }

  @Override public Object onRetainNonConfigurationInstance() {
    return gallery == null ? null : gallery.actions;
  }

  @Override public void onConfigurationChanged(android.content.res.Configuration config) {
    super.onConfigurationChanged(config);
    if (gallery == null) return;
    gallery.configure();
    boolean land = landscapeLayout();
    if (tasksDialog != null && (tasksPage.getOrientation() == LinearLayout.HORIZONTAL) != land) {
      int y = tasksScroll.getScrollY();
      taskHeading.setTextSize(land ? 18 : 20);
      tasksPage.removeAllViews();
      tasksPage.setOrientation(land ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
      buildTasks(land);
      refresh();
      ScrollView scroll = tasksScroll;
      scroll.post(() -> scroll.scrollTo(0, y));
    }
    if (settingsDialog != null) settingsDialog.configure(land);
    if (exportDialog != null) exportDialog.configure(land);
    if (photoDetails != null) photoDetails.resize();
  }

  @Override protected void onDestroy() {
    if (settingsDialog != null) settingsDialog.dismiss();
    if (tasksDialog != null) tasksDialog.dismiss();
    if (exportDialog != null) exportDialog.dismiss();
    if (photoDetails != null) photoDetails.dismiss();
    if (gallery != null) gallery.destroy();
    super.onDestroy();
  }

  final Runnable automaticUpdateCheck = new Runnable() {
    @Override public void run() {
      if (!resumed) return;
      updates.maybeCheck();
      scheduleAutomaticUpdateCheck();
    }
  };
  void scheduleAutomaticUpdateCheck() {
    handler.removeCallbacks(automaticUpdateCheck);
    if (resumed) handler.postDelayed(automaticUpdateCheck, updates.nextAutomaticCheckDelay());
  }

  @Override
  public void onCreate(Bundle state) {
    // After process death, a launcher restart gets a fresh Photos page. Configuration
    // changes keep the browser, and an external viewer always reopens its own intent.
    if (state != null && getLastNonConfigurationInstance() == null && !(this instanceof OpenImageActivity)
        && state.containsKey("gallery")) state = null;
    super.onCreate(state);
    if (Build.VERSION.SDK_INT >= 27 && (getResources().getConfiguration().uiMode
        & android.content.res.Configuration.UI_MODE_NIGHT_MASK) == android.content.res.Configuration.UI_MODE_NIGHT_NO) {
      View decor = getWindow().getDecorView();
      decor.setSystemUiVisibility(decor.getSystemUiVisibility() | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
    }
    UiStrings.language(this);
    if (state != null) {
      pendingStart = state.getInt("pendingStart", -2);
      tasksSelected = state.getBoolean("tasksSelected", false);
    }
    model = AppModel.get(this);
    updates = UpdateManager.get(this);
    prefs = getSharedPreferences(Options.PREFERENCES, 0);
    int savedFormat = prefs.getInt("format", 0);
    if (!Options.validFormat(savedFormat)) {
      savedFormat = 0;
      prefs.edit().putInt("format", 0).remove("options_7").apply();
    }
    current = Options.load(prefs, savedFormat);
    current.useSuffix = prefs.getBoolean("useSuffixGlobal", current.useSuffix);
    String f = prefs.getString("folder", "");
    if (!f.isEmpty())
      folder = Uri.parse(f);
    fullVersion = BuildConfig.VERSION_NAME;
    shortVersion = fullVersion.split("-", 2)[0];
    gallery = new Gallery(this, state == null ? null : state.getBundle("gallery"));
    if (state != null) {
      pendingBatch = state.getIntArray("pendingBatch");
      if (state.containsKey("exportDialog")) {
        exportDialog = GalleryExport.restore(this, state.getBundle("exportDialog"));
        if (exportDialog != null) exportDialog.show();
      }
    }
    if (tasksSelected || (!gallery.external && getIntent().getBooleanExtra("tasks", false))) showTasks();
    if (state != null && state.containsKey("settingsPage")) {
      showSettings(null);
      settingsDialog.selectPage(state.getInt("settingsPage"));
    }
  }
  @Override protected void onSaveInstanceState(Bundle state) {
    if (settingsDialog != null && settingsDialog.isShowing()) {
      state.putInt("settingsPage", settingsDialog.page);
    }
    if (gallery != null) {
      Bundle selection = new Bundle();
      gallery.save(selection);
      state.putBundle("gallery", selection);
      state.putIntArray("pendingBatch", pendingBatch);
      if (exportDialog != null) state.putBundle("exportDialog", exportDialog.saveDraft());
    }
    state.putInt("pendingStart", pendingStart);
    state.putBoolean("tasksSelected", tasksSelected);
    super.onSaveInstanceState(state);
  }
  @Override public void onRequestPermissionsResult(int request, String[] permissions, int[] grants) {
    super.onRequestPermissionsResult(request, permissions, grants);
    if (gallery != null) gallery.permissionResult(request, permissions, grants);
    if (request != NOTIFICATIONS || pendingStart == -2) return;
    int next = pendingStart;
    pendingStart = -2;
    if (next == -3) {
      List<AppModel.Task> batch = new ArrayList<>();
      if (pendingBatch != null) for (int i : pendingBatch)
        if (i >= 0 && i < model.tasks.size()) batch.add(model.tasks.get(i));
      pendingBatch = null;
      startBatch(batch);
    } else if (next == -1) startQueue(null);
    else synchronized (model) { if (next >= 0 && next < model.tasks.size()) startQueue(model.tasks.get(next)); }
  }
  @Override
  protected void onResume() {
    super.onResume();
    resumed = true;
    if (gallery != null) gallery.resume();
    model.listener = () -> handler.post(this::refresh);
    updates.setListener(() -> handler.post(() -> {
      if (resumed) {
        refreshUpdate();
        maybeOfferUpdate();
        scheduleAutomaticUpdateCheck();
      }
    }));
    if (updates.installPending()) updates.resumeInstall(this);
    handler.removeCallbacks(automaticUpdateCheck);
    automaticUpdateCheck.run();
    refreshUpdate();
    maybeOfferUpdate();
    refresh();
  }
  @Override
  protected void onPause() {
    resumed = false;
    if (gallery != null) gallery.pause();
    handler.removeCallbacks(automaticUpdateCheck);
    updates.setListener(null);
    if (updateDialog != null) { updateDialog.dismiss(); updateDialog = null; }
    model.listener = null;
    super.onPause();
  }
  @Override public void onWindowFocusChanged(boolean hasFocus) {
    super.onWindowFocusChanged(hasFocus);
    if (hasFocus) maybeOfferUpdate();
  }

  void openUpdates() {
    if (updates.state == UpdateManager.State.IDLE || updates.state == UpdateManager.State.UP_TO_DATE)
      updates.check(true);
    showUpdateDialog();
  }
  void maybeOfferUpdate() {
    if (!resumed || isFinishing() || settingsDialog != null || updateDialog != null || updates.state != UpdateManager.State.AVAILABLE)
      return;
    UpdateManifest.Release release = updates.release;
    if (release == null || release.versionCode <= updates.offeredVersionCode) return;
    if (model.running) {
      // Avoid interrupting conversion with an update prompt.
      updates.offeredVersionCode = release.versionCode;
      return;
    }
    if (hasWindowFocus()) showUpdateDialog();
  }
  void showUpdateDialog() {
    updateDialog = new AlertDialog.Builder(this).setTitle(t("App updates"))
        .setMessage("").setPositiveButton(t("Close"), null).setNegativeButton(t("Close"), null).create();
    updateDialog.setOnDismissListener(d -> { if (updateDialog == d) updateDialog = null; });
    updateDialog.show();
    refreshUpdate();
  }
  void bindVersion(TextView version) {
    versionView = version;
    version.setTag("app_version");
    version.setOnClickListener(v -> openUpdates());
    version.setFocusable(true);
    updateVersion();
  }
  private void updateVersion() {
    if (versionView == null) return;
    boolean available = updates.state == UpdateManager.State.AVAILABLE || updates.state == UpdateManager.State.READY;
    versionView.setText(shortVersion + (available ? " •" : ""));
    versionView.setContentDescription(fullVersion + ", " + t(available ? "update available" : "check for updates"));
  }
  void refreshUpdate() {
    if (resumed) updates.launchConfirmation(this);
    UpdateManager.State state = updates.state;
    updateVersion();
    if (updateDialog == null || !updateDialog.isShowing()) return;
    String message = updates.message;
    UpdateManifest.Release release = updates.release;
    if (state == UpdateManager.State.AVAILABLE && release != null) {
      updates.offeredVersionCode = Math.max(updates.offeredVersionCode, release.versionCode);
      message = tf("Version %s is available. Download the update?", release.version);
    }
    if (state == UpdateManager.State.DOWNLOADING) message = tf("Downloading update: %s%%", updates.progress);
    updateDialog.setMessage(t(message.isEmpty() ? "Check for updates" : message));
    Button action = updateDialog.getButton(AlertDialog.BUTTON_POSITIVE);
    Button close = updateDialog.getButton(AlertDialog.BUTTON_NEGATIVE);
    close.setVisibility(View.VISIBLE);
    text(close, state == UpdateManager.State.AVAILABLE ? "Later" : "Close");
    action.setVisibility(View.VISIBLE);
    if (state == UpdateManager.State.AVAILABLE) {
      text(action, "Download");
      action.setOnClickListener(v -> updates.download());
    } else if (state == UpdateManager.State.READY) {
      text(action, "Install");
      action.setOnClickListener(v -> {
        synchronized (model) {
          if (model.running) { updateDialog.setMessage(t("Wait for conversion to finish before installing.")); return; }
          for (AppModel.Source source : model.sources) if (source.inspecting) {
            updateDialog.setMessage(t("Wait for inspection to finish before installing.")); return;
          }
        }
        updates.install(this);
      });
    } else if (state == UpdateManager.State.INSTALLING && updates.canCancelInstall()) {
      text(action, "Cancel installation");
      action.setOnClickListener(v -> updates.cancelInstall());
    } else if (state == UpdateManager.State.ERROR || state == UpdateManager.State.UNAVAILABLE) {
      text(action, "Retry");
      action.setOnClickListener(v -> updates.check(true));
    } else {
      action.setVisibility(View.GONE);
    }
  }
  boolean landscapeLayout() {
    return getResources().getConfiguration().orientation
        == android.content.res.Configuration.ORIENTATION_LANDSCAPE;
  }
  int dp(int n) {
    return Math.round(n * getResources().getDisplayMetrics().density);
  }
  void build() {
    final boolean land = landscapeLayout();
    LinearLayout root = new LinearLayout(this);
    root.setOrientation(LinearLayout.VERTICAL);
    root.setOnApplyWindowInsetsListener((v, i) -> {
      v.setPadding(dp(12) + i.getSystemWindowInsetLeft(), dp(land ? 4 : 6) + i.getSystemWindowInsetTop(),
          dp(12) + i.getSystemWindowInsetRight(), dp(land ? 4 : 6) + i.getSystemWindowInsetBottom());
      return i;
    });
    setContentView(root);
    TextView title = new TextView(this);
    title.setText(R.string.app_name);
    title.setTag("settings_toggle");
    title.setContentDescription(t("Settings"));
    title.setOnClickListener(this::showSettings);
    title.setFocusable(true);
    title.setTextSize(land ? 18 : 20);
    title.setTypeface(android.graphics.Typeface.create("sans-serif-medium", android.graphics.Typeface.NORMAL));
    LinearLayout header = row(root);
    header.setGravity(Gravity.CENTER_VERTICAL);
    LinearLayout identity = new LinearLayout(this);
    identity.setOrientation(LinearLayout.HORIZONTAL);
    identity.setBaselineAligned(true);
    identity.setGravity(Gravity.START | Gravity.BOTTOM);
    identity.addView(title);
    TextView version = new TextView(this);
    version.setTextSize(12);
    version.setTranslationY(-dp(1));
    version.setIncludeFontPadding(false);
    version.setSingleLine(true);
    version.setEllipsize(android.text.TextUtils.TruncateAt.END);
    version.setTextColor(getColor(R.color.muted_text));
    try {
      fullVersion = getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
      shortVersion = fullVersion.split("-", 2)[0];
      bindVersion(version);
    } catch (android.content.pm.PackageManager.NameNotFoundException ignored) {
      version.setVisibility(View.GONE);
    }
    LinearLayout.LayoutParams versionLayout = new LinearLayout.LayoutParams(0, -2, 1);
    versionLayout.setMarginStart(dp(8));
    identity.addView(version, versionLayout);
    header.addView(identity, new LinearLayout.LayoutParams(0, -2, 1));
    Button reset = new Button(this);
    resetButton = reset;
    UiStyle.button(reset, android.R.color.transparent, R.color.primary);
    text(reset, "Reset settings");
    reset.setTextSize(land ? 13 : 14);
    reset.setAllCaps(false);
    reset.setTag("reset_settings");
    reset.setPadding(dp(8), 0, dp(8), 0);
    reset.setMinHeight(0); reset.setMinimumHeight(0);
    header.addView(reset, new LinearLayout.LayoutParams(-2, dp(land ? 30 : 36)));
    reset.setOnClickListener(v -> confirmResetSettings());
    FrameLayout pages = new FrameLayout(this);
    root.addView(pages, new LinearLayout.LayoutParams(-1, 0, 1));
    filesPage = new LinearLayout(this);
    filesPage.setOrientation(land ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
    pages.addView(filesPage, new FrameLayout.LayoutParams(-1, -1));
    tasksPage = new LinearLayout(this);
    tasksPage.setOrientation(land ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
    pages.addView(tasksPage, new FrameLayout.LayoutParams(-1, -1));

    LinearLayout filesLeft = filesPage;
    LinearLayout filesRight = filesPage;
    if (land) {
      filesLeft = new LinearLayout(this);
      filesLeft.setOrientation(LinearLayout.VERTICAL);
      LinearLayout.LayoutParams flLp = new LinearLayout.LayoutParams(0, -1, 1.0f);
      flLp.setMarginEnd(dp(10));
      filesPage.addView(filesLeft, flLp);
      filesRight = new LinearLayout(this);
      filesRight.setOrientation(LinearLayout.VERTICAL);
      filesPage.addView(filesRight, new LinearLayout.LayoutParams(0, -1, 1.2f));

      ((android.view.ViewGroup) header.getParent()).removeView(header);
      filesLeft.addView(header, new LinearLayout.LayoutParams(-1, -2));
    }

    folderLabel = new TextView(this);
    folderLabel.setTextSize(12);
    folderLabel.setSingleLine(true);
    folderLabel.setEllipsize(android.text.TextUtils.TruncateAt.END);
    folderLabel.setTextColor(accentColor());
    folderLabel.setBackground(UiStyle.ripple(folderLabel, Color.TRANSPARENT, accentColor(), 12));
    folderLabel.setGravity(Gravity.CENTER_VERTICAL);
    folderLabel.setCompoundDrawablesRelativeWithIntrinsicBounds(R.drawable.folder, 0, 0, 0);
    folderLabel.setCompoundDrawablePadding(dp(6));
    folderLabel.setOnClickListener(v -> pickFolder());
    filesLeft.addView(folderLabel, new LinearLayout.LayoutParams(-1, dp(land ? 26 : 28)));

    outputArea = new LinearLayout(this);
    outputArea.setTag("output_region");
    outputArea.setOrientation(LinearLayout.VERTICAL);
    filesLeft.addView(outputArea, land ? new LinearLayout.LayoutParams(-1, 0, 1)
        : new LinearLayout.LayoutParams(-1, -2));

    ScrollView outputScroll = new ScrollView(this) {
      @Override protected void onMeasure(int widthSpec, int heightSpec) {
        if (land) {
          super.onMeasure(widthSpec, heightSpec);
          return;
        }
        int max = (int) (getResources().getDisplayMetrics().heightPixels * 0.50f);
        int offered = View.MeasureSpec.getSize(heightSpec);
        int mode = View.MeasureSpec.getMode(heightSpec);
        if (mode != View.MeasureSpec.UNSPECIFIED) max = Math.min(max, offered);
        super.onMeasure(widthSpec, View.MeasureSpec.makeMeasureSpec(max, View.MeasureSpec.AT_MOST));
      }
    };
    outputArea.addView(outputScroll, land ? new LinearLayout.LayoutParams(-1, -1)
        : new LinearLayout.LayoutParams(-1, -2));
    LinearLayout outputContents = new LinearLayout(this);
    outputContents.setOrientation(LinearLayout.VERTICAL);
    outputScroll.addView(outputContents);
    optionsPanel = new LinearLayout(this);
    optionsPanel.setOrientation(LinearLayout.VERTICAL);
    outputContents.addView(optionsPanel);
    optionsFooter = new LinearLayout(this);
    optionsFooter.setOrientation(LinearLayout.VERTICAL);
    outputContents.addView(optionsFooter);
    applyModeUi();
    LinearLayout r = row(filesRight);
    if (!land) ((LinearLayout.LayoutParams) r.getLayoutParams()).topMargin = dp(4);
    button(r, "Add files", this::pick, land ? 32 : 36);
    r.getChildAt(0).setTag("add_files");
    button(r, "Clear", () -> { model.clearSources(); refresh(); }, land ? 32 : 36);
    filesScroll = listPanel();
    filesRight.addView(filesScroll, listLayout());
    sourceList = new LinearLayout(this);
    sourceList.setOrientation(LinearLayout.VERTICAL);
    filesScroll.addView(sourceList);
    r = row(filesRight);
    bottomBarSpacing(r);
    button(r, "Add to queue", this::addTasks, land ? 32 : 36);
    addToQueueBtn = (Button) r.getChildAt(0);
    addToQueueBtn.setTag("add_to_queue");

    buildTasks(land);

    r = row(root);
    r.setBackground(UiStyle.shape(r, getColor(R.color.card_surface), 24));
    r.setPadding(0, dp(2), 0, dp(2));
    filesTab = new Button(this);
    filesTab.setAllCaps(false);
    filesTab.setMinHeight(0); filesTab.setMinimumHeight(0);
    filesTab.setPadding(0, 0, 0, 0);
    text(filesTab, "FILES");
    filesTab.setTag("files_tab");
    tasksTab = new Button(this);
    tasksTab.setAllCaps(false);
    tasksTab.setMinHeight(0); tasksTab.setMinimumHeight(0);
    tasksTab.setPadding(0, 0, 0, 0);
    text(tasksTab, "TASKS");
    tasksTab.setTag("tasks_tab");
    r.addView(filesTab, sizedButtonLayout(land ? 30 : 34));
    r.addView(tasksTab, sizedButtonLayout(land ? 30 : 34));
    filesTab.setOnClickListener(v -> showPage(false));
    tasksTab.setOnClickListener(v -> showPage(true));
    renderInline();
    updateLookSummaries();
    showPage(tasksSelected);
  }
  private void buildTasks(boolean land) {
    if (land) {
      tasksScroll = listPanel();
      LinearLayout.LayoutParams tlLp = new LinearLayout.LayoutParams(0, -1, 1.55f);
      tlLp.setMargins(0, dp(2), dp(10), dp(4));
      tasksPage.addView(tasksScroll, tlLp);
      taskList = new LinearLayout(this);
      taskList.setOrientation(LinearLayout.VERTICAL);
      tasksScroll.addView(taskList);

      LinearLayout tasksRight = new LinearLayout(this);
      tasksRight.setOrientation(LinearLayout.VERTICAL);
      tasksRight.setPadding(0, dp(2), 0, dp(4));
      tasksPage.addView(tasksRight, new LinearLayout.LayoutParams(0, -1, 0.58f));

      TextView tasksTitle = new TextView(this);
      tasksTitle.setText(R.string.app_name);
      tasksTitle.setTextSize(16);
      tasksTitle.setTypeface(android.graphics.Typeface.create("sans-serif-medium", android.graphics.Typeface.NORMAL));
      tasksTitle.setOnClickListener(this::showSettings);
      LinearLayout.LayoutParams ttlp = new LinearLayout.LayoutParams(-1, -2);
      ttlp.bottomMargin = dp(6);
      if (gallery == null) tasksRight.addView(tasksTitle, ttlp);

      summary = new TextView(this);
      summary.setTextSize(13);
      summary.setLineSpacing(dp(3), 1f);
      tasksRight.addView(summary, new LinearLayout.LayoutParams(-1, -2));

      View spacer = new View(this);
      tasksRight.addView(spacer, new LinearLayout.LayoutParams(-1, 0, 1));

      Button removeAll = new Button(this);
      text(removeAll, "Remove all");
      UiStyle.button(removeAll, R.color.button_surface, R.color.button_text);
      removeAll.setAllCaps(false);
      removeAll.setTextSize(14);
      removeAll.setTag("remove_all");
      removeAll.setMinHeight(0); removeAll.setMinimumHeight(0);
      removeAll.setPadding(dp(4), 0, dp(4), 0);
      removeAll.setOnClickListener(v -> {
        if (model.running) {
          toast("Stop the queue before removing tasks");
          return;
        }
        model.removeAllTasks();
        refresh();
      });
      LinearLayout.LayoutParams rmLp = new LinearLayout.LayoutParams(-1, dp(32));
      rmLp.bottomMargin = dp(6);
      tasksRight.addView(removeAll, rmLp);

      startButton = new Button(this);
      startButton.setAllCaps(false);
      startButton.setTextSize(14);
      startButton.setTag("start_all");
      startButton.setMinHeight(0); startButton.setMinimumHeight(0);
      startButton.setPadding(dp(4), 0, dp(4), 0);
      tasksRight.addView(startButton, new LinearLayout.LayoutParams(-1, dp(32)));
      startButton.setOnClickListener(v -> {
        if (model.running) model.cancel();
        else startQueue(null);
      });
    } else {
      summary = new TextView(this);
      tasksPage.addView(summary);
      tasksScroll = listPanel();
      tasksPage.addView(tasksScroll, listLayout());
      taskList = new LinearLayout(this);
      taskList.setOrientation(LinearLayout.VERTICAL);
      tasksScroll.addView(taskList);
      LinearLayout r = row(tasksPage);
      bottomBarSpacing(r);
      button(r, "Remove all", () -> {
        if (model.running) {
          toast("Stop the queue before removing tasks");
          return;
        }
        model.removeAllTasks();
        refresh();
      });
      r.getChildAt(0).setTag("remove_all");
      startButton = new Button(this);
      startButton.setAllCaps(false);
      startButton.setTextSize(14);
      startButton.setTag("start_all");
      startButton.setMinHeight(dp(36));
      startButton.setPadding(dp(4), 0, dp(4), 0);
      r.addView(startButton, buttonLayout());
      startButton.setOnClickListener(v -> {
        if (model.running) model.cancel();
        else startQueue(null);
      });
    }

  }
  void showPage(boolean tasks) {
    if (gallery != null) {
      if (tasks) showTasks();
      return;
    }
    tasksSelected = tasks;
    filesPage.setVisibility(tasks ? View.GONE : View.VISIBLE);
    tasksPage.setVisibility(tasks ? View.VISIBLE : View.GONE);
    filesTab.setSelected(!tasks);
    tasksTab.setSelected(tasks);
    styleTab(filesTab, !tasks);
    styleTab(tasksTab, tasks);
    if (resetButton != null) {
      resetButton.setVisibility(tasks ? View.INVISIBLE : View.VISIBLE);
      resetButton.setEnabled(!tasks);
    }
  }
  void styleTab(Button tab, boolean selected) {
    UiStyle.button(tab, selected ? R.color.primary_container : android.R.color.transparent,
        selected ? R.color.on_primary_container : R.color.muted_text);
  }
  int accentColor() { return getColor(R.color.primary); }
  String folderName(Uri uri) {
    try {
      String id = android.provider.DocumentsContract.getTreeDocumentId(uri);
      int colon = id.indexOf(':');
      return colon >= 0 && colon + 1 < id.length() ? id.substring(colon + 1) : id;
    } catch (Exception ignored) {
      String name = uri.getLastPathSegment();
      return name == null ? t("Output folder") : name;
    }
  }
  void saveCurrent() {
    try { prefs.edit().putInt("format", current.format).putBoolean("useSuffixGlobal", current.useSuffix)
      .putString("options_" + current.format, current.save().toString()).apply(); }
    catch (Exception e) { toast(AppModel.message(e)); }
  }
  void confirmResetSettings() {
    new AlertDialog.Builder(this)
        .setTitle(t("Reset output settings?"))
        .setMessage(t("Restore defaults for all output formats."))
        .setNegativeButton(t("Cancel"), null)
        .setPositiveButton(t("Reset"), (dialog, which) -> resetOutputSettings()).show();
  }
  void resetOutputSettings() {
    android.content.SharedPreferences.Editor edit = prefs.edit();
    for (int i = 0; i < Options.LABELS.length; i++) edit.remove("options_" + i);
    edit.remove("format").remove("useSuffixGlobal").apply();
    current = Options.defaults(0);
    saveCurrent();
    if (gallery == null) renderInline();
    updateLookSummaries();
  }
  void inlineChoice(LinearLayout parent, boolean cell, String label, String[] values, int index,
      String tag, java.util.function.IntConsumer onChange) {
    LinearLayout container = new LinearLayout(this);
    container.setOrientation(cell ? LinearLayout.VERTICAL : LinearLayout.HORIZONTAL);
    container.setGravity(Gravity.CENTER_VERTICAL);
    LinearLayout.LayoutParams slot = new LinearLayout.LayoutParams(cell ? 0 : -1, -2, cell ? 1 : 0);
    if (cell && parent.getChildCount() > 0) slot.setMarginStart(dp(6));
    slot.bottomMargin = dp(landscapeLayout() ? 2 : 4);
    parent.addView(container, slot);
    TextView text = new TextView(this);
    text(text, label);
    text.setTextSize(13);
    text.setSingleLine(true);
    container.addView(text, cell ? new LinearLayout.LayoutParams(-1, -2)
        : new LinearLayout.LayoutParams(0, -2, 1));
    Spinner control = new ChoiceSpinner(this, values, index);
    control.setTag(tag);
    container.addView(control, cell ? new LinearLayout.LayoutParams(-1, -2)
        : new LinearLayout.LayoutParams(0, -2, 2));
    control.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
      public void onNothingSelected(AdapterView<?> p) {}
      public void onItemSelected(AdapterView<?> p, View v, int n, long id) {
        if (n != index && container.isAttachedToWindow()) {
          onChange.accept(n);
          saveCurrent();
          renderInline();
    updateLookSummaries();
        }
      }
    });
  }
  void renderInline() {
    optionsPanel.removeAllViews();
    optionsFooter.removeAllViews();
    inlineChoice(optionsPanel, false, "Format", Options.formatLabels(), Options.formatRow(current.format), "output_format", row -> {
      int n = Options.formatId(row);
      Options previous = current;
      saveCurrent();
      boolean suffix = current.useSuffix;
      current = Options.load(prefs, n);
      current.useSuffix = suffix;
      current.carryCustomSuffixFrom(previous);
    });
    int f = current.format;
    boolean gamut = f == 0 || f == 1 || f == 2 || f == 3 || f == 5 || f == Options.HEIF;
    boolean transfer = f == 1 || f == 3 || f == 5 || f == Options.HEIF;
    if (f == Options.EXR) {
      inlineChoice(optionsPanel, false, "Color gamut", Options.EXR_LABELS,
          Math.max(0, Arrays.asList(Options.EXR_CODES).indexOf(current.gamut)), "output_gamut",
          n -> current.setGamut(Options.EXR_CODES[n]));
      LinearLayout pair = row(optionsPanel);
      inlineChoice(pair, true, "Precision", new String[]{"FP16","FP32"}, current.transfer,
          "output_precision", n -> current.transfer = n);
      inlineChoice(pair, true, "Compression", new String[]{"Deflate", "Uncompressed"},
          current.compressed ? 0 : 1, "output_compression", n -> current.compressed = n == 0);
    } else if (gamut) {
      boolean jpegOnlyGamut = f == 0;
      String[] labels = jpegOnlyGamut ? new String[]{"Display P3"}
          : current.gainmap() ? GAIN_MAP_GAMUT_LABELS : DIRECT_GAMUT_LABELS;
      String[] codes = jpegOnlyGamut ? new String[]{"p3"}
          : current.gainmap() ? GAIN_MAP_GAMUT_CODES : DIRECT_GAMUT_CODES;
      if (f == 0) {
        inlineChoice(optionsPanel, false, "Color gamut", labels,
            Math.max(0, Arrays.asList(codes).indexOf(current.gamut)), "output_gamut",
            n -> current.setGamut(codes[n]));
      } else {
        LinearLayout pair = row(optionsPanel);
        inlineChoice(pair, true, "Color gamut", labels,
            Math.max(0, Arrays.asList(codes).indexOf(current.gamut)), "output_gamut",
            n -> current.setGamut(codes[n]));
        if (transfer) {
          String[] choices = f == 1 ? new String[]{"PQ", "HLG"}
              : new String[]{"PQ", "HLG", "Gain map"};
          inlineChoice(pair, true, "HDR representation", choices, current.transfer,
              "output_transfer", n -> current.applyTransfer(n));
        } else if (f == 2) {
          inlineChoice(pair, true, "TIFF compression", new String[]{"Deflate", "Uncompressed"},
              current.compressed ? 0 : 1, "output_compression", n -> current.compressed = n == 0);
        }
      }
    }
    if (current.hasEncoding()) {
      LinearLayout pair = row(optionsPanel);
      inlineChoice(pair, true, "Bit depth", current.depths(), current.depthIndex(), "output_depth", current::setDepth);
      inlineChoice(pair, true, "Chroma sampling", Options.CHROMA, current.chromaIndex(), "output_chroma", current::setChroma);
    }
    if (current.gainmap()) {
      if (f == 0) {
        LinearLayout pair = row(optionsPanel);
        inlineChoice(pair, true, "Gain map size", new String[]{"Quarter", "Half", "Full"},
            current.scale == 4 ? 0 : current.scale == 1 ? 2 : 1, "output_scale",
            n -> current.scale = new int[]{4, 2, 1}[n]);
        inlineChoice(pair, true, "Channels", new String[]{"Mono", "RGB"}, current.channels,
            "output_channels", n -> current.channels = n);
      } else {
        inlineChoice(optionsPanel, false, "Gain map size", new String[]{"Quarter", "Half", "Full"},
            current.scale == 4 ? 0 : current.scale == 1 ? 2 : 1, "output_scale",
            n -> current.scale = new int[]{4, 2, 1}[n]);
      }
    }
    if (f == 6)
      inlineChoice(optionsPanel, false, "Export", new String[]{"Original", "PNG", "TIFF", "JPEG"},
          current.extraction, "output_extraction", n -> current.extraction = n);
    LinearLayout checks = row(optionsFooter);
    checks.setPadding(0, 0, 0, 0);
    boolean forcedLossless = f == 1 || f == 2 || f == Options.EXR;
    CheckBox lossless = inlineCheck(checks, "Lossless",
        forcedLossless || current.lossless,
        "output_lossless");
    lossless.setSingleLine(true);
    lossless.setMinimumHeight(dp(22)); lossless.setMinHeight(dp(22));
    lossless.setPadding(0, 0, dp(4), 0);
    lossless.setEnabled(f == 3 || f == 4);
    lossless.setOnCheckedChangeListener((v, checked) -> {
      current.lossless = checked;
      saveCurrent();
      renderInline();
    updateLookSummaries();
    });
    CheckBox exif = inlineCheck(checks, "EXIF", !current.photoFrame && f != 6 && current.exif, "output_exif");
    exif.setSingleLine(true);
    exif.setMinimumHeight(dp(22)); exif.setMinHeight(dp(22));
    exif.setPadding(0, 0, dp(4), 0);
    exif.setEnabled(!current.photoFrame && f != 6);
    exif.setOnCheckedChangeListener((v, checked) -> { current.exif = checked; saveCurrent(); });
    CheckBox xmp = inlineCheck(checks, "XMP", !current.photoFrame && f != 6 && current.xmp, "output_xmp");
    xmp.setSingleLine(true);
    xmp.setMinimumHeight(dp(22)); xmp.setMinHeight(dp(22));
    xmp.setPadding(0, 0, dp(4), 0);
    xmp.setEnabled(!current.photoFrame && f != 6);
    xmp.setOnCheckedChangeListener((v, checked) -> { current.xmp = checked; saveCurrent(); });
    CheckBox frameChk = inlineCheck(checks, "Frame", f != 6 && current.photoFrame, "output_frame");
    frameChk.setSingleLine(true);
    frameChk.setMinimumHeight(dp(22)); frameChk.setMinHeight(dp(22));
    frameChk.setPadding(0, 0, 0, 0);
    frameChk.setEnabled(f != 6);
    frameChk.setOnCheckedChangeListener((v, checked) -> {
      current.setFrameFromControls(checked, exif.isChecked(), xmp.isChecked());
      saveCurrent();
      renderInline();
    });
    if (f != 6 || current.extraction == 3) {
      LinearLayout qualityRow = row(optionsFooter);
      qualityRow.setGravity(Gravity.CENTER_VERTICAL);
      TextView quality = new TextView(this);
      quality.setTextSize(14);
      String label = current.compressionFormat() ? "Compression: %s" : "Quality: %s";
      text(quality, label, current.quality);
      qualityRow.addView(quality);
      SeekBar seek = new SeekBar(this);
      seek.setTag("output_quality");
      seek.setMin(1);
      seek.setMax(current.compressionFormat() ? 9 : 100);
      seek.setProgress(current.quality);
      seek.setEnabled(!((f == 3 || f == 4) && current.lossless)
          && !((f == 2 || f == Options.EXR) && !current.compressed));
      qualityRow.addView(seek, new LinearLayout.LayoutParams(0, dp(36), 1));
      seek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
        public void onStartTrackingTouch(SeekBar b) {}
        public void onStopTrackingTouch(SeekBar b) { saveCurrent(); }
        public void onProgressChanged(SeekBar b, int n, boolean user) {
          if (user) { current.quality = n; text(quality, label, n); }
        }
      });
    }
    LinearLayout suffixRow = row(optionsFooter);
    suffixRow.setGravity(Gravity.CENTER_VERTICAL);
    CheckBox suffixCheck = new CheckBox(this);
    text(suffixCheck, "Use suffix");
    suffixCheck.setTextSize(14);
    suffixCheck.setMinHeight(0);
    suffixCheck.setChecked(current.useSuffix);
    suffixCheck.setTag("output_use_suffix");
    suffixRow.addView(suffixCheck, new LinearLayout.LayoutParams(-2, dp(32)));
    EditText suffix = new EditText(this);
    suffix.setTag("output_suffix");
    suffix.setSingleLine(true);
    UiStyle.field(suffix);
    suffix.setTextSize(14);
    suffix.setPadding(dp(6), 0, dp(6), 0);
    suffix.setText(current.suffix);
    suffix.setEnabled(current.useSuffix);
    suffixRow.addView(suffix, new LinearLayout.LayoutParams(0, dp(32), 1));
    suffixCheck.setOnCheckedChangeListener((v, checked) -> {
      current.useSuffix = checked;
      suffix.setEnabled(checked);
      saveCurrent();
    });
    suffix.addTextChangedListener(new android.text.TextWatcher() {
      public void beforeTextChanged(CharSequence text, int start, int count, int after) {}
      public void onTextChanged(CharSequence text, int start, int before, int count) {
        current.suffix = text.toString();
        saveCurrent();
      }
      public void afterTextChanged(android.text.Editable text) {}
    });
  }
  CheckBox inlineCheck(LinearLayout parent, String label, boolean checked, String tag) {
    final boolean land = landscapeLayout();
    CheckBox check = new CheckBox(this);
    text(check, label);
    check.setTextSize(land ? 12 : 14);
    check.setMinHeight(dp(land ? 28 : 36));
    check.setTag(tag);
    check.setChecked(checked);
    parent.addView(check, new LinearLayout.LayoutParams(0, dp(land ? 28 : 36), 1));
    return check;
  }

  LinearLayout row(LinearLayout p) {
    LinearLayout r = new LinearLayout(this);
    p.addView(r);
    return r;
  }
  void button(LinearLayout p, String text, Runnable action) {
    button(p, text, action, 36);
  }
  void button(LinearLayout p, String text, Runnable action, int heightDp) {
    Button b = new Button(this);
    text(b, text);
    switch (text) {
      case "Add to queue": UiStyle.button(b, R.color.primary_container, R.color.on_primary_container); break;
      case "Add files": UiStyle.button(b, R.color.button_surface, R.color.primary); break;
      case "Delete": UiStyle.button(b, R.color.button_surface, R.color.error); break;
      default: UiStyle.button(b, R.color.button_surface, R.color.button_text);
    }
    b.setAllCaps(false);
    b.setTextSize(heightDp < 36 ? 13 : 14);
    b.setMinHeight(0);
    b.setMinimumHeight(0);
    b.setPadding(dp(4), 0, dp(4), 0);
    p.addView(b, sizedButtonLayout(heightDp));
    b.setOnClickListener(v -> action.run());
  }
  LinearLayout.LayoutParams buttonLayout() {
    return sizedButtonLayout(36);
  }
  LinearLayout.LayoutParams sizedButtonLayout(int height) {
    LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, dp(height), 1);
    params.setMargins(dp(2), 0, dp(2), 0);
    return params;
  }
  LinearLayout.LayoutParams listLayout() {
    LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, 0, 1);
    params.setMargins(0, dp(4), 0, dp(4));
    return params;
  }
  void bottomBarSpacing(LinearLayout bar) {
    LinearLayout.LayoutParams params = (LinearLayout.LayoutParams) bar.getLayoutParams();
    params.bottomMargin = dp(3);
    bar.setLayoutParams(params);
  }
  ScrollView listPanel() {
    int inset = dp(6);
    int radius = dp(16) - inset;
    ScrollView scroll = new ScrollView(this) {
      private final android.graphics.Path viewport = new android.graphics.Path();

      @Override protected void onSizeChanged(int w, int h, int oldW, int oldH) {
        super.onSizeChanged(w, h, oldW, oldH);
        viewport.rewind();
        if (w > 2 * inset && h > 2 * inset) {
          viewport.addRoundRect(inset, inset, w - inset, h - inset, radius, radius,
              android.graphics.Path.Direction.CW);
        }
      }

      @Override protected void dispatchDraw(android.graphics.Canvas canvas) {
        // Keep the inner corners stationary while children scroll behind them.
        int saved = canvas.save();
        canvas.translate(getScrollX(), getScrollY());
        canvas.clipPath(viewport);
        canvas.translate(-getScrollX(), -getScrollY());
        super.dispatchDraw(canvas);
        canvas.restoreToCount(saved);
      }
    };
    scroll.setBackgroundResource(R.drawable.list_panel);
    scroll.setClipToOutline(true);
    scroll.setPadding(inset, inset, inset, inset);
    return scroll;
  }
  void addListItem(LinearLayout list, View item, int gapDp) {
    LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, -2);
    if (list.getChildCount() > 0) params.topMargin = dp(gapDp);
    list.addView(item, params);
  }
  void heading(LinearLayout p, String text) {
    TextView t = new TextView(this);
    text(t, text);
    t.setTextSize(18);
    t.setPadding(0, dp(6), 0, dp(4));
    p.addView(t);
  }
  void pick() {
    startActivityForResult(new Intent(this, PickerActivity.class), PICK);
  }
  void pickFolder() {
    Intent i =
        new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
    startActivityForResult(i, TREE);
  }
  @Override
  protected void onActivityResult(int request, int result, Intent data) {
    super.onActivityResult(request, result, data);
    if (gallery != null) gallery.activityResult(request, result, data);
    if (result != RESULT_OK || data == null)
      return;
    if (request == TREE) {
      Uri chosenFolder = data.getData();
      try {
        persistTree(chosenFolder, data.getFlags());
        folder = chosenFolder;
        prefs.edit().putString("folder", folder.toString()).apply();
        if (exportDialog != null) exportDialog.folderChosen();
      } catch (Exception e) {
        toast(AppModel.message(e));
      }
    } else if (request == LOOK_EDIT) {
      if (data.getBooleanExtra("action_queue", false)) {
        try {
          Options opt = Options.from(new org.json.JSONObject(data.getStringExtra("options_json")));
          String chosen = data.getStringExtra("output_tree");
          if (chosen != null) {
            folder = Uri.parse(chosen);
            prefs.edit().putString("folder", chosen).apply();
          }
          String sourceId = data.getStringExtra("source_id");
          int editIdx = data.getIntExtra("editing_task_index", -1);
          if (editIdx >= 0 && (editIdx >= model.tasks.size() ||
              !model.tasks.get(editIdx).source.id.equals(sourceId)))
            throw new IllegalStateException("Task no longer available");
          if (editIdx >= 0) {
            AppModel.Task t = model.tasks.get(editIdx);
            t.updateOptions(opt);
          if (data.hasExtra("task_color"))
            t.interpretation = new AppModel.Interpretation(data.getLongExtra("task_version", -1),
                data.getIntExtra("task_color", 0));
          } else {
            AppModel.Source found = null;
            for (AppModel.Source s : model.sources) {
              if (s.id.equals(sourceId)) { found = s; break; }
            }
            if (found == null) throw new IllegalStateException("Source no longer available");
            if (folder != null) {
              AppModel.Task task = new AppModel.Task(found, opt.copy(), folder);
              synchronized (model) { model.tasks.add(task); }
              if (gallery == null) showPage(true);
              else submitted(Collections.singletonList(task), data.getBooleanExtra("start_export", false));
            } else {
              toast("Select an output folder first");
            }
          }
        } catch (Exception e) {
          toast(AppModel.message(e));
        }
        refresh();
        return;
      }
      refresh();
      return;
    } else if (request == PICK) {
      ArrayList<Uri> uris = new ArrayList<>();
      if (data.getClipData() != null) {
        for (int i = 0; i < data.getClipData().getItemCount(); i++)
          uris.add(data.getClipData().getItemAt(i).getUri());
      } else if (data.getData() != null)
        uris.add(data.getData());
      ArrayList<String> names = data.getStringArrayListExtra("names");
      for (int i = 0; i < uris.size(); ++i) {
        Uri u = uris.get(i);
        AppModel.Source s = model.add(u, names != null && i < names.size() ? safeName(names.get(i)) : displayName(u));
        model.inspect(s);
      }
    }
    refresh();
  }
  void persistTree(Uri u, int flags) {
    boolean read = (flags & Intent.FLAG_GRANT_READ_URI_PERMISSION) != 0,
            write = (flags & Intent.FLAG_GRANT_WRITE_URI_PERMISSION) != 0;
    if (read && write)
      getContentResolver().takePersistableUriPermission(
          u, Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
    else if (read)
      getContentResolver().takePersistableUriPermission(u, Intent.FLAG_GRANT_READ_URI_PERMISSION);
    else if (write)
      getContentResolver().takePersistableUriPermission(u, Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
    else
      throw new SecurityException("Folder permission was not granted");
    if (!read || !write)
      throw new SecurityException("Folder needs read and write access");
  }
  String displayName(Uri u) {
    try (Cursor c = getContentResolver().query(
             u, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
      if (c != null && c.moveToFirst())
        return safeName(c.getString(0));
    } catch (Exception ignored) {
    }
    return "image";
  }
  String outputName(Uri uri, String fallback) {
    String cached = outputNames.get(uri);
    if (cached != null) return cached;
    String name = fallback;
    try (Cursor c = getContentResolver().query(
             uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
      if (c != null && c.moveToFirst() && c.getString(0) != null) {
        name = c.getString(0);
        outputNames.put(uri, name);
        return name;
      }
    } catch (Exception ignored) {
    }
    try {
      String id = android.provider.DocumentsContract.getDocumentId(uri);
      int slash = id.lastIndexOf('/');
      name = slash >= 0 ? id.substring(slash + 1) : id;
    } catch (Exception ignored) {
    }
    outputNames.put(uri, name);
    return name;
  }
  static String safeName(String s) {
    if (s == null)
      return "image";
    s = s.replaceAll("[\\\\/:*?\"<>|\\p{Cntrl}]", "_").trim();
    return s.isEmpty() ? "image" : s;
  }
  void addTasks() {
    if (!current.validSuffix()) {
      toast("Suffix contains an invalid character");
      return;
    }
    if (folder == null) {
      toast("Select an output folder first");
      return;
    }
    boolean any = false;
    synchronized (model) {
      for (AppModel.Source s : model.sources) any |= s.selected;
    }
    if (!any) {
      toast("Select files first");
      return;
    }
    Options snap = current.copy();
    snap.frame.load(getSharedPreferences(UiStrings.PREFERENCES,0));
    model.addTasks(snap, folder);
    refresh();
    toast("Added to queue");
  }
  void showInspector(AppModel.Source s) {
    model.inspect(s);
    activeSource = s; details = new TextView(this); details.setTextSize(14); details.setTextIsSelectable(true); details.setPadding(dp(20), dp(12), dp(20), dp(12));
    ScrollView scroll = new ScrollView(this); scroll.addView(details); inspectView(s);
    AlertDialog dialog = new AlertDialog.Builder(this).setTitle(t("SOURCE INSPECTOR")).setView(scroll).setPositiveButton(t("Close"), null).create();
    dialog.setOnDismissListener(d -> { activeSource = null; details = null; }); dialog.show();
  }
  void inspectView(AppModel.Source s) {
    details.setText(s.name + "\n" + technicalInfo(s));
  }
  String technicalInfo(AppModel.Source s) {
    org.json.JSONObject j = s.info;
    if (j == null) {
      return s.inspecting ? t("Inspecting…")
          : s.error.isEmpty() ? t("Waiting") : t("Inspection failed: ") + t(s.error);
    }
    StringBuilder b = new StringBuilder()
                          .append(j.optString("format"))
                          .append(" • ")
                          .append(j.optString("assetKind"))
                          .append("\n")
                          .append(j.optInt("width"))
                          .append(" × ")
                          .append(j.optInt("height"))
                          .append(" • ")
                          .append(j.optInt("bitDepth"))
                          .append(" bit\n\n")
                          .append(t("Format")).append(": ")
                          .append(j.optString("codec"))
                          .append(" • ")
                          .append(j.optString("pixelFormat"));
    if (j.has("colorModel")) b.append("\n").append(j.optString("colorModel"));
    if (j.optBoolean("isFloat")) b.append(" • Float");
    if (j.optBoolean("hasAlpha")) b.append(" • Alpha");
    if (j.has("inputInterpretation")) b.append("\n").append(t("Interpret Image")).append(" • ").append(j.optString("inputInterpretation"));
    if (j.has("signalWarning")) b.append("\n").append(t(j.optString("signalWarning")));
    inspectorSections(j, (title,value) -> b.append("\n\n").append(title).append(": ").append(value));
    return b.toString();
  }

  void inspectorSections(org.json.JSONObject j, java.util.function.BiConsumer<String,String> emit) {
    section(emit, j, "resolvedColor", "Resolved color");
    section(emit, j, "nativeSignal", "Native color signal");
    section(emit, j, "iccSignal", "ICC profile signal");
    section(emit, j, "metadata", "Metadata status");
    if (j.optBoolean("gainMapPresent")) {
      emit.accept(t("Gain map family"), j.optString("gainMapFamily"));
      section(emit, j, "baseRendition", "Base rendition");
      section(emit, j, "gainMapSize", "Gain map size");
      section(emit, j, "gainMapLayout", "Gain map layout");
      section(emit, j, "gainMapMetadata", "Gain map metadata");
      section(emit, j, "reconstructedHdr", "Reconstructed HDR");
    }
  }

  private void section(java.util.function.BiConsumer<String,String> emit, org.json.JSONObject root,
                       String key, String title) {
    org.json.JSONObject j = root.optJSONObject(key);
    if (j == null) return;
    StringJoiner fields = new StringJoiner(" • ");
    for (Iterator<String> keys = j.keys(); keys.hasNext();) {
      String k = keys.next();
      fields.add(k + " " + j.optString(k));
    }
    emit.accept(t(title), fields.toString());
  }

  View deleteIconButton(String tag, Runnable action) {
    TextView close = new TextView(this);
    close.setText("×");
    close.setTextSize(24);
    close.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
    close.setGravity(Gravity.CENTER);
    close.setIncludeFontPadding(false);
    close.setTag(tag);
    close.setContentDescription(t("Remove"));
    android.util.TypedValue ripple = new android.util.TypedValue();
    if (getTheme().resolveAttribute(android.R.attr.selectableItemBackgroundBorderless, ripple, true)) {
      close.setBackgroundResource(ripple.resourceId);
    }
    close.setOnClickListener(v -> action.run());
    return close;
  }
  void refresh() {
    if (settingsDialog != null) settingsDialog.refresh();
    updateLookSummaries();
    if (gallery != null) {
      gallery.updateTasks();
      if (activeSource != null && details != null) inspectView(activeSource);
      if (exportDialog != null) exportDialog.refresh();
      if (tasksDialog == null) return;
    } else {
      if (sourceList == null) return;
      folderLabel.setText(folder == null ? t("Choose output folder") : tf("Save to: %s", folderName(folder)));
      sourceList.removeAllViews();
    }
    int filesY = gallery == null ? filesScroll.getScrollY() : 0;
    int tasksY = tasksScroll.getScrollY();
    taskList.removeAllViews();
    int ready = 0, done = 0, failed = 0, skipped = 0, cancelled = 0;
    synchronized (model) {
      if (gallery == null) for (AppModel.Source s : model.sources) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setBackground(UiStyle.shape(box, getColor(R.color.card_surface), 12));
        box.setPadding(dp(4), 0, dp(4), dp(4));
        addListItem(sourceList, box, 4);
        LinearLayout line = row(box);
        line.setGravity(Gravity.CENTER_VERTICAL);
        CheckBox c = new CheckBox(this);
        c.setChecked(s.selected);
        c.setMinHeight(0);
        c.setMinimumHeight(0);
        line.addView(c, new LinearLayout.LayoutParams(-2, dp(30)));
        c.setOnCheckedChangeListener((v, checked) -> {
          s.selected = checked;
          if (checked) model.inspect(s);
        });
        TextView name = new TextView(this);
        name.setTextSize(16);
        name.setTypeface(android.graphics.Typeface.create("sans-serif-medium", android.graphics.Typeface.NORMAL));
        name.setText(s.name);
        line.addView(name, new LinearLayout.LayoutParams(0, -2, 1));
        TextView meta = new TextView(this);
        meta.setTextSize(13);
        meta.setPaddingRelative(dp(6), 0, dp(6), 0);
        meta.setTextColor(getColor(R.color.muted_text));
        org.json.JSONObject j = s.info;
        if (j != null) {
          org.json.JSONObject color = j.optJSONObject("color");
          int transfer = color == null ? 0 : color.optInt("transfer");
          StringBuilder metaText = new StringBuilder(j.optString("format"));
          if (j.optInt("width") > 0)
            metaText.append(" · ").append(j.optInt("width")).append("×").append(j.optInt("height"));
          if (j.optInt("bitDepth") > 0) {
            metaText.append(" · ").append(j.optInt("bitDepth")).append("-bit");
            if (transfer == 16) metaText.append(" PQ");
            else if (transfer == 18) metaText.append(" HLG");
          }
          if (j.optBoolean("gainMapPresent"))
            metaText.append(" · Gain Map");
          meta.setText(metaText.toString());
        } else {
          meta.setText(t(s.inspecting ? "Inspecting…" : s.error.isEmpty() ? "Waiting" : "Inspection failed"));
        }
        if (!s.error.isEmpty() && s.info == null)
          meta.setTextColor(getColor(R.color.error));
        box.addView(meta);
        line = row(box);
        line.setPadding(0, dp(2), 0, 0);
        button(line, "Edit & Preview", () -> preview(s));
        line.getChildAt(0).setTag("source_preview");
        button(line, "Inspect", () -> showInspector(s));
        line.getChildAt(1).setTag("source_inspect");
        button(line, "Delete", () -> {
          model.removeSource(s);
          refresh();
        });
        line.getChildAt(2).setTag("source_remove");
        for (int i = 0; i < line.getChildCount(); i++) {
          Button action = (Button) line.getChildAt(i);
          action.setMinHeight(0);
          action.setMinimumHeight(0);
          action.setMinWidth(0);
          action.setMinimumWidth(0);
          action.setPadding(0, 0, 0, 0);
          action.setSingleLine();
          action.setAutoSizeTextTypeUniformWithConfiguration(10, 14, 1, android.util.TypedValue.COMPLEX_UNIT_SP);
          if (i == 2) {
            LinearLayout.LayoutParams deleteParams = new LinearLayout.LayoutParams(0, dp(32), 0.62f);
            deleteParams.setMargins(dp(2), 0, dp(2), 0);
            action.setLayoutParams(deleteParams);
          } else {
            action.setLayoutParams(sizedButtonLayout(32));
          }
        }
      }
      for (AppModel.Task t : model.tasks) {
        switch (t.status) {
          case "Ready":
            ready++;
            break;
          case "Completed":
            done++;
            break;
          case "Failed":
            failed++;
            break;
          case "Skipped":
            skipped++;
            break;
          case "Cancelled":
            cancelled++;
            break;
        }
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(8), dp(4), dp(8), dp(4));
        box.setBackground(UiStyle.ripple(box, getColor(R.color.card_surface), accentColor(), 12));
        addListItem(taskList, box, 4);
        LinearLayout topRow = new LinearLayout(this);
        topRow.setOrientation(LinearLayout.HORIZONTAL);
        topRow.setGravity(Gravity.CENTER_VERTICAL);
        box.addView(topRow, new LinearLayout.LayoutParams(-1, -2));
        LinearLayout textCol = new LinearLayout(this);
        textCol.setOrientation(LinearLayout.VERTICAL);
        textCol.setPadding(0, 0, dp(2), 0);
        topRow.addView(textCol, new LinearLayout.LayoutParams(0, -2, 1));
        TextView first = new TextView(this);
        org.json.JSONObject sourceInfo = t.source.info;
        String sourceFormat = sourceInfo == null ? "" : sourceInfo.optString("format");
        if (sourceFormat.isEmpty()) {
          int dot = t.source.name.lastIndexOf('.');
          sourceFormat = dot < 0 || dot == t.source.name.length() - 1 ? t("Image")
              : t.source.name.substring(dot + 1).toUpperCase(java.util.Locale.ROOT);
        }
        String extraTag = t.options.format != 0 && t.options.gainmap() ? " (" + t("Gain Map") + ")" : "";
        if (t.options.photoFrame && t.options.format != 6) {
          extraTag += " + " + t("Photo Frame");
        }
        if (t.options.format != 6 && "nits".equals(t.options.lumaMode)) {
          extraTag += " · " + Math.round(t.options.lumaTargetNits) + "nit";
        } else if (t.options.format != 6 && "mult".equals(t.options.lumaMode)) {
          extraTag += String.format(java.util.Locale.ROOT, " · %.2f×", t.options.lumaMultiplier);
        }
        first.setText(sourceFormat + " → " + t(Options.LABELS[t.options.format]) + extraTag + " • " + t(t.status));
        first.setTextSize(16);
        if (t.status.equals("Failed") || t.status.equals("Cancelled") || t.status.equals("Skipped"))
          first.setTextColor(getColor(R.color.error));
        else if (t.status.equals("Completed"))
          first.setTextColor(getColor(R.color.success));
        else if (t.status.equals("Running"))
          first.setTextColor(getColor(R.color.primary));
        textCol.addView(first);
        TextView second = new TextView(this);
        String destination = t.folder.getLastPathSegment();
        String outputName = t.output == null ? t.filename : outputName(t.output, t.filename);
        second.setText(t.source.name + " → " + outputName + "\n"
            + (destination == null ? t("Output folder") : destination) + " • " + t(t.detail));
        second.setTextSize(14);
        second.setTextColor(getColor(R.color.muted_text));
        textCol.addView(second);
        topRow.addView(deleteIconButton("task_remove", () -> {
          if (model.running) {
            toast("Stop the queue before removing tasks");
            return;
          }
          model.removeTask(t);
          refresh();
        }), new LinearLayout.LayoutParams(dp(26), dp(36)));
        ProgressBar bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setProgressDrawable(getDrawable(R.drawable.task_progress));
        bar.setMax(100);
        bar.setProgress(t.progress);
        LinearLayout.LayoutParams trackLayout = new LinearLayout.LayoutParams(-1, dp(4));
        trackLayout.topMargin = dp(3);
        box.addView(bar, trackLayout);
        box.setOnClickListener(v -> taskMenu(t));
      }
    }
    if (gallery == null) filesScroll.post(() -> filesScroll.scrollTo(0, filesY));
    tasksScroll.post(() -> tasksScroll.scrollTo(0, tasksY));
    if (gallery == null && activeSource != null && details != null) inspectView(activeSource);
    if (startButton.isActivated() != model.running
        || !(startButton.getBackground() instanceof android.graphics.drawable.RippleDrawable)) {
      startButton.setActivated(model.running);
      UiStyle.button(startButton, model.running ? R.color.error_container : R.color.primary_container,
          model.running ? R.color.on_error_container : R.color.on_primary_container);
    }
    text(startButton, model.running ? "Stop" : "Start all");
    TextView taskTitle = gallery == null ? tasksTab : taskHeading;
    if (model.tasks.isEmpty()) text(taskTitle, "TASKS");
    else text(taskTitle, "TASKS (%s)", model.tasks.size());
    summary.setText(tf("Ready %s • Completed %s • Skipped %s • Failed %s • Cancelled %s",
        ready, done, skipped, failed, cancelled) + (model.running ? " • " + t("Running") : ""));
  }
  @Override public void onBackPressed() {
    if (gallery != null) gallery.back();
    else super.onBackPressed();
  }

  @Override protected void onNewIntent(Intent intent) {
    super.onNewIntent(intent);
    if (gallery != null && !gallery.external && intent.getBooleanExtra("tasks", false)) showTasks();
  }

  void showTasks() {
    if (tasksDialog != null || isFinishing()) return;
    getIntent().removeExtra("tasks");
    tasksSelected = true;
    Dialog dialog = tasksDialog = new Dialog(this, R.style.AppTheme);
    dialog.getWindow().setWindowAnimations(R.style.SettingsMotion);
    LinearLayout body = new LinearLayout(this);
    body.setFitsSystemWindows(true);
    body.setOrientation(LinearLayout.VERTICAL);
    dialog.setContentView(body);
    boolean land = landscapeLayout();
    LinearLayout header = row(body);
    header.setGravity(Gravity.CENTER_VERTICAL);
    header.addView(gallery.icon("back", "Back", dialog::dismiss, getColor(R.color.button_text)), dp(48), dp(44));
    taskHeading = new TextView(this);
    taskHeading.setTextSize(land ? 18 : 20);
    header.addView(taskHeading);
    tasksPage = new LinearLayout(this);
    tasksPage.setPadding(dp(12), 0, dp(12), dp(10));
    tasksPage.setOrientation(land ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
    body.addView(tasksPage, new LinearLayout.LayoutParams(-1, 0, 1));
    buildTasks(land);
    dialog.setOnDismissListener(d -> {
      tasksDialog = null;
      tasksSelected = false;
      tasksPage = taskList = null;
    });
    dialog.show();
    refresh();
  }

  AppModel.Source gallerySource(PickerFiles.Item item) {
    AppModel.Source source = model.fromGallery(item.uri, safeName(item.name));
    if (gallery.external) source.temporaryGrant = true;
    return source;
  }

  void inspectGallery(PickerFiles.Item item) {
    if (photoDetails != null) return;
    photoDetails = new PhotoDetails(this, item, gallerySource(item));
    photoDetails.setOnDismissListener(d -> photoDetails = null);
    photoDetails.show();
  }

  void editGallery(PickerFiles.Item item) {
    preview(gallerySource(item));
  }

  void exportGallery(List<PickerFiles.Item> items) {
    if (items.isEmpty() || exportDialog != null) return;
    ArrayList<AppModel.Source> batch = new ArrayList<>();
    for (PickerFiles.Item item : items) batch.add(gallerySource(item));
    exportDialog = new GalleryExport(this, batch, current.copy());
    exportDialog.show();
  }

  void submitted(List<AppModel.Task> batch, boolean now) {
    for (AppModel.Task task : batch) model.keepTemporary(task.source);
    refresh();
    if (!now) {
      toast("Added to queue");
      return;
    }
    showTasks();
    if (needsNotifications()) {
      pendingBatch = new int[batch.size()];
      for (int i = 0; i < batch.size(); i++) pendingBatch[i] = model.tasks.indexOf(batch.get(i));
      requestNotifications(-3);
    } else startBatch(batch);
  }

  private void startBatch(List<AppModel.Task> batch) {
    try {
      if (!model.startBatch(batch)) toast("Added to queue");
    } catch (Exception e) {
      toast("Unable to start conversion: " + AppModel.message(e));
    }
  }

  private boolean needsNotifications() {
    return Build.VERSION.SDK_INT >= 33 &&
        checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS) != android.content.pm.PackageManager.PERMISSION_GRANTED &&
        !prefs.getBoolean("notificationsAsked", false);
  }

  private void requestNotifications(int next) {
    pendingStart = next;
    prefs.edit().putBoolean("notificationsAsked", true).apply();
    if (Build.VERSION.SDK_INT >= 33)
      requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS}, NOTIFICATIONS);
  }

  void startQueue(AppModel.Task t) {
    if (needsNotifications()) {
      requestNotifications(t == null ? -1 : model.tasks.indexOf(t));
      return;
    }
    try {
      model.start(t);
    } catch (Exception e) {
      toast("Unable to start conversion: " + AppModel.message(e));
    }
  }
  void taskMenu(AppModel.Task t) {
    if (model.running) {
      toast("Stop the queue before editing tasks");
      return;
    }
    new AlertDialog.Builder(this)
        .setTitle(t.source.name)
        .setItems(UiStrings.choices(this, "Start task", "Clear status", "Edit settings", "Edit & Preview",
                      "Edit output base name",
                      "Move up", "Move down", "Open source", "Open output", "Details", "Remove"),
            (d, i) -> {
              if (i == 0) {
                if (model.resetTask(t)) startQueue(t);
              } else if (i == 1) {
                model.resetTask(t);
              } else if (i == 2) {
                model.inspect(t.source);
                editOptions(t.options, t);
              } else if (i == 3) {
                previewTask(t, model.tasks.indexOf(t));
              } else if (i == 4) {
                editName(t);
              } else if (i == 5 || i == 6) {
                synchronized (model) {
                  int n = model.tasks.indexOf(t), target = n + (i == 5 ? -1 : 1);
                  if (n >= 0 && target >= 0 && target < model.tasks.size())
                    Collections.swap(model.tasks, n, target);
                }
              } else if (i == 7) {
                open(t.source.uri);
              } else if (i == 8) {
                if (t.output == null) toast("No output yet");
                else open(t.output);
              } else if (i == 9) {
                new AlertDialog.Builder(this).setTitle(t("Task details"))
                    .setMessage(t(t.detail) + (t.output == null ? "" : "\n\n" + t.output)
                        + (t.hash.isEmpty() ? "" : "\n\nSHA-256: " + t.hash))
                    .setPositiveButton(t("Close"), null).show();
              } else if (i == 10) {
                model.removeTask(t);
              }
              refresh();
            })
        .show();
  }
  void editName(AppModel.Task t) {
    String filename = t.filename;
    int dot = filename.lastIndexOf('.');
    String base = dot > 0 ? filename.substring(0, dot) : filename;
    String ext = dot > 0 ? filename.substring(dot) : "";
    EditText e = new EditText(this);
    e.setSingleLine();
    e.setText(base);
    UiStyle.field(e);
    FrameLayout form = new FrameLayout(this);
    form.setPadding(dp(20), dp(8), dp(20), dp(8));
    form.addView(e, new FrameLayout.LayoutParams(-1, -2));
    new AlertDialog.Builder(this)
        .setTitle(t("Output base name (extension is fixed)"))
        .setView(form)
        .setPositiveButton(t("Save"),
            (d, i) -> {
              String n = e.getText().toString().trim();
              if (n.isEmpty() || !n.equals(safeName(n)) || n.equals(".") || n.equals("..")) {
                toast("Enter a valid base name");
                return;
              }
              t.customStem = n;
              t.filename = n + ext;
              t.status = "Ready";
              t.progress = 0;
              t.detail = "";
              t.output = null;
              t.hash = "";
              refresh();
            })
        .setNegativeButton(t("Cancel"), null)
        .show();
  }
  LinearLayout makeSummaryBar(String labelKey, boolean isLook) {
    LinearLayout bar = new LinearLayout(this);
    bar.setOrientation(LinearLayout.HORIZONTAL);
    bar.setGravity(Gravity.CENTER_VERTICAL);
    bar.setPadding(dp(12), dp(6), dp(12), dp(6));
    bar.setBackground(UiStyle.ripple(bar, getColor(R.color.card_surface), accentColor(), 12));
    TextView title = new TextView(this);
    text(title, labelKey);
    title.setTextSize(13);
    title.setTypeface(null, android.graphics.Typeface.BOLD);
    bar.addView(title, new LinearLayout.LayoutParams(dp(52), -2));
    TextView val = new TextView(this);
    val.setTextSize(13);
    val.setSingleLine(true);
    val.setEllipsize(android.text.TextUtils.TruncateAt.END);
    bar.addView(val, new LinearLayout.LayoutParams(0, -2, 1));
    TextView chev = new TextView(this);
    chev.setText("›");
    chev.setTextSize(18);
    bar.addView(chev, new LinearLayout.LayoutParams(-2, -2));
    bar.setTag(val);
    return bar;
  }

  void updateLookSummaries() {
    if (lookSummaryText != null) {
      String lumaStr;
      if ("identity".equals(current.lumaMode) ||
          ("mult".equals(current.lumaMode) && Math.abs(current.lumaMultiplier - 1.0) <= 0.005 && current.lumaColorBoost <= 0.0)) {
        lumaStr = t("Original (1.00×)");
      } else if ("nits".equals(current.lumaMode)) {
        lumaStr = Math.round(current.lumaTargetNits) + " nit · " +
            String.format(java.util.Locale.ROOT, "%.2f", current.lumaMidtoneFollow);
      } else {
        lumaStr = String.format(java.util.Locale.ROOT, "%.2f× · %.2f", current.lumaMultiplier, current.lumaMidtoneFollow);
      }
      String frameStr = t(current.photoFrame ? "Frame On" : "Frame Off");
      lookSummaryText.setText(lumaStr + " · " + frameStr);
    }
    if (exportSummaryText != null) {
      String fmt = t(Options.LABELS[current.format]);
      String xfer = current.format == Options.EXR ? (current.transfer == 1 ? " · FP32" : " · FP16") : current.format == 6 ? "" : (current.gainmap() ? " · Gain Map" : (current.transfer == 1 ? " · HLG" : " · PQ"));
      String q = current.format == 6 ? "" : (current.compressionFormat() ? (" · L" + current.quality) : (" · Q" + current.quality));
      exportSummaryText.setText(fmt + xfer + q);
    }
  }

  void openLookEditor() {
    AppModel.Source source = activeSource != null ? activeSource
        : (!model.sources.isEmpty() ? model.sources.get(0) : null);
    if (source != null && android.os.Build.VERSION.SDK_INT >= 34 &&
        getDisplay() != null && getDisplay().isHdr()) {
      try {
        Intent i = new Intent(this, HdrPreviewActivity.class)
            .setData(source.uri)
            .putExtra("source_id", source.id)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            .putExtra("open_editor", true)
            .putExtra("luma_mode", current.lumaMode)
            .putExtra("luma_target_nits", current.lumaTargetNits)
            .putExtra("luma_mult", current.lumaMultiplier)
            .putExtra("luma_bias", current.lumaMidtoneFollow)
            .putExtra("luma_color_boost", current.lumaColorBoost)
            .putExtra("photo_frame", current.photoFrame);
        startActivityForResult(i, LOOK_EDIT);
        return;
      } catch (Exception ignored) {}
    }
    LinearLayout box = new LinearLayout(this);
    box.setOrientation(LinearLayout.VERTICAL);
    box.setPadding(dp(20), dp(10), dp(20), dp(8));
    CheckBox pf = new CheckBox(this);
    text(pf, "Enable Photo Frame");
    pf.setChecked(current.photoFrame);
    box.addView(pf);
    TextView lbl = new TextView(this);
    lbl.setText(t("Multiplier") + ": " + String.format(java.util.Locale.ROOT, "%.2f×", current.lumaMultiplier));
    box.addView(lbl);
    SeekBar sb = new SeekBar(this);
    sb.setMax(775);
    sb.setProgress(Math.max(0, Math.min(775, (int) Math.round(current.lumaMultiplier * 100.0) - 25)));
    final double[] multVal = {current.lumaMultiplier};
    final boolean[] touched = {false};
    sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
      @Override public void onProgressChanged(SeekBar s, int p, boolean u) {
        if (!u) return;
        touched[0] = true;
        multVal[0] = (p + 25) / 100.0;
        lbl.setText(t("Multiplier") + ": " + String.format(java.util.Locale.ROOT, "%.2f×", multVal[0]));
      }
      @Override public void onStartTrackingTouch(SeekBar s) {}
      @Override public void onStopTrackingTouch(SeekBar s) {}
    });
    box.addView(sb);
    new AlertDialog.Builder(this)
        .setTitle(t("LOOK"))
        .setView(box)
        .setPositiveButton(t("Save"), (d, w) -> {
          current.photoFrame = pf.isChecked();
          if (touched[0]) {
            current.lumaMode = "mult";
            current.lumaMultiplier = multVal[0];
          }
          try { prefs.edit().putString("options_" + current.format, current.save().toString()).apply(); }
          catch (Exception ignored) {}
          updateLookSummaries();
        })
        .setNeutralButton(t("Reset"), (d, w) -> {
          current.lumaMode = "identity";
          current.lumaMultiplier = 1.0;
          current.lumaMidtoneFollow = 0.50;
          current.lumaColorBoost = 0.0;
          current.photoFrame = false;
          try { prefs.edit().putString("options_" + current.format, current.save().toString()).apply(); }
          catch (Exception ignored) {}
          updateLookSummaries();
        })
        .setNegativeButton(t("Cancel"), null)
        .show();
  }

  void applyModeUi() {
    if (outputArea != null) outputArea.setVisibility(View.VISIBLE);
    if (addToQueueBtn != null) addToQueueBtn.setVisibility(View.VISIBLE);
  }
  void previewTask(AppModel.Task t, int idx) {
    try {
      Intent i = new Intent(this, HdrPreviewActivity.class)
                     .setData(t.source.uri)
                     .putExtra("source_id", t.source.id)
                     .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                     .putExtra("options_json", t.options.save().toString())
                     .putExtra("source_name", t.source.name)
                     .putExtra("editing_task_index", idx)
                     .putExtra("task_color", t.interpretation.color)
                     .putExtra("task_version", t.interpretation.version)
                     .putExtra("start_chrome_visible", true)
                     .putExtra("luma_mode", t.options.lumaMode)
                     .putExtra("luma_target_nits", t.options.lumaTargetNits)
                     .putExtra("luma_mult", t.options.lumaMultiplier)
                     .putExtra("luma_bias", t.options.lumaMidtoneFollow)
                     .putExtra("luma_color_boost", t.options.lumaColorBoost)
                     .putExtra("photo_frame", t.options.photoFrame);
      startActivityForResult(i, LOOK_EDIT);
    } catch (Exception e) {
      toast("HDR preview unavailable: " + AppModel.message(e));
    }
  }
  void preview(AppModel.Source source) {
    try {
      if (gallery != null) gallery.releaseDetail();
      Options snap = current.copy();
      Intent i = new Intent(this, HdrPreviewActivity.class)
                     .setData(source.uri)
                     .putExtra("source_id", source.id)
                     .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                     .putExtra("options_json", snap.save().toString())
                     .putExtra("source_name", source.name)
                     .putExtra("editing_task_index", -1)
                     .putExtra("gallery", gallery != null)
                     .putExtra("start_chrome_visible", gallery != null)
                     .putExtra("luma_mode", snap.lumaMode)
                     .putExtra("luma_target_nits", snap.lumaTargetNits)
                     .putExtra("luma_mult", snap.lumaMultiplier)
                     .putExtra("luma_bias", snap.lumaMidtoneFollow)
                     .putExtra("luma_color_boost", snap.lumaColorBoost)
                     .putExtra("photo_frame", snap.photoFrame);
      startActivityForResult(i, LOOK_EDIT);
    } catch (Exception e) {
      toast("HDR preview unavailable: " + AppModel.message(e));
    }
  }
  void open(Uri u) {
    try {
      Intent i = new Intent(Intent.ACTION_VIEW)
                     .setDataAndType(u, getContentResolver().getType(u))
                     .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
      startActivity(Intent.createChooser(i, t("Open with")).putExtra(Intent.EXTRA_EXCLUDE_COMPONENTS,
          new ComponentName[]{new ComponentName(this,OpenImageActivity.class)}));
    } catch (Exception e) {
      toast("No app can open this document");
    }
  }
  void toast(String s) {
    Toast.makeText(this, t(s), Toast.LENGTH_LONG).show();
  }
  void editOptions(Options initial, AppModel.Task task) {
    new Editor(initial, task).show();
  }
  final class Editor {
    Options value;
    final AppModel.Task task;
    final HashMap<Integer, Options> drafts = new HashMap<>();
    LinearLayout panel;
    Spinner formatControl, transferControl, gamutControl, scaleControl,
        channelsControl, extractControl, compressionControl, depthControl, chromaControl;
    EditText qualityControl, suffixControl;
    SeekBar qualitySlider;
    CheckBox losslessControl, exifControl, xmpControl, frameControl, suffixCheck;
    boolean rebuilding;
    Editor(Options o, AppModel.Task t) {
      value = o.copy();
      task = t;
      if (t == null)
        value.useSuffix = prefs.getBoolean("useSuffixGlobal", value.useSuffix);
      drafts.put(value.format, value);
    }
    void show() {
      LinearLayout outer = new LinearLayout(MainActivity.this);
      outer.setOrientation(LinearLayout.VERTICAL);
      outer.setPadding(dp(20), dp(8), dp(20), dp(8));
      ScrollView scroll = new ScrollView(MainActivity.this);
      scroll.addView(outer);
      formatControl = new ChoiceSpinner(MainActivity.this, Options.formatLabels(), Options.formatRow(value.format));
      outer.addView(formatControl);
      panel = new LinearLayout(MainActivity.this);
      panel.setOrientation(LinearLayout.VERTICAL);
      outer.addView(panel);
      render();
      formatControl.setOnItemSelectedListener(
          new android.widget.AdapterView.OnItemSelectedListener() {
            public void onNothingSelected(android.widget.AdapterView<?> p) {}
            public void onItemSelected(android.widget.AdapterView<?> p, View v, int n, long id) {
              n = Options.formatId(n);
              if (n == value.format)
                return;
              try {
                read();
                drafts.put(value.format, value);
                Options previous = value;
                boolean suffixOn = value.useSuffix;
                value = drafts.containsKey(n) ? drafts.get(n) : Options.load(prefs, n);
                value.frame = previous.frame;
                value.useSuffix = suffixOn;
                value.carryCustomSuffixFrom(previous);
                render();
              } catch (Exception e) {
                toast(AppModel.message(e));
                formatControl.setSelection(Options.formatRow(value.format));
              }
            }
          });
      AlertDialog dialog = new AlertDialog.Builder(MainActivity.this)
                               .setTitle(t(task == null ? "Output settings" : "Edit queued task"))
                               .setView(scroll)
                               .setPositiveButton(t("Save"), null)
                               .setNeutralButton(t("Reset format"), null)
                               .setNegativeButton(t("Cancel"), null)
                               .create();
      dialog.setOnShowListener(x -> {
        dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
          try {
            read();
            if (task == null) {
              current = value.copy();
              prefs.edit()
                  .putInt("format", value.format)
                  .putBoolean("useSuffixGlobal", value.useSuffix)
                  .apply();
              for (Options d : drafts.values())
                prefs.edit().putString("options_" + d.format, d.save().toString()).apply();
              prefs.edit().putString("options_" + value.format, value.save().toString()).apply();
            } else {
              task.updateOptions(value);
            }
            dialog.dismiss();
            refresh();
            if (task == null) renderInline();
          } catch (Exception e) {
            toast(AppModel.message(e));
          }
        });
        dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(v -> {
          boolean suffixOn = value.useSuffix;
          FramePrefs oldFrame=value.frame;
          value = Options.defaults(value.format);
          value.frame=oldFrame;
          value.useSuffix = suffixOn;
          drafts.put(value.format, value);
          render();
        });
      });
      dialog.show();
    }
    Spinner spinner(String label, String[] choices, int index) {
      return spinner(panel, label, choices, index);
    }
    Spinner spinner(LinearLayout parent, String label, String[] choices, int index) {
      TextView l = new TextView(MainActivity.this);
      text(l, label);
      l.setTextSize(13);
      l.setPadding(0, dp(8), 0, dp(2));
      parent.addView(l);
      Spinner s = new ChoiceSpinner(MainActivity.this, choices, index);
      parent.addView(s, -1, -2);
      return s;
    }
    CheckBox check(String label, boolean b) {
      CheckBox c = new CheckBox(MainActivity.this);
      text(c, label);
      c.setChecked(b);
      panel.addView(c);
      return c;
    }
    EditText input(String label, String text, boolean number) {
      TextView l = new TextView(MainActivity.this);
      text(l, label);
      panel.addView(l);
      EditText e = new EditText(MainActivity.this);
      e.setSingleLine();
      if (number)
        e.setInputType(android.text.InputType.TYPE_CLASS_NUMBER);
      UiStyle.formField(e, landscapeLayout());
      e.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
      e.setText(text);
      panel.addView(e);
      return e;
    }
    void render() {
      rebuilding = true;
      panel.removeAllViews();
      transferControl = gamutControl = scaleControl = channelsControl =
          extractControl = compressionControl = depthControl = chromaControl = null;
      qualityControl = suffixControl = null;
      qualitySlider = null;
      losslessControl = exifControl = xmpControl = frameControl = suffixCheck = null;
      int f = value.format;
      boolean gm = value.gainmap();
      boolean hasTransfer = f == 1 || f == 3 || f == 5 || f == Options.HEIF;
      LinearLayout colorRow = hasTransfer ? row(panel) : panel;
      if (f == 0 || f == 1 || f == 2 || f == 3 || f == 5 || f == Options.HEIF) {
        boolean jpegOnlyGamut = f == 0;
        String[] labels = jpegOnlyGamut ? new String[] {"Display P3"}
            : gm ? GAIN_MAP_GAMUT_LABELS : DIRECT_GAMUT_LABELS;
        String[] codes = jpegOnlyGamut ? new String[] {"p3"}
            : gm ? GAIN_MAP_GAMUT_CODES : DIRECT_GAMUT_CODES;
        gamutControl = spinner(hasTransfer ? UiStyle.choiceCell(colorRow) : panel, "Gamut", labels,
            Math.max(0, Arrays.asList(codes).indexOf(value.gamut)));
      }
      if (hasTransfer) {
        String[] choices = (f == 3 || f == 5 || f == Options.HEIF) ? new String[] {"PQ / ST2084", "HLG", "Gain Map"}
                                              : new String[] {"PQ / ST2084", "HLG"};
        transferControl = spinner(UiStyle.choiceCell(colorRow), "HDR representation", choices, value.transfer);
        transferControl.setOnItemSelectedListener(
            new android.widget.AdapterView.OnItemSelectedListener() {
              public void onNothingSelected(android.widget.AdapterView<?> p) {}
              public void onItemSelected(android.widget.AdapterView<?> p, View v, int n, long id) {
                if (p != transferControl || rebuilding || n == value.transfer)
                  return;
                try {
                  int previousTransfer = value.transfer;
                  read();
                  value.transfer = previousTransfer;
                  value.applyTransfer(n);
                  render();
                } catch (Exception e) {
                  transferControl.setSelection(value.transfer);
                  toast(AppModel.message(e));
                }
              }
            });
      }
      if (value.hasEncoding()) {
        LinearLayout encodingRow = row(panel);
        depthControl = spinner(UiStyle.choiceCell(encodingRow), "Bit depth", value.depths(), value.depthIndex());
        chromaControl = spinner(UiStyle.choiceCell(encodingRow), "Chroma sampling", Options.CHROMA, value.chromaIndex());
        depthControl.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
          public void onNothingSelected(AdapterView<?> p) {}
          public void onItemSelected(AdapterView<?> p, View v, int n, long id) {
            if (p != depthControl || rebuilding || n == value.depthIndex()) return;
            value.suffix = suffixControl.getText().toString();
            value.setDepth(n);
            suffixControl.setText(value.suffix);
          }
        });
      }
      if (gm) {
        scaleControl = spinner("Gain map resolution", new String[] {"Quarter", "Half", "Full"},
            value.scale == 4       ? 0
                : value.scale == 1 ? 2
                                   : 1);
        if (f == 0)
          channelsControl =
              spinner("Gain map channels", new String[] {"Mono", "RGB"}, value.channels);
      }
      if (f == Options.EXR) {
        gamutControl = spinner("Gamut", Options.EXR_LABELS,
            Math.max(0, Arrays.asList(Options.EXR_CODES).indexOf(value.gamut)));
        transferControl = spinner("Precision", new String[]{"FP16","FP32"}, value.transfer);
      }
      if (f == 2 || f == Options.EXR) {
        if (f == 2) {
        TextView fixedTransfer = new TextView(MainActivity.this);
        text(fixedTransfer, "Transfer: PQ / ST2084");
        panel.addView(fixedTransfer);
        }
        compressionControl =
            spinner(f == 2 ? "TIFF compression" : "Compression", new String[] {"Deflate", "Uncompressed"}, value.compressed ? 0 : 1);
        compressionControl.setOnItemSelectedListener(
            new android.widget.AdapterView.OnItemSelectedListener() {
              public void onNothingSelected(android.widget.AdapterView<?> p) {}
              public void onItemSelected(android.widget.AdapterView<?> p, View v, int n, long id) {
                if (qualityControl != null)
                  qualityControl.setEnabled(n == 0);
                if (qualitySlider != null)
                  qualitySlider.setEnabled(n == 0);
              }
            });
      }
      if (f == 6) {
        extractControl = spinner(
            "Gain map export", new String[] {"Original", "PNG", "TIFF", "JPEG"}, value.extraction);
        extractControl.setOnItemSelectedListener(
            new android.widget.AdapterView.OnItemSelectedListener() {
              public void onNothingSelected(android.widget.AdapterView<?> p) {}
              public void onItemSelected(android.widget.AdapterView<?> p, View v, int n, long id) {
                if (qualityControl != null)
                  qualityControl.setEnabled(n == 3);
                if (qualitySlider != null)
                  qualitySlider.setEnabled(n == 3);
              }
            });
      }
      if (f == 3 || f == 4) {
        losslessControl = check("Lossless", value.lossless);
        losslessControl.setOnCheckedChangeListener((b, on) -> {
          if (qualityControl != null)
            qualityControl.setEnabled(!on);
          if (qualitySlider != null)
            qualitySlider.setEnabled(!on);
        });
      } else if (f == 1 || f == 2 || f == Options.EXR) {
        TextView fixed = new TextView(MainActivity.this);
        text(fixed, "Lossless");
        panel.addView(fixed);
      }
      qualityControl = input(value.compressionFormat() ? "Compression level (1–9)"
              : f == 0                                 ? "JPEG base and gain map quality (1–100)"
                                                       : "Quality (1–100)",
          Integer.toString(value.quality), true);
      qualityControl.setEnabled(((f != 2 && f != Options.EXR) || value.compressed) && (f != 6 || value.extraction == 3)
          && ((f != 3 && f != 4) || !value.lossless));
      qualitySlider = new SeekBar(MainActivity.this);
      qualitySlider.setMax(value.compressionFormat() ? 9 : 100);
      qualitySlider.setMin(1);
      qualitySlider.setProgress(value.quality);
      qualitySlider.setEnabled(qualityControl.isEnabled());
      panel.addView(qualitySlider);
      qualitySlider.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
        public void onStartTrackingTouch(SeekBar b) {}
        public void onStopTrackingTouch(SeekBar b) {}
        public void onProgressChanged(SeekBar b, int progress, boolean user) {
          if (user)
            qualityControl.setText(Integer.toString(progress));
        }
      });
      qualityControl.addTextChangedListener(new android.text.TextWatcher() {
        public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
        public void onTextChanged(CharSequence s, int start, int before, int count) {
          try {
            int n = Integer.parseInt(s.toString());
            if (n >= 1 && n <= qualitySlider.getMax())
              qualitySlider.setProgress(n);
          } catch (NumberFormatException ignored) {
          }
        }
        public void afterTextChanged(android.text.Editable e) {}
      });
      exifControl = check("Copy EXIF", !value.photoFrame && f != 6 && value.exif);
      xmpControl = check("Copy XMP", !value.photoFrame && f != 6 && value.xmp);
      frameControl = check("Frame", f != 6 && value.photoFrame);
      exifControl.setEnabled(!value.photoFrame && f != 6);
      xmpControl.setEnabled(!value.photoFrame && f != 6);
      frameControl.setEnabled(f != 6);
      frameControl.setOnCheckedChangeListener((btn, checked) -> {
        value.setFrameFromControls(checked, exifControl.isChecked(), xmpControl.isChecked());
        exifControl.setChecked(!checked && f != 6 && value.exif);
        xmpControl.setChecked(!checked && f != 6 && value.xmp);
        exifControl.setEnabled(!checked && f != 6);
        xmpControl.setEnabled(!checked && f != 6);
      });
      suffixCheck = check("Use suffix", value.useSuffix);
      suffixControl = input("Output suffix", value.suffix, false);
      rebuilding = false;
    }
    void read() {
      Options next = value.copy();
      int f = value.format;
      int q = Integer.parseInt(qualityControl.getText().toString());
      int max = value.compressionFormat() ? 9 : 100;
      if (q < 1 || q > max)
        throw new IllegalArgumentException("Value must be between 1 and " + max);
      next.quality = q;
      if (gamutControl != null) {
        boolean jpegOnlyGamut = f == 0;
        String[] codes = jpegOnlyGamut ? new String[] {"p3"}
            : value.gainmap() ? GAIN_MAP_GAMUT_CODES : DIRECT_GAMUT_CODES;
        next.setGamut((f == Options.EXR ? Options.EXR_CODES : codes)[gamutControl.getSelectedItemPosition()]);
      }
      if (depthControl != null) {
        next.setDepth(depthControl.getSelectedItemPosition());
        next.setChroma(chromaControl.getSelectedItemPosition());
      }
      if (transferControl != null)
        next.transfer = transferControl.getSelectedItemPosition();
      if (scaleControl != null)
        next.scale = new int[] {4, 2, 1}[scaleControl.getSelectedItemPosition()];
      if (channelsControl != null)
        next.channels = channelsControl.getSelectedItemPosition();
      if (extractControl != null)
        next.extraction = extractControl.getSelectedItemPosition();
      if (compressionControl != null)
        next.compressed = compressionControl.getSelectedItemPosition() == 0;
      if (losslessControl != null)
        next.lossless = losslessControl.isChecked();
      if (f != 6 && !value.photoFrame) {
        next.exif = exifControl.isChecked();
        next.xmp = xmpControl.isChecked();
      } else {
        next.exif = value.exif;
        next.xmp = value.xmp;
      }
      next.photoFrame = frameControl != null && frameControl.isChecked() && f != 6;
      next.useSuffix = suffixCheck.isChecked();
      next.suffix = suffixControl.getText().toString();
      if (!next.validSuffix())
        throw new IllegalArgumentException("Suffix contains an invalid character");
      value = next;
    }
  }
}
