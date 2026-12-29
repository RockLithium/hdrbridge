package org.hdrbridge;

import android.app.AlertDialog;
import android.app.Dialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.net.Uri;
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
  private final boolean landscape;
  final FramePrefs frame = new FramePrefs();
  private final Spinner language;
  final Spinner appearance;
  private final android.content.SharedPreferences prefs;
  private final String originalLanguage;
  final Spinner format;
  final Spinner resolution;
  private final Spinner baseCurve;
  private final CheckBox keepBase;
  private final Button apply, reset;
  private final TextView[] tabs=new TextView[4];
  private final ScrollView[] pages=new ScrollView[4];
  private final FramePicker picker;
  int page;
  void selectPage(int index) {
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
  void saveDraft(android.os.Bundle state) {
    state.putLong("settingsFrame",frame.pack());
    state.putInt("settingsPage",page);
    state.putInt("settingsResolution", resolution.getSelectedItemPosition());
    state.putInt("settingsFormat", format.getSelectedItemPosition());
    state.putString("settingsLanguage", UiStrings.language(host));
    state.putInt("settingsAppearance", appearance.getSelectedItemPosition());
    state.putInt("settingsBaseCurve", baseCurve.getSelectedItemPosition());
    state.putBoolean("settingsKeepBase", keepBase.isChecked());
  }
  void restore(android.os.Bundle state) {
    resolution.setSelection(state.getInt("settingsResolution"));
    format.setSelection(state.getInt("settingsFormat"));
    appearance.setSelection(state.getInt("settingsAppearance", appearance.getSelectedItemPosition()));
    baseCurve.setSelection(state.getInt("settingsBaseCurve", baseCurve.getSelectedItemPosition()));
    keepBase.setChecked(state.getBoolean("settingsKeepBase", keepBase.isChecked()));
    frame.unpack(state.getLong("settingsFrame",frame.pack()));
    picker.build();
    selectPage(state.getInt("settingsPage",0));
    refresh();
  }

  SettingsPage(MainActivity activity, boolean fp32, boolean animate) {
    super(activity, R.style.AppTheme);
    host = activity;
    prefs = host.getSharedPreferences(UiStrings.PREFERENCES, 0);
    originalLanguage = UiStrings.language(host.getApplicationContext());
    landscape = host.landscapeLayout();
    getWindow().setWindowAnimations(animate ? R.style.SettingsMotion : R.style.SettingsRestored);
    LinearLayout root = new LinearLayout(host);
    root.setFitsSystemWindows(true);
    root.setOrientation(LinearLayout.VERTICAL);
    setContentView(root);
    panel = new LinearLayout(host);
    panel.setGravity(Gravity.CENTER_VERTICAL);
    panel.setPadding(dp(20), dp(8), dp(20), 0);
    root.addView(panel, -1, -2);
    TextView title = label("Settings");
    title.setTextSize(landscape ? 18 : 20);
    title.setPadding(0, 0, 0, 0);
    title.setLayoutParams(new LinearLayout.LayoutParams(0, -2, 1));
    reset = action("Reset settings", () -> new AlertDialog.Builder(host)
        .setTitle(host.t("Reset settings?"))
        .setMessage(host.t("Restore defaults for all settings tabs."))
        .setNegativeButton(host.t("Cancel"), null)
        .setPositiveButton(host.t("Reset"), (dialog, which) -> resetDraft()).show());
    reset.setLayoutParams(new LinearLayout.LayoutParams(-2, dp(landscape ? 32 : 36)));
    reset.setPadding(dp(12), 0, dp(12), 0);
    reset.setTag("settings_reset");
    LinearLayout body=new LinearLayout(host);
    body.setOrientation(landscape?LinearLayout.HORIZONTAL:LinearLayout.VERTICAL);
    root.addView(body,new LinearLayout.LayoutParams(-1,0,1));
    LinearLayout nav=new LinearLayout(host);
    nav.setOrientation(landscape?LinearLayout.VERTICAL:LinearLayout.HORIZONTAL);
    nav.setPadding(dp(10),dp(4),dp(10),dp(4));
    if(landscape) {
      ScrollView rail=new ScrollView(host);
      rail.addView(nav);
      body.addView(rail,dp(164),-1);
    } else {
      HorizontalScrollView strip=new HorizontalScrollView(host);
      strip.setHorizontalScrollBarEnabled(false);
      strip.addView(nav);
      body.addView(strip,-1,-2);
    }
    FrameLayout deck=new FrameLayout(host);
    body.addView(deck,new LinearLayout.LayoutParams(landscape?0:-1,landscape?-1:0,1));
    String[] sections={"General","Processing","Photo Frame","About"};
    for(int i=0;i<sections.length;i++) {
      final int index=i;
      TextView tab=tabs[i]=new TextView(host);
      host.text(tab,sections[i]);
      tab.setGravity(Gravity.CENTER_VERTICAL|(landscape?Gravity.START:Gravity.CENTER_HORIZONTAL));
      tab.setPadding(dp(12),0,dp(12),0);
      tab.setTextSize(14);
      tab.setSingleLine();
      tab.setOnClickListener(v->selectPage(index));
      nav.addView(tab,landscape?-1:-2,dp(42));
      pages[i]=new ScrollView(host);
      deck.addView(pages[i],-1,-1);
    }
    selectPage(0);
    panel=column(0);
    language = choice("Language", UiStrings.LANGUAGE_NAMES, UiStrings.indexOf(UiStrings.language(host)));
    language.setTag("settings_language");
    appearance = choice("Appearance", new String[]{"System", "Light", "Dark"},
        host.appearance);
    panel=column(1);
    format = choice("Working format", new String[]{"Rec.2020 PQ16", "Rec.2020 Linear FP32"}, fp32 ? 1 : 0);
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
    picker=new FramePicker(host,frame,true,null,this::refresh);
    panel.addView(picker,-1,-2);
    panel = new LinearLayout(host);
    panel.setPadding(dp(20),0,dp(20),dp(12));
    root.addView(panel,-1,-2);
    action("Cancel", () -> finish(false, null));
    apply = action("Save", () -> finish(true, null));
    apply.setTag("settings_save");
    UiStyle.button(apply, R.color.primary_container, R.color.on_primary_container);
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
        if (!isShowing()) return;
        if (parent == language) {
          String tag = UiStrings.tagAt(position);
          if (!tag.equals(UiStrings.language(host))) {
            previewLanguage(tag);
            picker.build();
          }
        } else if (parent == appearance) {
          host.previewAppearance(position);
        }
        refresh();
      }
    };
    language.setOnItemSelectedListener(listener);
    appearance.setOnItemSelectedListener(listener);
    format.setOnItemSelectedListener(listener);
    resolution.setOnItemSelectedListener(listener);
    baseCurve.setOnItemSelectedListener(listener);
    keepBase.setOnCheckedChangeListener((button, checked) -> refresh());
    refresh();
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

  private void previewLanguage(String tag) {
    host.setLanguage(tag);
    ((ArrayAdapter<?>) baseCurve.getAdapter()).notifyDataSetChanged();
    ((ArrayAdapter<?>) resolution.getAdapter()).notifyDataSetChanged();
    ((ArrayAdapter<?>) appearance.getAdapter()).notifyDataSetChanged();
  }

  private void resetDraft() {
    if (host.model.running) return;
    java.util.Locale locale = android.content.res.Resources.getSystem().getConfiguration().getLocales().get(0);
    String tag = UiStrings.defaultLanguage(locale);
    language.setSelection(UiStrings.indexOf(tag));
    format.setSelection(0);
    resolution.setSelection(0);
    baseCurve.setSelection(0);
    keepBase.setChecked(false);
    frame.unpack(new FramePrefs().pack());
    // Hidden General controls may defer selection callbacks until the next layout.
    previewLanguage(tag);
    picker.build();
    appearance.setSelection(0);
    refresh();
    if (pages[0].getVisibility() == View.GONE) host.previewAppearance(0);
  }

  void refresh() {
    reset.setEnabled(!host.model.running);
    boolean fp = format.getSelectedItemPosition() == 1;
    format.setEnabled(!host.model.running);
    format.setAlpha(host.model.running ? .5f : 1f);
    apply.setEnabled(!host.model.running || fp == host.model.fp32);
  }

  boolean dirty() {
    return frame.changed(prefs) || !originalLanguage.equals(UiStrings.tagAt(language.getSelectedItemPosition()))
        || keepBase.isChecked() != prefs.getBoolean("preserve_sdr_base", false)
        || (baseCurve.getSelectedItemPosition() == 1) != prefs.getBoolean("reinhard_base", false)
        || resolution.getSelectedItemPosition() != prefs.getInt("scope_resolution", 0)
        || appearance.getSelectedItemPosition() != prefs.getInt("appearance", 0)
        || (format.getSelectedItemPosition() == 1) != host.model.fp32;
  }

  @Override public void cancel() {
    if (dirty()) confirm(null);
    else finish(false, null);
  }

  void confirm(Runnable after) {
    new AlertDialog.Builder(host).setMessage(host.t("Save changes to settings?"))
        .setNeutralButton(host.t("Cancel"), null)
        .setNegativeButton(host.t("Discard"), (d, i) -> finish(false, after))
        .setPositiveButton(host.t("Save"), (d, i) -> finish(true, after)).show();
  }

  private void finish(boolean save, Runnable after) {
    boolean changed = false;
    if (save && dirty()) {
      boolean fp = format.getSelectedItemPosition() == 1;
      synchronized (host.model) {
        changed = host.model.fp32 != fp;
        if (changed && host.model.running) return;
        host.model.fp32 = fp;
      }
      frame.store(prefs);
      String lang = UiStrings.tagAt(language.getSelectedItemPosition());
      host.setLanguage(lang);
      prefs.edit().putString(UiStrings.LANGUAGE, lang)
          .putBoolean("preserve_sdr_base", keepBase.isChecked())
          .putBoolean("reinhard_base", baseCurve.getSelectedItemPosition() == 1)
          .putInt("scope_resolution", resolution.getSelectedItemPosition())
          .putInt("appearance", appearance.getSelectedItemPosition())
          .putBoolean("linear_fp32", fp).apply();
      ConversionService.refreshNotification(host);
      host.updates.refreshNotificationLanguage();
    } else host.setLanguage(originalLanguage);
    host.previewLanguage = null;
    dismiss();
    host.settingsDialog = null;
    if (host.appearance == prefs.getInt("appearance", 0)) host.maybeOfferUpdate();
    host.previewAppearance(prefs.getInt("appearance", 0));
    if (after != null) after.run();
    if (changed) {
      host.model.executor.execute(NativeBridge::clearCache);
      if (after == null && host.activeSource != null) host.model.inspect(host.activeSource);
    }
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
