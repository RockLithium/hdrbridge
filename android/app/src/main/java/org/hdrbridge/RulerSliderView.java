package org.hdrbridge;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.view.MotionEvent;
import android.view.View;

final class RulerSliderView extends View {
  interface Listener {
    void onValueChanged(double value);
  }
  private double min = 0.0, max = 100.0, value = 50.0, step = 5.0, majorStep = 10.0;
  private Listener listener;
  private final Paint tickPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint majorPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint limitPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Paint centerPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private float lastX;
  private double fineStep = 1.0;
  private final Drag drag = new Drag();

  // Keep sub-step motion across events. Only the edited value is rounded.
  static final class Drag {
    private double raw;

    void begin(double value) { raw = value; }

    double move(double delta, double min, double max, double fineStep) {
      raw = Math.max(min, Math.min(max, raw + delta));
      return Math.max(min, Math.min(max, Math.round(raw / fineStep) * fineStep));
    }
  }

  RulerSliderView(Context context) {
    super(context);
    tickPaint.setColor(Color.argb(120, 255, 255, 255));
    tickPaint.setStrokeWidth(dp(1.2f));
    majorPaint.setColor(Color.argb(225, 255, 255, 255));
    majorPaint.setStrokeWidth(dp(1.8f));
    int accent = context.getColor(R.color.preview_primary);
    limitPaint.setColor(accent);
    limitPaint.setAlpha(230);
    limitPaint.setStrokeWidth(dp(2.2f));
    centerPaint.setColor(accent);
    centerPaint.setStrokeWidth(dp(2.4f));
    centerPaint.setStrokeCap(Paint.Cap.ROUND);
  }

  private float dp(float v) { return v * getResources().getDisplayMetrics().density; }

  void setListener(Listener l) { listener = l; }

  void configure(double min, double max, double fineStep, double step, double majorStep, double value) {
    this.min = min;
    this.max = max;
    this.fineStep = fineStep;
    this.step = Math.max(1e-4, step);
    this.majorStep = Math.max(1e-4, majorStep);
    this.value = Math.max(min, Math.min(max, value));
    invalidate();
  }

  void setValue(double value) {
    this.value = Math.max(min, Math.min(max, value));
    invalidate();
  }

  double getValue() { return value; }

  // Step to the adjacent grid point even when starting between ticks.
  static double snapPrev(double v, double step, double minV) {
    double idx = Math.ceil((v / step) - 1.0 - 1e-6);
    return Math.max(minV, idx * step);
  }
  static double snapNext(double v, double step, double maxV) {
    double idx = Math.floor((v / step) + 1.0 + 1e-6);
    return Math.min(maxV, idx * step);
  }

  void stepPrev() {
    double next = snapPrev(value, step, min);
    if (next == value) return;
    setValue(next);
    if (listener != null) listener.onValueChanged(value);
  }
  void stepNext() {
    double next = snapNext(value, step, max);
    // A typed target may be above the ruler. Do not replace it with the thumb's limit.
    if (next == value) return;
    setValue(next);
    if (listener != null) listener.onValueChanged(value);
  }

  @Override protected void onDraw(Canvas canvas) {
    super.onDraw(canvas);
    int w = getWidth(), h = getHeight();
    if (w <= 0 || h <= 0) return;
    float cx = w * 0.5f;
    float cy = h * 0.5f;
    float halfSpan = Math.max(1f, (w - dp(16)) * 0.5f);

    double minorStep = majorStep / 4.0;
    float pxPerMinor = dp(10f);
    double pxPerUnit = pxPerMinor / minorStep;

    long firstIdx = (long) Math.ceil((min - 1e-7) / minorStep);
    long lastIdx = (long) Math.floor((max + 1e-7) / minorStep);

    for (long idx = firstIdx; idx <= lastIdx; idx++) {
      double tv = idx * minorStep;
      float x = (float) (cx + (tv - value) * pxPerUnit);
      if (x < dp(4) || x > w - dp(4)) continue;
      boolean major = (Math.abs(idx) % 4 == 0);
      float dist = Math.abs(x - cx) / halfSpan;
      float alpha = Math.max(0f, 1f - dist * dist * 0.85f);
      Paint p = major ? majorPaint : tickPaint;
      p.setAlpha(Math.round(alpha * (major ? 230 : 125)));
      float halfH = major ? dp(10f) : dp(5f);
      canvas.drawLine(x, cy - halfH, x, cy + halfH, p);
    }

    float minX = (float) (cx + (min - value) * pxPerUnit);
    if (minX >= dp(2) && minX <= w - dp(2)) {
      float dist = Math.abs(minX - cx) / halfSpan;
      limitPaint.setAlpha(Math.round(Math.max(0.25f, 1f - dist * dist * 0.7f) * 235));
      canvas.drawLine(minX, cy - dp(12f), minX, cy + dp(12f), limitPaint);
    }
    float maxX = (float) (cx + (max - value) * pxPerUnit);
    if (maxX >= dp(2) && maxX <= w - dp(2)) {
      float dist = Math.abs(maxX - cx) / halfSpan;
      limitPaint.setAlpha(Math.round(Math.max(0.25f, 1f - dist * dist * 0.7f) * 235));
      canvas.drawLine(maxX, cy - dp(12f), maxX, cy + dp(12f), limitPaint);
    }

    canvas.drawLine(cx, cy - dp(13.5f), cx, cy + dp(13.5f), centerPaint);
  }

  @Override public boolean onTouchEvent(MotionEvent event) {
    if (!isEnabled()) return false;
    switch (event.getActionMasked()) {
      case MotionEvent.ACTION_DOWN:
        getParent().requestDisallowInterceptTouchEvent(true);
        lastX = event.getX();
        drag.begin(value);
        return true;
      case MotionEvent.ACTION_MOVE: {
        float dx = event.getX() - lastX;
        lastX = event.getX();
        double minorStep = majorStep / 4.0;
        double pxPerUnit = dp(10f) / minorStep;
        double delta = -dx / pxPerUnit;
        if (dx == 0f) return true;
        double next = drag.move(delta, min, max, fineStep);
        if (Math.abs(next - value) > 1e-5) {
          value = next;
          invalidate();
          if (listener != null) listener.onValueChanged(value);
        }
        return true;
      }
      case MotionEvent.ACTION_UP:
      case MotionEvent.ACTION_CANCEL:
        getParent().requestDisallowInterceptTouchEvent(false);
        return true;
    }
    return super.onTouchEvent(event);
  }
}
