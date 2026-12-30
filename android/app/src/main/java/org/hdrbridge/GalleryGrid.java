package org.hdrbridge;

import android.animation.Animator;
import android.animation.AnimatorListenerAdapter;
import android.animation.ValueAnimator;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.Typeface;
import android.os.Build;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.DecelerateInterpolator;
import android.widget.AbsListView;
import android.widget.LinearLayout;
import android.widget.BaseAdapter;
import android.widget.ListView;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

final class GalleryGrid extends ListView implements AbsListView.OnScrollListener {
  private final Gallery host;
  private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
  private final Rect thumb = new Rect();
  private final Runnable refine;
  private final Runnable dim = () -> {
    fading = true;
    fadeAt = android.os.SystemClock.uptimeMillis();
    invalidate();
  };
  private boolean active, fading, dragging, multi;
  private ValueAnimator returning;
  private long fadeAt;
  private float grab, focusX, focusY;
  private GalleryRows.Pinch pinch;
  private int target, labelIndex = -1;
  private String label;
  GalleryRows model;
  private int width;

  GalleryGrid(Gallery host) {
    super(host);
    this.host = host;
    refine = () -> host.thumbnails.scrolling(false);
    paint.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
    paint.setTextSize(dp(14));
    setPadding(dp(5), 0, dp(5), 0);
    setClipChildren(false);
    setClipToPadding(false);
    setDivider(null);
    setDividerHeight(0);
    setCacheColorHint(0);
    setItemsCanFocus(true);
    setVerticalScrollBarEnabled(false);
    setSelector(new android.graphics.drawable.ColorDrawable(0));
    setOnScrollListener(this);
  }

  private int dp(int value) { return host.dp(value); }

  @Override protected void onMeasure(int widthSpec, int heightSpec) {
    // Bind before ListView lays out children, even if a fast query finished before the first frame.
    int next = MeasureSpec.getSize(widthSpec);
    if (next > 0 && (next != width || model == null)) {
      width = next;
      host.measureGrid(this, next);
    }
    super.onMeasure(widthSpec, heightSpec);
  }

  void stopTracking() {
    if (returning != null) returning.cancel();
    finishZoom();
    removeCallbacks(refine);
    removeCallbacks(dim);
    movingList = active = fading = dragging = false;
    updateThumb(0);
    host.thumbnails.scrolling(false);
  }

  void display(GalleryRows rows, BaseAdapter adapter, int y) {
    stopTracking();
    labelIndex = -1;
    boolean sameCells = model != null && getAdapter() == adapter &&
        rows.columns == model.columns && rows.side == model.side && rows.rowHeight == model.rowHeight;
    model = rows;
    if (sameCells) adapter.notifyDataSetChanged();
    else setAdapter(adapter);
    if (!rows.rows.isEmpty()) jump(y);
  }

  int offset() {
    int first = getFirstVisiblePosition();
    if (model == null || getChildCount() == 0 || first >= model.rows.size()) return 0;
    return Math.max(0, getPaddingTop() + model.rows.get(first).top() - getChildAt(0).getTop());
  }

  void toTop(boolean animate) {
    stopTracking();
    smoothScrollBy(0, 0);
    int start = offset();
    if (!animate || start == 0 || getHeight() == 0 || !ValueAnimator.areAnimatorsEnabled()) {
      host.scrollHeader(0,0);
      if (model != null && !model.rows.isEmpty()) jump(0);
      return;
    }
    // Keep both ends of a long return in motion without binding thousands
    // of intervening tiles. Skip the middle once while the list is moving fast.
    int screen = getHeight();
    int travel = Math.min(start,3*screen);
    scrollState(true);
    returning = ValueAnimator.ofInt(travel,0);
    returning.setDuration(190 + 75L * travel / screen);
    returning.setInterpolator(new DecelerateInterpolator(1.5f));
    returning.addUpdateListener(a -> {
      int remaining = (int)a.getAnimatedValue();
      int y = remaining > 2*screen ? start-travel+remaining : remaining;
      int delta = y-offset();
      if (Math.abs(delta) > screen/2) jump(y);
      else if (delta != 0) scrollListBy(delta);
    });
    returning.addListener(new AnimatorListenerAdapter() {
      @Override public void onAnimationEnd(Animator animation) {
        returning = null;
        scrollState(false);
      }
    });
    returning.start();
  }

  private void jump(int y) {
    int row = model.atPixel(y);
    setSelectionFromTop(row, model.rows.get(row).top() - y);
  }

  private boolean movingList;
  private int previousY;
  private void scrollState(boolean moving) {
    movingList = moving;
    previousY = offset();
    if (!moving) host.settleHeader(previousY);
    removeCallbacks(refine);
    removeCallbacks(dim);
    active = true;
    fading = false;
    host.thumbnails.scrolling(true);
    if (!moving) {
      postDelayed(refine, 100);
      postDelayed(dim, 1100);
    }
    invalidate();
  }

