package org.hdrbridge;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.database.Cursor;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.provider.OpenableColumns;
import android.text.Editable;
import android.text.InputType;
import android.text.TextWatcher;
import android.view.Display;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.Surface;
import android.view.SurfaceControl;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.AdapterView;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Locale;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.function.Consumer;
import org.json.JSONObject;

public final class HdrPreviewActivity extends Activity {
  private final Object lock = new Object();
  private HandlerThread worker;
  private Handler handler;
  private SurfaceView view;
  private long nativeSession;
  private int imageWidth, imageHeight, width, height;
  private float frameRatio=1f, canvasRatio=1f;
  private float canvasHeight() { return imageHeight*canvasRatio; }
  private float fitScale = 1, scale = 1, x, y, basePeak = 1, peak = 1, displayHeadroom;
  private int attachMode = 0;
  private float lastAppliedHeadroom = -1f;
  private float referenceNits = 203f;
  private boolean isSdr = false;
  private boolean isFit = true, closing, surfaceReady, attached, renderPending, warned;
  private Display hdrDisplay;
  private int retries;

  private String lumaMode = "identity"; // "identity" | "nits" | "mult"
  private double lumaTargetNits = 1000.0;
  private double lumaMult = 1.0;
  private double lumaBias = 0.50;
  private double lumaColorBoost = 0.0;
  private boolean photoFrame = false;
  private int editingTaskIndex = -1;
  private Options exportDraft = Options.defaults(0);
  private final java.util.Map<Integer, Options> exportDrafts = new java.util.HashMap<>();
  private static final int PICK_OUTPUT = 53;
  private String sourceName = "";

  private volatile boolean chromeVisible = false;
  private volatile boolean showHistogram = false;
  private boolean comparingOriginal = false;
  private int activeTool = 0; // 0=Brightness, 1=Midtone Follow, 2=Color Boost
  private boolean sliderIsMult = true;
  private boolean syncing = false;

  private FrameLayout windowRoot, rightSlot;
  private LinearLayout topBar, bottomPanel, rightPanel;
  private View rightDivider, rightSpacer;
  private FrameLayout canvasHost, exportOverlay;
  private HistogramOverlayView histogramView;
  private ProbeOverlay probe;
  private volatile boolean showProbe;
  private static final int PROBE_HEIGHT = 24;
  private RulerSliderView ruler;
  private TextView valueReadout, titleView;
  private ValueDialog valueDialog;
  private Button modeToggleBtn, histToggleBtn, frameTopBtn, backBtn, exportBtnTop;
  private LinearLayout resetAllBtn;
  private LinearLayout topTitlesBox, topRow1, topRow2;
  private final LinearLayout[] toolBtns = new LinearLayout[3];
  private final TextView[] toolIcons = new TextView[3];
  private final TextView[] toolLabels = new TextView[3];
  private TextView resetAllIcon, resetAllLabel;
  private String frameFontPath = "", frameLogoDir = "";
  private boolean frameAssetsReady = false;
  private boolean landscapeUi = false;
  private int lastConfigWidthPx = 0;
  private android.animation.ValueAnimator bounceAnim, fitAnim, zoomAnim;

  private final Consumer<Display> hdrRatioListener = display -> {
    Display current = Build.VERSION.SDK_INT >= 30 ? getDisplay() : null;
    if (display != null && current != null && display.getDisplayId() != current.getDisplayId()) return;
    float next = readDisplayHeadroom(display);
    boolean changed;
    synchronized (lock) {
      changed = Math.abs(next - displayHeadroom) > 0.01f;
      if (changed) displayHeadroom = next;
    }
    if (changed) requestRender();
  };

  private static float readDisplayHeadroom(Display display) {
    if (Build.VERSION.SDK_INT < 34 || display == null) return 0;
    if (!display.isHdr()) return 1f;
    if (!display.isHdrSdrRatioAvailable()) return 0;
    float ratio = display.getHdrSdrRatio();
    return Float.isFinite(ratio) && ratio > 0 ? Math.max(1f, ratio) : 1f;
  }

  private void syncDisplayHdrListener() {
    if (Build.VERSION.SDK_INT < 34) return;
    Display current = getDisplay();
    if (hdrDisplay != null && (current == null || current.getDisplayId() != hdrDisplay.getDisplayId())) {
      hdrDisplay.unregisterHdrSdrRatioChangedListener(hdrRatioListener);
      hdrDisplay = null;
    }
    if (current != null && hdrDisplay == null && current.isHdrSdrRatioAvailable()) {
      current.registerHdrSdrRatioChangedListener(getMainExecutor(), hdrRatioListener);
      hdrDisplay = current;
    }
  }

