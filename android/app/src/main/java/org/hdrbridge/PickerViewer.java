package org.hdrbridge;

import android.animation.*;
import android.view.animation.DecelerateInterpolator;
import android.graphics.*;
import android.view.*;
import android.widget.*;
import java.util.List;
import org.hdrbridge.PickerFiles.Item;

final class PickerViewer extends FrameLayout {
  private final Gallery host;
  private List<Item> items;
  private final PickerDetail detail;
  private boolean suspended;
  private int position;
  private final LinearLayout top;
  private final Filmstrip film;
  private final View bottom;
  private final TextView name, counter, add, warning;
  private final Gallery.Check check;
  private final Stage stage;
  private final LinearLayout controls;
  private float chrome = 1f;
  private boolean visible = true;
  private ValueAnimator chromeAnim;

  PickerViewer(Gallery host, List<Item> items, int start) {
    super(host);
    this.host = host;
    setBackground(backdrop);
    this.items = items;
    stage = new Stage();
    detail = new PickerDetail(host, host.hdr(), overview -> {
      if (overview != null) stage.current.setImageBitmap(overview);
      stage.current.invalidate();
    });
    addView(stage, -1, -1);
    top = host.row();
    top.setBackground(new android.graphics.drawable.GradientDrawable(
        android.graphics.drawable.GradientDrawable.Orientation.TOP_BOTTOM,
        new int[]{0xcf000000,0x97000000,0x76000000,0x00000000}));
    top.addView(host.icon("back", "Back", host::closeViewer, Color.WHITE), dp(48), dp(44));
    LinearLayout titles = new LinearLayout(host);
    titles.setOrientation(LinearLayout.VERTICAL);
    titles.setGravity(Gravity.CENTER);
    name = host.label("", 15, Color.WHITE);
    name.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
    counter = host.label("", 12, 0xffc1c7d0);
    titles.addView(name, -1, -2);
    titles.addView(counter, -1, -2);
    top.addView(titles, Gallery.weight(-1));
    if (host.home != null) top.addView(host.icon("details", "Details", this::details, Color.WHITE), dp(44), dp(44));
    check = new Gallery.Check(host);
    check.setOnClickListener(v -> host.toggle(items.get(position)));
    top.addView(check, dp(48), dp(44));
    addView(top, new LayoutParams(-1, dp(54), Gravity.TOP));
    warning = host.label("", 14, 0xffc1c7d0);
    stage.addView(warning, -1, -1);
    film = new Filmstrip();
    controls = new LinearLayout(host);
    controls.setOrientation(LinearLayout.VERTICAL);
    controls.setBackground(new android.graphics.drawable.GradientDrawable(
        android.graphics.drawable.GradientDrawable.Orientation.BOTTOM_TOP,
        new int[]{0xe0000000,0xb8000000,0x88000000,0x00000000}));
    controls.addView(film, -1, dp(58));
    if (host.home == null) {
      LinearLayout pick = host.row();
      pick.setPadding(dp(7),0,dp(9),0);
      TextView back = host.button(host.t("Back"),host::closeViewer);
      back.setTextColor(0xffa2cbfa);
      pick.addView(back,Gallery.weight(dp(40)));
      add = host.primary("",() -> host.finishPick(items.get(position)));
      add.setBackground(UiStyle.ripple(add,0xffa2cbfa,Color.BLACK,24));
      add.setTextColor(0xff102f48);
      pick.addView(add,Gallery.weight(dp(40)));
      bottom = pick;
    } else {
      add = null;
      bottom = new GalleryDock(host,this::dockAction);
    }
    controls.addView(bottom,new LinearLayout.LayoutParams(-1,dp(56)));
    controls.setGravity(Gravity.CENTER_HORIZONTAL);
    controls.setClipToPadding(false);
    controls.setClipChildren(false);
    addView(controls, new LayoutParams(-1, -2, Gravity.BOTTOM));
    layoutChanged();
    go(start);
  }

