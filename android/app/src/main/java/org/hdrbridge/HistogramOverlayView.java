package org.hdrbridge;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.view.View;

final class HistogramOverlayView extends View {
  private static final int BINS = 1024, SIDE = 1024;
  enum Mode { HISTOGRAM, WAVEFORM, CURVE }
  private volatile Mode mode = Mode.HISTOGRAM;
  private final double[][] plot = new double[3][BINS];
  private final int[] liveBins = new int[3 * BINS];
  private boolean hasHistogram;
  private Bitmap waveform;
  private final Paint wavePaint = new Paint(Paint.FILTER_BITMAP_FLAG);
  private double refPeakNits = 203.0;
  private double targetNits = 203.0;
  private double bias = 0.50;
  private boolean bypass = false;

  private final Paint bgPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint hdrPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint linePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint dashPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint borderPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint dotPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Path path = new Path();

  HistogramOverlayView(Context context, Runnable requestRender) {
    super(context);
    bgPaint.setColor(Color.argb(215, 18, 20, 24));
    hdrPaint.setColor(Color.argb(110, 56, 62, 74));
    borderPaint.setStyle(Paint.Style.STROKE);
    borderPaint.setStrokeWidth(dp(1f));
    borderPaint.setColor(Color.argb(140, 110, 120, 138));
    fillPaint.setStyle(Paint.Style.FILL);
    linePaint.setStyle(Paint.Style.STROKE);
    linePaint.setStrokeWidth(dp(1.4f));
    dashPaint.setStyle(Paint.Style.STROKE);
    dashPaint.setStrokeWidth(dp(1f));
    dashPaint.setPathEffect(new DashPathEffect(new float[]{dp(3f), dp(3f)}, 0));
    textPaint.setColor(Color.argb(232, 222, 228, 240));
    textPaint.setTextSize(dp(11f));
    textPaint.setTypeface(android.graphics.Typeface.create("sans-serif-medium", android.graphics.Typeface.NORMAL));
    dotPaint.setColor(Color.rgb(255, 200, 175));
    setOnClickListener(v -> {
      mode = mode == Mode.HISTOGRAM ? Mode.WAVEFORM : mode == Mode.WAVEFORM ? Mode.CURVE : Mode.HISTOGRAM;
      if (mode != Mode.CURVE) requestRender.run();
      invalidate();
    });
  }

  private float dp(float v) { return v * getResources().getDisplayMetrics().density; }

  Mode mode() { return mode; }

  private final int[] histogramOutput = new int[3 * BINS];
  private int[] waveOutput;

  int[] output(Mode requested) {
    if (requested == Mode.HISTOGRAM) return histogramOutput;
    if (waveOutput == null) waveOutput = new int[SIDE * SIDE];
    return waveOutput;
  }

  void clearScope() {
    waveform = null;
    hasHistogram = false;
    invalidate();
  }

  void setScope(Mode requested, int[] data) {
    if (requested == Mode.HISTOGRAM) {
      System.arraycopy(data, 0, liveBins, 0, liveBins.length);
      hasHistogram = true;
    } else {
      if (waveform == null) {
        waveform = Bitmap.createBitmap(SIDE, SIDE, Bitmap.Config.ARGB_8888);
        waveform.setHasMipMap(true);
      }
      waveform.setPixels(data, 0, SIDE, 0, 0, SIDE, SIDE);
    }
    if (mode == requested) invalidate();
  }

  void setParams(double refPeak, double target, double bias, boolean bypass) {
    this.refPeakNits = refPeak;
    this.targetNits = refPeak > 0.0 ? target : 0.0;
    this.bias = Math.max(0.05, Math.min(0.95, bias));
    this.bypass = bypass;
    invalidate();
  }

  private static double nitsToPq(double nits) {
    double y = Math.max(0.0, nits / 10000.0);
    double ym = Math.pow(y, 2610.0 / 16384.0);
    return Math.pow((3424.0 / 4096.0 + (2413.0 / 4096.0 * 32.0) * ym) /
        (1.0 + (2392.0 / 4096.0 * 32.0) * ym), (2523.0 / 4096.0) * 128.0);
  }

