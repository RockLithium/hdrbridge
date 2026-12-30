package org.hdrbridge;

import android.content.ClipData;
import android.content.Intent;
import android.net.Uri;
import java.util.*;

/** A separate viewer session, so returning to the sender never replaces the local selection. */
public final class OpenImageActivity extends MainActivity {
  List<Uri> incoming() {
    LinkedHashSet<Uri> images = new LinkedHashSet<>();
    Intent intent = getIntent();
    String action = intent.getAction();
    try {
      if (Intent.ACTION_VIEW.equals(action)) add(images,intent.getData());
      else if (Intent.ACTION_SEND.equals(action) || Intent.ACTION_SEND_MULTIPLE.equals(action)) {
        ClipData clip = intent.getClipData();
        if (clip != null)
          for (int i=0; i<clip.getItemCount(); i++) add(images,clip.getItemAt(i).getUri());
        if (Intent.ACTION_SEND.equals(action)) add(images,intent.getParcelableExtra(Intent.EXTRA_STREAM));
        else {
          ArrayList<Uri> streams = intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM);
          if (streams != null) for (Uri uri : streams) add(images,uri);
        }
      }
    } catch (RuntimeException e) { images.clear(); }
    return new ArrayList<>(images);
  }
  private static void add(Set<Uri> images, Uri uri) {
    if (uri != null && "content".equals(uri.getScheme()) && uri.getAuthority() != null)
      images.add(uri);
  }
}