  record Origin(RectF tile, RectF visible, Bitmap image) {
    static Origin from(ImageView photo, View browser, int visibleTop) {
      Rect clip = new Rect();
      if (!photo.getLocalVisibleRect(clip) || !(photo.getDrawable() instanceof
          android.graphics.drawable.BitmapDrawable source)) return null;
      int[] pos = new int[2], base = new int[2];
      photo.getLocationInWindow(pos);
      browser.getLocationInWindow(base);
      int x = pos[0] - base[0], y = pos[1] - base[1];
      clip.offset(x, y);
      clip.top = Math.max(clip.top, visibleTop);
      if (clip.isEmpty()) return null;
      RectF tile = new RectF(x,y,x+photo.getWidth(),y+photo.getHeight());
      RectF visible = new RectF(clip);
      if (photo.getScaleType() == ImageView.ScaleType.FIT_CENTER) {
        // Start at the actual image inside the collection tile, excluding the letterbox.
        tile.set(source.getBounds());
        photo.getImageMatrix().mapRect(tile);
        tile.offset(x,y);
        if (!visible.intersect(tile)) return null;
      }
      return new Origin(tile, visible, source.getBitmap());
    }
  }

  private ValueAnimator transition;
  private Origin origin;
  private float reveal = 1;
  private boolean leaving;
  private final android.graphics.drawable.ColorDrawable backdrop =
      new android.graphics.drawable.ColorDrawable(Color.BLACK);

  boolean leaving() { return leaving; }

  void enter(Origin from, Runnable finish) {
    if (from != null && stage.current.getDrawable() == null)
      stage.current.setImageBitmap(from.image());
    reveal = 0;
    transition(from, 1, finish);
  }

  void exit(Origin to, Runnable finish) {
    leaving = true;
    if (chromeAnim != null) chromeAnim.cancel();
    stage.stop();
    stage.resetPages();
    transition(to, 0, finish);
  }

  private void cancelTransition() {
    if (transition == null) return;
    transition.removeAllListeners();
    transition.cancel();
    transition = null;
  }

  private void transition(Origin tile, float end, Runnable finish) {
    cancelTransition();
    origin = tile;
    if (!ValueAnimator.areAnimatorsEnabled() || reveal == end) {
      reveal(end);
      origin = null;
      finish.run();
      return;
    }
    reveal(reveal);
    transition = ValueAnimator.ofFloat(reveal, end);
    transition.setDuration(Math.round((leaving ? 215 : 275) * Math.abs(end - reveal)));
    transition.setInterpolator(new DecelerateInterpolator(1.65f));
    transition.addUpdateListener(a -> reveal((float)a.getAnimatedValue()));
    transition.addListener(new AnimatorListenerAdapter() {
      @Override public void onAnimationEnd(Animator animation) {
        transition = null;
        origin = null;
        finish.run();
      }
    });
    transition.start();
  }

  private void reveal(float progress) {
    reveal = progress;
    backdrop.setAlpha(Math.round(255 * progress));
    top.setAlpha(chrome*progress);
    controls.setAlpha(chrome*progress);
    warning.setAlpha(progress);
    stage.current.setAlpha(origin == null ? progress : 1);
    stage.current.invalidate();
  }

  @Override public boolean dispatchTouchEvent(MotionEvent event) {
    if (leaving) return true;
    if (transition != null && event.getActionMasked() == MotionEvent.ACTION_DOWN) transition.end();
    return super.dispatchTouchEvent(event);
  }

  private void details() {
    if (!leaving && host.home != null) host.home.inspectGallery(items.get(position));
  }

  android.net.Uri uri() { return items.get(position).uri; }

  private void dockAction(String name,View anchor) {
    if (leaving || stage.motion != null || stage.paging) return;
    Item file = items.get(position);
    List<Item> photo = java.util.Collections.singletonList(file);
    switch(name) {
      case "Share" -> host.actions.share(photo);
      case "Edit" -> host.home.editGallery(file);
      case "Export" -> host.home.exportGallery(photo);
      case "More" -> host.actions.menu(anchor,photo);
      case "Remove" -> host.removeCollected(photo);
      case "Delete" -> host.actions.delete(anchor,photo);
      case "Restore" -> host.actions.trashAction(photo,true);
    }
  }

  private int dp(int size) { return host.dp(size); }

  private final Rect safe = new Rect();
  void insets(Rect bars) {
    if (bars.equals(safe) && top.getPaddingBottom() > 0) return;
    safe.set(bars);
    top.setPadding(bars.left,bars.top,bars.right,dp(20));
    insetControls();
    top.getLayoutParams().height = bars.top + dp(host.wide() ? 64 : 74);
    requestLayout();
  }

