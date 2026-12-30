package org.hdrbridge;

import android.app.*;
import android.os.Build;
import android.view.*;
import android.widget.*;
import android.graphics.Typeface;
import java.util.*;
import java.util.function.Consumer;
import org.hdrbridge.PickerFiles.Item;
import org.hdrbridge.GalleryTransfer.Target;

final class GalleryDestination {
  static void show(Gallery g, boolean moving, boolean allowAlbums, Consumer<Target> choose) {
    if (!allowAlbums || Build.VERSION.SDK_INT < 29) { choose.accept(null); return; }
    MainActivity host = g.home;
    String title = host.t(moving ? "Move to…" : "Copy to…");
    GridView grid = new GridView(host) {
      @Override protected void onConfigurationChanged(android.content.res.Configuration config) {
        super.onConfigurationChanged(config);
        setNumColumns(g.wide() ? 4 : 2);
        getLayoutParams().height = Math.min(g.dp(415),getResources().getDisplayMetrics().heightPixels/2);
        requestLayout();
      }
    };
    grid.setNumColumns(g.wide() ? 4 : 2);
    grid.setHorizontalSpacing(g.dp(8));
    grid.setVerticalSpacing(g.dp(6));
    grid.setPadding(g.dp(16),g.dp(8),g.dp(16),0);
    grid.setClipToPadding(false);
    grid.setStretchMode(GridView.STRETCH_COLUMN_WIDTH);
    grid.setSelector(new android.graphics.drawable.ColorDrawable(0));
    FrameLayout panel = new FrameLayout(host);
    panel.addView(grid, -1, Math.min(g.dp(415),host.getWindow().getDecorView().getHeight()/2));
    ProgressBar loading = new ProgressBar(host);
    panel.addView(loading,new FrameLayout.LayoutParams(g.dp(34),g.dp(34),Gravity.CENTER));
    AlertDialog dialog = new AlertDialog.Builder(host).setTitle(title).setView(panel)
        .setNeutralButton(host.t("New album"),(d,w) -> newAlbum(g,choose))
        .setPositiveButton(host.t("Other folder…"),(d,w) -> choose.accept(null)).show();
    g.actions.track(dialog);
    boolean recent = g.recentFirst();
    g.read(() -> {
      LinkedHashMap<Target,Item> albums = new LinkedHashMap<>();
      try {
        List<Item> images = PickerFiles.media(host.getContentResolver(), null);
        PickerFiles.sort(images,recent);
        for (Item file : images) {
          if (file.folder == null || !(file.folder.startsWith("DCIM/") || file.folder.startsWith("Pictures/"))) continue;
          albums.putIfAbsent(Target.album(file),file);
        }
      } catch (Exception ignored) {}
      List<Item> covers = new ArrayList<>(albums.values());
      covers.sort(Comparator.comparing((Item i) -> !i.camera));
      host.runOnUiThread(() -> {
        if (!dialog.isShowing()) return;
        panel.removeView(loading);
        if (covers.isEmpty()) grid.setVisibility(View.GONE);
        grid.setAdapter(new BaseAdapter() {
          @Override public int getCount() { return covers.size(); }
          @Override public Object getItem(int i) { return covers.get(i); }
          @Override public long getItemId(int i) { return i; }
          @Override public View getView(int i, View reuse, ViewGroup parent) {
            LinearLayout card;
            if (reuse != null) card = (LinearLayout)reuse;
            else {
              card = new LinearLayout(host);
              card.setOrientation(LinearLayout.VERTICAL);
              card.setPadding(g.dp(6),g.dp(6),g.dp(6),0);
              card.setBackground(UiStyle.ripple(card,host.getColor(R.color.card_surface),host.getColor(R.color.primary),16));
              ImageView photo = new ImageView(host);
              photo.setScaleType(ImageView.ScaleType.CENTER_CROP);
              photo.setBackground(UiStyle.shape(photo,host.getColor(R.color.list_surface),11));
              photo.setClipToOutline(true);
              card.addView(photo,-1,g.dp(88));
              TextView label = g.label("",14,host.getColor(R.color.button_text));
              label.setTypeface(Typeface.create("sans-serif-medium",Typeface.NORMAL));
              card.addView(label,-1,g.dp(30));
              card.addView(g.label("",11,host.getColor(R.color.muted_text)),-1,g.dp(21));
            }
            Item cover = covers.get(i);
            ((TextView)card.getChildAt(1)).setText(cover.album);
            ((TextView)card.getChildAt(2)).setText(cover.folder);
            g.thumbnails.bindTile((ImageView)card.getChildAt(0),cover,g.dp(128),null);
            return card;
          }
        });
        grid.setOnItemClickListener((a,v,i,id) -> {
          dialog.dismiss();
          choose.accept(Target.album(covers.get(i)));
        });
      });
    });
  }

  static boolean validAlbum(String name) {
    return !name.isEmpty() && !name.startsWith(".") && !name.endsWith(".") &&
        name.equals(MainActivity.safeName(name)) && name.length() <= 100;
  }
  private static void newAlbum(Gallery g, Consumer<Target> choose) {
    MainActivity host = g.home;
    EditText name = new EditText(host);
    name.setSingleLine();
    name.setHint(host.t("Name"));
    FrameLayout wrap = new FrameLayout(host);
    wrap.setPadding(g.dp(20),g.dp(10),g.dp(20),0);
    wrap.addView(name,-1,-2);
    AlertDialog dialog = new AlertDialog.Builder(host).setTitle(host.t("New album"))
        .setView(wrap)
        .setNegativeButton(host.t("Cancel"),null)
        .setPositiveButton(host.t("Create"),null).show();
    g.actions.track(dialog);
    dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
      String value = name.getText().toString().trim();
      if (!validAlbum(value)) { name.setError(host.t("Invalid album name")); return; }
      dialog.dismiss();
      choose.accept(new Target("external_primary","Pictures/"+value+"/",null));
    });
  }
}
