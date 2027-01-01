package org.hdrbridge;

import android.app.AlertDialog;
import android.app.Dialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.net.Uri;
import android.os.Build;
import android.view.Gravity;
import android.view.View;
import android.widget.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;

final class SettingsPage extends Dialog {
  private final MainActivity host;
  private LinearLayout panel;
  private boolean landscape;
  private final LinearLayout body, nav;
  private final FrameLayout deck;
  private final TextView title;
  final FramePrefs frame = new FramePrefs();
  private final Spinner language;
  final Spinner appearance;
  private final android.content.SharedPreferences prefs;
  private final View back;
  private boolean resetting;
  final Spinner format;
  final Spinner resolution;
  private final Spinner baseCurve;
  private final Spinner cacheLimit;
  private final Button clearCache;
  private final CheckBox keepBase;
  private final Button reset;
  private static final String[] SECTIONS = {"General", "Processing", "Photo Frame", "About"};
  private final TextView[] tabs = new TextView[SECTIONS.length];
  private final ScrollView[] pages = new ScrollView[SECTIONS.length];
  private final FramePicker picker;
  int page;
  void selectPage(int index) {
    if(Build.VERSION.SDK_INT>=34 && (index==2 || page==2)) {
      boolean hdr=index==2 && host.getDisplay()!=null && host.getDisplay().isHdr();
      getWindow().setColorMode(hdr ? ActivityInfo.COLOR_MODE_HDR : ActivityInfo.COLOR_MODE_DEFAULT);
    }
    page=index;
    for(int i=0;i<tabs.length;i++) {
      boolean active=i==index;
      pages[i].setVisibility(active?View.VISIBLE:View.GONE);
      tabs[i].setSelected(active);
      tabs[i].setTextColor(host.getColor(active?R.color.on_primary_container:R.color.button_text));
      tabs[i].setBackground(active?UiStyle.shape(tabs[i],host.getColor(R.color.primary_container),12):null);
      if(active) tabs[i].post(()->tabs[index].requestRectangleOnScreen(
          new android.graphics.Rect(0,0,tabs[index].getWidth(),tabs[index].getHeight())));
    }
  }
  SettingsPage(MainActivity activity, boolean fp32, boolean animate) {
    super(activity, R.style.AppTheme);
    host = activity;
    prefs = host.getSharedPreferences(UiStrings.PREFERENCES, 0);
    landscape = host.landscapeLayout();
    getWindow().setWindowAnimations(animate ? R.style.SettingsMotion : R.style.SettingsRestored);
    LinearLayout root = new LinearLayout(host);
    root.setFitsSystemWindows(true);
    root.setOrientation(LinearLayout.VERTICAL);
    setContentView(root);
    panel = new LinearLayout(host);
    panel.setGravity(Gravity.CENTER_VERTICAL);
    panel.setPadding(dp(4), dp(6), dp(16), 0);
    root.addView(panel, -1, -2);
    back = Gallery.icon(host, "back", "Back", this::cancel, host.getColor(R.color.button_text));
    panel.addView(back, dp(48), dp(44));
    title = label("Settings");
    title.setTextSize(landscape ? 18 : 20);
    title.setPadding(0, 0, 0, 0);
    title.setSingleLine();
    title.setAutoSizeTextTypeUniformWithConfiguration(13, landscape ? 18 : 20, 1, android.util.TypedValue.COMPLEX_UNIT_SP);
    title.setLayoutParams(new LinearLayout.LayoutParams(0, -2, 1));
    reset = action("Reset settings", () -> new AlertDialog.Builder(host)
        .setTitle(host.t("Reset settings?"))
        .setMessage(host.t("Restore defaults for all settings tabs."))
        .setNegativeButton(host.t("Cancel"), null)
        .setPositiveButton(host.t("Reset"), (dialog, which) -> resetAll()).show());
    reset.setLayoutParams(new LinearLayout.LayoutParams(-2, dp(landscape ? 32 : 36)));
    reset.setPadding(dp(12), 0, dp(12), 0);
    reset.setTag("settings_reset");
    body=new LinearLayout(host);
    root.addView(body,new LinearLayout.LayoutParams(-1,0,1));
    nav=new LinearLayout(host);
    nav.setPadding(dp(10),dp(4),dp(10),dp(4));
    deck=new FrameLayout(host);
    body.addView(deck);
    for(int i=0;i<SECTIONS.length;i++) {
      final int index=i;
      TextView tab=tabs[i]=new TextView(host);
      host.text(tab,SECTIONS[i]);
      tab.setAutoSizeTextTypeUniformWithConfiguration(10,14,1,android.util.TypedValue.COMPLEX_UNIT_SP);
      tab.setTextSize(14);
      tab.setSingleLine();
      tab.setOnClickListener(v->selectPage(index));
      nav.addView(tab,landscape?-1:dp(80),dp(42));
      pages[i]=new ScrollView(host);
      deck.addView(pages[i],-1,-1);
    }
    layoutTabs();
    selectPage(0);
    panel=column(0);
    language = choice("Language", UiStrings.LANGUAGE_NAMES, UiStrings.indexOf(UiStrings.language(host)));
    language.setTag("settings_language");
    appearance = choice("Appearance", new String[]{"System", "Light", "Dark"},
        prefs.getInt("appearance", 0));
    cacheLimit = choice("Thumbnail cache", PickerCache.LABELS, PickerCache.limit(host));
    clearCache = action("Clear thumbnails", () -> updateUsage(true));
    updateUsage(false);
    panel=column(1);
    format = choice("Working format", AppModel.WORKING_FORMATS, fp32 ? 1 : 0);
    resolution = choice("Scope resolution", new String[]{"Auto", "Low", "Medium", "High"},
        prefs.getInt("scope_resolution", 0));
    baseCurve = choice("SDR base", new String[]{"Adaptive", "Reinhard"},
        prefs.getBoolean("reinhard_base", false) ? 1 : 0);
    keepBase = new CheckBox(host);
    host.text(keepBase, "Preserve SDR base");
    keepBase.setTextColor(host.getColor(R.color.button_text));
    keepBase.setChecked(prefs.getBoolean("preserve_sdr_base", false));
    panel.addView(keepBase, -1, dp(44));
    panel=column(2);
    frame.load(prefs);
    picker=new FramePicker(host,frame,true,null,() -> frame.store(prefs));
    panel.addView(picker,-1,-2);
    panel=column(3);
    label("HDR Bridge  " + host.fullVersion);
    action("Check for updates", host::openUpdates);
    action("GitHub", () -> {
      try {
        host.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/RockLithium/hdrbridge")));
      } catch (ActivityNotFoundException e) { host.toast(AppModel.message(e)); }
    });
    action("Third-party licenses", this::licenses);
    AdapterView.OnItemSelectedListener listener = new AdapterView.OnItemSelectedListener() {
      public void onNothingSelected(AdapterView<?> parent) {}
      public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
        if (parent.getSelectedItemPosition() == position) applyChanges();
      }
    };
    language.setOnItemSelectedListener(listener);
    appearance.setOnItemSelectedListener(listener);
    format.setOnItemSelectedListener(listener);
    resolution.setOnItemSelectedListener(listener);
    baseCurve.setOnItemSelectedListener(listener);
    cacheLimit.setOnItemSelectedListener(listener);
    keepBase.setOnCheckedChangeListener((button, checked) -> applyChanges());
    refresh();
  }

  void configure(boolean land) {
    if (landscape == land) return;
    landscape = land;
    title.setAutoSizeTextTypeUniformWithConfiguration(13, land ? 18 : 20, 1, android.util.TypedValue.COMPLEX_UNIT_SP);
    reset.getLayoutParams().height = dp(land ? 32 : 36);
    reset.requestLayout();
    ((FrameLayout)nav.getParent()).removeView(nav);
    body.removeViewAt(0);
    layoutTabs();
    picker.build();
    selectPage(page);
  }

  private void layoutTabs() {
    body.setOrientation(landscape ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
    nav.setOrientation(landscape ? LinearLayout.VERTICAL : LinearLayout.HORIZONTAL);
    deck.setLayoutParams(new LinearLayout.LayoutParams(landscape ? 0 : -1, landscape ? -1 : 0, 1));
    for (TextView tab : tabs) {
      tab.setGravity(Gravity.CENTER_VERTICAL|(landscape?Gravity.START:Gravity.CENTER_HORIZONTAL));
      int gap = dp(landscape ? 12 : 3);
      tab.setPadding(gap,0,gap,0);
      tab.getLayoutParams().width = landscape ? -1 : dp(80);
    }
    if(landscape) {
      ScrollView rail=new ScrollView(host);
      rail.addView(nav);
      body.addView(rail,0,new LinearLayout.LayoutParams(dp(164),-1));
    } else {
      HorizontalScrollView strip=new HorizontalScrollView(host);
      strip.setHorizontalScrollBarEnabled(false);
      strip.addView(nav);
      strip.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
        int width = Math.max(dp(80), (r - l - nav.getPaddingLeft() - nav.getPaddingRight()) / tabs.length);
        for (TextView tab : tabs) {
          if (tab.getLayoutParams().width == width) continue;
          tab.getLayoutParams().width = width;
          tab.requestLayout();
        }
      });
      body.addView(strip,0,new LinearLayout.LayoutParams(-1,-2));
    }
  }

  private void updateUsage(boolean clear) {
    clearCache.setEnabled(false);
    PickerCache store = PickerCache.get(host);
    PickerCache.IO.execute(() -> {
      if (clear) store.clear();
      long bytes = store.usage();
      host.runOnUiThread(() -> {
        if (!isShowing()) return;
        String size = android.text.format.Formatter.formatShortFileSize(host, bytes);
        host.text(clearCache, "Clear thumbnails (%s)", size);
        clearCache.setEnabled(bytes > 0);
      });
    });
  }

  private LinearLayout column(int index) {
    LinearLayout content = new LinearLayout(host);
    content.setOrientation(LinearLayout.VERTICAL);
    content.setPadding(dp(20),dp(8),dp(20),dp(16));
    pages[index].addView(content);
    return content;
  }

  private int dp(int value) { return host.dp(value); }

  private TextView label(String name) {
    TextView label = new TextView(host);
    host.text(label, name);
    label.setTextColor(host.getColor(R.color.button_text));
    label.setTextSize(16);
    label.setPadding(0, dp(14), 0, dp(6));
    panel.addView(label);
    return label;
  }

  private Spinner choice(String name, String[] items, int selection) {
    TextView heading = label(name);
    heading.setTextSize(13);
    heading.setPadding(0, dp(8), 0, dp(2));
    Spinner spinner = new ChoiceSpinner(host, items, selection);
    spinner.setId(View.generateViewId());
    heading.setLabelFor(spinner.getId());
    panel.addView(spinner, -1, -2);
    return spinner;
  }

  private Button action(String name, Runnable run) {
    Button button = new Button(host);
    host.text(button, name);
    button.setGravity(Gravity.CENTER);
    button.setPadding(dp(6), 0, dp(6), 0);
    button.setOnClickListener(v -> run.run());
    UiStyle.button(button, R.color.card_surface, R.color.button_text);
    LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, dp(landscape ? 32 : 36));
    if (panel.getOrientation() == LinearLayout.HORIZONTAL) {
      lp.width = 0;
      lp.weight = 1;
      if (panel.getChildCount() > 0) lp.leftMargin = dp(8);
    }
    lp.topMargin = dp(8);
    panel.addView(button, lp);
    return button;
  }

  private void resetAll() {
    if (host.model.running) return;
    resetting = true;
    java.util.Locale locale = android.content.res.Resources.getSystem().getConfiguration().getLocales().get(0);
    language.setSelection(UiStrings.indexOf(UiStrings.defaultLanguage(locale)));
    appearance.setSelection(0);
    format.setSelection(0);
    resolution.setSelection(0);
    cacheLimit.setSelection(PickerCache.DEFAULT);
    baseCurve.setSelection(0);
    keepBase.setChecked(false);
    frame.unpack(new FramePrefs().pack());
    frame.store(prefs);
    picker.build();
    resetting = false;
    applyChanges();
  }

  void refresh() {
    reset.setEnabled(!host.model.running);
    format.setEnabled(!host.model.running);
    format.setAlpha(host.model.running ? .5f : 1f);
  }

  private void applyChanges() {
    if (resetting || !isShowing()) return;
    String lang = UiStrings.tagAt(language.getSelectedItemPosition());
    boolean languageChanged = !lang.equals(UiStrings.language(host));
    boolean cacheChanged = cacheLimit.getSelectedItemPosition() != PickerCache.limit(host);
    int mode = appearance.getSelectedItemPosition();
    boolean themeChanged = mode != prefs.getInt("appearance", 0);
    boolean fp = format.getSelectedItemPosition() == 1;
    boolean precisionChanged = host.model.fp32 != fp && host.model.setWorkingFormat(fp);
    if (fp != host.model.fp32) format.setSelection(host.model.fp32 ? 1 : 0);
    if (!languageChanged && !cacheChanged && !themeChanged && !precisionChanged
        && keepBase.isChecked() == prefs.getBoolean("preserve_sdr_base", false)
        && (baseCurve.getSelectedItemPosition() == 1) == prefs.getBoolean("reinhard_base", false)
        && resolution.getSelectedItemPosition() == prefs.getInt("scope_resolution", 0)) return;
    prefs.edit().putInt(PickerCache.SETTING, cacheLimit.getSelectedItemPosition())
        .putBoolean("preserve_sdr_base", keepBase.isChecked())
        .putBoolean("reinhard_base", baseCurve.getSelectedItemPosition() == 1)
        .putInt("scope_resolution", resolution.getSelectedItemPosition())
        .putInt("appearance", mode).apply();
    if (languageChanged) {
      host.setLanguage(lang);
      back.setContentDescription(host.t("Back"));
      picker.build();
      ConversionService.refreshNotification(host);
      host.updates.refreshNotificationLanguage();
    }
    if (cacheChanged) {
      PickerCache.get(host).setLimit(PickerCache.limit(host));
      updateUsage(false);
    }
    if (host.gallery != null && (cacheChanged || languageChanged))
      host.gallery.settingsChanged(languageChanged);
    if (precisionChanged) {
      host.model.executor.execute(NativeBridge::clearCache);
      if (host.activeSource != null) host.model.inspect(host.activeSource);
    }
    if (themeChanged) host.recreate();
  }

  @Override public void cancel() {
    applyChanges();
    super.cancel();
    host.settingsDialog = null;
    host.maybeOfferUpdate();
  }

  private void licenses() {
    try {
      ArrayList<String> names = new ArrayList<>(Arrays.asList(host.getAssets().list("licenses")));
      names.add("Roboto-LICENSE.txt");
      new AlertDialog.Builder(host).setTitle(host.t("Third-party licenses"))
          .setItems(names.toArray(new String[0]), (d, i) -> showLicense(names.get(i))).show();
    } catch (IOException e) { host.toast(AppModel.message(e)); }
  }

  private void showLicense(String name) {
    String path = (name.equals("Roboto-LICENSE.txt") ? "fonts/" : "licenses/") + name;
    try (BufferedReader reader = new BufferedReader(new InputStreamReader(
        host.getAssets().open(path), StandardCharsets.UTF_8))) {
      StringBuilder body = new StringBuilder();
      for (String line; (line = reader.readLine()) != null;) body.append(line).append('\n');
      new AlertDialog.Builder(host).setTitle(name).setMessage(body)
          .setPositiveButton(host.t("Close"), null).show();
    } catch (IOException e) { host.toast(AppModel.message(e)); }
  }
}