  private void insetControls() {
    int edge = host.home == null ? 0 : dp(14);
    controls.setPadding(safe.left+edge,dp(20),safe.right+edge,
        safe.bottom + (host.home == null ? 0 : GalleryDock.margin(host)));
  }

  void layoutChanged() {
    insetControls();
    top.getLayoutParams().height = safe.top + dp(host.wide() ? 64 : 74);
    film.getLayoutParams().height = dp(host.wide() ? 44 : 58);
    bottom.getLayoutParams().height = bottom instanceof GalleryDock ?
        GalleryDock.height(host) : dp(host.wide() ? 46 : 56);
    if (chromeAnim != null) chromeAnim.cancel();
    stage.reset();
    requestLayout();
    film.sync();
  }

  private void go(int index) {
    if (index < 0 || index >= items.size()) return;
    position = index;
    Item item = items.get(position);
    stage.reset();
    warning.setText("");
    stage.current.bind(item);
    updateTitle();
  }

  void suspend(boolean value) {
    suspended = value;
    if (!value) stage.current.invalidate();
  }

  void releaseDetail() {
    detail.reset();
  }

  void refresh(List<Item> latest) {
    if (latest.isEmpty()) { host.closeViewer(); return; }
    if (latest.size() == items.size()) {
      int i = 0;
      while (i < items.size() && items.get(i).revision.equals(latest.get(i).revision)
          && items.get(i).name.equals(latest.get(i).name)) ++i;
      if (i == items.size()) return;
    }
    Item before = items.get(position);
    int index = 0;
    while (index < latest.size() && !latest.get(index).uri.equals(before.uri)) ++index;
    stage.stop();
    stage.resetPages();
    items = latest;
    if (index == latest.size()) go(Math.min(position, latest.size()-1));
    else if (!before.revision.equals(latest.get(index).revision)) go(index);
    else { position = index; updateTitle(); }
  }

  private void updateTitle() {
    name.setText(items.get(position).name);
    counter.setText((position+1) + " / " + items.size());
    warning.setText(stage.current.failed ? host.t("Preview unavailable") : "");
    film.setVisibility(items.size() > 1 ? VISIBLE : GONE);
    selectionChanged();
  }

  void selectionChanged() {
    check.number(host.rank(items.get(position)));
    if (add != null) add.setText(host.count() == 0 ? host.t("Add this image")
        : host.t("Add selected") + " (" + host.count() + ")");
    film.sync();
  }

  private final class Filmstrip extends FrameLayout {
    private int radius, step;

    Filmstrip() {
      super(host);
      setWillNotDraw(false);
      setHorizontalFadingEdgeEnabled(true);
      setFadingEdgeLength(dp(32));
    }
    @Override protected float getLeftFadingEdgeStrength() { return 1; }
    @Override protected float getRightFadingEdgeStrength() { return 1; }

    @Override protected void onMeasure(int w, int h) {
      int width = Math.min(MeasureSpec.getSize(w),dp(580));
      int size = dp(host.wide() ? 38 : 48);
      int pitch = size + dp(4);
      int next = Math.round(width / (2f * pitch)) + 1;
      if (next != radius || pitch != step) {
        radius = next;
        step = pitch;
        removeAllViews();
        for (int i = 0; i <= 2 * radius; ++i)
          addView(new Cell(),new LayoutParams(size,size,Gravity.CENTER));
        sync();
      }
      super.onMeasure(MeasureSpec.makeMeasureSpec(width,MeasureSpec.EXACTLY),h);
    }

    void sync() {
      if (getVisibility() != VISIBLE || controls.getVisibility() != VISIBLE) return;
      for (int i = position-radius; i <= position+radius && getChildCount() > 0; i++) {
        Cell cell = (Cell)getChildAt(Math.floorMod(i,getChildCount()));
        cell.bind(i);
      }
      follow(0);
    }

