package org.hdrbridge;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.os.Bundle;

public final class PickerActivity extends Activity {
  private Gallery gallery;
  @Override protected void attachBaseContext(Context base) {
    super.attachBaseContext(base);
    UiStyle.applyAppearance(this, base);
  }
  @Override protected void onCreate(Bundle saved) {
    super.onCreate(saved);
    gallery = new Gallery(this, saved);
  }
  @Override protected void onSaveInstanceState(Bundle state) {
    gallery.save(state);
    super.onSaveInstanceState(state);
  }
  @Override protected void onResume() { super.onResume(); gallery.resume(); }
  @Override protected void onPause() { gallery.pause(); super.onPause(); }
  @Override protected void onDestroy() { gallery.destroy(); super.onDestroy(); }
  @Override public void onConfigurationChanged(Configuration cfg) {
    super.onConfigurationChanged(cfg);
    gallery.configure();
  }
  @Override public void onRequestPermissionsResult(int code, String[] permissions, int[] grants) {
    super.onRequestPermissionsResult(code, permissions, grants);
    gallery.permissionResult(code, permissions, grants);
  }
  @Override protected void onActivityResult(int request, int result, Intent data) {
    super.onActivityResult(request, result, data);
    gallery.activityResult(request, result, data);
  }
  @Override public void onBackPressed() { gallery.back(); }
}