  @Override public void onScrollStateChanged(AbsListView view, int state) {
    if (state == SCROLL_STATE_TOUCH_SCROLL) finishZoom();
    scrollState(returning != null || dragging || state != SCROLL_STATE_IDLE);
  }
  @Override public void onScroll(AbsListView view, int first, int visible, int total) {
    int y = offset();
    if (movingList && !multi) host.scrollHeader(y-previousY,y);
    previousY = y;
    invalidate();
  }

  private int maxOffset() { return model == null ? 0 : model.height + getPaddingTop() + getPaddingBottom() - getHeight(); }
  private int travel() { return getHeight() - getPaddingTop() - getPaddingBottom() - dp(56); }
  private int gripCenter(int position) {
    return getPaddingTop() + dp(28) + Math.round((float)position / maxOffset() * travel());
  }

  @Override protected void dispatchDraw(Canvas c) {
    super.dispatchDraw(c);
    float opacity = fading ? 1 - (android.os.SystemClock.uptimeMillis() - fadeAt) / 200f : 1;
    if (opacity <= 0) active = false;
    if (!active || maxOffset() <= 0 || travel() <= 0 || getChildCount() == 0) {
      updateThumb(0);
      return;
    }
    int pos = dragging ? target : Math.min(maxOffset(), offset());
    int y = gripCenter(pos);
    updateThumb(y);
    int x = getWidth() - dp(10), half = dp(21);
    float radius = dp(7);
    if (fading) postInvalidateOnAnimation();
    paint.setColor(host.getColor(R.color.primary_container));
    paint.setAlpha(Math.round(255 * opacity));
    c.drawRoundRect(x-radius-1, y-half-1, x+radius+1, y+half+1, radius, radius, paint);
    paint.setColor(host.getColor(R.color.primary));
    paint.setAlpha(Math.round(255 * opacity));
    c.drawRoundRect(x-radius, y-half, x+radius, y+half, radius, radius, paint);
    paint.setColor(host.getColor(R.color.app_background));
    paint.setAlpha(Math.round(255 * opacity));
    for (int i = -1; i <= 1; i++) {
      int line = y + i * dp(4);
      c.drawRoundRect(x-dp(3), line, x+dp(3), line+dp(1), dp(1), dp(1), paint);
    }
    if (!dragging) return;
    int file = model.rows.get(model.atPixel(pos)).first();
    if (labelIndex != file) {
      label = host.scrollLabel(file);
      labelIndex = file;
    }
    String text = label == null ? String.format(Locale.ROOT, "%.0f%%", 100f * pos / maxOffset()) : label;
    float right = x - dp(19), left = right - paint.measureText(text) - 2 * dp(14);
    float r = dp(19);
    paint.setColor(host.getColor(R.color.primary_container));
    c.drawRoundRect(left, y-r, right, y+r, r, r, paint);
    paint.setColor(host.getColor(R.color.on_primary_container));
    c.drawText(text, left + dp(14), y - (paint.ascent()+paint.descent()) / 2, paint);
  }

  private void updateThumb(int y) {
    if (y == 0 ? thumb.isEmpty() : thumb.centerY() == y && thumb.right == getWidth()) return;
    if (y == 0) thumb.setEmpty();
    else thumb.set(getWidth()-dp(34), y-dp(25), getWidth(), y+dp(25));
    if (Build.VERSION.SDK_INT >= 29)
      setSystemGestureExclusionRects(y == 0 ? Collections.emptyList() : Collections.singletonList(new Rect(thumb)));
  }