    void follow(float offset) {
      for (int i = 0; i < getChildCount(); i++) {
        Cell cell = (Cell)getChildAt(i);
        if (cell.getVisibility() != VISIBLE) continue;
        float delta = cell.index - position - offset;
        float emphasis = Math.max(0,1-Math.abs(delta));
        float scale = .86f + .14f*emphasis;
        cell.setTranslationX(step*delta);
        cell.setScaleX(scale);
        cell.setScaleY(scale);
        cell.setAlpha(.76f + .24f*emphasis);
        cell.border.setAlpha(Math.round(255*emphasis));
      }
    }

    private final class Cell extends FrameLayout {
      final ImageView photo = new ImageView(host);
      final TextView number = host.label("",10,0xff102f48);
      final android.graphics.drawable.GradientDrawable border = UiStyle.shape(this,Color.TRANSPARENT,7);
      int index;
      Cell() {
        super(host);
        setBackground(UiStyle.shape(this,0xff262b30,7));
        setClipToOutline(true);
        photo.setScaleType(ImageView.ScaleType.CENTER_CROP);
        addView(photo,-1,-1);
        number.setBackground(UiStyle.shape(number,0xffa2cbfa,16));
        number.setMinWidth(dp(18));
        addView(number,new LayoutParams(-2,dp(18),Gravity.END | Gravity.TOP));
        border.setStroke(dp(2),0xffa2cbfa);
        setForeground(border);
        setOnClickListener(v -> { if (stage.motion == null && !stage.paging) stage.pageTo(index); });
      }
      void bind(int i) {
        index = i;
        if (i < 0 || i >= items.size()) {
          if (getVisibility() != INVISIBLE) {
            setVisibility(INVISIBLE);
            host.thumbnails.unbind(photo);
          }
          return;
        }
        setVisibility(VISIBLE);
        Item item = items.get(i);
        setContentDescription(item.name);
        setSelected(i == position);
        int rank = host.rank(item);
        number.setVisibility(rank == 0 ? GONE : VISIBLE);
        if (rank > 0) number.setText(Integer.toString(rank));
        host.thumbnails.bind(photo,item,false,null);
      }
    }
  }