  private int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }

  private GradientDrawable pill(int color, int radiusDp) {
    GradientDrawable d = new GradientDrawable();
    d.setColor(color);
    d.setCornerRadius(dp(radiusDp));
    return d;
  }

  @Override protected void attachBaseContext(android.content.Context base) {
    super.attachBaseContext(base);
    UiStyle.applyAppearance(this, base);
  }

  private int scopeResolution;

  @Override public void onCreate(Bundle saved) {
    super.onCreate(saved);
    scopeResolution = getSharedPreferences(UiStrings.PREFERENCES, 0).getInt("scope_resolution", 0);
    setTitle(UiStrings.get(this, "HDR preview"));
    if (Build.VERSION.SDK_INT < 34 || getDisplay() == null || !getDisplay().isHdr()) {
      unavailable("Native HDR preview requires Android 14 or later and an HDR display.");
      return;
    }
    getWindow().setColorMode(ActivityInfo.COLOR_MODE_HDR);
    getWindow().setBackgroundDrawable(new ColorDrawable(Color.BLACK));
    if (Build.VERSION.SDK_INT >= 30) {
      getWindow().setDecorFitsSystemWindows(false);
      WindowManager.LayoutParams lp = getWindow().getAttributes();
      lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
      getWindow().setAttributes(lp);
    }
    Intent intent = getIntent();
    if (intent != null) {
      String optJson = intent.getStringExtra("options_json");
      if (optJson != null && !optJson.isEmpty()) {
        try { exportDraft = Options.from(new JSONObject(optJson)); } catch (Exception ignored) {}
      }
      String lm = intent.getStringExtra("luma_mode");
      if (lm != null && !lm.isEmpty()) lumaMode = lm;
      lumaTargetNits = intent.getDoubleExtra("luma_target_nits", exportDraft.lumaTargetNits);
      lumaMult = intent.getDoubleExtra("luma_mult", exportDraft.lumaMultiplier);
      lumaBias = intent.getDoubleExtra("luma_bias", exportDraft.lumaMidtoneFollow);
      lumaColorBoost = intent.getDoubleExtra("luma_color_boost", exportDraft.lumaColorBoost);
      editingTaskIndex = intent.getIntExtra("editing_task_index", -1);
      if(editingTaskIndex<0) exportDraft.frame.load(getSharedPreferences(UiStrings.PREFERENCES,0));
      photoFrame = intent.getBooleanExtra("photo_frame", exportDraft.photoFrame);
      exportDraft.photoFrame = photoFrame;
      chromeVisible = intent.getBooleanExtra("start_chrome_visible", false);
      sourceName = intent.getStringExtra("source_name") != null ? intent.getStringExtra("source_name") : "";
      if (saved != null && saved.containsKey("editor_options")) {
        try {
          exportDraft = Options.from(new JSONObject(saved.getString("editor_options")));
          photoFrame = exportDraft.photoFrame;
          lumaMode = exportDraft.lumaMode;
          lumaTargetNits = exportDraft.lumaTargetNits;
          lumaMult = exportDraft.lumaMultiplier;
          lumaBias = exportDraft.lumaMidtoneFollow;
          lumaColorBoost = exportDraft.lumaColorBoost;
          chromeVisible = true;
        } catch (org.json.JSONException ignored) {}
      }
      if (exportDraft.format == 6) photoFrame = false;
      sliderIsMult = !"nits".equals(lumaMode);
    }
    if (sourceName.isEmpty() && intent != null && intent.getData() != null) {
      sourceName = queryName(intent.getData());
    }

    displayHeadroom = readDisplayHeadroom(getDisplay());
    syncDisplayHdrListener();

    windowRoot = new FrameLayout(this);
    windowRoot.setBackgroundColor(Color.BLACK);
    windowRoot.setWillNotDraw(false);

    // Keep SurfaceView full-screen across chrome toggles to avoid resize flicker.
    canvasHost = new FrameLayout(this);
    canvasHost.setBackgroundColor(Color.BLACK);
    view = new SurfaceView(this);
    view.setZOrderOnTop(false);
    view.setZOrderMediaOverlay(false);
    canvasHost.addView(view, new FrameLayout.LayoutParams(-1, -1));

    probe = new ProbeOverlay();
    probe.setVisibility(View.GONE);
    canvasHost.addView(probe, new FrameLayout.LayoutParams(-1, -1));
    windowRoot.addView(canvasHost, new FrameLayout.LayoutParams(-1, -1));

    topBar = buildTopBar();
    topBar.setElevation(dp(8));

    histogramView = new HistogramOverlayView(this, this::requestRender);
    histogramView.setElevation(dp(9));
    histogramView.setVisibility(View.GONE);
    windowRoot.addView(histogramView, new FrameLayout.LayoutParams(dp(176), dp(104), Gravity.TOP | Gravity.END));

    bottomPanel = buildBottomPanel();
    bottomPanel.setElevation(dp(8));

    // A nearly transparent fixed slot prevents HyperOS from clipping the rail to its initial bounds.
    rightSlot = new FrameLayout(this);
    rightSlot.setBackgroundColor(Color.argb(1, 0, 0, 0));
    rightSlot.setWillNotDraw(false);
    rightSlot.setClipChildren(true);
    rightPanel = new LinearLayout(this);
    rightPanel.setOrientation(LinearLayout.VERTICAL);
    rightPanel.setBackgroundColor(panelColor(196));
    rightPanel.setElevation(0f);
    rightPanel.forceHasOverlappingRendering(false);
    rightPanel.setClickable(true);
    rightPanel.setFocusable(false);
    rightDivider = new View(this);
    rightDivider.setBackgroundColor(Color.argb(42, 255, 255, 255));
    rightSpacer = new View(this);

    landscapeUi = isLandscapeConfig(getResources().getConfiguration());
    applyChromeOrientation(landscapeUi);

    exportOverlay = new FrameLayout(this) {
      @Override public boolean onInterceptTouchEvent(MotionEvent event) {
        return leavingExport || super.onInterceptTouchEvent(event);
      }
    };
    exportOverlay.setClickable(true);
    exportOverlay.setElevation(dp(16));
    exportOverlay.setVisibility(View.GONE);
    windowRoot.addView(exportOverlay, new FrameLayout.LayoutParams(-1, -1));

    setContentView(windowRoot);
    applyChromeVisibilityImmediate();
    hideSystemBars();

    worker = new HandlerThread("hdr-preview-gl", android.os.Process.THREAD_PRIORITY_DISPLAY);
    worker.start();
    handler = new Handler(worker.getLooper());
    setupGestures();
    view.getHolder().addCallback(new SurfaceHolder.Callback() {
      @Override public void surfaceCreated(SurfaceHolder holder) {
        synchronized (lock) { surfaceReady = true; }
        attach(holder.getSurface());
      }
      @Override public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        lastConfigWidthPx = w;
        boolean nowLand = w > h;
        if (nowLand != landscapeUi) {
          landscapeUi = nowLand;
          applyChromeOrientation(landscapeUi);
          applyChromeVisibilityImmediate();
        }
        snapInterruptedFitToTarget();
        synchronized (lock) {
          final int oldW = width;
          final int oldH = height;
          final float[] oldRect = activeRectFor(oldW, oldH, chromeVisible);
          final boolean hasCenter = oldW > 0 && oldH > 0 && scale > 0f;
          final float imgCenterX = hasCenter ? ((oldRect[0] + oldRect[2]) * 0.5f - x) / scale : 0f;
          final float imgCenterY = hasCenter ? ((oldRect[1] + oldRect[3]) * 0.5f - y) / scale : 0f;

          width = w; height = h; surfaceReady = true;
          if (imageWidth <= 0 || imageHeight <= 0 || fitScale <= 0f || isFit) {
            fitLocked();
          } else {
            fitScale = Math.min((float) w / imageWidth, (float) h / canvasHeight());
            float minZoom = fitScale * 0.25f;
            float maxZoom = Math.max(fitScale * 32f, 4f);
            scale = Math.max(minZoom, Math.min(maxZoom, scale));
            if (hasCenter) {
              float[] newRect = activeRectFor(w, h, chromeVisible);
              x = (newRect[0] + newRect[2]) * 0.5f - imgCenterX * scale;
              y = (newRect[1] + newRect[3]) * 0.5f - imgCenterY * scale;
            }
            clampLocked();
          }
        }
        if (landscapeUi && rightSlot != null) {
          android.view.ViewGroup.LayoutParams rlp = rightSlot.getLayoutParams();
          int rw = rightPanelWidth();
          if (rlp != null && rlp.width != rw) {
            rlp.width = rw;
            rightSlot.setLayoutParams(rlp);
          }
        }
        updateHistogramPlacement();
        attach(holder.getSurface());
        requestRender();
      }
      @Override public void surfaceDestroyed(SurfaceHolder holder) {
        CountDownLatch latch = new CountDownLatch(1);
        boolean posted = false;
        synchronized (lock) {
          surfaceReady = false;
          if (handler != null) {
            posted = handler.post(() -> {
              try {
                long session; boolean detach;
                synchronized (lock) { session = nativeSession; detach = attached; attached = false; attachMode = 0; lastAppliedHeadroom = -1f; }
                if (session != 0 && detach) NativeBridge.previewDetachSurface(session);
              } finally { latch.countDown(); }
            });
          }
        }
        if (posted) {
          try { latch.await(2, TimeUnit.SECONDS); }
          catch (InterruptedException ignored) { Thread.currentThread().interrupt(); }
        }
      }
    });
    decode();
  }

  private boolean isLandscapeConfig(android.content.res.Configuration cfg) {
    return cfg != null && cfg.orientation == android.content.res.Configuration.ORIENTATION_LANDSCAPE;
  }

  private int rightPanelWidth() {
    int screenW = lastConfigWidthPx > 0 ? lastConfigWidthPx
        : (width > 0 ? width : getResources().getDisplayMetrics().widthPixels);
    return rightPanelWidthFor(screenW);
  }

  private int rightPanelWidthFor(int screenW) {
    int maxAllowed = screenW - dp(176) - dp(24);
    int target = dp(330);
    return Math.max(dp(260), Math.min(target, maxAllowed));
  }

  private void detachFromParent(View v) {
    if (v != null && v.getParent() instanceof android.view.ViewGroup) {
      ((android.view.ViewGroup) v.getParent()).removeView(v);
    }
  }

  private void applyChromeOrientation(boolean land) {
    detachFromParent(topBar);
    detachFromParent(bottomPanel);
    detachFromParent(rightDivider);
    detachFromParent(rightSpacer);
    detachFromParent(rightPanel);
    detachFromParent(rightSlot);

    topBar.removeAllViews();
    detachFromParent(backBtn);
    detachFromParent(topTitlesBox);
    detachFromParent(frameTopBtn);
    detachFromParent(histToggleBtn);
    detachFromParent(exportBtnTop);
    if (land) {
      topBar.setOrientation(LinearLayout.VERTICAL);
      topBar.setBackgroundColor(Color.TRANSPARENT);
      topBar.setElevation(0f);
      topBar.setPadding(dp(12), dp(14), dp(12), dp(8));

      topRow1.removeAllViews();
      topRow1.addView(backBtn, new LinearLayout.LayoutParams(dp(36), dp(36)));
      topRow1.addView(topTitlesBox, new LinearLayout.LayoutParams(0, -2, 1));
      topBar.addView(topRow1, new LinearLayout.LayoutParams(-1, -2));

      topRow2.removeAllViews();
      LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(dp(36), dp(36));
      flp.setMarginEnd(dp(6));
      topRow2.addView(frameTopBtn, flp);
      LinearLayout.LayoutParams hlp = new LinearLayout.LayoutParams(dp(36), dp(36));
      hlp.setMarginEnd(dp(8));
      topRow2.addView(histToggleBtn, hlp);
      View gap = new View(this);
      topRow2.addView(gap, new LinearLayout.LayoutParams(0, 1, 1));
      topRow2.addView(exportBtnTop, new LinearLayout.LayoutParams(-2, dp(34)));
      LinearLayout.LayoutParams r2lp = new LinearLayout.LayoutParams(-1, -2);
      r2lp.topMargin = dp(8);
      topBar.addView(topRow2, r2lp);

      bottomPanel.setBackgroundColor(Color.TRANSPARENT);
      bottomPanel.setElevation(0f);
      bottomPanel.setPadding(dp(12), dp(8), dp(12), dp(12));

      rightPanel.removeAllViews();
      rightPanel.addView(topBar, new LinearLayout.LayoutParams(-1, -2));
      rightPanel.addView(rightDivider, new LinearLayout.LayoutParams(-1, Math.max(1, dp(1))));
      rightPanel.addView(rightSpacer, new LinearLayout.LayoutParams(-1, 0, 1));
      rightPanel.addView(bottomPanel, new LinearLayout.LayoutParams(-1, -2));

      topBar.setVisibility(View.VISIBLE);
      topBar.setAlpha(1f);
      topBar.setTranslationY(0f);
      bottomPanel.setVisibility(View.VISIBLE);
      bottomPanel.setAlpha(1f);
      bottomPanel.setTranslationY(0f);
      rightPanel.setTranslationX(chromeVisible ? 0f : rightPanelWidth());
      rightPanel.setAlpha(1f);
      rightPanel.setVisibility(View.VISIBLE);
      rightSlot.removeAllViews();
      rightSlot.addView(rightPanel, new FrameLayout.LayoutParams(-1, -1));
      rightSlot.setVisibility(chromeVisible ? View.VISIBLE : View.INVISIBLE);

      windowRoot.addView(rightSlot, new FrameLayout.LayoutParams(rightPanelWidth(), -1, Gravity.END));
    } else {
      topBar.setOrientation(LinearLayout.HORIZONTAL);
      topBar.setGravity(Gravity.CENTER_VERTICAL);
      topBar.setBackgroundColor(panelColor(190));
      topBar.setElevation(dp(8));
      topBar.setPadding(dp(12), dp(28), dp(12), dp(10));
      topBar.addView(backBtn, new LinearLayout.LayoutParams(dp(40), dp(40)));
      topBar.addView(topTitlesBox, new LinearLayout.LayoutParams(0, -2, 1));
      LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(dp(38), dp(38));
      flp.setMarginEnd(dp(6));
      topBar.addView(frameTopBtn, flp);
      LinearLayout.LayoutParams hlp = new LinearLayout.LayoutParams(dp(38), dp(38));
      hlp.setMarginEnd(dp(8));
      topBar.addView(histToggleBtn, hlp);
      topBar.addView(exportBtnTop, new LinearLayout.LayoutParams(-2, dp(36)));

      bottomPanel.setBackgroundColor(panelColor(196));
      bottomPanel.setElevation(dp(8));
      bottomPanel.setPadding(dp(14), dp(8), dp(14), dp(14));
      rightPanel.setTranslationX(0f);
      rightPanel.setVisibility(View.GONE);
      rightSlot.setVisibility(View.GONE);
      topBar.setTranslationY(0f);
      topBar.setAlpha(chromeVisible ? 1f : 0f);
      topBar.setVisibility(chromeVisible ? View.VISIBLE : View.GONE);
      bottomPanel.setTranslationY(0f);
      bottomPanel.setAlpha(chromeVisible ? 1f : 0f);
      bottomPanel.setVisibility(chromeVisible ? View.VISIBLE : View.GONE);

      windowRoot.addView(topBar, new FrameLayout.LayoutParams(-1, -2, Gravity.TOP));
      windowRoot.addView(bottomPanel, new FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM));
    }
    syncToolButtonsForOrientation(land);
    if (exportOverlay != null) exportOverlay.bringToFront();
    updateHistogramPlacement();
  }

  private void syncToolButtonsForOrientation(boolean land) {
    TextView[] icons = new TextView[]{resetAllIcon, toolIcons[0], toolIcons[1], toolIcons[2]};
    TextView[] labels = new TextView[]{resetAllLabel, toolLabels[0], toolLabels[1], toolLabels[2]};
    LinearLayout[] boxes = new LinearLayout[]{resetAllBtn, toolBtns[0], toolBtns[1], toolBtns[2]};
    for (int i = 0; i < 4; i++) {
      if (boxes[i] == null) continue;
      if (icons[i] != null) icons[i].setGravity(Gravity.CENTER);
      if (labels[i] != null) {
        labels[i].setGravity(Gravity.CENTER);
        labels[i].setIncludeFontPadding(false);
        labels[i].setMinLines(land ? 2 : 0);
        labels[i].setMaxLines(2);
      }
      android.view.ViewGroup.LayoutParams lp = boxes[i].getLayoutParams();
      if (lp != null) {
        lp.height = android.view.ViewGroup.LayoutParams.WRAP_CONTENT;
        boxes[i].setLayoutParams(lp);
      }
    }
  }

  private void updateHistogramPlacement() {
    if (histogramView == null) return;
    if (showProbe) probe.updateClip();
    int w = dp(176), h = dp(104);
    int topMargin = showProbe ? (int)activeRectFor(width, height, true)[1] + dp(12)
                              : landscapeUi ? dp(12) : dp(88);
    int endMargin = (landscapeUi && chromeVisible) ? rightPanelWidth() + dp(10) : dp(12);
    android.view.ViewGroup.LayoutParams cur = histogramView.getLayoutParams();
    if (cur instanceof FrameLayout.LayoutParams) {
      FrameLayout.LayoutParams flp = (FrameLayout.LayoutParams) cur;
      if (flp.width == w && flp.height == h && flp.topMargin == topMargin
          && flp.getMarginEnd() == endMargin && flp.gravity == (Gravity.TOP | Gravity.END)) {
        return;
      }
    }
    FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(w, h, Gravity.TOP | Gravity.END);
    lp.setMargins(0, topMargin, endMargin, 0);
    histogramView.setLayoutParams(lp);
  }

  private LinearLayout buildTopBar() {
    LinearLayout bar = new LinearLayout(this);
    bar.setOrientation(LinearLayout.HORIZONTAL);
    bar.setGravity(Gravity.CENTER_VERTICAL);
    bar.setBackgroundColor(panelColor(190));
    bar.setPadding(dp(12), dp(28), dp(12), dp(10));

    topRow1 = new LinearLayout(this);
    topRow1.setOrientation(LinearLayout.HORIZONTAL);
    topRow1.setGravity(Gravity.CENTER_VERTICAL);
    topRow2 = new LinearLayout(this);
    topRow2.setOrientation(LinearLayout.HORIZONTAL);
    topRow2.setGravity(Gravity.CENTER_VERTICAL);

    backBtn = circleBtn("←", v -> finish());

    topTitlesBox = new LinearLayout(this);
    topTitlesBox.setOrientation(LinearLayout.VERTICAL);
    topTitlesBox.setPadding(dp(10), 0, dp(8), 0);
    TextView app = new TextView(this);
    app.setText(R.string.app_name);
    app.setTextColor(Color.argb(165, 255, 255, 255));
    app.setTextSize(11);
    topTitlesBox.addView(app);
    titleView = new TextView(this);
    titleView.setText(sourceName.isEmpty() ? UiStrings.get(this, "Edit") : sourceName);
    titleView.setTextColor(getColor(R.color.preview_on_surface));
    titleView.setTextSize(14);
    titleView.setSingleLine(true);
    titleView.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
    topTitlesBox.addView(titleView);
    titleView.setOnClickListener(v -> showInputColor());
    titleView.setEnabled(false);

    frameTopBtn = circleBtn("▢", v -> {
      if (exportDraft.format == 6) return;
      photoFrame = !photoFrame;
      exportDraft.photoFrame = photoFrame;
      pushLuma();
    });

    frameTopBtn.setOnLongClickListener(v->{showFrameMenu();return true;});
    histToggleBtn = new Button(this) {
      private final Paint icon = new Paint(Paint.ANTI_ALIAS_FLAG);
      @Override protected void onDraw(Canvas c) {
        super.onDraw(c);
        c.save();
        c.translate(getWidth()*.5f, getHeight()*.5f);
        float factor = getResources().getDisplayMetrics().density;
        c.scale(factor, factor);
        icon.setColor(getCurrentTextColor());
        icon.setStrokeCap(Paint.Cap.ROUND);
        icon.setStrokeWidth(2.2f);
        c.drawLine(-9, 6, -9, 0, icon);
        c.drawLine(-4, 6, -4, -9, icon);
        c.drawLine(1, 1, 1, -4, icon);
        c.translate(6, 3);
        c.rotate(45);
        c.drawRoundRect(-2.5f,-10,2.5f,-3,2.5f,2.5f,icon);
        icon.setStrokeWidth(1.6f);
        c.drawLine(-3.5f,-4,3.5f,-4,icon);
        c.drawLine(-1.6f,-4,-1.6f,5,icon);
        c.drawLine(1.6f,-4,1.6f,5,icon);
        c.drawLine(-1.6f,5,0,8,icon);
        c.drawLine(1.6f,5,0,8,icon);
        c.restore();
      }
    };
    histToggleBtn.setContentDescription(UiStrings.get(this, "Histogram / Color sampler"));
    histToggleBtn.setOnLongClickListener(v -> {
      snapInterruptedFitToTarget();
      synchronized (lock) {
        showProbe = !showProbe;
        if (isFit) fitLocked();
        else {
          y += dp(PROBE_HEIGHT) * (showProbe ? .5f : -.5f);
          clampLocked();
        }
      }
      probe.reset();
      probe.syncVisibility();
      updateHistogramPlacement();
      requestRender();
      return true;
    });
    histToggleBtn.setOnClickListener(v -> {
      showHistogram = !showHistogram;
      histogramView.animate().setListener(null).cancel();
      if (showHistogram) {
        updateHistogramPlacement();
        histogramView.setAlpha(1f);
        histogramView.setVisibility(View.VISIBLE);
        histogramView.bringToFront();
        pushLuma();
      } else {
        histogramView.setVisibility(View.GONE);
      }
      styleToggle(histToggleBtn, showHistogram);
    });
    styleToggle(frameTopBtn, photoFrame);
    styleToggle(histToggleBtn, showHistogram);

    exportBtnTop = new Button(this);
    exportBtnTop.setText(UiStrings.get(this, "Export"));
    exportBtnTop.setAllCaps(false);
    exportBtnTop.setTextSize(13);
    UiStyle.button(exportBtnTop, R.color.preview_primary, R.color.preview_on_primary);
    exportBtnTop.setPadding(dp(16), 0, dp(16), 0);
    exportBtnTop.setOnClickListener(v -> openExportOverlay());
    return bar;
  }

  private LinearLayout buildBottomPanel() {
    LinearLayout panel = new LinearLayout(this);
    panel.setOrientation(LinearLayout.VERTICAL);
    panel.setBackgroundColor(panelColor(196));
    panel.setPadding(dp(14), dp(8), dp(14), dp(14));

    LinearLayout valRow = new LinearLayout(this) {
      @Override protected void onMeasure(int widthSpec, int heightSpec) {
        if (modeToggleBtn.getVisibility() == VISIBLE) {
          measureChild(modeToggleBtn, widthSpec, heightSpec);
          int room = MeasureSpec.getSize(widthSpec) - modeToggleBtn.getMeasuredWidth() - dp(10);
          int width = Math.max(dp(64), Math.min(dp(208), room));
          if (width != valueReadout.getMaxWidth()) valueReadout.setMaxWidth(width);
        }
        super.onMeasure(widthSpec, heightSpec);
      }
    };
    valRow.setOrientation(LinearLayout.HORIZONTAL);
    valRow.setGravity(Gravity.CENTER);
    valueReadout = new TextView(this);
    valueReadout.setTextColor(getColor(R.color.preview_on_surface));
    valueReadout.setTextSize(14);
    valueReadout.setGravity(Gravity.CENTER);
    valueReadout.setMaxLines(1);
    valueReadout.setAutoSizeTextTypeUniformWithConfiguration(10, 14, 1, android.util.TypedValue.COMPLEX_UNIT_SP);
    valueReadout.setMinWidth(dp(64));
    valueReadout.setMinHeight(dp(32));
    valueReadout.setPadding(dp(9), 0, dp(9), 0);
    valueReadout.setBackground(UiStyle.ripple(valueReadout, getColor(R.color.preview_surface_container_high),
        getColor(R.color.preview_primary), 16));
    valueReadout.setOnClickListener(v -> editValue());
    valRow.addView(valueReadout, new LinearLayout.LayoutParams(-2, -2));

    modeToggleBtn = new Button(this);
    modeToggleBtn.setAllCaps(false);
    modeToggleBtn.setTextSize(11);
    UiStyle.button(modeToggleBtn, R.color.preview_surface_container_high, R.color.preview_primary);
    modeToggleBtn.setPadding(dp(10), dp(2), dp(10), dp(2));
    modeToggleBtn.setMinHeight(0);
    modeToggleBtn.setMinimumHeight(0);
    modeToggleBtn.setMinWidth(0);
    modeToggleBtn.setMinimumWidth(0);
    modeToggleBtn.setOnClickListener(v -> {
      sliderIsMult = !sliderIsMult;
      configureRulerForActiveTool();
    });
    LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(-2, dp(24));
    mlp.setMarginStart(dp(10));
    valRow.addView(modeToggleBtn, mlp);
    panel.addView(valRow, new LinearLayout.LayoutParams(-1, -2));

    LinearLayout sliderRow = new LinearLayout(this);
    sliderRow.setOrientation(LinearLayout.HORIZONTAL);
    sliderRow.setGravity(Gravity.CENTER_VERTICAL);
    LinearLayout.LayoutParams srlp = new LinearLayout.LayoutParams(-1, dp(46));
    srlp.setMargins(0, dp(6), 0, dp(10));

    LinearLayout capsule = new LinearLayout(this);
    capsule.setOrientation(LinearLayout.HORIZONTAL);
    capsule.setGravity(Gravity.CENTER_VERTICAL);
    capsule.setBackground(pill(getColor(R.color.preview_surface_container), 23));
    capsule.setPadding(dp(6), 0, dp(6), 0);

    Button prevBtn = arrowBtn("‹", v -> ruler.stepPrev());
    capsule.addView(prevBtn, new LinearLayout.LayoutParams(dp(34), dp(38)));
    ruler = new RulerSliderView(this);
    ruler.setListener(this::onRulerChanged);
    capsule.addView(ruler, new LinearLayout.LayoutParams(0, dp(40), 1));
    Button nextBtn = arrowBtn("›", v -> ruler.stepNext());
    capsule.addView(nextBtn, new LinearLayout.LayoutParams(dp(34), dp(38)));
    sliderRow.addView(capsule, new LinearLayout.LayoutParams(0, dp(46), 1));

    Button resetItem = circleBtn("↺", v -> resetActiveTool());
    LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(dp(38), dp(38));
    rlp.setMarginStart(dp(8));
    sliderRow.addView(resetItem, rlp);
    panel.addView(sliderRow, srlp);

    LinearLayout toolRow = new LinearLayout(this);
    toolRow.setOrientation(LinearLayout.HORIZONTAL);
    toolRow.setBaselineAligned(false);
    toolRow.setGravity(Gravity.CENTER_VERTICAL);

    resetAllBtn = toolIconBtn("↺", UiStrings.get(this, "Reset all"), -1);
    resetAllBtn.setOnClickListener(v -> resetAllTools());
    toolRow.addView(resetAllBtn, new LinearLayout.LayoutParams(0, -2, 1));

    View div = new View(this);
    div.setBackgroundColor(Color.argb(60, 255, 255, 255));
    LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(dp(1), dp(26));
    dlp.setMargins(dp(4), 0, dp(4), 0);
    toolRow.addView(div, dlp);

    String[] icons = {"☀", "◐", "◔"};
    String[] labels = {
        UiStrings.get(this, "Brightness"),
        UiStrings.get(this, "Midtone Follow"),
        UiStrings.get(this, "Color Boost"),
    };
    for (int i = 0; i < 3; i++) {
      final int idx = i;
      LinearLayout b = toolIconBtn(icons[i], labels[i], i);
      b.setOnClickListener(v -> {
        activeTool = idx;
        configureRulerForActiveTool();
      });
      toolBtns[i] = b;
      toolRow.addView(b, new LinearLayout.LayoutParams(0, -2, 1));
    }
    panel.addView(toolRow);

    TextView hint = new TextView(this);
    hint.setText(UiStrings.get(this, "Hold image to compare original"));
    hint.setTextColor(Color.argb(130, 255, 255, 255));
    hint.setTextSize(11);
    hint.setGravity(Gravity.CENTER);
    LinearLayout.LayoutParams hntLp = new LinearLayout.LayoutParams(-1, -2);
    hntLp.topMargin = dp(8);
    panel.addView(hint, hntLp);

    configureRulerForActiveTool();
    return panel;
  }

  private void styleToggle(Button button, boolean active) {
    if (button == null) return;
    UiStyle.button(button, active ? R.color.preview_primary_container : R.color.preview_surface_container_high,
        active ? R.color.preview_on_primary_container : R.color.preview_on_surface);
  }

  private int panelColor(int alpha) {
    return (getColor(R.color.preview_surface) & 0x00ffffff) | (alpha << 24);
  }

  private Button circleBtn(String glyph, View.OnClickListener click) {
    Button b = new Button(this);
    b.setText(glyph);
    UiStyle.button(b, R.color.preview_surface_container_high, R.color.preview_on_surface);
    b.setTextSize(16);
    b.setAllCaps(false);
    b.setPadding(0, 0, 0, 0);
    b.setMinWidth(0); b.setMinimumWidth(0);
    b.setMinHeight(0); b.setMinimumHeight(0);
    b.setOnClickListener(click);
    return b;
  }

  private Button arrowBtn(String glyph, View.OnClickListener click) {
    Button b = new Button(this);
    b.setText(glyph);
    UiStyle.button(b, android.R.color.transparent, R.color.preview_primary);
    b.setTextSize(22);
    b.setAllCaps(false);
    b.setPadding(0, 0, 0, 0);
    b.setMinWidth(0); b.setMinimumWidth(0);
    b.setOnClickListener(click);
    return b;
  }

  private LinearLayout toolIconBtn(String icon, String label, int idx) {
    LinearLayout box = new LinearLayout(this);
    box.setOrientation(LinearLayout.VERTICAL);
    box.setGravity(Gravity.CENTER_HORIZONTAL | Gravity.TOP);
    box.setPadding(dp(4), dp(7), dp(4), dp(7));
    box.setClickable(true);
    box.setFocusable(true);

    TextView iv = new TextView(this);
    iv.setText(icon);
    iv.setTextSize(14);
    iv.setTextColor(getColor(R.color.preview_on_surface));
    iv.setGravity(Gravity.CENTER);
    iv.setIncludeFontPadding(false);
    box.addView(iv, new LinearLayout.LayoutParams(-1, dp(20)));

    TextView lv = new TextView(this);
    lv.setText(label);
    lv.setTextSize(11);
    lv.setTextColor(getColor(R.color.preview_on_surface));
    lv.setGravity(Gravity.CENTER);
    lv.setIncludeFontPadding(false);
    lv.setLineSpacing(dp(1), 1f);
    lv.setMaxLines(2);
    LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(-1, -2);
    llp.topMargin = dp(2);
    box.addView(lv, llp);

    if (idx < 0) {
      resetAllIcon = iv;
      resetAllLabel = lv;
    } else {
      toolIcons[idx] = iv;
      toolLabels[idx] = lv;
    }
    return box;
  }

  private float[] activeRectFor(int vw, int vh, boolean withChrome) {
    if (!withChrome) return new float[]{0f, 0f, vw, vh};
    float inset = showProbe ? dp(PROBE_HEIGHT) : 0;
    if (landscapeUi) {
      float rightInset = rightPanelWidth();
      return new float[]{0f, inset, Math.max(1f, vw - rightInset), vh};
    }
    float topInset = measureBarHeight(topBar, 76) + inset;
    float botInset = measureBarHeight(bottomPanel, 180);
    return new float[]{0f, topInset, vw, Math.max(topInset + 1f, vh - botInset)};
  }

  private float[] computeFitTarget(boolean withChrome) {
    if (width <= 0 || height <= 0 || imageWidth <= 0 || imageHeight <= 0) {
      return new float[]{scale, x, y};
    }
    float[] r = activeRectFor(width, height, withChrome);
    float availW = Math.max(1f, r[2] - r[0]);
    float availH = Math.max(1f, r[3] - r[1]);
    float s = Math.min(availW / imageWidth, availH / canvasHeight());
    float tx = r[0] + (availW - imageWidth * s) * 0.5f;
    float ty = r[1] + (availH - canvasHeight() * s) * 0.5f;
    return new float[]{s, tx, ty};
  }

  private boolean cancelImageAnimations() {
    boolean hadRunningFit = fitAnim != null && fitAnim.isRunning();
    if (fitAnim != null) { fitAnim.cancel(); fitAnim = null; }
    if (bounceAnim != null) { bounceAnim.cancel(); bounceAnim = null; }
    if (zoomAnim != null) { zoomAnim.cancel(); zoomAnim = null; }
    return hadRunningFit;
  }

  private void snapInterruptedFitToTarget() {
    if (!cancelImageAnimations()) return;
    topBar.animate().setListener(null).cancel();
    bottomPanel.animate().setListener(null).cancel();
    rightPanel.animate().withEndAction(null).setListener(null).cancel();
    histogramView.animate().setListener(null).cancel();
    if (landscapeUi) {
      rightSlot.setVisibility(chromeVisible ? View.VISIBLE : View.INVISIBLE);
      rightPanel.setVisibility(View.VISIBLE);
      rightPanel.setAlpha(1f);
      rightPanel.setTranslationX(chromeVisible ? 0f : rightPanelWidth());
    } else {
      topBar.setVisibility(chromeVisible ? View.VISIBLE : View.GONE);
      topBar.setAlpha(chromeVisible ? 1f : 0f);
      topBar.setTranslationY(0f);
      bottomPanel.setVisibility(chromeVisible ? View.VISIBLE : View.GONE);
      bottomPanel.setAlpha(chromeVisible ? 1f : 0f);
      bottomPanel.setTranslationY(0f);
    }
    probe.syncVisibility();
    histogramView.setVisibility(chromeVisible && showHistogram ? View.VISIBLE : View.GONE);
    histogramView.setAlpha(chromeVisible && showHistogram ? 1f : 0f);
    synchronized (lock) {
      if (isFit && width > 0 && height > 0 && imageWidth > 0 && imageHeight > 0) {
        float[] t = computeFitTarget(chromeVisible);
        scale = t[0]; x = t[1]; y = t[2];
      }
    }
    requestRender();
  }

  private void applyChromeVisibilityImmediate() {
    topBar.animate().setListener(null).cancel();
    bottomPanel.animate().setListener(null).cancel();
    rightPanel.animate().withEndAction(null).setListener(null).cancel();
    histogramView.animate().setListener(null).cancel();
    cancelImageAnimations();
    if (landscapeUi) {
      rightSlot.setVisibility(chromeVisible ? View.VISIBLE : View.INVISIBLE);
      rightPanel.setVisibility(View.VISIBLE);
      rightPanel.setAlpha(1f);
      rightPanel.setTranslationX(chromeVisible ? 0f : rightPanelWidth());
    } else {
      topBar.setVisibility(chromeVisible ? View.VISIBLE : View.GONE);
      topBar.setAlpha(chromeVisible ? 1f : 0f);
      topBar.setTranslationY(0f);
      bottomPanel.setVisibility(chromeVisible ? View.VISIBLE : View.GONE);
      bottomPanel.setAlpha(chromeVisible ? 1f : 0f);
      bottomPanel.setTranslationY(0f);
    }
    updateHistogramPlacement();
    probe.syncVisibility();
    histogramView.setVisibility(chromeVisible && showHistogram ? View.VISIBLE : View.GONE);
    histogramView.setAlpha(chromeVisible && showHistogram ? 1f : 0f);

    if (chromeVisible) {
      if (landscapeUi) rightSlot.bringToFront();
      else { topBar.bringToFront(); bottomPanel.bringToFront(); }
      if (showHistogram) histogramView.bringToFront();
    }
    if (exportOverlay != null && exportOverlay.getVisibility() == View.VISIBLE) exportOverlay.bringToFront();
    synchronized (lock) {
      if (isFit && width > 0 && height > 0 && imageWidth > 0 && imageHeight > 0) {
        float[] t = computeFitTarget(chromeVisible);
        scale = t[0]; x = t[1]; y = t[2];
      }
    }
    requestRender();
  }

  private int measureBarHeight(View v, int fallbackDp) {
    if (v == null) return dp(fallbackDp);
    int barWidth = lastConfigWidthPx > 0 ? lastConfigWidthPx : getResources().getDisplayMetrics().widthPixels;
    if (!v.isLayoutRequested() && v.getWidth() == barWidth && v.getHeight() > 0) return v.getHeight();
    int wSpec = View.MeasureSpec.makeMeasureSpec(barWidth, View.MeasureSpec.EXACTLY);
    int hSpec = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED);
    v.measure(wSpec, hSpec);
    return v.getMeasuredHeight() > 0 ? v.getMeasuredHeight() : dp(fallbackDp);
  }

  private void setChromeMotionRate(boolean moving) {
    if (Build.VERSION.SDK_INT < 35) return;
    float rate = moving ? View.REQUESTED_FRAME_RATE_CATEGORY_HIGH : View.REQUESTED_FRAME_RATE_CATEGORY_DEFAULT;
    topBar.setRequestedFrameRate(rate);
    bottomPanel.setRequestedFrameRate(rate);
    rightPanel.setRequestedFrameRate(rate);
  }

  private void applyChromeVisibility() {
    final boolean land = landscapeUi;
    float topH = land ? 0f : measureBarHeight(topBar, 76);
    float botH = land ? 0f : measureBarHeight(bottomPanel, 180);
    float rightW = land ? rightPanelWidth() : 0f;
    topBar.animate().setListener(null).cancel();
    bottomPanel.animate().setListener(null).cancel();
    rightPanel.animate().withEndAction(null).setListener(null).cancel();
    histogramView.animate().setListener(null).cancel();
    cancelImageAnimations();

    final boolean showing = chromeVisible;
    float probeStart = probe.getVisibility() == View.VISIBLE ? probe.getAlpha() : 0f;
    if (showing && showProbe) probe.setVisibility(View.VISIBLE);
    final float topStartY = showing ? (topBar.getVisibility() == View.VISIBLE ? topBar.getTranslationY() : -topH) : topBar.getTranslationY();
    final float topEndY = showing ? 0f : -topH;
    final float botStartY = showing ? (bottomPanel.getVisibility() == View.VISIBLE ? bottomPanel.getTranslationY() : botH) : bottomPanel.getTranslationY();
    final float botEndY = showing ? 0f : botH;
    final float rightStartX = showing ? (rightSlot.getVisibility() == View.VISIBLE ? rightPanel.getTranslationX() : rightW) : rightPanel.getTranslationX();
    final float rightEndX = showing ? 0f : rightW;
    final View alphaRef = land ? rightPanel : topBar;
    final float barStartA = showing ? (alphaRef.getVisibility() == View.VISIBLE ? alphaRef.getAlpha() : 0f) : alphaRef.getAlpha();
    final float barEndA = showing ? 1f : 0f;
    final boolean histActive = showHistogram;
    final float histStartA = histogramView.getVisibility() == View.VISIBLE ? histogramView.getAlpha() : 0f;
    final float histEndA = (showing && histActive) ? 1f : 0f;

    if (showing) {
      updateHistogramPlacement();
      if (land) {
        rightSlot.setVisibility(View.VISIBLE);
        rightSlot.bringToFront();
        rightPanel.setAlpha(1f);
        rightPanel.setTranslationX(rightStartX);
        rightPanel.setVisibility(View.VISIBLE);
      } else {
        topBar.setAlpha(barStartA);
        topBar.setTranslationY(topStartY);
        bottomPanel.setAlpha(barStartA);
        bottomPanel.setTranslationY(botStartY);
        topBar.setVisibility(View.VISIBLE);
        bottomPanel.setVisibility(View.VISIBLE);
        topBar.bringToFront();
        bottomPanel.bringToFront();
      }
      if (histActive) {
        histogramView.setAlpha(histStartA);
        histogramView.setVisibility(View.VISIBLE);
        histogramView.bringToFront();
      }
      if (windowRoot != null) {
        windowRoot.requestLayout();
        windowRoot.invalidate();
      }
    }

    final boolean hasImg;
    final float s0, x0, y0;
    float s1, x1, y1;
    boolean moveImg = false;
    synchronized (lock) {
      hasImg = width > 0 && height > 0 && imageWidth > 0 && imageHeight > 0;
      s0 = scale; x0 = x; y0 = y;
      s1 = s0; x1 = x0; y1 = y0;
      if (hasImg) {
        float drawW = imageWidth * s0, drawH = canvasHeight() * s0;
        if (isFit) {
          float[] t = computeFitTarget(showing);
          s1 = t[0]; x1 = t[1]; y1 = t[2];
          moveImg = true;
        } else {
          boolean gapX = (x0 > 0.5f) || (x0 + drawW < width - 0.5f);
          boolean gapY = (y0 > 0.5f) || (y0 + drawH < height - 0.5f);
          if (showing) {
            float[] eRect = activeRectFor(width, height, true);
            float eW = Math.max(1f, eRect[2] - eRect[0]);
            float eH = Math.max(1f, eRect[3] - eRect[1]);
            float[] t = clampedXYForScale(x0, y0, s0, true);
            if (gapX && drawW <= eW + 0.5f) { x1 = t[0]; moveImg = true; }
            if (gapY && drawH <= eH + 0.5f) { y1 = t[1]; moveImg = true; }
          } else {
            float[] t = clampedXYForScale(x0, y0, s0, false);
            if (gapX) { x1 = t[0]; moveImg = true; }
            if (gapY) { y1 = t[1]; moveImg = true; }
          }
        }
      }
    }
    final float fs1 = s1, fx1 = x1, fy1 = y1;
    final boolean doMoveImg = moveImg && (Math.abs(fs1 - s0) > 1e-4f || Math.abs(fx1 - x0) > 0.5f || Math.abs(fy1 - y0) > 0.5f);

    // On MIUI/HyperOS, translating the rail over HDR content can stall without a redraw.
    fitAnim = android.animation.ValueAnimator.ofFloat(0f, 1f);
    fitAnim.setDuration(220);
    fitAnim.setInterpolator(new android.view.animation.DecelerateInterpolator(1.6f));
    fitAnim.addUpdateListener(a -> {
      float f = (float) a.getAnimatedValue();
      if (land) {
        float tx = rightStartX + (rightEndX - rightStartX) * f;
        rightPanel.setTranslationX(tx);
        rightPanel.setAlpha(1f);
        rightPanel.invalidate();
        rightSlot.invalidate();
        if (windowRoot != null) windowRoot.invalidate();
      } else {
        topBar.setTranslationY(topStartY + (topEndY - topStartY) * f);
        topBar.setAlpha(barStartA + (barEndA - barStartA) * f);
        bottomPanel.setTranslationY(botStartY + (botEndY - botStartY) * f);
        bottomPanel.setAlpha(barStartA + (barEndA - barStartA) * f);
      }
      if (showProbe) probe.fade(probeStart + ((showing ? 1f : 0f) - probeStart)*f);
      if (histActive || histogramView.getVisibility() == View.VISIBLE) {
        histogramView.setAlpha(histStartA + (histEndA - histStartA) * f);
      }
      if (doMoveImg) {
        synchronized (lock) {
          scale = s0 + (fs1 - s0) * f;
          x = x0 + (fx1 - x0) * f;
          y = y0 + (fy1 - y0) * f;
        }
      }
      if (doMoveImg || showProbe) requestRender();
    });
    fitAnim.addListener(new android.animation.AnimatorListenerAdapter() {
      private boolean cancelled = false;
      @Override public void onAnimationCancel(android.animation.Animator animation) {
        cancelled = true;
      }
      @Override public void onAnimationEnd(android.animation.Animator animation) {
        if (fitAnim == animation) {
          fitAnim = null;
          setChromeMotionRate(false);
        }
        if (cancelled) return;
        if (land) {
          rightPanel.setTranslationX(showing ? 0f : rightW);
          rightPanel.setAlpha(1f);
          rightSlot.setVisibility(showing ? View.VISIBLE : View.INVISIBLE);
          rightSlot.invalidate();
          if (windowRoot != null) windowRoot.invalidate();
        } else {
          topBar.setTranslationY(showing ? 0f : -topH);
          topBar.setAlpha(showing ? 1f : 0f);
          topBar.setVisibility(showing ? View.VISIBLE : View.GONE);
          bottomPanel.setTranslationY(showing ? 0f : botH);
          bottomPanel.setAlpha(showing ? 1f : 0f);
          bottomPanel.setVisibility(showing ? View.VISIBLE : View.GONE);
        }
        probe.syncVisibility();
        if (!showing && !chromeVisible) {
          histogramView.setVisibility(View.GONE);
        } else if (showing && chromeVisible && !showHistogram) {
          histogramView.setVisibility(View.GONE);
        } else if (showing && chromeVisible && showHistogram) {
          histogramView.setAlpha(1f);
          histogramView.setVisibility(View.VISIBLE);
        }
      }
    });
    setChromeMotionRate(true);
    fitAnim.start();
    if (showing && histActive && !doMoveImg && !showProbe) requestRender();
  }

  private double refPeakNits() { return isSdr ? 203.0 : referenceNits; }
  private double effectiveTargetNits() {
    if (exportDraft.format == 6 || refPeakNits() <= 0.0) return refPeakNits();
    double ref = refPeakNits();
    if ("nits".equals(lumaMode)) return Math.max(0.0, Math.min(10000.0, lumaTargetNits));
    if ("mult".equals(lumaMode)) return linearWorking ? Math.min(Float.MAX_VALUE, ref * lumaMult) : Math.max(0.0, Math.min(10000.0, ref * lumaMult));
    return ref;
  }

  private double displayedMultiplier(double ref, double target) {
    // A capped 10000-nit target must not move the multiplier thumb.
    if ("mult".equals(lumaMode)) return lumaMult;
    return ref > 0.0 ? target / ref : 1.0;
  }

  private void configureRulerForActiveTool() {
    syncing = true;
    for (int i = 0; i < 3; i++) {
      if (toolBtns[i] == null) continue;
      boolean sel = (i == activeTool);
      int fg = sel ? getColor(R.color.preview_on_primary) : getColor(R.color.preview_on_surface);
      toolBtns[i].setBackground(UiStyle.ripple(toolBtns[i], sel ? getColor(R.color.preview_primary) : Color.TRANSPARENT, fg, 16));
      if (toolIcons[i] != null) toolIcons[i].setTextColor(fg);
      if (toolLabels[i] != null) toolLabels[i].setTextColor(fg);
    }
    modeToggleBtn.setVisibility(activeTool == 0 ? View.VISIBLE : View.GONE);
    valueReadout.setMaxWidth(activeTool == 0 ? dp(208) : Integer.MAX_VALUE);
    double ref = refPeakNits();
    double tgt = effectiveTargetNits();
    if (activeTool == 0) {
      if (sliderIsMult) {
        ruler.configure(0.0, 8.00, 0.01, 0.25, 1.00, displayedMultiplier(ref, tgt));
        modeToggleBtn.setText("× ⇄ nit");
      } else {
        ruler.configure(0.0, 4000.0, 1.0, 100.0, 400.0, tgt);
        modeToggleBtn.setText("nit ⇄ ×");
      }
    } else if (activeTool == 1) {
      ruler.configure(0.05, 0.95, 0.01, 0.05, 0.10, lumaBias);
    } else {
      ruler.configure(0.0, 100.0, 1.0, 5.0, 10.0, lumaColorBoost * 100.0);
    }
    syncing = false;
    updateReadout();
  }

  private void editValue() {
    if (closing || exportDraft.format == 6 || valueDialog != null) return;
    AdjustmentInput input;
    double value;
    if (activeTool == 0 && sliderIsMult) {
      input = AdjustmentInput.MULTIPLIER;
      value = displayedMultiplier(refPeakNits(), effectiveTargetNits());
    } else if (activeTool == 0) {
      input = AdjustmentInput.NITS;
      value = effectiveTargetNits();
    } else if (activeTool == 1) {
      input = AdjustmentInput.MIDTONE;
      value = lumaBias;
    } else {
      input = AdjustmentInput.BOOST;
      value = lumaColorBoost * 100.0;
    }
    valueDialog = new ValueDialog(input, value);
    valueDialog.show();
  }

  // A separate, undimmed window keeps the HDR surface at its original size while typing.
  private final class ValueDialog extends Dialog {
    private final AdjustmentInput input;
    private final EditText field;
    private boolean changed;

    ValueDialog(AdjustmentInput input, double value) {
      super(HdrPreviewActivity.this, R.style.PreviewValueDialog);
      this.input = input;
      Window window = getWindow();
      window.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
      window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
      window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE |
          WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
      setCanceledOnTouchOutside(false);
      setOnDismissListener(d -> valueDialog = null);

      LinearLayout body = new LinearLayout(getContext());
      body.setOrientation(LinearLayout.VERTICAL);
      body.setBackground(pill(getColor(R.color.preview_surface_container), 18));
      body.setPadding(dp(16), dp(12), dp(16), dp(10));
      TextView title = new TextView(getContext());
      title.setTextColor(getColor(R.color.preview_primary));
      title.setText(String.format(Locale.ROOT, "%s   %s – %s%s",
          UiStrings.get(HdrPreviewActivity.this, input.label),
          input.format(input.min), input.format(input.max), input.unit));
      body.addView(title);
      LinearLayout row = new LinearLayout(getContext());
      row.setGravity(Gravity.CENTER_VERTICAL);
      body.addView(row);
      field = new EditText(getContext()) {
        @Override public boolean onKeyPreIme(int keyCode, KeyEvent event) {
          if (keyCode != KeyEvent.KEYCODE_BACK) return super.onKeyPreIme(keyCode, event);
          if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled()) ValueDialog.this.cancel();
          return true;
        }
      };
      field.setSingleLine();
      // Validate the complete draft on commit. A digits filter could turn pasted "-5" into "5".
      field.setRawInputType(InputType.TYPE_CLASS_NUMBER |
          (input.decimal ? InputType.TYPE_NUMBER_FLAG_DECIMAL : 0));
      field.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
      field.setText(input.format(value));
      field.addTextChangedListener(new TextWatcher() {
        @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
        @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
        @Override public void afterTextChanged(Editable s) { changed = true; }
      });
      field.setSelectAllOnFocus(true);
      field.setOnEditorActionListener((v, action, event) -> {
        if (action != EditorInfo.IME_ACTION_DONE &&
            (event == null || event.getKeyCode() != KeyEvent.KEYCODE_ENTER)) return false;
        if (event == null || event.getAction() == KeyEvent.ACTION_UP) commit();
        return true;
      });
      field.setMinWidth(dp(88));
      row.addView(field, new LinearLayout.LayoutParams(dp(100), -2, 1));
      Button cancel = circleBtn(UiStrings.get(HdrPreviewActivity.this, "Cancel"), v -> cancel());
      Button done = circleBtn(UiStrings.get(HdrPreviewActivity.this, "Done"), v -> commit());
      UiStyle.button(done, R.color.preview_primary, R.color.preview_on_primary);
      for (Button b : new Button[]{cancel, done}) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(dp(72), dp(40));
        lp.setMarginStart(dp(8));
        row.addView(b, lp);
      }
      setContentView(body);
      field.requestFocus();
      field.selectAll();
    }

    @Override public boolean onTouchEvent(MotionEvent event) {
      View decor = getWindow().getDecorView();
      if (event.getActionMasked() == MotionEvent.ACTION_OUTSIDE ||
          (event.getActionMasked() == MotionEvent.ACTION_DOWN &&
           (event.getX() < 0 || event.getY() < 0 || event.getX() >= decor.getWidth() ||
            event.getY() >= decor.getHeight()))) {
        commit();
        return true;
      }
      return super.onTouchEvent(event);
    }

    private void commit() {
      if (!isShowing()) return;
      String draft = field.getText().toString();
      dismiss();
      // The displayed value may be a rounded conversion from the other unit.
      if (closing || !changed || exportDraft.format == 6) return;
      Double value = input.parse(draft);
      if (value == null) return;
      ruler.setValue(value);
      onRulerChanged(value);
    }
  }

  private void onRulerChanged(double v) {
    if (syncing || exportDraft.format == 6) return;
    double ref = refPeakNits();
    if (activeTool == 0) {
      if (sliderIsMult) {
        lumaMode = "mult";
        lumaMult = v;
        lumaTargetNits = Math.max(0.0, Math.min(10000.0, ref * v));
      } else {
        lumaMode = "nits";
        lumaTargetNits = v;
        lumaMult = ref > 0.0 ? Math.max(0.0, Math.min(50.0, v / ref)) : 1.0;
      }
    } else if (activeTool == 1) {
      lumaBias = Math.max(0.05, Math.min(0.95, v));
    } else {
      lumaColorBoost = Math.max(0.0, Math.min(1.0, v / 100.0));
      if ("identity".equals(lumaMode) && lumaColorBoost > 0.0) {
        lumaMode = "mult";
        lumaMult = 1.0;
      }
    }
    pushLuma();
  }

  private void resetActiveTool() {
    if (activeTool == 0) {
      lumaMode = "identity";
      lumaMult = 1.0;
      lumaTargetNits = refPeakNits();
    } else if (activeTool == 1) {
      lumaBias = 0.50;
    } else {
      lumaColorBoost = 0.0;
    }
    configureRulerForActiveTool();
    pushLuma();
  }

  private void resetAllTools() {
    lumaMode = "identity";
    lumaMult = 1.0;
    lumaTargetNits = refPeakNits();
    lumaBias = 0.50;
    lumaColorBoost = 0.0;
    configureRulerForActiveTool();
    pushLuma();
  }

  private void updateReadout() {
    valueReadout.setEnabled(exportDraft.format != 6);
    if (exportDraft.format == 6) {
      valueReadout.setText(UiStrings.get(this, "Extract Gain Map"));
      histogramView.setParams(refPeakNits(), refPeakNits(), lumaBias, true);
      return;
    }
    double ref = refPeakNits();
    double tgt = effectiveTargetNits();
    double mult = displayedMultiplier(ref, tgt);
    if (activeTool == 0) {
      String nits = AdjustmentInput.NITS.format(tgt) + " nit" + (tgt > 4000 ? "↑" : "");
      String ratio = AdjustmentInput.MULTIPLIER.format(mult) + "×" + (mult > 8 ? "↑" : "");
      valueReadout.setText(sliderIsMult
          ? ratio + "  (" + nits + ")" : nits + "  (" + ratio + ")");
    } else if (activeTool == 1) {
      valueReadout.setText(String.format(Locale.ROOT, "%.2f", lumaBias));
    } else {
      String hint = lumaColorBoost > 0.0 && tgt <= ref
          ? "  " + UiStrings.get(this, "Only applies when brightening") : "";
      valueReadout.setText(Math.round(lumaColorBoost * 100.0) + "%" + hint);
    }
    histogramView.setParams(ref, tgt, lumaBias, comparingOriginal || "identity".equals(lumaMode));
  }

  private void ensureFrameAssetsExtracted() {
    if (frameAssetsReady) return;
    frameAssetsReady = true;
    try {
      File font = new File(getFilesDir(), "Roboto-Bold.ttf");
      if (!font.exists()) {
        try (InputStream in = getAssets().open("fonts/Roboto-Bold.ttf");
             FileOutputStream out = new FileOutputStream(font)) {
          byte[] buf = new byte[16384]; int n;
          while ((n = in.read(buf)) != -1) out.write(buf, 0, n);
        }
      }
      frameFontPath = font.getAbsolutePath();
      File logoDir = new File(getFilesDir(), "frame-logos");
      if (!logoDir.exists()) logoDir.mkdirs();
      String[] logos = getAssets().list("frame-logos");
      if (logos != null) {
        for (String name : logos) {
          if (!name.endsWith(".svg")) continue;
          File dst = new File(logoDir, name);
          if (!dst.exists()) {
            try (InputStream in = getAssets().open("frame-logos/" + name);
                 FileOutputStream out = new FileOutputStream(dst)) {
              byte[] buf = new byte[8192]; int n;
              while ((n = in.read(buf)) != -1) out.write(buf, 0, n);
            }
          }
        }
      }
      frameLogoDir = logoDir.getAbsolutePath();
    } catch (Exception ignored) {}
  }

  private void pushLuma() {
    boolean editable = exportDraft.format != 6;
    if (frameTopBtn != null) frameTopBtn.setEnabled(editable);
    if (modeToggleBtn != null) modeToggleBtn.setEnabled(editable);
    if (resetAllBtn != null) resetAllBtn.setEnabled(editable);
    for (View tool : toolBtns) if (tool != null) tool.setEnabled(editable);
    if (ruler != null) ruler.setEnabled(editable);
    int mode = !editable ? 0 : "nits".equals(lumaMode) ? 1 : "mult".equals(lumaMode) ? 2 : 0;
    float tgt = (float) effectiveTargetNits();
    long session;
    synchronized (lock) { session = nativeSession; }
    if (session != 0) {
      if (photoFrame) {
        ensureFrameAssetsExtracted();
        NativeBridge.previewSetFrameAssets(session, frameFontPath, frameLogoDir);
        String json=exportDraft.frame.json();
        if(frameSession!=session || !frameJson.equals(json)){
          frameRatio=NativeBridge.previewFrameOptions(session,json);
          frameSession=session;
          frameJson=json;
        }
      }
      NativeBridge.previewSetLuma(session, mode, tgt, (float) lumaMult,
          (float) lumaBias, (float) lumaColorBoost, comparingOriginal ? 1 : 0);
      boolean framed=editable && photoFrame && !comparingOriginal;
      NativeBridge.previewSetFrame(session, framed ? 1 : 0);
      synchronized(lock) {
        float next=framed?frameRatio:1f;
        if(canvasRatio!=next) {
          y+=imageHeight*scale*(canvasRatio-next)*.5f;
          canvasRatio=next;
          if(isFit) fitLocked();
        }
      }
      float effectiveTargetRatio = comparingOriginal || mode == 0 ? 1f : tgt / 203f;
      peak = Math.max(1f, Math.min(16f, Math.max(basePeak, effectiveTargetRatio)));
      int curMode;
      boolean isAttached;
      float prevHeadroom;
      synchronized (lock) { isAttached = attached; curMode = attachMode; prevHeadroom = lastAppliedHeadroom; }
      if (isAttached && Math.abs(peak - prevHeadroom) > 0.01f) {
        applyHeadroom(curMode);
      }
      requestRender();
    }
    styleToggle(frameTopBtn, photoFrame);
    updateReadout();
  }

  private String snapshotEditor() throws org.json.JSONException {
    exportDraft.photoFrame = photoFrame && exportDraft.format != 6;
    exportDraft.lumaMode = exportDraft.format == 6 ? "identity" : lumaMode;
    exportDraft.lumaTargetNits = lumaTargetNits;
    exportDraft.lumaMultiplier = lumaMult;
    exportDraft.lumaMidtoneFollow = lumaBias;
    exportDraft.lumaColorBoost = lumaColorBoost;
    return exportDraft.save().toString();
  }

  @Override protected void onSaveInstanceState(Bundle state) {
    try { state.putString("editor_options", snapshotEditor()); }
    catch (org.json.JSONException ignored) {}
    super.onSaveInstanceState(state);
  }

  private void queueEditor(Uri selectedTree) throws org.json.JSONException {
    if (!exportDraft.validSuffix()) {
      android.widget.Toast.makeText(this, UiStrings.get(this, "Suffix contains an invalid character"),
          android.widget.Toast.LENGTH_SHORT).show();
      return;
    }
    if (editingTaskIndex < 0 && selectedTree == null &&
        getSharedPreferences(Options.PREFERENCES, 0).getString("folder", "").isEmpty()) {
      startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
          .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION |
                    Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION), PICK_OUTPUT);
      return; // Cancellation leaves this editor and its draft open.
    }
    Intent res = new Intent().setData(getIntent().getData())
        .putExtra("source_id", getIntent().getStringExtra("source_id"))
        .putExtra("options_json", snapshotEditor())
        .putExtra("editing_task_index", editingTaskIndex)
        .putExtra("source_name", sourceName)
        .putExtra("action_queue", true);
    if (selectedTree != null) res.putExtra("output_tree", selectedTree.toString());
    setResult(RESULT_OK, res);
    finish();
  }

  @Override protected void onActivityResult(int request, int result, Intent data) {
    super.onActivityResult(request, result, data);
    if (request != PICK_OUTPUT || result != RESULT_OK || data == null || data.getData() == null) return;
    try {
      int access = Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION;
      if ((data.getFlags() & access) != access) throw new SecurityException("Folder needs read and write access");
      getContentResolver().takePersistableUriPermission(data.getData(), access);
      queueEditor(data.getData());
    } catch (Exception e) {
      android.widget.Toast.makeText(this, AppModel.message(e), android.widget.Toast.LENGTH_LONG).show();
    }
  }

  private boolean leavingExport;
  private android.window.OnBackInvokedCallback exportBack;
  private android.animation.ValueAnimator exportTransition;

  private void cancelExportTransition() {
    if (exportTransition == null) return;
    exportTransition.removeAllListeners();
    exportTransition.cancel();
    exportTransition = null;
  }

  private void animateExport(View page, boolean entering) {
    if (Build.VERSION.SDK_INT < 34) return;
    cancelExportTransition();
    // Keep the window covered so HDR compositors don't reuse the first frame's crop.
    ColorDrawable backdrop = (ColorDrawable) exportOverlay.getBackground();
    if (entering) {
      backdrop.setAlpha(1);
      page.setTranslationX(dp(96));
      page.setAlpha(0f);
    }
    float fromX = page.getTranslationX(), toX = entering ? 0f : dp(96);
    float fromAlpha = page.getAlpha(), toAlpha = entering ? 1f : 0f;
    int fadeDelay = entering ? 50 : 35;
    int fadeDuration = 83;
    int slideDuration = 450;
    int duration = entering ? slideDuration : fadeDelay + fadeDuration;
    android.view.animation.Interpolator motion = android.view.animation.AnimationUtils.loadInterpolator(
        this, android.R.interpolator.fast_out_extra_slow_in);
    exportTransition = android.animation.ValueAnimator.ofFloat(0f, duration);
    exportTransition.setDuration(duration);
    exportTransition.setInterpolator(new android.view.animation.LinearInterpolator());
    exportTransition.addUpdateListener(anim -> {
      float elapsed = (float) anim.getAnimatedValue();
      float slide = motion.getInterpolation(elapsed / slideDuration);
      float fade = Math.max(0f, Math.min(1f, (elapsed - fadeDelay) / fadeDuration));
      float alpha = fromAlpha + (toAlpha - fromAlpha) * fade;
      backdrop.setAlpha(Math.max(1, Math.round(alpha * 255)));
      page.setAlpha(alpha);
      page.setTranslationX(fromX + (toX - fromX) * slide);
      exportOverlay.invalidate();
      windowRoot.invalidate();
    });
    exportTransition.addListener(new android.animation.AnimatorListenerAdapter() {
      @Override public void onAnimationEnd(android.animation.Animator animation) {
        exportTransition = null;
        if (entering || isDestroyed()) return;
        exportOverlay.setVisibility(View.GONE);
        exportOverlay.removeAllViews();
        detachExportBack();
        leavingExport = false;
        exportBtnTop.requestFocus();
      }
    });
    exportTransition.start();
  }

  private void closeExport() {
    if (leavingExport || exportOverlay.getVisibility() != View.VISIBLE) return;
    leavingExport = true;
    View page = exportOverlay.getChildAt(0);
    page.requestFocus();
    getSystemService(android.view.inputmethod.InputMethodManager.class)
        .hideSoftInputFromWindow(page.getWindowToken(), 0);
    animateExport(page, false);
  }

  private void openExportOverlay() {
    if (Build.VERSION.SDK_INT < 34 || leavingExport) return;
    boolean entering = exportOverlay.getVisibility() != View.VISIBLE;
    if (!entering) cancelExportTransition();
    final boolean land = landscapeUi;
    exportOverlay.removeAllViews();
    LinearLayout root = new LinearLayout(this);
    root.setOrientation(LinearLayout.VERTICAL);
    root.setPadding(dp(20), dp(land ? 16 : 36), dp(20), dp(land ? 14 : 18));

    TextView heading = new TextView(this);
    heading.setText(UiStrings.get(this, "Export"));
    heading.setTextColor(getColor(R.color.preview_on_surface));
    heading.setTextSize(land ? 18 : 20);
    root.addView(heading);

    LinearLayout formTop = new LinearLayout(this);
    formTop.setOrientation(LinearLayout.VERTICAL);
    LinearLayout formBottom = new LinearLayout(this);
    formBottom.setOrientation(LinearLayout.VERTICAL);

    LinearLayout footer = new LinearLayout(this);
    footer.setOrientation(LinearLayout.HORIZONTAL);
    Button backBtn = new Button(this);
    backBtn.setText(UiStrings.get(this, "Back"));
    backBtn.setAllCaps(false);
    UiStyle.button(backBtn, R.color.preview_surface_container_highest, R.color.preview_on_surface);
    backBtn.setOnClickListener(v -> closeExport());
    LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(0, dp(land ? 32 : 36), 1);
    blp.setMarginEnd(dp(8));
    footer.addView(backBtn, blp);

    Button queueBtn = new Button(this);
    queueBtn.setText(UiStrings.get(this, editingTaskIndex >= 0 ? "Update" : "Queue"));
    queueBtn.setAllCaps(false);
    UiStyle.button(queueBtn, R.color.preview_primary, R.color.preview_on_primary);
    queueBtn.setOnClickListener(v -> {
      try {
        if (!leavingExport) queueEditor(null);
      } catch (Exception e) {
        android.widget.Toast.makeText(this, AppModel.message(e), android.widget.Toast.LENGTH_LONG).show();
      }
    });
    footer.addView(queueBtn, new LinearLayout.LayoutParams(0, dp(land ? 32 : 36), 1));

    if (land) {
      LinearLayout cols = new LinearLayout(this);
      cols.setOrientation(LinearLayout.HORIZONTAL);
      LinearLayout.LayoutParams colsLp = new LinearLayout.LayoutParams(-1, 0, 1);
      colsLp.topMargin = dp(6);
      root.addView(cols, colsLp);

      ScrollView leftScroll = new ScrollView(this);
      leftScroll.addView(formTop);
      LinearLayout.LayoutParams lslp = new LinearLayout.LayoutParams(0, -1, 1);
      lslp.setMarginEnd(dp(16));
      cols.addView(leftScroll, lslp);

      LinearLayout rightCol = new LinearLayout(this);
      rightCol.setOrientation(LinearLayout.VERTICAL);
      ScrollView rightScroll = new ScrollView(this);
      rightScroll.addView(formBottom);
      rightCol.addView(rightScroll, new LinearLayout.LayoutParams(-1, 0, 1));
      LinearLayout.LayoutParams flp = new LinearLayout.LayoutParams(-1, -2);
      flp.topMargin = dp(8);
      rightCol.addView(footer, flp);
      cols.addView(rightCol, new LinearLayout.LayoutParams(0, -1, 1));
    } else {
      ScrollView scroll = new ScrollView(this);
      LinearLayout form = new LinearLayout(this);
      form.setOrientation(LinearLayout.VERTICAL);
      form.setPadding(0, dp(10), 0, dp(10));
      form.addView(formTop);
      form.addView(formBottom);
      scroll.addView(form);
      root.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
      root.addView(footer);
    }

    exportDraft.photoFrame = photoFrame;
    final Runnable[] renderForm = new Runnable[1];
    final boolean[] rebuilding = {false};
    renderForm[0] = () -> {
      rebuilding[0] = true;
      formTop.removeAllViews();
      formBottom.removeAllViews();
      int f = exportDraft.format;

      TextView fmtLbl = darkLabel(UiStrings.get(this, "Format"));
      formTop.addView(fmtLbl);
      Spinner fmt = new ChoiceSpinner(this, Options.formatLabels(), Options.formatRow(f));
      fmt.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
        @Override public void onNothingSelected(AdapterView<?> p) {}
        @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
          pos = Options.formatId(pos);
          if (p.getParent() != formTop || rebuilding[0] || pos == exportDraft.format) return;
          Options previous = exportDraft;
          exportDrafts.put(previous.format, previous);
          exportDraft = exportDrafts.get(pos);
          if (exportDraft == null)
            exportDraft = Options.load(getSharedPreferences(Options.PREFERENCES, 0), pos);
          exportDraft.frame=previous.frame;
          exportDraft.useSuffix = previous.useSuffix;
          exportDraft.carryCustomSuffixFrom(previous);
          if (pos == 6) photoFrame = false;
          else if (previous.format == 6) photoFrame = exportDraft.photoFrame;
          exportDraft.photoFrame = photoFrame;
          pushLuma();
          renderForm[0].run();
        }
      });
      formTop.addView(fmt);

      boolean gm = exportDraft.gainmap();
      boolean hasTransfer = f == 1 || f == 3 || f == 5 || f == Options.HEIF;
      LinearLayout colorRow = new LinearLayout(this);
      if (hasTransfer) formTop.addView(colorRow, -1, -2);
      if (f == 0 || f == 1 || f == 2 || f == 3 || f == 5 || f == Options.HEIF || f == Options.EXR) {
        String[] labels = f == Options.EXR ? Options.EXR_LABELS : f == 0 ? new String[]{"Display P3"}
            : gm ? new String[]{"Display P3", "Rec.2020"} : new String[]{"Rec.2020", "Display P3"};
        String[] codes = f == Options.EXR ? Options.EXR_CODES : f == 0 ? new String[]{"p3"}
            : gm ? new String[]{"p3", "rec2020"} : new String[]{"rec2020", "p3"};
        LinearLayout gamutCell = hasTransfer ? UiStyle.choiceCell(colorRow) : formTop;
        gamutCell.addView(darkLabel(UiStrings.get(this, "Color gamut")));
        int sel = 0;
        for (int i = 0; i < codes.length; i++) if (codes[i].equals(exportDraft.gamut)) sel = i;
        Spinner gam = new ChoiceSpinner(this, labels, sel);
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
        transferCell.addView(darkLabel(UiStrings.get(this, "HDR representation")));
        Spinner tr = new ChoiceSpinner(this, choices, Math.min(exportDraft.transfer, choices.length - 1));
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
        LinearLayout columns = new LinearLayout(this);
        formTop.addView(columns);
        for (boolean depth : new boolean[]{true, false}) {
          LinearLayout cell = UiStyle.choiceCell(columns);
          cell.addView(darkLabel(UiStrings.get(this, depth ? "Bit depth" : "Chroma sampling")));
          Spinner choice = new ChoiceSpinner(this, depth ? exportDraft.depths() : Options.CHROMA,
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
        formTop.addView(darkLabel(UiStrings.get(this, "Gain map resolution")));
        int scIdx = exportDraft.scale == 4 ? 0 : exportDraft.scale == 1 ? 2 : 1;
        Spinner sc = new ChoiceSpinner(this, new String[]{UiStrings.get(this, "Quarter"), UiStrings.get(this, "Half"), UiStrings.get(this, "Full")}, scIdx);
        sc.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
          @Override public void onNothingSelected(AdapterView<?> p) {}
          @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
            if (p.getParent() == formTop) exportDraft.scale = new int[]{4, 2, 1}[pos];
          }
        });
        formTop.addView(sc);
        if (f == 0) {
          formTop.addView(darkLabel(UiStrings.get(this, "Gain map channels")));
          Spinner ch = new ChoiceSpinner(this, new String[]{UiStrings.get(this, "Mono"), "RGB"}, exportDraft.channels);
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
          LinearLayout labels = new LinearLayout(this);
          LinearLayout.LayoutParams firstLabel = new LinearLayout.LayoutParams(0, -2, 1);
          firstLabel.rightMargin = dp(8);
          labels.addView(darkLabel(UiStrings.get(this, "Precision")), firstLabel);
          labels.addView(darkLabel(UiStrings.get(this, "Compression")), new LinearLayout.LayoutParams(0, -2, 1));
          formTop.addView(labels);
          controls = new LinearLayout(this);
          formTop.addView(controls);
          Spinner precision = new ChoiceSpinner(this, new String[]{"FP16","FP32"}, exportDraft.transfer);
          precision.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onNothingSelected(AdapterView<?> p) {}
            @Override public void onItemSelected(AdapterView<?> p, View v, int pos, long id) {
              if (p.getParent() != null && p.getParent().getParent() == formTop) exportDraft.transfer = pos;
            }
          });
          LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -2, 1);
          lp.rightMargin = dp(8);
          controls.addView(precision, lp);
        } else formTop.addView(darkLabel(UiStrings.get(this, "TIFF compression")));
        final LinearLayout parent = controls;
        int cpCur = exportDraft.compressed ? 0 : 1;
        Spinner cp = new ChoiceSpinner(this, new String[]{"Deflate", "Uncompressed"}, cpCur);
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
        formTop.addView(darkLabel(UiStrings.get(this, "Gain map export")));
        Spinner ex = new ChoiceSpinner(this, new String[]{UiStrings.get(this, "Original"), "PNG", "TIFF", "JPEG"}, exportDraft.extraction);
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

      LinearLayout checks = new LinearLayout(this);
      checks.setOrientation(LinearLayout.HORIZONTAL);
      checks.setPadding(0, dp(8), 0, dp(4));
      boolean forcedLossless = f == 1 || f == 2 || f == Options.EXR;
      CheckBox losslessChk = darkCheck(UiStrings.get(this, "Lossless"), forcedLossless || exportDraft.lossless);
      losslessChk.setEnabled(f == 3 || f == 4);
      CheckBox exifChk = darkCheck("EXIF", !photoFrame && f != 6 && exportDraft.exif);
      exifChk.setEnabled(!photoFrame && f != 6);
      exifChk.setOnCheckedChangeListener((b, c) -> { if (!photoFrame) exportDraft.exif = c; });
      CheckBox xmpChk = darkCheck("XMP", !photoFrame && f != 6 && exportDraft.xmp);
      xmpChk.setEnabled(!photoFrame && f != 6);
      xmpChk.setOnCheckedChangeListener((b, c) -> { if (!photoFrame) exportDraft.xmp = c; });
      CheckBox frameChk = darkCheck(UiStrings.get(this, "Frame"), f != 6 && photoFrame);
      frameChk.setEnabled(f != 6);
      frameChk.setOnCheckedChangeListener((b, c) -> {
        exportDraft.setFrameFromControls(c, exifChk.isChecked(), xmpChk.isChecked());
        photoFrame = exportDraft.photoFrame;
        exifChk.setChecked(!photoFrame && exportDraft.exif);
        xmpChk.setChecked(!photoFrame && exportDraft.xmp);
        exifChk.setEnabled(!photoFrame);
        xmpChk.setEnabled(!photoFrame);
        pushLuma();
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
        TextView qLbl = darkLabel(UiStrings.format(this, comp ? "Compression: %s" : "Quality: %s", exportDraft.quality));
        formBottom.addView(qLbl);
        SeekBar qBar = new SeekBar(this);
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
            qLbl.setText(UiStrings.format(HdrPreviewActivity.this, comp ? "Compression: %s" : "Quality: %s", p + 1));
          }
          @Override public void onStartTrackingTouch(SeekBar s) {}
          @Override public void onStopTrackingTouch(SeekBar s) {}
        });
        formBottom.addView(qBar);
      }

      LinearLayout sufRow = new LinearLayout(this);
      sufRow.setGravity(Gravity.CENTER_VERTICAL);
      CheckBox sufChk = darkCheck(UiStrings.get(this, "Use suffix"), exportDraft.useSuffix);

      sufRow.addView(sufChk);
      android.widget.EditText sufEdit = new android.widget.EditText(this);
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

    exportOverlay.addView(root, new FrameLayout.LayoutParams(-1, -1));
    exportOverlay.setBackground(new ColorDrawable(getColor(R.color.preview_surface)));
    root.setFocusableInTouchMode(true);
    exportOverlay.setVisibility(View.VISIBLE);
    root.requestFocus();
    if (entering) {
      exportBack = this::closeExport;
      getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
          android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, exportBack);
      animateExport(root, true);
    }
    exportOverlay.bringToFront();
  }

  private TextView darkLabel(String text) {
    TextView t = new TextView(this);
    t.setText(text);
    t.setTextColor(Color.argb(195, 255, 255, 255));
    t.setTextSize(13);
    t.setPadding(0, dp(8), 0, dp(2));
    return t;
  }

  private CheckBox darkCheck(String text, boolean checked) {
    CheckBox c = new CheckBox(this);
    c.setText(text);
    c.setSingleLine();
    c.setAutoSizeTextTypeUniformWithConfiguration(10, 14, 1, android.util.TypedValue.COMPLEX_UNIT_SP);
    int ink = getColor(R.color.preview_on_surface);
    c.setTextColor(UiStyle.enabledColors(ink, (ink & 0xffffff) | 0x66000000));
    c.setChecked(checked);
    return c;
  }

  @Override public void onBackPressed() {
    if (exportOverlay != null && exportOverlay.getVisibility() == View.VISIBLE) {
      closeExport();
      return;
    }
    super.onBackPressed();
  }

  @Override public void onWindowFocusChanged(boolean hasFocus) {
    super.onWindowFocusChanged(hasFocus);
    if (hasFocus && !closing) hideSystemBars();
  }

  @Override public void onConfigurationChanged(Configuration newConfig) {
    super.onConfigurationChanged(newConfig);
    if (frameMenu!=null) frameMenu.dismiss();
    if (colorMenu != null) colorMenu.dismiss();
    if (closing) return;
    lastConfigWidthPx = newConfig.screenWidthDp > 0 ? dp(newConfig.screenWidthDp) : 0;
    boolean nowLand = isLandscapeConfig(newConfig);
    if (nowLand != landscapeUi) {
      landscapeUi = nowLand;
      applyChromeOrientation(landscapeUi);
      applyChromeVisibilityImmediate();
      if (exportOverlay != null && exportOverlay.getVisibility() == View.VISIBLE) {
        openExportOverlay();
      }
    } else {
      if (landscapeUi && rightSlot != null) {
        android.view.ViewGroup.LayoutParams rlp = rightSlot.getLayoutParams();
        int rw = rightPanelWidth();
        if (rlp != null && rlp.width != rw) {
          rlp.width = rw;
          rightSlot.setLayoutParams(rlp);
        }
      }
      updateHistogramPlacement();
    }
    hideSystemBars();
    if (Build.VERSION.SDK_INT >= 34) {
      syncDisplayHdrListener();
      float next = readDisplayHeadroom(getDisplay());
      boolean changed;
      synchronized (lock) {
        changed = Math.abs(next - displayHeadroom) > 0.01f;
        if (changed) displayHeadroom = next;
      }
      if (changed) requestRender();
    }
  }

  private void hideSystemBars() {
    if (Build.VERSION.SDK_INT < 30) return;
    WindowInsetsController controller = getWindow().getInsetsController();
    if (controller == null) return;
    controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
    controller.hide(WindowInsets.Type.systemBars());
  }

  private final class ProbeOverlay extends View {
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final int[] colors = {0xffff8585, 0xff80e5a2, 0xff82baff, 0xffedf2fa, 0xffc4ccd8};
    private final String[] fields = new String[5];
    private float[] lastReading;
    private int count;
    private int px, py;
    private float lensX, lensY, lensRadius;
    private float markerOpacity;
    private int clipTop, clipRight, clipBottom;

    void updateClip() {
      float[] rect = activeRectFor(width, height, true);
      synchronized (lock) {
        clipTop = Math.round(rect[1]);
        clipRight = Math.round(rect[2]);
        clipBottom = Math.round(rect[3]);
      }
    }

    void fade(float opacity) {
      setAlpha(opacity);
      synchronized (lock) { markerOpacity = opacity; }
    }
    private boolean centered, dragging, recalling, moved, pinching;
    private float left, top, step, downX, downY;

    ProbeOverlay() { super(HdrPreviewActivity.this); }

    void syncVisibility() {
      setVisibility(showProbe && chromeVisible ? VISIBLE : GONE);
      fade(showProbe && chromeVisible ? 1f : 0f);
      invalidate();
    }

    void reset() {
      synchronized (lock) { lensRadius = 0; centered = false; }
      dragging = recalling = moved = false;
      step = 0;
      count = 0;
      invalidate();
    }

    // The renderer returns RGBA and the exact on-screen photo origin and pixel step.
    void sample(long session, int sx, int sy) {
      float[] result = new float[7];
      NativeBridge.previewProbe(session, sx, sy, result);
      post(() -> {
        synchronized (lock) { if (closing || nativeSession != session || !showProbe) return; }
        left = result[4]; top = result[5]; step = result[6];
        if (!(step > 0)) return;
        if (!centered) { recall(); return; }
        if (sx != px || sy != py) return;
        if (count != 0 && result[0] == lastReading[0] && result[1] == lastReading[1]
            && result[2] == lastReading[2] && result[3] == lastReading[3]) return;
        lastReading = result;
        count = result[3] < 1 ? 5 : 4;
        double luma = .2627*result[0] + .6780*result[1] + .0593*result[2];
        for (int i = 0; i < count; ++i) {
          double v = i == 3 ? luma : result[i == 4 ? 3 : i];
          double m = Math.abs(v);
          String fmt = m >= 1e6 || (m > 0 && m < .001) ? "%.2e" :
              m < 1 ? "%.3f" : m < 100 ? "%.2f" : m < 10000 ? "%.1f" : "%.0f";
          fields[i] = "RGBYA".charAt(i) + " " + String.format(Locale.ROOT, fmt, v) + (i == 3 ? " nit" : "");
        }
        invalidate();
      });
    }

    private void recall() {
      float[] r = activeRectFor(width, height, true);
      move((r[0]+r[2])*.5f, (r[1]+r[3])*.5f);
    }

    private void move(float sx, float sy) {
      if (!(step > 0)) return;
      synchronized (lock) {
        px = (int)Math.floor((sx-left)/step);
        py = (int)Math.floor((sy-top)/step);
        centered = true;
      }
      invalidate();
      requestRender();
    }

    private float markerX() { return left + (px+.5f)*step; }
    private float markerY() { return top + (py+.5f)*step; }

    private void placeLens(float sx, float sy, float[] r) {
      float radius = Math.min(dp(48), Math.min(r[2], r[3]-r[1])*.5f);
      float cx = Math.max(radius, Math.min(r[2]-radius, sx));
      float above = sy-dp(80), below = sy+dp(80);
      float cy = above-radius >= r[1] ? above : below;
      if (showHistogram && cx+radius > histogramView.getLeft() && cy-radius < histogramView.getBottom()) {
        if (below+radius <= r[3] && below-radius >= histogramView.getBottom()) cy = below;
        else cx = Math.max(radius, histogramView.getLeft()-radius-dp(4));
      }
      cy = Math.max(r[1]+radius, Math.min(r[3]-radius, cy));
      if (Math.hypot(cx-sx,cy-sy) < radius+dp(16)) {
        cx = sx < r[2]*.5f ? r[2]-radius : radius;
      }
      synchronized (lock) {
        lensX = cx; lensY = cy; lensRadius = radius;
      }
    }

    private void finishDrag() {
      dragging = recalling = false;
      synchronized (lock) { lensRadius = 0; }
      requestRender();
    }

    boolean handleTouch(MotionEvent e) {
      float sx = e.getX(), sy = e.getY();
      int action = e.getActionMasked();
      if (action == MotionEvent.ACTION_DOWN) {
        float[] r = activeRectFor(width, height, true);
        pinching = false;
        downX = sx; downY = sy;
        moved = false;
        recalling = sy >= r[1]-dp(PROBE_HEIGHT) && sy < r[1] && sx < r[2];
        dragging = !recalling && centered && markerX() >= 0 && markerX() < r[2]
            && markerY() >= r[1] && markerY() < r[3]
            && Math.hypot(sx-markerX(),sy-markerY()) <= dp(24);
        if (dragging || recalling) snapInterruptedFitToTarget();
        if (dragging) {
          placeLens(sx, sy, r);
          requestRender();
        }
      }
      // The scale detector sees the entire stream. Keep an unmatched UP away from
      // the single-touch detector when a second finger takes over a probe drag.
      if (pinching) return true;
      if (!dragging && !recalling) return false;
      if (action == MotionEvent.ACTION_POINTER_DOWN || action == MotionEvent.ACTION_CANCEL) {
        pinching = action == MotionEvent.ACTION_POINTER_DOWN;
        finishDrag();
        return true;
      }
      if (Math.hypot(sx-downX,sy-downY) > dp(4)) moved = true;
      if ((action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_UP) && dragging && moved) {
        float[] r = activeRectFor(width, height, true);
        placeLens(sx, sy, r);
        move(Math.max(0, Math.min(r[2]-1,sx)), Math.max(r[1], Math.min(r[3]-1,sy)));
      }
      if (action == MotionEvent.ACTION_UP) {
        if (recalling && !moved) recall();
        finishDrag();
      }
      return true;
    }

    @Override protected void onDraw(Canvas c) {
      float[] r = activeRectFor(width, height, true);
      float w = r[2], bar = dp(PROBE_HEIGHT);
      paint.setStyle(Paint.Style.FILL);
      paint.setColor(0xff141414);
      c.drawRect(0,r[1]-bar,w,r[1],paint);
      if (count != 0) {
        paint.setTextAlign(Paint.Align.CENTER);
        paint.setTextSize(dp(12));
        float cell = dp(72);
        for (int i = 0; i < count; i++) cell = Math.max(cell, paint.measureText(fields[i])+dp(5));
        if (cell*count > w) {
          paint.setTextSize(paint.getTextSize()*w/(cell*count));
          cell = w/count;
        }
        float baseline = r[1] - (bar + paint.ascent() + paint.descent())*.5f;
        for (int i = 0; i < count; ++i) {
          paint.setColor(colors[i]);
          c.drawText(fields[i], w*.5f + (i-(count-1)*.5f)*cell, baseline, paint);
        }
      }
    }
  }

  private void setupGestures() {
    ScaleGestureDetector pinch = new ScaleGestureDetector(this,
        new ScaleGestureDetector.SimpleOnScaleGestureListener() {
          @Override public boolean onScaleBegin(ScaleGestureDetector d) {
            snapInterruptedFitToTarget();
            return true;
          }
          @Override public boolean onScale(ScaleGestureDetector d) {
            float factor = d.getScaleFactor();
            if (factor == 1f) return true;
            synchronized (lock) { zoomLocked(factor, d.getFocusX(), d.getFocusY()); }
            requestRender();
            return true;
          }
        });
    GestureDetector gestures = new GestureDetector(this,
        new GestureDetector.SimpleOnGestureListener() {
          @Override public boolean onDown(MotionEvent e) {
            // Stop spring-back but let a second tap reverse the running panel animation.
            if (bounceAnim != null) { bounceAnim.cancel(); bounceAnim = null; }
            return true;
          }
          @Override public boolean onSingleTapConfirmed(MotionEvent e) {
            chromeVisible = !chromeVisible;
            applyChromeVisibility();
            return true;
          }
          @Override public boolean onDoubleTap(MotionEvent e) {
            snapInterruptedFitToTarget();
            animateDoubleTapZoom(e.getX(), e.getY());
            return true;
          }
          @Override public boolean onScroll(MotionEvent a, MotionEvent b, float dx, float dy) {
            snapInterruptedFitToTarget();
            synchronized (lock) {
              float[] bounds = clampedXY(x, y);
              float rx = Math.abs(x - bounds[0]) > 0.5f ? 0.35f : 1.0f;
              float ry = Math.abs(y - bounds[1]) > 0.5f ? 0.35f : 1.0f;
              x -= dx * rx;
              y -= dy * ry;
              // Keep Fit active through spring-back.
            }
            requestRender();
            return true;
          }
          @Override public void onLongPress(MotionEvent e) {
            snapInterruptedFitToTarget();
            comparingOriginal = true;
            pushLuma();
          }
        });
    view.setOnTouchListener((v, event) -> {
      pinch.onTouchEvent(event);
      if (showProbe && chromeVisible && probe.handleTouch(event)) {
        if (event.getActionMasked() == MotionEvent.ACTION_UP) springBackIfOverscrolled();
        return true;
      }
      if (!pinch.isInProgress()) gestures.onTouchEvent(event);
      int action = event.getActionMasked();
      if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
        if (comparingOriginal) {
          comparingOriginal = false;
          pushLuma();
        }
        if (!pinch.isInProgress()) springBackIfOverscrolled();
        if (action == MotionEvent.ACTION_UP) v.performClick();
      }
      return true;
    });
  }

  private float[] clampedXY(float cx, float cy) {
    return clampedXY(cx, cy, chromeVisible);
  }

  private float[] clampedXY(float cx, float cy, boolean withChrome) {
    return clampedXYForScale(cx, cy, scale, withChrome);
  }

  private float[] clampedXYForScale(float cx, float cy, float targetScale, boolean withChrome) {
    if (width <= 0 || height <= 0 || imageWidth <= 0 || imageHeight <= 0) return new float[]{cx, cy};
    float[] r = activeRectFor(width, height, withChrome);
    float availW = Math.max(1f, r[2] - r[0]);
    float availH = Math.max(1f, r[3] - r[1]);
    float drawW = imageWidth * targetScale, drawH = canvasHeight() * targetScale;
    float tx = drawW <= availW ? r[0] + (availW - drawW) * 0.5f
                               : Math.max(r[2] - drawW, Math.min(r[0], cx));
    float ty = drawH <= availH ? r[1] + (availH - drawH) * 0.5f
                               : Math.max(r[3] - drawH, Math.min(r[1], cy));
    return new float[]{tx, ty};
  }

  private void springBackIfOverscrolled() {
    if (zoomAnim != null && zoomAnim.isRunning()) return;
    float sx, sy, ex, ey;
    synchronized (lock) {
      sx = x; sy = y;
      float[] t = clampedXY(x, y);
      ex = t[0]; ey = t[1];
    }
    if (Math.abs(ex - sx) < 0.5f && Math.abs(ey - sy) < 0.5f) return;
    if (bounceAnim != null) bounceAnim.cancel();
    bounceAnim = android.animation.ValueAnimator.ofFloat(0f, 1f);
    bounceAnim.setDuration(260);
    bounceAnim.setInterpolator(new android.view.animation.DecelerateInterpolator(2.2f));
    bounceAnim.addUpdateListener(a -> {
      float f = (float) a.getAnimatedValue();
      synchronized (lock) {
        x = sx + (ex - sx) * f;
        y = sy + (ey - sy) * f;
      }
      requestRender();
    });
    bounceAnim.addListener(new android.animation.AnimatorListenerAdapter() {
      private boolean cancelled = false;
      @Override public void onAnimationCancel(android.animation.Animator animation) {
        cancelled = true;
      }
      @Override public void onAnimationEnd(android.animation.Animator animation) {
        if (bounceAnim == animation) bounceAnim = null;
        if (cancelled) return;
        synchronized (lock) {
          if (width > 0 && height > 0 && imageWidth > 0 && imageHeight > 0) {
            float[] ft = computeFitTarget(chromeVisible);
            if (Math.abs(scale - ft[0]) < 1e-3f) {
              isFit = true;
            }
          }
        }
      }
    });
    bounceAnim.start();
  }

  private void animateDoubleTapZoom(float fx, float fy) {
    float ss, sx, sy, es, ex, ey;
    synchronized (lock) {
      if (width <= 0 || height <= 0 || imageWidth <= 0 || imageHeight <= 0 || fitScale <= 0f) return;
      ss = scale; sx = x; sy = y;
      if (!isFit) {
        fitScale = Math.min((float) width / imageWidth, (float) height / canvasHeight());
        float[] t = computeFitTarget(chromeVisible);
        es = t[0]; ex = t[1]; ey = t[2];
        isFit = true;
      } else {
        float maxZoom = Math.max(fitScale * 32f, 4f);
        es = Math.max(fitScale * .25f, Math.min(maxZoom, ss * 2f));
        float ratio = es / ss;
        float[] clamped = clampedXYForScale(fx - (fx - sx) * ratio, fy - (fy - sy) * ratio, es, chromeVisible);
        ex = clamped[0]; ey = clamped[1];
        isFit = false;
      }
      if (Math.abs(es - ss) < 1e-4f && Math.abs(ex - sx) < 0.5f && Math.abs(ey - sy) < 0.5f) {
        scale = es; x = ex; y = ey;
        requestRender();
        return;
      }
    }
    zoomAnim = android.animation.ValueAnimator.ofFloat(0f, 1f);
    zoomAnim.setDuration(240);
    zoomAnim.setInterpolator(new android.view.animation.DecelerateInterpolator(2.0f));
    zoomAnim.addUpdateListener(a -> {
      float f = (float) a.getAnimatedValue();
      synchronized (lock) {
        // Affine interpolation in scale/x/y keeps the tapped focal point drift-free.
        scale = ss + (es - ss) * f;
        x = sx + (ex - sx) * f;
        y = sy + (ey - sy) * f;
      }
      requestRender();
    });
    zoomAnim.addListener(new android.animation.AnimatorListenerAdapter() {
      @Override public void onAnimationEnd(android.animation.Animator animation) {
        if (zoomAnim == animation) zoomAnim = null;
      }
    });
    zoomAnim.start();
  }

  private void zoomLocked(float factor, float fx, float fy) {
    if (imageWidth <= 0 || fitScale <= 0) return;
    if (fitAnim != null) fitAnim.cancel();
    if (zoomAnim != null) { zoomAnim.cancel(); zoomAnim = null; }
    isFit = false;
    float maxZoom = Math.max(fitScale * 32f, 4f);
    float next = Math.max(fitScale * .25f, Math.min(maxZoom, scale * factor));
    float ratio = next / scale;
    x = fx - (fx - x) * ratio; y = fy - (fy - y) * ratio; scale = next;
    clampLocked();
  }
  private void clampLocked() {
    float[] t = clampedXY(x, y, chromeVisible);
    x = t[0]; y = t[1];
  }
  private void fitLocked() {
    if (width <= 0 || height <= 0 || imageWidth <= 0 || imageHeight <= 0) return;
    fitScale = Math.min((float) width / imageWidth, (float) height / canvasHeight());
    float[] t = computeFitTarget(chromeVisible);
    scale = t[0]; x = t[1]; y = t[2];
    isFit = true;
  }

  private String queryName(Uri uri) {
    try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
      if (c != null && c.moveToFirst() && c.getString(0) != null) return c.getString(0);
    } catch (RuntimeException ignored) {}
    return uri.getLastPathSegment() != null ? uri.getLastPathSegment() : "";
  }

  private final Handler colorUi = new Handler(android.os.Looper.getMainLooper());
  private final java.util.concurrent.ExecutorService colorWorker =
      java.util.concurrent.Executors.newSingleThreadExecutor(r -> new Thread(r, "hdr-preview-decode"));
  private volatile int decodeGeneration;
  private boolean linearWorking;
  private int displayedColor;
  private long displayedVersion;
  private AppModel.Source displayedSource;
  private android.widget.PopupWindow frameMenu;
  private long frameSession;
  private String frameJson="";
  private void showFrameMenu() {
    if(closing || exportDraft.format==6 || frameMenu!=null) return;
    if(colorMenu!=null) colorMenu.dismiss();
    FramePicker picker=new FramePicker(this,exportDraft.frame,false,exportDraft,()->{
      if(closing) return;
      photoFrame=exportDraft.photoFrame;
      if(editingTaskIndex<0) exportDraft.frame.store(getSharedPreferences(UiStrings.PREFERENCES,0));
      pushLuma();
    });
    picker.setPadding(dp(8),0,dp(8),dp(8));
    android.widget.ScrollView scroll=new android.widget.ScrollView(this);
    scroll.addView(picker);
    frameMenu=new android.widget.PopupWindow(scroll,Math.min(windowRoot.getWidth(),dp(410)),-2,true);
    frameMenu.setBackgroundDrawable(UiStyle.shape(scroll,getColor(R.color.preview_surface_container),16));
    frameMenu.setOutsideTouchable(true);
    frameMenu.setElevation(dp(8));
    frameMenu.setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
    frameMenu.setOnDismissListener(()->{frameMenu=null;picker.flush();});
    frameMenu.showAsDropDown(landscapeUi ? topRow1 : topBar,0,0,Gravity.END);
  }
  private android.widget.PopupWindow colorMenu;
  private long colorMenuVersion;
  private final Runnable refreshColor = this::decode;

  private void showInputColor() {
    if(frameMenu!=null) frameMenu.dismiss();
    if (closing || displayedSource == null || colorMenu != null) return;
    AppModel.Source source = displayedSource;
    long version = displayedVersion;
    String auto = UiStrings.get(this, "Auto");
    String[] spaces = {auto, "Rec.2020 ST2084", "Rec.2020 HLG", "ACES", "ACEScc", "ACEScct", "ACEScg", "Adobe RGB (1998)",
        "DaVinci Wide Gamut / DaVinci Intermediate", "DaVinci Wide Gamut / Linear", "DCI-P3",
        "Display P3", "P3-D65 Gamma 2.4", "P3-D65 Gamma 2.6", "P3-D65 ST2084", "ProPhoto RGB",
        "Rec.709 (OETF)", "Rec.709 Gamma 2.2", "Rec.709 Gamma 2.4", "Rec.2020 (OETF)",
        "Rec.2020 Gamma 2.4", "scRGB", "sRGB"};
    int[] pairs = {0, 0x101, 0x201, 0xc02, 0x303, 0x403, 0xc03, 0x504, 0x605, 0xc05, 0xa06, 0x1007, 0x907, 0xa07, 0x107, 0xd08,
        0xe09, 0x809, 0x909, 0xf01, 0x901, 0xb09, 0x1009};
    String[] gamuts = {auto, "Rec.2020", "ACES", "ACEScg", "Adobe RGB (1998)", "DaVinci Wide Gamut", "DCI-P3", "P3-D65", "ProPhoto RGB", "sRGB / Rec.709"};
    String[] curves = {auto, "ST2084", "HLG", "ACEScc", "ACEScct", "Adobe RGB (1998)",
        "DaVinci Intermediate", "Gamma 1.8", "Gamma 2.2", "Gamma 2.4", "Gamma 2.6",
        "Linear (80 nit)", "Linear (203 nit)", "ProPhoto RGB", "Rec.709 (OETF)", "Rec.2020 (OETF)", "sRGB"};
    android.content.SharedPreferences prefs = getSharedPreferences(Options.PREFERENCES, 0);
    boolean separateInitially = prefs.getBoolean("separateInputColor", false);
    int[] draft = {source.color};
    LinearLayout panel = new LinearLayout(this);
    panel.setOrientation(LinearLayout.VERTICAL);
    panel.setPadding(dp(12), dp(10), dp(12), dp(4));
    ChoiceSpinner preset = new ChoiceSpinner(this, spaces, 0);
    Runnable syncPreset = () -> {
      for (int i = 0; i < pairs.length; ++i) {
        if (pairs[i] == draft[0]) {
          if (preset.getCount() != pairs.length) preset.setChoices(spaces, i);
          else preset.setSelection(i);
          return;
        }
      }
      String[] custom = java.util.Arrays.copyOf(spaces, spaces.length + 1);
      custom[spaces.length] = gamuts[draft[0] & 255] + " / " + curves[draft[0] >> 8];
      preset.setChoices(custom, spaces.length);
    };
    syncPreset.run();
    Spinner gamut = new ChoiceSpinner(this, gamuts, source.color & 255);
    Spinner curve = new ChoiceSpinner(this, curves, source.color >> 8);
    LinearLayout row = new LinearLayout(this);
    LinearLayout.LayoutParams left = new LinearLayout.LayoutParams(0, -2, 1);
    left.setMarginEnd(dp(6));
    row.addView(gamut, left);
    row.addView(curve, new LinearLayout.LayoutParams(0, -2, 1));
    panel.addView(preset, -1, -2);
    panel.addView(row);
    CheckBox split = darkCheck(UiStrings.get(this, "Separate color gamut and transfer function"), separateInitially);
    row.setVisibility(separateInitially ? View.VISIBLE : View.GONE);
    preset.setVisibility(separateInitially ? View.GONE : View.VISIBLE);
    panel.addView(split, -1, dp(40));
    int width = Math.min(windowRoot.getWidth(), Math.max(topBar.getWidth(), dp(380)));
    colorMenuVersion = version;
    colorMenu = new android.widget.PopupWindow(panel, width, -2, true);
    colorMenu.setBackgroundDrawable(UiStyle.shape(panel, getColor(R.color.preview_surface_container), 16));
    colorMenu.setElevation(dp(8));
    colorMenu.setOutsideTouchable(true);
    colorMenu.setOnDismissListener(() -> colorMenu = null);
    android.widget.PopupWindow menu = colorMenu;
    Runnable update = () -> {
      if (colorMenu != menu || closing) return;
      int index = preset.getSelectedItemPosition();
      if (!split.isChecked() && (index < 0 || index >= pairs.length)) return;
      int value = split.isChecked() ? gamut.getSelectedItemPosition() | (curve.getSelectedItemPosition() << 8)
                                    : pairs[index];
      if (value == draft[0]) return;
      if (!source.applyColor(version, value)) {
        colorMenu.dismiss();
        decode();
        return;
      }
      draft[0] = value;
      if (!split.isChecked() && preset.getCount() > pairs.length) syncPreset.run();
      ++decodeGeneration;
      colorUi.removeCallbacks(refreshColor);
      colorUi.postDelayed(refreshColor, 160);
    };
    AdapterView.OnItemSelectedListener listener = new AdapterView.OnItemSelectedListener() {
      public void onItemSelected(AdapterView<?> parent, View view, int pos, long id) { update.run(); }
      public void onNothingSelected(AdapterView<?> parent) {}
    };
    preset.setOnItemSelectedListener(listener);
    gamut.setOnItemSelectedListener(listener);
    curve.setOnItemSelectedListener(listener);
    split.setOnCheckedChangeListener((v, separate) -> {
      if (separate) {
        gamut.setSelection(draft[0] & 255);
        curve.setSelection(draft[0] >> 8);
      } else {
        syncPreset.run();
      }
      prefs.edit().putBoolean("separateInputColor", separate).apply();
      row.setVisibility(separate ? View.VISIBLE : View.GONE);
      preset.setVisibility(separate ? View.GONE : View.VISIBLE);
    });
    colorMenu.showAsDropDown(landscapeUi ? topRow1 : topBar, 0, 0, Gravity.END);
  }

  private void decode() {
    if (closing) return;
    int generation = ++decodeGeneration;
    String id = getIntent().getStringExtra("source_id");
    AppModel model = AppModel.get(this);
    colorWorker.execute(() -> {
      if (generation != decodeGeneration) return;
      AppModel.Source source = null;
      long handle = 0;
      try {
        source = model.acquirePreview(id);
        int limit = NativeBridge.previewMaxTextureSize();
        if (limit <= 0) throw new IOException("HDR graphics initialization failed.");
        int color, working;
        long revision;
        boolean allowed;
        try (AppModel.Snapshot input = model.inspectNow(source)) {
          revision = source.version;
          color = input.decode & 65535;
          working = input.decode & 65536;
          allowed = !input.info.optBoolean("gainMapPresent") && !"CMYK".equals(input.info.optString("colorModel"));

          if (generation != decodeGeneration) return;
          handle = NativeBridge.previewDecode(input.file.getAbsolutePath(), limit, input.decode);
        }
        if (handle == 0) throw new IOException("Unable to decode this image.");
        float[] stats = NativeBridge.previewStats(handle);
        if (stats == null || stats.length < 3 || stats[0] <= 0 || stats[1] <= 0)
          throw new IOException("Invalid image dimensions.");
        long ready = handle;
        AppModel.Source current = source;
        runOnUiThread(() -> {
          synchronized (lock) {
            if (closing || generation != decodeGeneration || current.version != revision) {
              NativeBridge.previewDestroy(ready);
              return;
            }
            long old = nativeSession;
            nativeSession = ready;
            attached = false;
            attachMode = 0;
            lastAppliedHeadroom = -1f;
            if (old != 0) handler.post(() -> NativeBridge.previewDestroy(old));
            boolean resetFit = old == 0 || imageWidth != Math.round(stats[0]) || imageHeight != Math.round(stats[1]);
            imageWidth = Math.round(stats[0]); imageHeight = Math.round(stats[1]);
            basePeak = Math.max(1f, Math.min(16f, stats[2]));
            peak = basePeak;
            if (stats.length >= 5) {
              referenceNits = stats[3] >= 0 ? stats[3] : 203f;
              isSdr = stats[4] > 0.5f;
            }
            if (resetFit) { fitLocked(); probe.reset(); }
          }
          frameSession=0;
          displayedSource = current;
          displayedVersion = revision;
          displayedColor = color;
          linearWorking = working != 0;
          if (colorMenu != null && (!allowed || revision != colorMenuVersion)) colorMenu.dismiss();
          if (titleView != null) {
            titleView.setEnabled(allowed);
            titleView.setCompoundDrawablesWithIntrinsicBounds(0, 0, allowed ? android.R.drawable.arrow_down_float : 0, 0);
          }
          model.changed();
          histogramView.clearScope();
          configureRulerForActiveTool();
          pushLuma();
          attach(view.getHolder().getSurface());
        });
        handle = 0;
      } catch (Exception | OutOfMemoryError error) {
        String detail = error.getMessage();
        runOnUiThread(() -> {
          if (closing || generation != decodeGeneration) return;
          if (displayedSource != null && displayedSource.applyColor(displayedVersion, displayedColor)) {
            if (colorMenu != null) colorMenu.dismiss();
            model.inspect(displayedSource);
            return;
          }
          unavailable((detail != null && !detail.isEmpty()) ? detail : "Unable to open this image for HDR preview.");
        });
      } finally {
        if (handle != 0) NativeBridge.previewDestroy(handle);
        if (source != null) model.releasePreview(source);
      }
    });
  }

  private void attach(Surface surface) {
    synchronized (lock) {
      if (closing || !surfaceReady || nativeSession == 0 || handler == null) return;
      handler.post(() -> {
        long session;
        synchronized (lock) {
          if (closing || !surfaceReady || nativeSession == 0 || attached || !surface.isValid()) return;
          session = nativeSession;
        }
        int mode = NativeBridge.previewAttachSurface(session, surface);
        synchronized (lock) {
          if (closing || !surfaceReady || nativeSession != session) {
            if (mode > 0) NativeBridge.previewDetachSurface(session);
            return;
          }
          if (mode <= 0) { runOnUiThread(() -> unavailable("This display cannot present native HDR preview.")); return; }
          attached = true;
          attachMode = mode;
        }
        runOnUiThread(() -> applyHeadroom(mode));
        requestRender();
      });
    }
  }

  private void applyHeadroom(int mode) {
    if (closing || view == null) return;
    float target = Math.max(1f, Math.min(16f, peak));
    synchronized (lock) { lastAppliedHeadroom = target; }
    if (Build.VERSION.SDK_INT >= 35) {
      getWindow().setDesiredHdrHeadroom(target);
      if (mode != 1) view.setDesiredHdrHeadroom(target);
    } else if (Build.VERSION.SDK_INT >= 34 && mode != 1) {
      SurfaceControl sc = view.getSurfaceControl();
      if (sc != null && sc.isValid()) try (SurfaceControl.Transaction tx = new SurfaceControl.Transaction()) {
        tx.setExtendedRangeBrightness(sc, 1f, target); tx.apply();
      }
    }
  }

  // A busy swapchain must never hold a newer animation or gesture frame behind a timer.
  private final Runnable retryRender = () -> {
    synchronized (lock) { scheduleLocked(); }
  };
  private void requestRender() { synchronized (lock) { retries = 0; scheduleLocked(); } }
  private void scheduleLocked() {
    if (closing || handler == null || renderPending) return;
    handler.removeCallbacks(retryRender);
    renderPending = true;
    if (!handler.post(this::render)) renderPending = false;
  }
  // Only the GL worker writes the reusable output. Hand it back after the UI copies it.
  private boolean scopePending, scopeDeferred;

  private void updateScope(long session) {
    HistogramOverlayView.Mode mode = histogramView.mode();
    if (mode == HistogramOverlayView.Mode.CURVE) return;
    synchronized (lock) {
      if (scopePending) {
        scopeDeferred = true;
        return;
      }
    }
    int[] data = histogramView.output(mode);
    if (!NativeBridge.previewScope(session, scopeResolution, mode == HistogramOverlayView.Mode.WAVEFORM, data)) return;
    synchronized (lock) { scopePending = true; }
    runOnUiThread(() -> {
      try {
        synchronized (lock) { if (closing || nativeSession != session) return; }
        histogramView.setScope(mode, data);
      } finally {
        synchronized (lock) {
          scopePending = false;
          if (scopeDeferred) scheduleLocked();
          scopeDeferred = false;
        }
      }
    });
  }

  private void render() {
    long session; int w, h, px, py, clipTop, clipRight, clipBottom;
    float zoom, tx, ty, hdr, lensX, lensY, radius, markerOpacity;
    synchronized (lock) {
      renderPending = false;
      if (closing || !surfaceReady || !attached || nativeSession == 0 || width <= 0 || height <= 0) return;
      session = nativeSession; w = width; h = height; zoom = scale; tx = x; ty = y; hdr = displayHeadroom;
      px = probe.px; py = probe.py;
      lensX = probe.lensX; lensY = probe.lensY;
      radius = chromeVisible && showProbe ? probe.lensRadius : 0;
      markerOpacity = showProbe && probe.centered ? probe.markerOpacity : 0;
      clipTop = probe.clipTop; clipRight = probe.clipRight; clipBottom = probe.clipBottom;
    }
    int result = NativeBridge.previewRender(session, w, h, zoom, tx, ty, hdr, px, py, lensX, lensY, radius,
        getResources().getDisplayMetrics().density, markerOpacity, clipTop, clipRight, clipBottom);
    if (result > 0 && chromeVisible && showProbe) probe.sample(session, px, py);
    if (result > 0 && chromeVisible && showHistogram) updateScope(session);
    synchronized (lock) {
      if (closing || !surfaceReady) return;
      if (result == 0 && !renderPending && retries++ < 12)
        handler.postDelayed(retryRender, retries <= 2 ? 2 : 16);
      else if (result < 0) runOnUiThread(() -> unavailable("This display cannot present native HDR preview."));
    }
  }

  private void unavailable(String message) {
    synchronized (lock) { if (closing || warned || isFinishing()) return; warned = true; }
    new AlertDialog.Builder(this).setTitle(UiStrings.get(this, "Preview unavailable"))
        .setMessage(UiStrings.get(this, message))
        .setPositiveButton(UiStrings.get(this, "OK"), (d, w) -> finish())
        .setOnCancelListener(d -> finish()).show();
  }

  private void detachExportBack() {
    if (Build.VERSION.SDK_INT >= 34 && exportBack != null) {
      getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback(exportBack);
      exportBack = null;
    }
  }

  @Override public void onDestroy() {
    leavingExport = false;
    cancelExportTransition();
    detachExportBack();
    if(frameMenu!=null) frameMenu.dismiss();
    if (valueDialog != null) valueDialog.dismiss();
    if (hdrDisplay != null && Build.VERSION.SDK_INT >= 34) {
      hdrDisplay.unregisterHdrSdrRatioChangedListener(hdrRatioListener);
      hdrDisplay = null;
    }
    long fallback = 0;
    synchronized (lock) {
      closing = true;
      ++decodeGeneration;
      colorUi.removeCallbacksAndMessages(null);
      colorWorker.shutdown();
      if (colorMenu != null) colorMenu.dismiss();
      if (displayedSource != null && displayedSource.color != displayedColor)
        AppModel.get(this).inspect(displayedSource);
      long session = nativeSession;
      nativeSession = 0;
      if (handler != null) {
        if (session != 0 && !handler.post(() -> NativeBridge.previewDestroy(session))) fallback = session;
        worker.quitSafely();
        handler = null;
      } else fallback = session;
    }
    if (fallback != 0) NativeBridge.previewDestroy(fallback);
    super.onDestroy();
  }
}