  @Override public boolean dispatchTouchEvent(MotionEvent event) {
    int action = event.getActionMasked();
    if (action == MotionEvent.ACTION_DOWN) {
      if (returning != null) returning.cancel();
      pinch = null;
      multi = dragging = false;
      if (maxOffset() > 0 && travel() > 0 && thumb.contains((int)event.getX(), (int)event.getY())) {
        finishZoom();
        dragging = true;
        super.dispatchTouchEvent(event);
        cancelList(event);
        target = Math.min(maxOffset(), offset());
        grab = event.getY() - gripCenter(target);
        scrollState(true);
      }
    }
    if (dragging) {
      if (action == MotionEvent.ACTION_MOVE && maxOffset() > 0 && travel() > 0) {
        float fraction = (event.getY() - grab - getPaddingTop() - dp(28)) / travel();
        target = Math.round(Math.max(0f, Math.min(1f, fraction)) * maxOffset());
        jump(target);
        invalidate();
      }
      if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
        dragging = false;
        scrollState(false);
      }
      return true;
    }
    if (action == MotionEvent.ACTION_POINTER_DOWN && host.zoomable() && getChildCount() > 0) {
      if (!multi) cancelList(event);
      multi = true;
      getParent().requestDisallowInterceptTouchEvent(true);
    }
    if (multi) {
      if (event.getPointerCount() == 2 &&
          (action == MotionEvent.ACTION_POINTER_DOWN || action == MotionEvent.ACTION_MOVE)) {
        if (pinch == null) {
          focusX = (event.getX(0) + event.getX(1)) * .5f;
          focusY = (event.getY(0) + event.getY(1)) * .5f;
          pinch = host.beginZoom(focusX, focusY, distance(event));
        } else host.zoom(pinch, distance(event));
      } else pinch = null;
      if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
        multi = false;
        getParent().requestDisallowInterceptTouchEvent(false);
      }
      return true;
    }
    return super.dispatchTouchEvent(event);
  }

  private void cancelList(MotionEvent e) {
    MotionEvent cancel = MotionEvent.obtain(e);
    cancel.setAction(MotionEvent.ACTION_CANCEL);
    super.dispatchTouchEvent(cancel);
    cancel.recycle();
  }

  private static float distance(MotionEvent e) {
    return (float)Math.hypot(e.getX(0)-e.getX(1), e.getY(0)-e.getY(1));
  }

  private record Cell(View view, float x, float y, float width, float alpha) {
    Cell(View view, int left, int top) {
      this(view, left + view.getX(), top + view.getY(), view.getWidth() * view.getScaleX(), view.getAlpha());
    }
  }
  private Map<Object, Cell> previous;
  private final List<View> moving = new ArrayList<>();
  private static final int ZOOM_MS = 190;
  private final Runnable finish = this::finishZoom;

  private Map<Object, Cell> cells() {
    Map<Object, Cell> result = new LinkedHashMap<>();
    for (int i = 0; i < getChildCount(); ++i) {
      View child = getChildAt(i);
      if (child instanceof LinearLayout line) {
        for (int j = 0; j < line.getChildCount(); ++j) {
          View tile = line.getChildAt(j);
          if (tile.getVisibility() == VISIBLE)
            result.put(tile.getTag(), new Cell(tile, line.getLeft(), line.getTop()));
        }
      } else result.put(child.getTag(), new Cell(child, 0, 0));
    }
    return result;
  }

  void reflow(GalleryRows rows, BaseAdapter adapter, int y) {
    Map<Object, Cell> old = previous != null ? previous : cells();
    display(rows, adapter, y);
    previous = old;
    host.thumbnails.scrolling(true);
  }

  @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
    super.onLayout(changed, l, t, r, b);
    if (previous == null) return;
    Map<Object, Cell> old = previous;
    previous = null;
    for (Cell dest : cells().values()) {
      View view = dest.view;
      Cell origin = old.remove(view.getTag());
      view.setPivotX(0);
      view.setPivotY(0);
      if (origin != null) {
        float scale = origin.width / dest.width;
        view.setAlpha(origin.alpha);
        view.setScaleX(scale);
        view.setScaleY(scale);
        view.setTranslationX(origin.x - dest.x);
        view.setTranslationY(origin.y - dest.y);
      } else {
        view.setAlpha(0f);
        view.setTranslationX((focusX - dest.x) * .12f);
        view.setTranslationY((focusY - dest.y) * .12f);
      }
      moving.add(view);
      view.animate().translationX(0).translationY(0).scaleX(1).scaleY(1).alpha(1)
          .setInterpolator(new DecelerateInterpolator(1.5f))
          .setDuration(ZOOM_MS).start();
    }
    // Fading tiles reuse their original HDR drawables until the new rows settle.
    for (Cell cell : old.values()) {
      View view = cell.view;
      if (view.getParent() instanceof ViewGroup group) group.removeView(view);
      getOverlay().add(view);
      float scale = cell.width / view.getWidth();
      view.layout((int)cell.x, (int)cell.y, (int)cell.x + view.getWidth(), (int)cell.y + view.getHeight());
      view.setPivotX(0);
      view.setPivotY(0);
      view.setScaleX(scale);
      view.setScaleY(scale);
      view.setAlpha(cell.alpha);
      view.animate().alpha(0).scaleX(scale*.85f).scaleY(scale*.85f).setDuration(ZOOM_MS / 2).start();
    }
    postDelayed(finish, ZOOM_MS + 16);
  }

  private void finishZoom() {
    previous = null;
    if (moving.isEmpty()) return;
    removeCallbacks(finish);
    for (View view : moving) {
      view.animate().cancel();
      view.setAlpha(1);
      view.setTranslationX(0);
      view.setTranslationY(0);
      view.setScaleX(1);
      view.setScaleY(1);
    }
    moving.clear();
    getOverlay().clear();
    host.thumbnails.scrolling(false);
  }
}