  @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
    super.onLayout(changed, l, t, r, b);
    if (changed) applyChrome(visible ? 1 : 0);
  }

  private void applyChrome(float fraction) {
    chrome = fraction;
    int visibility = fraction > 0 ? VISIBLE : INVISIBLE;
    top.setVisibility(visibility);
    boolean restoreFilm = visibility == VISIBLE && controls.getVisibility() != VISIBLE;
    controls.setVisibility(visibility);
    if (restoreFilm) film.sync();
    top.setTranslationY((fraction - 1) * dp(10));
    controls.setTranslationY((1 - fraction) * dp(12));
    top.setAlpha(fraction * reveal);
    controls.setAlpha(fraction * reveal);
  }

  private void toggleChrome() {
    if (chromeAnim != null) chromeAnim.cancel();
    visible = !visible;
    host.bars(visible);
    chromeAnim = ValueAnimator.ofFloat(chrome, visible ? 1 : 0);
    chromeAnim.setDuration(220);
    chromeAnim.setInterpolator(new DecelerateInterpolator(1.6f));
    chromeAnim.addUpdateListener(a -> applyChrome((float)a.getAnimatedValue()));
    chromeAnim.start();
  }

  @Override protected void onDetachedFromWindow() {
    cancelTransition();
    if (chromeAnim != null) chromeAnim.cancel();
    stage.stop();
    detail.close();
    super.onDetachedFromWindow();
  }

  // Both pages use the same animated viewport. Changing the toolbar position
  // never relayouts the image or kicks off another decode.
  private final class Photo extends ImageView {
    boolean failed;
    Item bound;
    final RectF clip = new RectF(), bounds = new RectF();
    float zoom = 1, x, y;
    Photo() {
      super(host);
      setScaleType(ScaleType.MATRIX);
    }
    void bind(Item item) {
      if (stage.current == this) detail.reset();
      bound = item;
      failed = false;
      host.thumbnails.bind(this, item, true, () -> {
        failed = true;
        if (stage.current == this) warning.setText(host.t("Preview unavailable"));
      });
    }
    float centerY() { return getHeight() * .5f; }
    float fit() {
      if (getDrawable() == null) return 1;
      return Math.min((float)getWidth() / getDrawable().getIntrinsicWidth(),
                      (float)getHeight() / getDrawable().getIntrinsicHeight());
    }
    float boundX(float z) {
      return getDrawable() == null ? 0 : Math.max(0, (getDrawable().getIntrinsicWidth()*fit()*z-getWidth())/2);
    }
    float boundY(float z) {
      return getDrawable() == null ? 0 : Math.max(0, (getDrawable().getIntrinsicHeight()*fit()*z-getHeight())/2);
    }
    void transform(float z, float px, float py) {
      zoom = z;
      x = px;
      y = py;
      invalidate();
    }
    private final Path mask = new Path();
    private final RectF window = new RectF();

    // Move and scale the uncropped image uniformly. Only the visible window
    // changes aspect ratio between the thumbnail and the fitted view.
    private void drawTransition(Canvas canvas, float scale) {
      float t = 1 - reveal;
      float cx = getWidth() * .5f + x, cy = centerY() + y;
      if (origin == null) {
        float factor = 1 - .18f * t;
        canvas.scale(factor, factor, getWidth() * .5f, centerY());
        canvas.clipRect(clip);
        return;
      }
      RectF tile = origin.tile(), visible = origin.visible();
      float w = getDrawable().getIntrinsicWidth() * scale;
      float h = getDrawable().getIntrinsicHeight() * scale;
      float factor = reveal + t * Math.max(tile.width()/w, tile.height()/h);
      window.set(clip.left*reveal + visible.left*t, clip.top*reveal + visible.top*t,
                 clip.right*reveal + visible.right*t, clip.bottom*reveal + visible.bottom*t);
      mask.rewind();
      mask.addRoundRect(window, dp(8)*t, dp(8)*t, Path.Direction.CW);
      canvas.clipPath(mask);
      canvas.translate(cx*reveal + tile.centerX()*t, cy*reveal + tile.centerY()*t);
      canvas.scale(factor, factor);
      canvas.translate(-cx, -cy);
    }
    @Override protected void onDraw(Canvas c) {
      if (getDrawable() == null) return;
      float s = fit() * zoom;
      c.save();
      clip.set(0, 0, getWidth(), getHeight());
      if (reveal < 1 && this == stage.current) drawTransition(c, s);
      else c.clipRect(clip);
      c.save();
      c.translate((getWidth() - getDrawable().getIntrinsicWidth()*s)/2 + x,
                  centerY() - getDrawable().getIntrinsicHeight()*s/2 + y);
      c.scale(s, s);
      super.onDraw(c);
      c.restore();
      if (this == stage.current && !suspended && !host.thumbnails.loading(this) &&
          getDrawable() instanceof android.graphics.drawable.BitmapDrawable drawable) {
        Bitmap b = drawable.getBitmap();
        float w = getDrawable().getIntrinsicWidth()*s, h = getDrawable().getIntrinsicHeight()*s;
        float l = (getWidth()-w)/2 + x, t = centerY()-h/2 + y;
        bounds.set(l, t, l+w, t+h);
        detail.draw(c, bound, b, host.thumbnails.platformOverview(this), bounds, clip, zoom > 1.01f);
      }
      c.restore();
    }
  }

  private static float clamp(float x, float bound) {
    return Math.max(-bound, Math.min(bound, x));
  }

  // A reversed settle can still be showing the old neighbor. Rebasing on the
  // incoming page before it reaches the viewport would require a third page.
  static boolean destinationVisible(int position, int target, float shift) {
    return target > position ? shift <= 0 : target < position ? shift >= 0 : true;
  }

  @android.annotation.SuppressLint("ClickableViewAccessibility")
  private final class Stage extends FrameLayout {
    Photo current = new Photo(), other = new Photo();
    private int neighbor = -1, settleTarget = -1;
    private boolean multi, paging, zooming;
    private float shift, drag, residual, fling, downX, downY;
    private ValueAnimator motion;
    private final ScaleGestureDetector pinch;
    private final GestureDetector taps;
    Stage() {
      super(host);
      addView(current, -1, -1);
      addView(other, -1, -1);
      other.setVisibility(INVISIBLE);
      pinch = new ScaleGestureDetector(host, new ScaleGestureDetector.SimpleOnScaleGestureListener() {
        @Override public boolean onScaleBegin(ScaleGestureDetector d) {
          if (settlingPage()) motion.end();
          else stop();
          resetPages();
          return current.getDrawable() != null;
        }
        @Override public boolean onScale(ScaleGestureDetector d) {
          scaleTo(current.zoom*d.getScaleFactor(), d.getFocusX(), d.getFocusY(), false);
          return true;
        }
      });
      pinch.setQuickScaleEnabled(false);
      taps = new GestureDetector(host, new GestureDetector.SimpleOnGestureListener() {
        @Override public boolean onDown(MotionEvent e) { return true; }
        @Override public boolean onSingleTapConfirmed(MotionEvent e) {
          if (isAttachedToWindow() && !multi && !paging) toggleChrome();
          return true;
        }
        @Override public boolean onDoubleTap(MotionEvent e) {
          if (settlingPage()) motion.end();
          zooming = true;
          scaleTo(Math.abs(current.zoom - 1) < .001f ? 2 : 1, e.getX(), e.getY(), true);
          return true;
        }
        @Override public boolean onScroll(MotionEvent a, MotionEvent b, float dx, float dy) {
          if (multi || zooming) return true;
          float distance = b.getX() - downX;
          boolean horizontal = Math.abs(distance) > Math.abs(b.getY()-downY);
          if (settlingPage()) {
            // The outgoing photo may still be zoomed after a filmstrip tap.
            // A vertical drag must not start a pan while the page owns motion.
            if (!horizontal) return true;
            takeOverPage();
          }
          if (current.zoom == 1 && (paging || horizontal)) {
            paging = true;
            int next = position + (distance < 0 ? 1 : -1);
            drag = next < 0 || next >= items.size() ? distance*.3f : clamp(distance, span());
            current.y = 0;
            slide(drag + residual);
          } else if (current.zoom != 1) {
            float rx = Math.abs(current.x) > current.boundX(current.zoom) ? .35f : 1;
            float ry = Math.abs(current.y) > current.boundY(current.zoom) ? .35f : 1;
            current.transform(current.zoom, current.x-dx*rx, current.y-dy*ry);
          }
          return true;
        }
        @Override public boolean onFling(MotionEvent a, MotionEvent b, float vx, float vy) {
          if (Math.abs(vx) > Math.abs(vy)) fling = vx;
          return true;
        }
      });
      taps.setIsLongpressEnabled(false);
    }
    void stop() {
      if (motion != null) motion.cancel();
      motion = null;
    }
    void reset() {
      stop();
      resetPages();
      current.transform(1, 0, 0);
    }
    private void resetPages() {
      settleTarget = -1;
      paging = false;
      drag = residual = 0;
      shift = 0;
      neighbor = -1;
      current.setTranslationX(0);
      film.follow(0);
      other.setVisibility(INVISIBLE);
      host.thumbnails.unbind(other);
      warning.setTranslationX(0);
    }
    private float span() { return getWidth() + dp(12); }
    private boolean settlingPage() {
      return motion != null && settleTarget >= 0;
    }
    private void slide(float offset) {
      if (offset != 0) preview(position + (offset < 0 ? 1 : -1));
      translate(clamp(offset, span()));
    }
    private void takeOverPage() {
      // Carry the remaining screen displacement separately from the new drag.
      int before = position;
      float offset = shift;
      long left = motion.getDuration() - motion.getCurrentPlayTime();
      if (destinationVisible(before, settleTarget, offset)) {
        motion.end();
      } else {
        stop();
        settleTarget = -1;
        drag = residual = 0;
      }
      float rest = offset + Integer.signum(position-before)*span();
      if (Math.abs(rest) < 1 || left <= 0 || Math.abs(position-before) > 1) return;
      residual = rest;
      animateTo((int)left, 1.6f, f -> {
        residual = rest*(1-f);
        slide(drag + residual);
      }, null);
    }
    private void translate(float value) {
      shift = value;
      current.setTranslationX(value);
      warning.setTranslationX(value);
      if (neighbor >= 0) other.setTranslationX(value + (neighbor > position ? span() : -span()));
      if (chrome > 0) film.follow(-value/span() * (neighbor < 0 ? 1 : Math.abs(neighbor-position)));
    }
    private void preview(int target) {
      int index = target >= 0 && target < items.size() ? target : -1;
      if (index == neighbor) return;
      neighbor = index;
      other.setVisibility(index < 0 ? INVISIBLE : VISIBLE);
      if (index < 0) host.thumbnails.unbind(other);
      else {
        other.transform(1, 0, 0);
        // A drag is speculative until settling finishes. Never start a
        // neighboring overview decode or retire the current source here.
        other.failed = false;
        host.thumbnails.showCached(other, items.get(index));
      }
    }
    private void animateTo(int duration, float factor, java.util.function.Consumer<Float> frame, Runnable finish) {
      stop();
      motion = ValueAnimator.ofFloat(0, 1);
      motion.setDuration(duration);
      motion.setInterpolator(new DecelerateInterpolator(factor));
      motion.addUpdateListener(a -> frame.accept((float)a.getAnimatedValue()));
      motion.addListener(new AnimatorListenerAdapter() {
        boolean cancelled;
        @Override public void onAnimationCancel(Animator a) { cancelled = true; }
        @Override public void onAnimationEnd(Animator a) {
          if (motion == a) motion = null;
          if (!cancelled && finish != null) finish.run();
        }
      });
      motion.start();
    }
    void pageTo(int target) {
      if (target == position) return;
      preview(target);
      translate(shift);
      settle(target);
    }
    private void finishPage(boolean change) {
      if (change) {
        position = neighbor;
        Photo previous = current;
        current = other;
        other = previous;
        current.bind(items.get(position));
        updateTitle();
      }
      resetPages();
    }
    private void settle(int target) {
      paging = false;
      boolean change = target != position && target >= 0 && target < items.size();
      settleTarget = change ? target : position;
      float from = shift, to = change ? (target > position ? -span() : span()) : 0;
      animateTo(change ? 220 : 260, change ? 1.6f : 2.2f, f -> {
        float offset = from + (to-from)*f;
        if (change && offset*to >= 0) preview(target);
        translate(offset);
      }, () -> finishPage(change));
    }
    private void scaleTo(float requested, float fx, float fy, boolean animate) {
      if (current.getDrawable() == null || getWidth() <= 0) return;
      float z = Math.max(.25f, Math.min(Math.max(32, 4/current.fit()), requested));
      float ratio = z / current.zoom;
      float x = current.x * ratio + (fx-getWidth()*.5f)*(1-ratio);
      float y = current.y * ratio + (fy-current.centerY())*(1-ratio);
      x = clamp(x, current.boundX(z));
      y = clamp(y, current.boundY(z));
      if (animate) animateZoom(z, x, y, true);
      else current.transform(z, x, y);
    }
    private void animateZoom(float z, float x, float y, boolean doubleTap) {
      float startZ = current.zoom, sx = current.x, sy = current.y;
      if (startZ == z && sx == x && sy == y) return;
      animateTo(doubleTap ? 240 : 260, doubleTap ? 2 : 2.2f,
          f -> current.transform(startZ+(z-startZ)*f, sx+(x-sx)*f, sy+(y-sy)*f),
          () -> current.transform(z,x,y));
    }
    @Override public boolean onTouchEvent(MotionEvent e) {
      int action = e.getActionMasked();
      if (action == MotionEvent.ACTION_DOWN) {
        if (!settlingPage()) {
          stop();
          if (paging || shift != 0 || neighbor >= 0) resetPages();
        }
        downX = e.getX();
        downY = e.getY();
        fling = 0;
        multi = paging = zooming = false;
      }
      multi |= e.getPointerCount() > 1;
      pinch.onTouchEvent(e);
      taps.onTouchEvent(e);
      if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
        if (paging) {
          boolean flick = Math.abs(fling) > dp(480) && fling * drag > 0;
          boolean advance = !multi && action == MotionEvent.ACTION_UP && (flick || Math.abs(drag) > getWidth()*.22f);
          settle(advance ? position + (drag < 0 ? 1 : -1) : position);
        } else if (!zooming && !settlingPage()) {
          float z = current.zoom;
          if (z == 1 && current.x == 0 && current.y == 0) return true;
          animateZoom(z, clamp(current.x, current.boundX(z)), clamp(current.y, current.boundY(z)), false);
        }
      }
      return true;
    }
  }
}
