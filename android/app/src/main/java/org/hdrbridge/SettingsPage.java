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
  private final Spinner language;
  final Spinner appearance;
  private final android.content.SharedPreferences prefs;
  private final String originalLanguage;
  final Spinner format;
  private final TextView hint;
  private final Button apply;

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
    panel = root;
    TextView title = label("Settings");
    title.setTextSize(landscape ? 18 : 20);
    title.setPadding(dp(20), dp(16), dp(20), dp(6));
    LinearLayout columns = new LinearLayout(host);
    root.addView(columns, new LinearLayout.LayoutParams(-1, 0, 1));
    panel = column(columns, false);
    language = choice("Language", new String[]{"English", "简体中文"}, UiStrings.chinese(host) ? 1 : 0);
    language.setTag("settings_language");
    appearance = choice("Appearance", new String[]{"System", "Light", "Dark"},
        host.appearance);
    format = choice("Working format", new String[]{"Rec.2020 PQ16", "Rec.2020 Linear FP32"}, fp32 ? 1 : 0);
    hint = label("");
    hint.setTextSize(14);
    hint.setTextColor(host.getColor(R.color.muted_text));
    LinearLayout content = panel;
    panel = new LinearLayout(host);
    content.addView(panel, -1, -2);
    action("Cancel", () -> finish(false, null));
    apply = action("Save", () -> finish(true, null));
    apply.setTag("settings_save");
    UiStyle.button(apply, R.color.primary_container, R.color.on_primary_container);
    panel = content;
    if (landscape) panel = column(columns, true);
    else {
      View divider = new View(host);
      divider.setBackgroundColor(host.getColor(R.color.muted_text));
      divider.setAlpha(.25f);
      LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(-1, dp(1));
      params.topMargin = dp(16);
      panel.addView(divider, params);
    }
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
          host.setLanguage(position == 1 ? "zh-CN" : "en");
          ((ArrayAdapter<?>) appearance.getAdapter()).notifyDataSetChanged();
        } else if (parent == appearance) {
          host.previewAppearance(position);
        }
        refresh();
      }
    };
    language.setOnItemSelectedListener(listener);
    appearance.setOnItemSelectedListener(listener);
    format.setOnItemSelectedListener(listener);
    refresh();
  }

  private LinearLayout column(LinearLayout columns, boolean right) {
    ScrollView scroll = new ScrollView(host);
    columns.addView(scroll, new LinearLayout.LayoutParams(0, -1, 1));
    LinearLayout content = new LinearLayout(host);
    content.setOrientation(LinearLayout.VERTICAL);
    content.setPadding(dp(right ? 8 : 20), 0, dp(landscape && !right ? 8 : 20), dp(16));
    scroll.addView(content);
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

  void refresh() {
    boolean fp = format.getSelectedItemPosition() == 1;
    format.setEnabled(!host.model.running);
    format.setAlpha(host.model.running ? .5f : 1f);
    apply.setEnabled(dirty() && (!host.model.running || fp == host.model.fp32));
    host.text(hint, fp ? "Retains negative and extended RGB values. Working pixels use twice the memory."
                       : "16-bit PQ pixels use less memory.");
  }

  boolean dirty() {
    return !originalLanguage.equals(language.getSelectedItemPosition() == 1 ? "zh-CN" : "en")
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
    if (save) {
      boolean fp = format.getSelectedItemPosition() == 1;
      synchronized (host.model) {
        changed = host.model.fp32 != fp;
        if (changed && host.model.running) return;
        host.model.fp32 = fp;
      }
      String lang = language.getSelectedItemPosition() == 1 ? "zh-CN" : "en";
      host.setLanguage(lang);
      prefs.edit().putString(UiStrings.LANGUAGE, lang)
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
