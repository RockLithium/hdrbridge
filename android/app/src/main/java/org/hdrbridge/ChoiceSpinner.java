package org.hdrbridge;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Rect;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.widget.CheckedTextView;
import android.widget.ListPopupWindow;
import android.widget.ListView;
import android.widget.Spinner;
import android.widget.TextView;

final class ChoiceSpinner extends Spinner {
  private static final int MAX_ROWS = 7;
  private final int ink, accent, surface;
  private int rowHeight;
  private ListPopupWindow menu;
  private boolean reopen;

  ChoiceSpinner(Context context, String[] choices, int selection) {
    // MODE_DIALOG keeps Spinner's built-in drag handler from opening a second list.
    super(context, MODE_DIALOG);
    boolean preview = context instanceof HdrPreviewActivity;
    ink = context.getColor(preview ? R.color.preview_on_surface : R.color.button_text);
    accent = context.getColor(preview ? R.color.preview_primary : R.color.primary);
    surface = context.getColor(preview ? R.color.preview_surface_container_highest : R.color.dialog_surface);
    int fill = context.getColor(preview ? R.color.preview_surface_container_high : R.color.card_surface);
    setBackground(UiStyle.ripple(this, fill, accent, 10));
    setPadding(0, 0, 0, 0);
    sizeRows(getResources().getConfiguration());
    setChoices(choices, selection);
  }

  private void sizeRows(Configuration config) {
    boolean landscape = config.orientation == Configuration.ORIENTATION_LANDSCAPE;
    TextView sample = new TextView(getContext());
    sample.setTextSize(15);
    int textHeight = sample.getPaint().getFontMetricsInt(null);
    setMinimumHeight(Math.max(dp(landscape ? 32 : 36), textHeight + dp(6)));
    rowHeight = Math.max(dp(landscape ? 36 : 40), textHeight + dp(10));
  }

  void setChoices(String[] choices, int selection) {
    setAdapter(new ArrayAdapter<String>(getContext(), android.R.layout.simple_spinner_item, choices) {
      @Override public View getView(int position, View recycled, ViewGroup parent) {
        TextView text = (TextView) super.getView(position, recycled, parent);
        UiStrings.bind(text, getItem(position));
        text.setTextColor(ink);
        UiStyle.selection(text);
        return text;
      }
    });
    setSelection(Math.max(0, Math.min(selection, choices.length - 1)));
  }

  private int dp(int size) { return UiStyle.dp(this, size); }

  @Override protected void onMeasure(int widthSpec, int heightSpec) {
    int height = resolveSize(getMinimumHeight(), heightSpec);
    super.onMeasure(widthSpec, MeasureSpec.makeMeasureSpec(height, MeasureSpec.EXACTLY));
  }

  @Override public boolean performClick() {
    if (!isEnabled() || getCount() == 0 || menu != null) return false;
    Rect frame = new Rect();
    getWindowVisibleDisplayFrame(frame);
    int[] pos = new int[2];
    getLocationOnScreen(pos);
    int below = frame.bottom - pos[1] - getHeight();
    int above = pos[1] - frame.top;
    int visible = Math.min(Math.min(MAX_ROWS, getCount()), Math.max(1, Math.max(above, below) / rowHeight));
    String[] values = new String[getCount()];
    TextView sample = new TextView(getContext());
    sample.setTextSize(15);
    int width = getWidth();
    for (int i = 0; i < values.length; ++i) {
      values[i] = UiStrings.get(getContext(), getItemAtPosition(i).toString());
      width = Math.max(width, (int) Math.ceil(sample.getPaint().measureText(values[i])) + dp(36));
    }
    ListPopupWindow popup = new ListPopupWindow(getContext());
    popup.setAnchorView(this);
    popup.setModal(true);
    popup.setBackgroundDrawable(UiStyle.shape(this, surface, 14));
    popup.setWidth(Math.max(getWidth(), Math.min(width, frame.width())));
    popup.setHeight(visible * rowHeight);
    popup.setHorizontalOffset(Math.max(frame.left - pos[0], Math.min(0, frame.right - pos[0] - popup.getWidth())));
    popup.setVerticalOffset(0);
    int selected = Math.max(0, getSelectedItemPosition());
    popup.setAdapter(new ArrayAdapter<String>(getContext(), android.R.layout.simple_list_item_single_choice, values) {
      @Override public View getView(int position, View recycled, ViewGroup parent) {
        CheckedTextView row = recycled instanceof CheckedTextView
            ? (CheckedTextView) recycled : new CheckedTextView(getContext());
        row.setLayoutParams(new ListView.LayoutParams(-1, rowHeight));
        row.setSingleLine();
        row.setEllipsize(android.text.TextUtils.TruncateAt.END);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(14), 0, dp(14), 0);
        row.setTextSize(15);
        row.setText(getItem(position));
        row.setTextColor(position == selected ? accent : ink);
        row.setBackgroundColor(position == selected ? (accent & 0xffffff) | 0x1f000000 : 0);
        return row;
      }
    });
    popup.setOnItemClickListener((parent, view, position, id) -> {
      popup.dismiss();
      setSelection(position);
    });
    popup.setOnDismissListener(() -> menu = null);
    menu = popup;
    popup.show();
    ListView list = popup.getListView();
    list.setPadding(0, 0, 0, 0);
    list.setDivider(null);
    list.setDividerHeight(0);
    list.setVerticalScrollBarEnabled(visible < getCount());
    list.setClipToOutline(true);
    list.setBackground(UiStyle.shape(this, surface, 14));
    list.setChoiceMode(ListView.CHOICE_MODE_SINGLE);
    list.setItemChecked(selected, true);
    int first = Math.max(0, Math.min(selected - visible / 2, getCount() - visible));
    list.setSelectionFromTop(selected, (selected - first) * rowHeight);
    return true;
  }

  private void suspendMenu() {
    if (menu == null) return;
    reopen = true;
    menu.dismiss();
  }

  @Override protected void onConfigurationChanged(Configuration config) {
    super.onConfigurationChanged(config);
    suspendMenu();
    sizeRows(config);
    requestLayout();
  }

  @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
    super.onLayout(changed,l,t,r,b);
    if (!reopen) return;
    reopen = false;
    post(this::restoreMenu);
  }

  private void restoreMenu() {
    if (!isAttachedToWindow() || !isShown() || menu != null) return;
    requestRectangleOnScreen(new Rect(0,0,getWidth(),getHeight()),true);
    performClick();
  }

  @Override protected void onDetachedFromWindow() {
    suspendMenu();
    super.onDetachedFromWindow();
  }
}