  private static double mapPq(double x, double P, double T, double b) {
    if (T == P) return x;
    if (T > P) {
      double u = Math.max(0.0, Math.min(1.0, x / P));
      double sb = u / (((1.0 / b) - 2.0) * (1.0 - u) + 1.0);
      return x + (T - P) * sb;
    }
    if (x <= P) {
      double k = 1.0 / b - 2.0;
      double A = T * k, Q = P + (T + x) * k, C = x * (k + 1.0);
      double disc = Math.max(0.0, Q * Q - 4.0 * A * C);
      double u = (2.0 * C) / Math.max(1e-12, Q + Math.sqrt(disc));
      return T * Math.max(0.0, Math.min(1.0, u));
    }
    return Math.max(0.0, Math.min(1.0, x - (P - T)));
  }

  @Override protected void onDraw(Canvas canvas) {
    super.onDraw(canvas);
    float w = getWidth(), h = getHeight();
    if (w <= 0 || h <= 0) return;
    float r = dp(8f);
    RectF box = new RectF(0, 0, w, h);
    canvas.drawRoundRect(box, r, r, bgPaint);

    double P = nitsToPq(refPeakNits);
    double T = nitsToPq(targetNits);
    if (mode == Mode.HISTOGRAM) { P = Math.min(P, 1); T = Math.min(T, 1); }

    if (mode == Mode.WAVEFORM) {
      float left = dp(26f), top = dp(8f), bottom = h - top;
      if (waveform != null) canvas.drawBitmap(waveform, null, new RectF(left, top, w - dp(3f), bottom), wavePaint);
      dashPaint.setColor(Color.argb(105, 190, 200, 218));
      textPaint.setTextAlign(Paint.Align.RIGHT);
      textPaint.setTextSize(dp(10f));
      for (int n : new int[]{0, 10, 203, 1000, 10000}) {
        float y = bottom - (bottom - top) * (float)nitsToPq(n);
        canvas.drawLine(left, y, w - dp(3f), y, dashPaint);
        canvas.drawText(n >= 1000 ? (n / 1000) + "k" : Integer.toString(n), left - dp(3f), y + dp(3.5f), textPaint);
      }
    } else if (mode == Mode.CURVE) {
      float padL = dp(28f), padR = dp(10f), padT = dp(10f), padB = dp(18f);
      float gx = padL, gy = padT;
      float gw = Math.max(dp(10f), w - padL - padR);
      float gh = Math.max(dp(10f), h - padT - padB);

      textPaint.setTextSize(dp(10f));
      double[] ticks = {0.0, 203.0, 1000.0, 10000.0};
      String[] lbls = {"0", "203", "1k", "10k"};
      dashPaint.setColor(Color.argb(80, 165, 178, 198));
      for (int i = 0; i < 4; i++) {
        float tv = (float) nitsToPq(ticks[i]);
        float tx = gx + tv * gw;
        float ty = gy + gh - tv * gh;
        if (i > 0 && i < 3) {
          canvas.drawLine(tx, gy, tx, gy + gh, dashPaint);
          canvas.drawLine(gx, ty, gx + gw, ty, dashPaint);
        }
        textPaint.setTextAlign(Paint.Align.CENTER);
        canvas.drawText(lbls[i], tx, h - dp(4f), textPaint);
        textPaint.setTextAlign(Paint.Align.RIGHT);
        canvas.drawText(lbls[i], padL - dp(4f), ty + dp(3.5f), textPaint);
      }

      dashPaint.setColor(Color.argb(100, 195, 205, 220));
      canvas.drawLine(gx, gy + gh, gx + gw, gy, dashPaint);

      float px = gx + (float) P * gw;
      float ty = gy + gh - (float) T * gh;
      dashPaint.setColor(Color.argb(165, 110, 180, 245));
      if (refPeakNits <= 10000) canvas.drawLine(px, gy, px, gy + gh, dashPaint);
      if (targetNits <= 10000) canvas.drawLine(gx, ty, gx + gw, ty, dashPaint);

      path.reset();
      for (int i = 0; i <= 64; i++) {
        double x = i / 64.0;
        double y = bypass ? x : mapPq(x, P, T, bias);
        float cx = gx + (float) x * gw;
        float cy = gy + gh - (float) y * gh;
        if (i == 0) path.moveTo(cx, cy); else path.lineTo(cx, cy);
      }
      linePaint.setColor(Color.rgb(110, 195, 255));
      linePaint.setStrokeWidth(dp(1.8f));
      canvas.save();
      canvas.clipRect(gx, gy, gx + gw, gy + gh);
      canvas.drawPath(path, linePaint);
      canvas.restore();
      if (refPeakNits <= 10000 && targetNits <= 10000) canvas.drawCircle(px, ty, dp(2.8f), dotPaint);
    } else {
      float foot = dp(18f);
      float gh = Math.max(dp(12f), h - foot - dp(3f));
      float sdrX = (float) (nitsToPq(203.0) * w);
      canvas.drawRect(sdrX, dp(2f), w - dp(2f), gh, hdrPaint);

      dashPaint.setColor(Color.argb(85, 190, 200, 218));
      for (double tn : new double[]{400.0, 1000.0, 2000.0, 4000.0}) {
        float tx = (float) (nitsToPq(tn) * w);
        canvas.drawLine(tx, dp(2f), tx, gh, dashPaint);
      }

      if (hasHistogram) {
        int columns = Math.max(2, Math.min(BINS, Math.round(w - dp(4f))));
        double maxV = 1.0;
        for (int c = 0; c < 3; c++) {
          java.util.Arrays.fill(plot[c], 0, columns, 0.);
          for (int i = 0; i < BINS; i++) {
            double l = liveBins[c * BINS + Math.max(0, i - 1)];
            double m = liveBins[c * BINS + i];
            double ri = liveBins[c * BINS + Math.min(BINS - 1, i + 1)];
            double v = 0.25 * l + 0.50 * m + 0.25 * ri;
            int column = i * columns / BINS;
            plot[c][column] = Math.max(plot[c][column], v);
            // Ignore black and clipped-white spikes when scaling the other peaks.
            if (i > 1 && i < BINS - 2) maxV = Math.max(maxV, v);
          }
        }
        int[] fills = {
            Color.argb(46, 240, 85, 85),
            Color.argb(46, 95, 220, 120),
            Color.argb(46, 90, 165, 255),
        };
        int[] strokes = {
            Color.argb(232, 245, 112, 112),
            Color.argb(232, 112, 232, 138),
            Color.argb(232, 108, 185, 255),
        };
        linePaint.setStrokeWidth(dp(1.6f));
        for (int c = 0; c < 3; c++) {
          Path poly = new Path();
          path.reset();
          poly.moveTo(dp(2f), gh);
          for (int i = 0; i < columns; i++) {
            double f = Math.min(1.0, Math.sqrt(plot[c][i] / maxV));
            float gx = dp(2f) + i * (w - dp(4f)) / (columns - 1f);
            float gy = gh - (float) f * (gh - dp(5f));
            poly.lineTo(gx, gy);
            if (i == 0) path.moveTo(gx, gy); else path.lineTo(gx, gy);
          }
          poly.lineTo(w - dp(2f), gh);
          poly.close();
          fillPaint.setColor(fills[c]);
          canvas.drawPath(poly, fillPaint);
          linePaint.setColor(strokes[c]);
          canvas.drawPath(path, linePaint);
        }
      }

      float tx = (float) (T * w);
      dashPaint.setColor(Color.argb(235, 255, 200, 170));
      canvas.drawLine(tx, dp(2f), tx, gh, dashPaint);

      textPaint.setTextSize(dp(11f));
      textPaint.setTextAlign(Paint.Align.CENTER);
      canvas.drawText("SDR", sdrX * 0.5f, h - dp(4f), textPaint);
      canvas.drawText("HDR", sdrX + (w - sdrX) * 0.5f, h - dp(4f), textPaint);
    }
    canvas.drawRoundRect(box, r, r, borderPaint);
  }
}
