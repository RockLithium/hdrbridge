package org.hdrbridge;

import android.content.SharedPreferences;
import org.json.*;

final class FramePrefs {
  static final String[] styles={"Outer","Inset","Bar","Overlay"};
  static final String[] backgrounds={"Blur","White","Charcoal","Light blur","Dark blur"};
  static final int[][] allowed={{0,1,2},{0,1,2},{1,2,3,4},{}};
  int style;
  final int[] bg=new int[styles.length], hidden=new int[styles.length];
  FramePrefs() {
    for(int i=0;i<styles.length;i++) if(allowed[i].length>0) bg[i]=allowed[i][0];
  }
  final String[] text={"",""};

  int card(int i) {
    if(i<0) return 0;
    int start=1, stride=1;
    for(int k=0;k<styles.length;k++) {
      int count=Math.max(1,allowed[k].length);
      if(k<i) start+=count;
      stride+=count;
    }
    for(int n=0;n<allowed[i].length;n++) if(allowed[i][n]==bg[i]) start+=n;
    return stride*hidden[i]+start;
  }
  long pack() {
    // Preserve the original two style bits and the five bits per preset.
    long value=(style&3) | ((long)(style>>2)<<60);
    for(int i=0;i<styles.length;i++) value|=(long)(bg[i]+8*hidden[i])<<(2+5*i);
    return value;
  }
  void unpack(long bits) {
    style=((int)bits&3) | ((int)(bits>>>60)<<2);
    if(style>=styles.length) style=0;
    for(int i=0;i<styles.length;i++) {
      int v=(int)(bits>>(2+5*i));
      hidden[i]=(v>>3)&3;
      for(int id:allowed[i]) if(id==(v&7)) bg[i]=id;
    }
  }
  private static final String KEY="frame_presets";
  boolean changed(SharedPreferences p) { return pack()!=p.getLong(KEY,new FramePrefs().pack()); }
  void load(SharedPreferences p) { unpack(p.getLong(KEY,new FramePrefs().pack())); }
  void store(SharedPreferences p) { p.edit().putLong(KEY,pack()).apply(); }
  void read(JSONObject j) {
    unpack(j.optLong(KEY,pack()));
    text[0]=j.optString("frame_caption1","");
    text[1]=j.optString("frame_caption2","");
  }
  void write(JSONObject j) throws JSONException {
    j.put(KEY,pack()).put("frame_style",style).put("frame_background",bg[style])
        .put("frame_camera",(hidden[style]&1)==0).put("frame_parameters",(hidden[style]&2)==0)
        .put("frame_caption1",text[0]).put("frame_caption2",text[1]);
  }
  String json() {
    JSONObject j=new JSONObject();
    try { write(j); } catch(JSONException e) { throw new IllegalStateException(e); }
    return j.toString();
  }
}
