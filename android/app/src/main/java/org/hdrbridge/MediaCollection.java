package org.hdrbridge;

import android.content.*;
import android.net.Uri;
import android.provider.DocumentsContract;
import java.util.*;
import org.json.*;
import org.hdrbridge.PickerFiles.Item;

/** Ordered references only. URI grants and queued tasks have independent lifetimes. */
final class MediaCollection {
  static final String PREF = "collection_v1", ORDER = "collection_order";
  static final String[] SORT = {"Order added", "Name", "Date taken", "Date modified"};
  record Ref(String key, String uri, long taken, long added) {}
  private final LinkedHashMap<String,Ref> refs = new LinkedHashMap<>();

  MediaCollection(String json) {
    try {
      JSONArray rows = new JSONArray(json);
      for (int i=0; i<rows.length(); ++i) {
        JSONArray row = rows.getJSONArray(i);
        add(new Ref(row.getString(0),row.getString(1),row.optLong(2),row.optLong(3)));
      }
    } catch (JSONException ignored) { /* Keep any readable entries. */ }
  }

  static Ref reference(Uri uri, Uri media, long taken, long added) {
    String key = uri.toString();
    if (media != null) key = "media:" + ContentUris.parseId(media);
    else try {
      key = uri.getAuthority()+":"+DocumentsContract.getDocumentId(uri);
    } catch (IllegalArgumentException ignored) {}
    return new Ref(key,uri.toString(),taken,added);
  }

  String encode() {
    JSONArray rows = new JSONArray();
    for (Ref r : refs.values()) rows.put(new JSONArray().put(r.key).put(r.uri).put(r.taken).put(r.added));
    return rows.toString();
  }
  void save(SharedPreferences prefs) { prefs.edit().putString(PREF,encode()).apply(); }
  int size() { return refs.size(); }
  List<Ref> snapshot() { return new ArrayList<>(refs.values()); }
  void add(Ref r) { refs.putIfAbsent(r.key,r); }
  void remove(Set<String> uris) { refs.values().removeIf(r -> uris.contains(r.uri)); }
  void clear() { refs.clear(); }

  void changed(Map<String,Ref> changes) {
    List<Ref> before = snapshot();
    refs.clear();
    for (Ref r : before) {
      Ref next = changes.getOrDefault(r.key,r);
      if (next != null) add(next == r ? r : new Ref(next.key,next.uri,r.taken,r.added));
    }
  }

  static void sort(List<Item> items, int order) {
    if (order == 1) items.sort(Comparator.comparing(i -> i.name,String.CASE_INSENSITIVE_ORDER));
    else if (order == 2 || order == 3) PickerFiles.sort(items,order == 3);
  }
}
