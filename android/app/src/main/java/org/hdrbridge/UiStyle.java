package org.hdrbridge;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.EditText;
import android.widget.TextView;

final class UiStyle {
  private UiStyle() {}

  static LinearLayout choiceCell(LinearLayout row) {
    LinearLayout cell = new LinearLayout(row.getContext());
    cell.setOrientation(LinearLayout.VERTICAL);
    LinearLayout.LayoutParams slot = new LinearLayout.LayoutParams(0, -2, 1);
    if (row.getChildCount() > 0) slot.setMarginStart(dp(row, 8));
    row.addView(cell, slot);
    return cell;
  }

  static void applyAppearance(android.app.Activity activity, Context base) {
    int mode = base.getSharedPreferences(UiStrings.PREFERENCES, 0).getInt("appearance", 0);
    applyAppearance(activity, mode);
  }

  static void applyAppearance(android.app.Activity activity, int mode) {
    if (mode == 0) return;
    android.content.res.Configuration override = new android.content.res.Configuration();
    override.uiMode = mode == 2 ? android.content.res.Configuration.UI_MODE_NIGHT_YES
                               : android.content.res.Configuration.UI_MODE_NIGHT_NO;
    activity.applyOverrideConfiguration(override);
  }

  static int dp(View v, int n) {
    return Math.round(v.getResources().getDisplayMetrics().density * n);
  }

  static GradientDrawable shape(View v, int color, int radius) {
    GradientDrawable d = new GradientDrawable();
    d.setCornerRadius(dp(v, radius));
    d.setColor(color);
    return d;
  }

  static RippleDrawable ripple(View v, int fill, int ink, int radius) {
    return new RippleDrawable(ColorStateList.valueOf((ink & 0xffffff) | 0x33000000),
        shape(v, fill, radius), shape(v, Color.WHITE, radius));
  }

  static ColorStateList enabledColors(int normal, int disabled) {
    return new ColorStateList(new int[][]{{-android.R.attr.state_enabled}, {}},
        new int[]{disabled, normal});
  }

  static void button(Button b, int surface, int text) {
    Context c = b.getContext();
    int ink = c.getColor(text);
    int fill = c.getColor(surface);
    GradientDrawable face = shape(b, fill, 32);
    face.setColor(enabledColors(fill, fill == Color.TRANSPARENT ? fill : (fill & 0xffffff) | 0x55000000));
    b.setBackground(new RippleDrawable(ColorStateList.valueOf((ink & 0xffffff) | 0x33000000),
        face, shape(b, Color.WHITE, 32)));
    b.setTextColor(enabledColors(ink, (c.getColor(c instanceof HdrPreviewActivity
        ? R.color.preview_on_surface : R.color.button_text) & 0xffffff) | 0x66000000));
    b.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
    b.setLetterSpacing(0);
  }

  static void selection(TextView t) {
    t.setSingleLine();
    t.setEllipsize(android.text.TextUtils.TruncateAt.END);
    t.setCompoundDrawablesRelativeWithIntrinsicBounds(0, 0, R.drawable.chevron, 0);
    t.setCompoundDrawablePadding(dp(t, 3));
    t.setPaddingRelative(dp(t, 10), 0, dp(t, 6), 0);
    t.setGravity(android.view.Gravity.CENTER_VERTICAL);
    t.setTextSize(15);
  }

  static void formField(EditText e, boolean landscape) {
    field(e);
    int height = Math.max(dp(e, landscape ? 32 : 36), e.getPaint().getFontMetricsInt(null) + dp(e, 6));
    e.setMinimumHeight(height);
    e.setMinHeight(height);
  }

  static void field(EditText e) {
    Context c = e.getContext();
    boolean dark = c instanceof HdrPreviewActivity;
    int accent = c.getColor(dark ? R.color.preview_primary : R.color.primary);
    int fill = c.getColor(dark ? R.color.preview_surface_container_high : R.color.card_surface);
    GradientDrawable bg = shape(e, fill, 10);
    bg.setColor(enabledColors(fill, (fill & 0xffffff) | 0x66000000));
    bg.setStroke(dp(e, 1), new ColorStateList(new int[][]{{android.R.attr.state_focused}, {}},
        new int[]{accent, Color.TRANSPARENT}));
    e.setBackground(bg);
    e.setPaddingRelative(dp(e, 10), 0, dp(e, 10), 0);
    e.setMinHeight(dp(e, 40));
    e.setTextSize(15);
  }
}
