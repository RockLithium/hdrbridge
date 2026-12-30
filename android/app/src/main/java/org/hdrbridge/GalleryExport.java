package org.hdrbridge;

import android.app.*;
import android.os.Bundle;
import android.view.*;
import android.widget.*;
import java.util.*;
import org.json.*;

final class GalleryExport extends Dialog {
  private final MainActivity host;
  private final ArrayList<AppModel.Source> sources;
  private final Map<Integer, Options> drafts = new HashMap<>();
  private ExportForm form;
  private LinearLayout body;
  private TextView heading;
  private TextView folder;
  private int pending;

  GalleryExport(MainActivity host, ArrayList<AppModel.Source> sources, Options draft) {
    super(host, R.style.AppTheme);
    this.host = host;
    this.sources = sources;
    getWindow().setWindowAnimations(R.style.SettingsMotion);
    setOnDismissListener(d -> { if (host.exportDialog == this) host.exportDialog = null; });
    draft.frame.load(host.getSharedPreferences(UiStrings.PREFERENCES, 0));
    build(draft);
  }

  private void build(Options draft) {
    boolean land = host.landscapeLayout();
    LinearLayout outer = new LinearLayout(host);
    outer.setFitsSystemWindows(true);
    outer.setOrientation(LinearLayout.VERTICAL);
    setContentView(outer);
    body = new LinearLayout(host);
    body.setOrientation(LinearLayout.VERTICAL);
    body.setPadding(host.dp(20), host.dp(land ? 6 : 14), host.dp(20), host.dp(land ? 10 : 18));
    outer.addView(body, -1, -1);
    LinearLayout header = host.row(body);
    header.setGravity(Gravity.CENTER_VERTICAL);
    heading = new TextView(host);
    heading.setTextSize(land ? 18 : 20);
    heading.setText(host.t("Export") + "  ·  " + sources.size());
    header.addView(heading, Gallery.weight(-2));
    TextView reset = host.gallery.button(host.t("Reset settings"), this::reset);
    reset.setTag("reset_settings");
    reset.setAutoSizeTextTypeWithDefaults(TextView.AUTO_SIZE_TEXT_TYPE_NONE);
    reset.setTextSize(14);
    header.addView(reset, -2, host.dp(36));
    folder = host.gallery.button("", () -> { pending = 0; host.pickFolder(); });
    folder.setCompoundDrawablesRelativeWithIntrinsicBounds(R.drawable.folder, 0, 0, 0);
    folder.setCompoundDrawablePadding(host.dp(6));
    folder.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
    folder.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
    body.addView(folder, -1, host.dp(land ? 32 : 40));
    form = new ExportForm(host, land, body, draft, drafts, changed -> {}, false,
        this::dismiss, () -> submit(false), () -> submit(true));
    refresh();
  }

  void configure(boolean land) {
    body.setPadding(host.dp(20), host.dp(land ? 6 : 14), host.dp(20), host.dp(land ? 10 : 18));
    heading.setTextSize(land ? 18 : 20);
    folder.getLayoutParams().height = host.dp(land ? 32 : 40);
    form.configure(land);
  }

  private void reset() {
    new AlertDialog.Builder(host).setTitle(host.t("Reset output settings?"))
        .setMessage(host.t("Restore defaults for all output formats."))
        .setNegativeButton(host.t("Cancel"), null)
        .setPositiveButton(host.t("Reset"), (d, which) -> {
          host.resetOutputSettings();
          drafts.clear();
          Options draft = host.current.copy();
          draft.frame.load(host.getSharedPreferences(UiStrings.PREFERENCES, 0));
          build(draft);
        }).show();
  }

  void refresh() {
    folder.setText(host.folder == null ? host.t("Choose output folder") :
        host.tf("Save to: %s", host.folderName(host.folder)));
    form.start.setEnabled(!host.model.running && !host.model.updateInstalling);
  }

  void folderChosen() {
    int action = pending;
    pending = 0;
    refresh();
    if (action != 0) submit(action == 2);
  }

  private void submit(boolean now) {
    Options options = form.exportDraft;
    if (!options.validSuffix()) {
      host.toast("Suffix contains an invalid character");
      return;
    }
    if (host.folder == null) {
      pending = now ? 2 : 1;
      host.pickFolder();
      return;
    }
    host.current = options.copy();
    host.saveCurrent();
    List<AppModel.Task> batch = new ArrayList<>();
    for (AppModel.Source source : sources)
      batch.add(new AppModel.Task(source, options.copy(), host.folder));
    synchronized (host.model) { host.model.tasks.addAll(batch); }
    dismiss();
    host.submitted(batch, now);
  }

  Bundle saveDraft() {
    Bundle state = new Bundle();
    state.putInt("pending", pending);
    ArrayList<String> ids = new ArrayList<>();
    for (AppModel.Source source : sources) ids.add(source.id);
    state.putStringArrayList("ids", ids);
    try { state.putString("options", form.exportDraft.save().toString()); }
    catch (JSONException ignored) {}
    return state;
  }

  static GalleryExport restore(MainActivity host, Bundle state) {
    Map<String,AppModel.Source> byId = new HashMap<>();
    for (AppModel.Source s : host.model.sources) byId.put(s.id, s);
    ArrayList<AppModel.Source> sources = new ArrayList<>();
    for (String id : state.getStringArrayList("ids")) {
      AppModel.Source s = byId.get(id);
      if (s == null) return null;
      sources.add(s);
    }
    try {
      Options draft = Options.from(new JSONObject(state.getString("options", "{}")));
      GalleryExport dialog = new GalleryExport(host, sources, draft);
      dialog.pending = state.getInt("pending");
      return dialog;
    } catch (JSONException e) { return null; }
  }
}
