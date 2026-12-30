package org.hdrbridge;

import android.app.Activity;
import android.view.*;
import android.widget.*;
import java.util.Map;
import java.util.function.Consumer;

final class ExportForm {
  private final Activity host;
  private final boolean preview;
  private boolean land;
  private final LinearLayout root, formTop, formBottom, footer;
  private View content;
  private boolean photoFrame;
  Options exportDraft;
  Button start;

  private int dp(int v) { return Math.round(v * host.getResources().getDisplayMetrics().density); }

  ExportForm(Activity host, boolean land, LinearLayout root, Options options,
             Map<Integer, Options> exportDrafts, Consumer<Options> changed, boolean update,
             Runnable back, Runnable queue, Runnable run) {
    this.host = host;
    this.land = land;
    this.root = root;
    preview = host instanceof HdrPreviewActivity;
    exportDraft = options;
    formTop = new LinearLayout(host);
    formTop.setOrientation(LinearLayout.VERTICAL);
    formBottom = new LinearLayout(host);
    formBottom.setOrientation(LinearLayout.VERTICAL);

    footer = new LinearLayout(host);
    footer.setOrientation(LinearLayout.HORIZONTAL);
    action(footer, "Back", back, false);
    action(footer, update ? "Update" : "Queue", queue, run == null).setTag("add_to_queue");
    if (run != null) start = action(footer, "Export", run, true);

    layoutForm();

    photoFrame = exportDraft.photoFrame;
    final Runnable[] renderForm = new Runnable[1];
    final boolean[] rebuilding = {false};
    renderForm[0] = () -> {
      rebuilding[0] = true;
      formTop.removeAllViews();
      formBottom.removeAllViews();
      int f = exportDraft.format;

      TextView fmtLbl = label(UiStrings.get(host, "Format"));
      formTop.addView(fmtLbl);
      Spinner fmt = new ChoiceSpinner(host, Options.formatLabels(), Options.formatRow(f));
      fmt.setTag("output_format");
      fmt.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
        @Override public void onNothingSelected(AdapterView<?> p) {}
        @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
          pos = Options.formatId(pos);
          if (p.getParent() != formTop || rebuilding[0] || pos == exportDraft.format) return;
          Options previous = exportDraft;
          exportDrafts.put(previous.format, previous);
          exportDraft = exportDrafts.get(pos);
          if (exportDraft == null)
            exportDraft = Options.load(host.getSharedPreferences(Options.PREFERENCES, 0), pos);
          exportDraft.frame=previous.frame;
          exportDraft.useSuffix = previous.useSuffix;
          exportDraft.carryCustomSuffixFrom(previous);
          if (pos == 6) photoFrame = false;
          else if (previous.format == 6) photoFrame = exportDraft.photoFrame;
          exportDraft.photoFrame = photoFrame;
          changed.accept(exportDraft);
          renderForm[0].run();
        }
      });
      formTop.addView(fmt);

      boolean gm = exportDraft.gainmap();
      boolean hasTransfer = f == 1 || f == 3 || f == 5 || f == Options.HEIF;
      LinearLayout colorRow = new LinearLayout(host);
      if (hasTransfer) formTop.addView(colorRow, -1, -2);
      if (f == 0 || f == 1 || f == 2 || f == 3 || f == 5 || f == Options.HEIF || f == Options.EXR) {
        String[] labels = f == Options.EXR ? Options.EXR_LABELS : f == 0 ? new String[]{"Display P3"}
            : gm ? new String[]{"Display P3", "Rec.2020"} : new String[]{"Rec.2020", "Display P3"};
        String[] codes = f == Options.EXR ? Options.EXR_CODES : f == 0 ? new String[]{"p3"}
            : gm ? new String[]{"p3", "rec2020"} : new String[]{"rec2020", "p3"};
        LinearLayout gamutCell = hasTransfer ? UiStyle.choiceCell(colorRow) : formTop;
        gamutCell.addView(label(UiStrings.get(host, "Color gamut")));
        int sel = 0;
        for (int i = 0; i < codes.length; i++) if (codes[i].equals(exportDraft.gamut)) sel = i;
        Spinner gam = new ChoiceSpinner(host, labels, sel);
        gam.setTag("output_gamut");
        gam.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
          @Override public void onNothingSelected(AdapterView<?> p) {}
          @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
            if (hasTransfer ? colorRow.getParent() == formTop : p.getParent() == formTop) exportDraft.setGamut(codes[pos]);
          }
        });
        gamutCell.addView(gam, -1, -2);
      }

      if (hasTransfer) {
        String[] choices = (f == 3 || f == 5 || f == Options.HEIF) ? new String[]{"PQ / ST2084", "HLG", "Gain Map"}
                                              : new String[]{"PQ / ST2084", "HLG"};
        LinearLayout transferCell = UiStyle.choiceCell(colorRow);
        transferCell.addView(label(UiStrings.get(host, "HDR representation")));
        Spinner tr = new ChoiceSpinner(host, choices, Math.min(exportDraft.transfer, choices.length - 1));
        tr.setTag("output_transfer");
        tr.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
          @Override public void onNothingSelected(AdapterView<?> p) {}
          @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
            if (colorRow.getParent() != formTop || rebuilding[0] || pos == exportDraft.transfer) return;
            exportDraft.applyTransfer(pos);
            renderForm[0].run();
          }
        });
        transferCell.addView(tr, -1, -2);
      }

      if (exportDraft.hasEncoding()) {
        LinearLayout columns = new LinearLayout(host);
        formTop.addView(columns);
        for (boolean depth : new boolean[]{true, false}) {
          LinearLayout cell = UiStyle.choiceCell(columns);
          cell.addView(label(UiStrings.get(host, depth ? "Bit depth" : "Chroma sampling")));
          Spinner choice = new ChoiceSpinner(host, depth ? exportDraft.depths() : Options.CHROMA,
              depth ? exportDraft.depthIndex() : exportDraft.chromaIndex());
          cell.addView(choice, -1, -2);
          choice.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            public void onNothingSelected(AdapterView<?> p) {}
            public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
              if (columns.getParent() != formTop || rebuilding[0]) return;
              if (!depth) exportDraft.setChroma(pos);
              else if (pos != exportDraft.depthIndex()) {
                exportDraft.setDepth(pos);
                renderForm[0].run();
              }
            }
          });
        }
      }
      if (gm) {
        formTop.addView(label(UiStrings.get(host, "Gain map resolution")));
        int scIdx = exportDraft.scale == 4 ? 0 : exportDraft.scale == 1 ? 2 : 1;
        Spinner sc = new ChoiceSpinner(host, new String[]{UiStrings.get(host, "Quarter"), UiStrings.get(host, "Half"), UiStrings.get(host, "Full")}, scIdx);
        sc.setTag("output_scale");
        sc.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
          @Override public void onNothingSelected(AdapterView<?> p) {}
          @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
            if (p.getParent() == formTop) exportDraft.scale = new int[]{4, 2, 1}[pos];
          }
        });
        formTop.addView(sc);
        if (f == 0) {
          formTop.addView(label(UiStrings.get(host, "Gain map channels")));
          Spinner ch = new ChoiceSpinner(host, new String[]{UiStrings.get(host, "Mono"), "RGB"}, exportDraft.channels);
          ch.setTag("output_channels");
          ch.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onNothingSelected(AdapterView<?> p) {}
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
              if (p.getParent() == formTop) exportDraft.channels = pos;
            }
          });
          formTop.addView(ch);
        }
      }

      if (f == 2 || f == Options.EXR) {
        LinearLayout controls = formTop;
        if (f == Options.EXR) {
          LinearLayout labels = new LinearLayout(host);
          LinearLayout.LayoutParams firstLabel = new LinearLayout.LayoutParams(0, -2, 1);
          firstLabel.rightMargin = dp(8);
          labels.addView(label(UiStrings.get(host, "Precision")), firstLabel);
          labels.addView(label(UiStrings.get(host, "Compression")), new LinearLayout.LayoutParams(0, -2, 1));
          formTop.addView(labels);
          controls = new LinearLayout(host);
          formTop.addView(controls);
          Spinner precision = new ChoiceSpinner(host, new String[]{"FP16","FP32"}, exportDraft.transfer);
          precision.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onNothingSelected(AdapterView<?> p) {}
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
              if (p.getParent() != null && p.getParent().getParent() == formTop) exportDraft.transfer = pos;
            }
          });
          LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -2, 1);
          lp.rightMargin = dp(8);
          controls.addView(precision, lp);
        } else formTop.addView(label(UiStrings.get(host, "TIFF compression")));
        final LinearLayout parent = controls;
        int cpCur = exportDraft.compressed ? 0 : 1;
        Spinner cp = new ChoiceSpinner(host, new String[]{"Deflate", "Uncompressed"}, cpCur);
        cp.setTag("output_compression");
        cp.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
          @Override public void onNothingSelected(AdapterView<?> p) {}
          @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
            boolean next = (pos == 0);
            if (p.getParent() != parent || (parent != formTop && parent.getParent() != formTop) || rebuilding[0] || next == exportDraft.compressed) return;
            exportDraft.compressed = next;
            renderForm[0].run();
          }
        });
        if (f == Options.EXR) parent.addView(cp, new LinearLayout.LayoutParams(0, -2, 1));
        else formTop.addView(cp);
      }

      if (f == 6) {
        formTop.addView(label(UiStrings.get(host, "Gain map export")));
        Spinner ex = new ChoiceSpinner(host, new String[]{UiStrings.get(host, "Original"), "PNG", "TIFF", "JPEG"}, exportDraft.extraction);
        ex.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
          @Override public void onNothingSelected(AdapterView<?> p) {}
          @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
            if (p.getParent() != formTop || rebuilding[0] || pos == exportDraft.extraction) return;
            exportDraft.extraction = pos;
            renderForm[0].run();
          }
        });
        formTop.addView(ex);
      }

      LinearLayout checks = new LinearLayout(host);
      checks.setOrientation(LinearLayout.HORIZONTAL);
      checks.setPadding(0, dp(8), 0, dp(4));
      boolean forcedLossless = f == 1 || f == 2 || f == Options.EXR;
      CheckBox losslessChk = check(UiStrings.get(host, "Lossless"), forcedLossless || exportDraft.lossless);
      losslessChk.setTag("output_lossless");
      losslessChk.setEnabled(f == 3 || f == 4);
      CheckBox exifChk = check("EXIF", !photoFrame && f != 6 && exportDraft.exif);
      exifChk.setEnabled(!photoFrame && f != 6);
      exifChk.setOnCheckedChangeListener((b, c) -> { if (!photoFrame) exportDraft.exif = c; });
      CheckBox xmpChk = check("XMP", !photoFrame && f != 6 && exportDraft.xmp);
      xmpChk.setEnabled(!photoFrame && f != 6);
      xmpChk.setOnCheckedChangeListener((b, c) -> { if (!photoFrame) exportDraft.xmp = c; });
      CheckBox frameChk = check(UiStrings.get(host, "Frame"), f != 6 && photoFrame);
      frameChk.setEnabled(f != 6);
      frameChk.setOnCheckedChangeListener((b, c) -> {
        exportDraft.setFrameFromControls(c, exifChk.isChecked(), xmpChk.isChecked());
        photoFrame = exportDraft.photoFrame;
        exifChk.setChecked(!photoFrame && exportDraft.exif);
        xmpChk.setChecked(!photoFrame && exportDraft.xmp);
        exifChk.setEnabled(!photoFrame);
        xmpChk.setEnabled(!photoFrame);
        changed.accept(exportDraft);
      });
      checks.addView(losslessChk, new LinearLayout.LayoutParams(0, dp(32), 1));
      checks.addView(exifChk, new LinearLayout.LayoutParams(0, dp(32), 1));
      checks.addView(xmpChk, new LinearLayout.LayoutParams(0, dp(32), 1));
      checks.addView(frameChk, new LinearLayout.LayoutParams(0, dp(32), 1));
      formBottom.addView(checks);

      if (f != 6 || exportDraft.extraction == 3) {
        boolean comp = exportDraft.compressionFormat();
        int maxQ = comp ? 9 : 100;
        exportDraft.quality = Math.max(1, Math.min(maxQ, exportDraft.quality));
        TextView qLbl = label(UiStrings.format(host, comp ? "Compression: %s" : "Quality: %s", exportDraft.quality));
        formBottom.addView(qLbl);
        SeekBar qBar = new SeekBar(host);
        qBar.setTag("output_quality");
        losslessChk.setOnCheckedChangeListener((b, checked) -> {
          exportDraft.lossless = checked;
          qBar.setEnabled(!checked);
        });
        qBar.setMax(maxQ - 1);
        qBar.setProgress(exportDraft.quality - 1);
        qBar.setEnabled(!((f == 3 || f == 4) && exportDraft.lossless) && !((f == 2 || f == Options.EXR) && !exportDraft.compressed));
        qBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
          @Override public void onProgressChanged(SeekBar s, int p, boolean u) {
            exportDraft.quality = p + 1;
            qLbl.setText(UiStrings.format(host, comp ? "Compression: %s" : "Quality: %s", p + 1));
          }
          @Override public void onStartTrackingTouch(SeekBar s) {}
          @Override public void onStopTrackingTouch(SeekBar s) {}
        });
        formBottom.addView(qBar);
      }

      LinearLayout sufRow = new LinearLayout(host);
      sufRow.setGravity(Gravity.CENTER_VERTICAL);
      CheckBox sufChk = check(UiStrings.get(host, "Use suffix"), exportDraft.useSuffix);

      sufRow.addView(sufChk);
      android.widget.EditText sufEdit = new android.widget.EditText(host);
      sufEdit.setTag("output_suffix");
      sufEdit.setSingleLine();
      UiStyle.formField(sufEdit, land);
      sufEdit.setText(exportDraft.suffix);
      sufEdit.setEnabled(exportDraft.useSuffix);
      sufChk.setOnCheckedChangeListener((b, c) -> {
        exportDraft.useSuffix = c;
        sufEdit.setEnabled(c);
      });
      sufEdit.addTextChangedListener(new android.text.TextWatcher() {
        @Override public void beforeTextChanged(CharSequence s, int st, int c, int a) {}
        @Override public void onTextChanged(CharSequence s, int st, int b, int c) {}
        @Override public void afterTextChanged(android.text.Editable e) { exportDraft.suffix = e.toString(); }
      });
      sufRow.addView(sufEdit, new LinearLayout.LayoutParams(0, -2, 1));
      formBottom.addView(sufRow);
      formBottom.post(() -> rebuilding[0] = false);
    };
    renderForm[0].run();
  }

  void configure(boolean landscape) {
    if (land == landscape) return;
    land = landscape;
    View focus = root.findFocus();
    for (View part : new View[]{formTop,formBottom,footer})
      ((ViewGroup)part.getParent()).removeView(part);
    root.removeView(content);
    for (int i = 0; i < footer.getChildCount(); ++i)
      footer.getChildAt(i).getLayoutParams().height = dp(land ? 32 : 36);
    layoutForm();
    if (focus != null) focus.requestFocus();
  }

  private void layoutForm() {
    if (land) {
      LinearLayout cols = new LinearLayout(host);
      cols.setOrientation(LinearLayout.HORIZONTAL);
      LinearLayout.LayoutParams colsLp = new LinearLayout.LayoutParams(-1, 0, 1);
      colsLp.topMargin = dp(6);
      content = cols;
      root.addView(cols, colsLp);

      ScrollView leftScroll = new ScrollView(host);
      leftScroll.addView(formTop);
      LinearLayout.LayoutParams lslp = new LinearLayout.LayoutParams(0, -1, 1);
      lslp.setMarginEnd(dp(16));
      cols.addView(leftScroll, lslp);

      LinearLayout rightCol = new LinearLayout(host);
      rightCol.setOrientation(LinearLayout.VERTICAL);
      ScrollView rightScroll = new ScrollView(host);
      rightScroll.addView(formBottom);
      rightCol.addView(rightScroll, new LinearLayout.LayoutParams(-1, 0, 1));
      LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(-1, -2);
      flp.topMargin = dp(8);
      rightCol.addView(footer, flp);
      cols.addView(rightCol, new LinearLayout.LayoutParams(0, -1, 1));
    } else {
      ScrollView scroll = new ScrollView(host);
      LinearLayout form = new LinearLayout(host);
      form.setOrientation(LinearLayout.VERTICAL);
      form.setPadding(0, dp(10), 0, dp(10));
      form.addView(formTop);
      form.addView(formBottom);
      scroll.addView(form);
      content = scroll;
      root.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
      root.addView(footer);
    }
  }

  private Button action(LinearLayout footer, String label, Runnable action, boolean primary) {
    Button b = new Button(host);
    b.setText(UiStrings.get(host, label));
    b.setAllCaps(false);
    b.setMinHeight(0);
    b.setMinimumHeight(0);
    b.setPadding(dp(4), 0, dp(4), 0);
    b.setSingleLine();
    b.setAutoSizeTextTypeUniformWithConfiguration(10, 14, 1, android.util.TypedValue.COMPLEX_UNIT_SP);
    if (preview) UiStyle.button(b, primary ? R.color.preview_primary : R.color.preview_surface_container_highest,
        primary ? R.color.preview_on_primary : R.color.preview_on_surface);
    else UiStyle.button(b, primary ? R.color.primary_container : R.color.button_surface,
        primary ? R.color.on_primary_container : R.color.button_text);
    b.setOnClickListener(v -> action.run());
    LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(land ? 32 : 36), 1);
    if (footer.getChildCount() != 0) lp.setMarginStart(dp(8));
    footer.addView(b, lp);
    return b;
  }

  private TextView label(String text) {
    TextView t = new TextView(host);
    t.setText(text);
    t.setTextColor(host.getColor(preview ? R.color.preview_on_surface : R.color.muted_text));
    t.setTextSize(13);
    t.setPadding(0, dp(8), 0, dp(2));
    return t;
  }

  private CheckBox check(String text, boolean checked) {
    CheckBox c = new CheckBox(host);
    c.setText(text);
    c.setSingleLine();
    c.setAutoSizeTextTypeUniformWithConfiguration(10, 14, 1, android.util.TypedValue.COMPLEX_UNIT_SP);
    int ink = host.getColor(preview ? R.color.preview_on_surface : R.color.button_text);
    c.setTextColor(UiStyle.enabledColors(ink, (ink & 0xffffff) | 0x66000000));
    c.setChecked(checked);
    return c;
  }
}
