package org.hdrbridge;

import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Canvas;
import android.graphics.Path;
import android.graphics.drawable.GradientDrawable;
import android.view.*;
import android.widget.*;

final class GalleryDock extends FrameLayout {
  private final Gallery host;
  private final int ink;
  private final java.util.function.BiConsumer<String,View> handler;
  private final LinearLayout navigation, actions, trash, collection;
  private View shown;
  private int selected = -1;

  GalleryDock(Gallery gallery) {
    this(gallery,null);
  }

  GalleryDock(Gallery gallery, java.util.function.BiConsumer<String,View> viewer) {
    super(gallery);
    host = gallery;
    handler = viewer == null ? host::dockAction : viewer;
    ink = getContext().getColor(R.color.button_text);
    if (viewer != null) {
      navigation = actions = trash = collection = null;
      java.util.List<String> buttons = new java.util.ArrayList<>();
      if (host.inTrash()) {
        buttons.add("Restore");
        buttons.add("Delete");
      } else {
        buttons.add("Share");
        if (host.hdr()) buttons.add("Edit");
        buttons.add("Export");
        if (!host.external) buttons.add(host.inCollection() ? "Remove" : "Delete");
        buttons.add("More");
      }
      shown = group(buttons.toArray(new String[0]),null);
      shown.setVisibility(VISIBLE);
    } else {
      navigation = group(new String[]{"Photos","Albums","Folders"},"Search");
      actions = group(host.external ? new String[]{"Share","Preview","Export","More"}
          : new String[]{"Share","Preview","Export","Delete","More"},null);
      collection = group(new String[]{"Share","Preview","Export","Remove","More"},null);
      trash = group(new String[]{"Restore","Preview","Delete"},null);
    }
    setClipToPadding(false);
    setClipChildren(false);
  }

  static int height(Gallery host) { return host.dp(host.wide() ? 46 : 52); }
  static int margin(Gallery host) { return host.dp(host.wide() ? 11 : 16); }

  private void surface(View v) {
    int color = getContext().getColor(R.color.card_surface);
    GradientDrawable bg = UiStyle.shape(v,(color & 0xffffff) | 0xf7000000,32);
    bg.setStroke(Math.max(1,host.dp(1)),(ink & 0xffffff) | 0x21000000);
    v.setBackground(bg);
    v.setElevation(host.dp(5));
  }

  private LinearLayout group(String[] names, String extra) {
    LinearLayout row = host.row();
    row.setClipChildren(false);
    LinearLayout pill = host.row();
    int pad = host.dp(3);
    pill.setPadding(pad,pad,pad,pad);
    surface(pill);
    row.addView(pill,Gallery.weight(-1));
    for (String name : names) {
      LinearLayout tab = new LinearLayout(host);
      tab.setOrientation(LinearLayout.VERTICAL);
      tab.setGravity(Gravity.CENTER);
      tab.setContentDescription(host.t(host.inTrash() && name.equals("Delete") ? "Delete permanently" : name));
      tab.setFocusable(true);
      tab.setOnClickListener(v -> { if (row == shown) handler.accept(name,v); });
      tab.setBackground(UiStyle.ripple(tab,Color.TRANSPARENT,ink,26));
      View symbol = new Symbol(name);
      tab.addView(symbol,host.dp(24),host.dp(23));
      TextView label = host.label(host.t(name),11,ink);
      label.setIncludeFontPadding(false);
      label.setAutoSizeTextTypeUniformWithConfiguration(9,12,1,android.util.TypedValue.COMPLEX_UNIT_SP);
      label.setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
      tab.addView(label,-1,host.dp(16));
      pill.addView(tab,Gallery.weight(-1));
    }
    if (extra != null) {
      FrameLayout circle = new FrameLayout(host);
      surface(circle);
      View icon = host.icon("search",extra,() -> {},ink);
      icon.setOnClickListener(v -> { if (row == shown) handler.accept(extra,v); });
      icon.setBackground(UiStyle.ripple(icon,Color.TRANSPARENT,ink,32));
      circle.addView(icon,-1,-1);
      LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(height(host),-1);
      lp.leftMargin = host.dp(10);
      row.addView(circle,lp);
    }
    row.setVisibility(INVISIBLE);
    addView(row,-1,-1);
    return row;
  }

  @Override protected void onMeasure(int w, int h) {
    if (navigation != null) navigation.getChildAt(1).getLayoutParams().width = height(host);
    super.onMeasure(MeasureSpec.makeMeasureSpec(Math.min(host.dp(340),MeasureSpec.getSize(w)),
        MeasureSpec.EXACTLY),h);
  }

