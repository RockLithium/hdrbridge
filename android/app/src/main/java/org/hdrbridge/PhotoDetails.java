package org.hdrbridge;

import android.app.Dialog;
import android.content.*;
import android.database.Cursor;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.net.Uri;
import android.os.Build;
import android.provider.MediaStore;
import android.view.*;
import android.widget.*;
import java.text.DateFormat;
import java.util.*;
import org.json.JSONObject;

final class PhotoDetails extends Dialog {
  private final MainActivity host;
  private final PickerFiles.Item item;
  private final AppModel.Source source;
  private final LinearLayout sheet, disclosure, report;
  private final TextView path, dimensions, dates, camera, format, warning;
  private final View arrow;
  private long taken;
  private String originalDate = "";
  private float dragStart;
  private volatile boolean closed;

  PhotoDetails(MainActivity activity, PickerFiles.Item file, AppModel.Source input) {
    super(activity, android.R.style.Theme_Material_Dialog_NoActionBar);
    host = activity;
    item = file;
    source = input;
    Window w = getWindow();
    w.setBackgroundDrawable(new ColorDrawable(0));
    w.setGravity(Gravity.BOTTOM);
    w.setDimAmount(.35f);
    setCanceledOnTouchOutside(true);
    sheet = new LinearLayout(host) {
      @Override protected void onMeasure(int width, int height) {
        int limit = Math.round(getResources().getDisplayMetrics().heightPixels * .9f);
        if (limit > 0 && MeasureSpec.getSize(height) > limit)
          height = MeasureSpec.makeMeasureSpec(limit, MeasureSpec.AT_MOST);
        super.onMeasure(width,height);
      }
    };
    sheet.setOrientation(LinearLayout.VERTICAL);
    sheet.setBackground(UiStyle.shape(sheet, host.getColor(R.color.dialog_surface), 22));
    sheet.setPadding(dp(21), dp(9), dp(21), dp(15));
    setContentView(sheet);
    View handle = new View(host);
    handle.setBackground(UiStyle.shape(handle, host.getColor(R.color.muted_text), 2));
    LinearLayout.LayoutParams h = new LinearLayout.LayoutParams(dp(36), dp(4));
    h.gravity = Gravity.CENTER_HORIZONTAL;
    sheet.addView(handle, h);
    LinearLayout header = new LinearLayout(host);
    header.setGravity(Gravity.CENTER_VERTICAL);
    TextView title = text(19, false);
    title.setText(host.t("Details"));
    header.addView(title, Gallery.weight(-2));
    header.addView(Gallery.icon(host, "close", "Close", this::cancel, host.getColor(R.color.button_text)), dp(42), dp(42));
    sheet.addView(header, -1, dp(48));
    ScrollView scroll = new ScrollView(host);
    LinearLayout content = new LinearLayout(host);
    content.setOrientation(LinearLayout.VERTICAL);
    scroll.addView(content);
    sheet.addView(scroll,-1,-2);
    line(content,16,false,0).setText(item.name);
    path = line(content,13,true,2);
    dimensions = line(content,15,false,11);
    format = line(content,14,true,3);
    format.setText(host.t("Inspecting…"));
    dates = line(content,14,true,4);
    camera = line(content,15,false,12);
    camera.setVisibility(View.GONE);
    warning = line(content,14,false,10);
    warning.setTextColor(host.getColor(R.color.error));
    warning.setVisibility(View.GONE);
    int accent = host.getColor(R.color.primary);
    disclosure = new LinearLayout(host);
    disclosure.setGravity(Gravity.CENTER_VERTICAL);
    disclosure.setBackground(UiStyle.ripple(disclosure,0,accent,12));
    disclosure.setFocusable(true);
    disclosure.setOnClickListener(v -> toggleInspector());
    TextView heading = text(13,false);
    heading.setTextColor(accent);
    heading.setTypeface(Typeface.create("sans-serif-medium",Typeface.NORMAL));
    heading.setText(host.t("SOURCE INSPECTOR"));
    disclosure.addView(heading,Gallery.weight(-2));
    arrow = Gallery.icon(host,"parent","Expand",this::toggleInspector,accent);
    arrow.setClickable(false);
    arrow.setFocusable(false);
    arrow.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
    arrow.setRotation(-90);
    disclosure.addView(arrow,dp(36),dp(36));
    disclosure.setContentDescription(heading.getText() + ", " + host.t("Expand"));
    LinearLayout.LayoutParams toggle = new LinearLayout.LayoutParams(-1,dp(48));
    toggle.topMargin = dp(8);
    content.addView(disclosure,toggle);
    disclosure.setVisibility(View.GONE);
    report = new LinearLayout(host);
    report.setTag("inspector_report");
    report.setOrientation(LinearLayout.VERTICAL);
    report.setVisibility(View.GONE);
    content.addView(report,-1,-2);
    summary(0,0,item.size);
    header.setOnTouchListener((v,e) -> {
      if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
        sheet.animate().cancel();
        dragStart = e.getRawY() - sheet.getTranslationY();
      } else if (e.getActionMasked() == MotionEvent.ACTION_MOVE) {
        sheet.setTranslationY(Math.max(0,e.getRawY()-dragStart));
      } else if (e.getActionMasked() == MotionEvent.ACTION_UP || e.getActionMasked() == MotionEvent.ACTION_CANCEL) {
        boolean close = e.getActionMasked() == MotionEvent.ACTION_UP && sheet.getTranslationY() > dp(56);
        sheet.animate().translationY(close ? sheet.getHeight() : 0).setDuration(165)
            .withEndAction(close ? this::dismiss : null).start();
        v.performClick();
      }
      return true;
    });
  }

  private void toggleInspector() {
    boolean expand = report.getVisibility() != View.VISIBLE;
    disclosure.setContentDescription(host.t("SOURCE INSPECTOR") + ", " + host.t(expand ? "Collapse" : "Expand"));
    arrow.animate().rotation(expand ? 90 : -90).setDuration(170).start();
    report.setVisibility(expand ? View.VISIBLE : View.GONE);
    if (expand) {
      report.setAlpha(0);
      report.animate().alpha(1).setDuration(160).start();
    }
  }

  private int dp(int n) { return host.dp(n); }
  private TextView text(int size, boolean muted) {
    TextView v = new TextView(host);
    v.setTextColor(host.getColor(muted ? R.color.muted_text : R.color.button_text));
    v.setTextSize(size);
    if (size >= 16) v.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
    return v;
  }
  private TextView line(LinearLayout body, int size, boolean muted, int gap) {
    TextView v = text(size,muted);
    v.setTextIsSelectable(true);
    v.setPadding(0,dp(gap),0,0);
    body.addView(v,-1,-2);
    return v;
  }
  void resize() {
    getWindow().setLayout(Math.min(host.getResources().getDisplayMetrics().widthPixels, dp(570)),
        ViewGroup.LayoutParams.WRAP_CONTENT);
    sheet.requestLayout();
  }
  @Override protected void onStart() {
    super.onStart();
    resize();
    sheet.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
      @Override public void onLayoutChange(View v,int l,int t,int r,int b,int ol,int ot,int or,int ob) {
        v.removeOnLayoutChangeListener(this);
        v.setTranslationY(b-t);
        v.animate().translationY(0).setDuration(235)
            .setInterpolator(new android.view.animation.DecelerateInterpolator(1.7f)).start();
      }
    });
    host.gallery.read(this::readBasic);
    host.model.executor.execute(this::readTechnical);
  }
  @Override public void dismiss() {
    closed = true;
    super.dismiss();
  }

  private void readBasic() {
    ContentResolver resolver = host.getContentResolver();
    String location = "";
    long timestamp = 0;
    Uri media = PickerFiles.mediaUri(host,item.uri);
    if (media != null) {
      String dir = Build.VERSION.SDK_INT >= 29 ? MediaStore.MediaColumns.RELATIVE_PATH : "_data";
      try (Cursor c = resolver.query(media, new String[]{dir, "datetaken"}, null,null,null)) {
        if (c != null && c.moveToFirst()) {
          if (!c.isNull(0)) location = c.getString(0);
          if (Build.VERSION.SDK_INT < 29) location = location.substring(0,location.lastIndexOf('/')+1);
          timestamp = c.getLong(1);
        }
      } catch (RuntimeException ignored) {}
    }
    if (location.isEmpty()) location = PickerFiles.parentLabel(host,item.uri);
    String folder = location;
    long time = timestamp;
    host.runOnUiThread(() -> {
      if (closed) return;
      path.setText(folder);
      taken = time;
      updateDates();
    });
  }

  private void readTechnical() {
    if (closed) return;
    try (AppModel.Inspection snap = host.model.inspectNow(source)) {
      if (closed) return;
      String tags = NativeBridge.captureInfo(snap.file.getAbsolutePath());
      JSONObject exif = tags == null ? new JSONObject() : new JSONObject(tags);
      String date = exif.optString("DateTimeOriginal").trim();
      String equipment = equipment(exif);
      long length = snap.file.length();
      host.runOnUiThread(() -> {
        if (closed) return;
        originalDate = date.replaceFirst("^(\\d{4}):(\\d\\d):(\\d\\d)", "$1-$2-$3").replace('T',' ');
        updateDates();
        camera.setText(equipment);
        camera.setVisibility(equipment.isEmpty() ? View.GONE : View.VISIBLE);
        summary(snap.info.optInt("width"), snap.info.optInt("height"), length);
      });
    } catch (Exception ignored) {
      // The technical report carries the inspector's own diagnostic.
    } finally {
      host.model.release(source);
      host.runOnUiThread(() -> { if (!closed) showInspector(source.info); });
    }
  }
  private void showInspector(JSONObject info) {
    if (info == null) {
      format.setText(host.technicalInfo(source));
      return;
    }
    StringJoiner brief = new StringJoiner("  ·  ");
    brief.add(info.optString("format"));
    int depth = info.optInt("bitDepth");
    if (depth > 0) brief.add(depth + " bit");
    if (info.optBoolean("gainMapPresent")) brief.add(host.t("HDR gain map"));
    else {
      String kind = info.optString("assetKind");
      brief.add(switch (kind) {
        case "direct-hdr" -> "HDR";
        case "non-HDR" -> "SDR";
        default -> kind;
      });
      JSONObject color = info.optJSONObject("resolvedColor");
      String transfer = color == null ? "" : color.optString("transferName");
      if (!transfer.isEmpty() && !transfer.equalsIgnoreCase("unknown")) brief.add(transfer);
    }
    format.setText(brief.toString());
    String alert = info.optString("signalWarning");
    warning.setText(host.t(alert));
    warning.setVisibility(alert.isEmpty() ? View.GONE : View.VISIBLE);

    StringJoiner encoding = new StringJoiner("  ·  ");
    for (String key : new String[]{"assetKind","codec","pixelFormat","colorModel"})
      if (!info.optString(key).isEmpty()) encoding.add(info.optString(key));
    if (info.optBoolean("isFloat")) encoding.add("Float");
    if (info.optBoolean("hasAlpha")) encoding.add("Alpha");
    if (encoding.length() > 0) section(host.t("Format"),encoding.toString());
    if (info.has("inputInterpretation"))
      section(host.t("Interpret Image"),info.optString("inputInterpretation"));
    host.inspectorSections(info,this::section);
    disclosure.setVisibility(View.VISIBLE);
  }

  private void section(String name,String value) {
    line(report,13,true,12).setText(name);
    line(report,14,false,2).setText(value);
  }

  private void summary(int w, int h, long bytes) {
    List<String> bits = new ArrayList<>();
    if (w > 0 && h > 0) bits.add(String.format(Locale.getDefault(),"%d × %d  ·  %.2f MP",w,h,(double)w*h/1e6));
    if (bytes > 0) bits.add(android.text.format.Formatter.formatFileSize(host,bytes));
    dimensions.setText(String.join("  ·  ",bits));
    updateDates();
  }
  private void updateDates() {
    DateFormat format = DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.MEDIUM);
    String photo = !originalDate.isEmpty() ? originalDate : taken > 0 ? format.format(new Date(taken)) : "";
    List<String> rows = new ArrayList<>();
    if (!photo.isEmpty()) rows.add(host.t("Taken") + "  " + photo);
    if (item.modified > 0) rows.add(host.t("Modified") + "  " + format.format(new Date(item.modified)));
    dates.setText(String.join("\n",rows));
  }
  private String equipment(JSONObject fields) {
    String make = fields.optString("Make").trim(), model = fields.optString("Model").trim();
    if (model.regionMatches(true,0,make,0,make.length())) make = "";
    List<String> lines = new ArrayList<>(), exposure = new ArrayList<>();
    lines.add((make+" "+model).trim());
    lines.add(fields.optString("LensModel").trim());
    String focal = fields.optString("FocalLength"), eq = fields.optString("FocalLengthIn35mmFormat");
    if (!focal.isEmpty() && !"0".equals(focal)) exposure.add(focal+" mm");
    if (!eq.isEmpty() && !"0".equals(eq)) exposure.add(host.tf("%s mm equivalent",eq));
    String[][] tags = {{"FNumber","ƒ/",""},{"ExposureTime",""," s"},{"ISO","ISO ",""}};
    for (String[] tag : tags) {
      String v = fields.optString(tag[0]);
      if (!v.isEmpty() && !"0".equals(v)) exposure.add(tag[1]+v+tag[2]);
    }
    lines.add(String.join("  ·  ",exposure));
    lines.removeIf(String::isEmpty);
    return String.join("\n",lines);
  }
}