  void update(int tab,boolean selecting,boolean bin,boolean search) {
    if (selected != tab) {
      LinearLayout pill = (LinearLayout)navigation.getChildAt(0);
      for (int i=0; i<3; i++) {
        View v = pill.getChildAt(i);
        v.setSelected(i == tab);
        v.setBackground(UiStyle.ripple(v,i == tab ? host.getColor(R.color.primary_container)
            : Color.TRANSPARENT,ink,26));
        ((TextView)((LinearLayout)v).getChildAt(1)).setTextColor(i == tab ?
            host.getColor(R.color.on_primary_container) : ink);
      }
      selected = tab;
    }
    View next = selecting ? (bin ? trash : host.inCollection() ? collection : actions) : search ? null : navigation;
    if (shown == next) return;
    boolean animate = isShown() && isLaidOut() && android.animation.ValueAnimator.areAnimatorsEnabled();
    for (View layer : new View[]{navigation,actions,trash,collection}) {
      layer.animate().cancel();
      if (layer != shown && layer != next) layer.setVisibility(INVISIBLE);
    }
    View old = shown;
    shown = next;
    if (old != null) {
      if (animate) old.animate().alpha(0).translationY(host.dp(selecting ? -6 : 6))
          .setDuration(115).withEndAction(() -> { if (shown != old) old.setVisibility(INVISIBLE); }).start();
      else old.setVisibility(INVISIBLE);
    }
    if (next != null) {
      next.bringToFront();
      next.setVisibility(VISIBLE);
      next.setAlpha(animate ? 0 : 1);
      next.setTranslationY(animate ? host.dp(selecting ? 8 : -8) : 0);
      if (animate) next.animate().alpha(1).translationY(0).setDuration(170).start();
    }
  }

  private final class Symbol extends View {
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path = new Path();
    private final String name;
    Symbol(String name) {
      super(host);
      this.name = name;
      p.setStrokeWidth(1.7f);
      p.setStrokeCap(Paint.Cap.ROUND);
      p.setStrokeJoin(Paint.Join.ROUND);
      p.setStyle(Paint.Style.STROKE);
    }
    @Override protected void onDraw(Canvas c) {
      float d = getResources().getDisplayMetrics().density;
      c.translate(getWidth()/2f,getHeight()/2f);
      c.scale(d,d);
      p.setColor(isSelected() ? host.getColor(R.color.on_primary_container) : ink);
      path.rewind();
      switch(name) {
        case "Photos" -> {
          c.drawRoundRect(-9,-7.5f,9,7.5f,2,2,p);
          c.drawCircle(-4.5f,-3,1.2f,p);
          path.moveTo(-8,5); path.lineTo(-3,0); path.lineTo(-.8f,2.2f);
          path.lineTo(3.8f,-2.5f); path.lineTo(9,3);
        }
        case "Albums" -> {
          c.drawLine(-5,-9,5,-9,p);
          c.drawLine(-7,-6,7,-6,p);
          c.drawRoundRect(-9,-3,9,9,2,2,p);
        }
        case "Folders" -> {
          path.moveTo(-9,-6); path.quadTo(-9,-8,-7,-8); path.lineTo(-3,-8);
          path.lineTo(0,-5); path.lineTo(7,-5); path.quadTo(9,-5,9,-3); path.lineTo(9,6);
          path.quadTo(9,8,7,8); path.lineTo(-7,8); path.quadTo(-9,8,-9,6); path.close();
          c.drawLine(-9,-1,9,-1,p);
        }
        case "Share" -> {
          c.drawLine(-4.8f,-1.4f,4.8f,-6.2f,p);
          c.drawLine(-4.8f,1.4f,4.8f,6.2f,p);
          c.drawCircle(-7,0,2.5f,p);
          c.drawCircle(7,-7.5f,2.5f,p);
          c.drawCircle(7,7.5f,2.5f,p);
        }
        case "Preview" -> {
          path.moveTo(-10,0); path.quadTo(0,-13,10,0); path.quadTo(0,13,-10,0);
          c.drawCircle(0,0,3.1f,p);
        }
        case "Edit" -> {
          path.moveTo(-9,9); path.lineTo(-8,4); path.lineTo(5,-9);
          path.lineTo(9,-5); path.lineTo(-4,8); path.close();
          c.drawLine(2,-6,6,-2,p);
        }
        case "More" -> {
          p.setStyle(Paint.Style.FILL);
          for (int x=-7; x<=7; x+=7) c.drawCircle(x,0,1.85f,p);
        }
        case "Export" -> {
          path.moveTo(4,-5); path.lineTo(4,-6); path.quadTo(4,-8,2,-8);
          path.lineTo(-8,-8); path.quadTo(-10,-8,-10,-6); path.lineTo(-10,6);
          path.quadTo(-10,8,-8,8); path.lineTo(2,8); path.quadTo(4,8,4,6); path.lineTo(4,5);
          c.drawLine(-3,0,10,0,p);
          path.moveTo(6,-4); path.lineTo(10,0); path.lineTo(6,4);
        }
        case "Restore" -> {
          c.drawArc(-8,-8,8,8,-150,286,false,p);
          path.moveTo(-8,-9); path.lineTo(-8,-3); path.lineTo(-2,-3);
          path.moveTo(0,-4); path.lineTo(0,0); path.lineTo(3,2);
        }
        case "Remove" -> {
          c.drawCircle(0,0,9,p);
          c.drawLine(-4,0,4,0,p);
        }
        case "Delete" -> {
          c.drawLine(-8,-6,8,-6,p); c.drawLine(-3,-9,3,-9,p);
          path.moveTo(-6,-6); path.lineTo(-5,9); path.lineTo(5,9); path.lineTo(6,-6);
          c.drawLine(-2,-2,-2,5,p); c.drawLine(2,-2,2,5,p);
        }
      }
      c.drawPath(path,p);
    }
  }
}
