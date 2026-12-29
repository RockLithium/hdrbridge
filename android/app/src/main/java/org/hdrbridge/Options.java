package org.hdrbridge;

import android.content.SharedPreferences;
import org.json.*;

/** A detached task snapshot. Keys are also the native core option names. */
final class Options {
  static final String PREFERENCES = "android_options_v3";
  // 7 and 8 are retired Photo Frame settings.
  static final int EXR = 9, HEIF = 10;
  static final String[] EXR_CODES = {"rec2020","aces","acescg","p3","prophoto","srgb"};
  static final String[] EXR_LABELS = {"Linear Rec.2020", "ACES", "ACEScg",
      "Linear Display P3", "Linear ProPhoto RGB", "Linear sRGB"};
  static boolean validFormat(int id) { return (id >= 0 && id <= 6) || id == EXR || id == HEIF; }
  private static final int[] DISPLAY_ORDER = {0, 1, 5, HEIF, 3, 2, 4, EXR, 6};
  static int formatId(int row) { return DISPLAY_ORDER[row]; }
  static int formatRow(int id) {
    for (int i = 0; i < DISPLAY_ORDER.length; ++i) if (DISPLAY_ORDER[i] == id) return i;
    return 0;
  }
  static String[] formatLabels() {
    String[] items = new String[DISPLAY_ORDER.length];
    for (int i = 0; i < items.length; ++i) items[i] = LABELS[formatId(i)];
    return items;
  }

  static final String[] MODES = {"ultrahdr", "png-pq16", "tiff-pq16", "jxl-pq16", "jxr-scrgb-fp16",
      "avif-pq10", "gainmap-extract", "", "", "exr", "heif-pq10"};
  static final String[] LABELS = {"Ultra HDR JPEG", "HDR PNG", "HDR TIFF", "JPEG XL",
      "JPEG XR FP16", "HDR AVIF", "Extract Gain Map", "", "", "OpenEXR", "HDR HEIF"};
  static final String[] CHROMA = {"4:4:4", "4:2:2", "4:2:0"};
  int directDepth = 10, mapDepth = 10, directChroma, mapChroma;
  boolean hasEncoding() { return format == 5 || format == HEIF; }
  boolean allows8() { return format == HEIF && gainmap(); }
  String[] depths() {
    return allows8() ? new String[]{"8-bit","10-bit","12-bit"} : new String[]{"10-bit","12-bit"};
  }
  int depth() { return gainmap() ? mapDepth : directDepth; }
  int depthIndex() { return (depth() - (allows8() ? 8 : 10)) / 2; }
  int chromaIndex() { return gainmap() ? mapChroma : directChroma; }
  void setChroma(int index) {
    if (gainmap()) mapChroma = index;
    else directChroma = index;
  }
  String automaticSuffix() {
    if (hasEncoding() && !gainmap()) return (transfer == 1 ? "_direct-hlg" : "_direct-pq") + directDepth;
    return defaultSuffix(format, transfer);
  }
  void setDepth(int index) {
    boolean automatic = automaticSuffix().equals(suffix);
    int bits = (allows8() ? 8 : 10) + index * 2;
    if (gainmap()) mapDepth = bits;
    else directDepth = bits;
    if (automatic) suffix = automaticSuffix();
  }
  int format, quality, transfer, scale, channels, extraction;
  boolean lossless, compressed, exif, xmp, useSuffix;
  FramePrefs frame = new FramePrefs();
  boolean photoFrame = false;
  String lumaMode = "identity"; // "identity" | "nits" | "mult"
  double lumaTargetNits = 1000.0;
  double lumaMultiplier = 1.0;
  double lumaMidtoneFollow = 0.50;
  double lumaColorBoost = 0.0;
  String gamut, directGamut, gainmapGamut, suffix;
  static Options defaults(int f) {
    int safeF = validFormat(f) ? f : 0;
    Options o = new Options();
    o.format = safeF;
    o.quality = new int[] {95, 4, 6, 95, 100, 95, 95, 0, 0, 4, 90}[safeF];
    o.mapChroma = safeF == HEIF ? 2 : 0;
    o.lossless = safeF == 1 || safeF == 2 || safeF == 3 || safeF == 4 || safeF == EXR;
    o.compressed = true;
    o.exif = o.xmp = true;
    o.useSuffix = true;
    o.scale = 1;
    o.channels = safeF == 0 ? 1 : 0;
    o.directGamut = "rec2020";
    o.gainmapGamut = "p3";
    o.gamut = safeF == 0 ? o.gainmapGamut : o.directGamut;
    o.suffix = defaultSuffix(safeF, 0);
    return o;
  }
  static String defaultSuffix(int f, int tr) {
    switch (f) {
      case 0:
        return "_ultrahdr";
      case 1:
        return tr == 1 ? "_hdr-hlg" : "_hdr-pq16";
      case 2:
        return "_hdr-pq16";
      case 3:
        return tr == 2 ? "_gainmap" : tr == 1 ? "_hlg16" : "_pq16";
      case 4:
        return "_scrgb-fp16";
      case EXR: return "_linear";
      case HEIF:
      case 5:
        return tr == 2 ? "_gainmap" : tr == 1 ? "_direct-hlg10" : "_direct-pq10";
      default:
        return "_gainmap";
    }
  }
  void setFrameFromControls(boolean checked, boolean exifChecked, boolean xmpChecked) {
    if (checked && !photoFrame && format != 6) {
      exif = exifChecked;
      xmp = xmpChecked;
    }
    photoFrame = checked && format != 6;
  }
  boolean validSuffix() {
    return !useSuffix || !suffix.matches(".*[\\\\/:*?\"<>|\\p{Cntrl}].*");
  }
  boolean compressionFormat() {
    return format == 1 || format == 2 || format == EXR;
  }
  void setGamut(String next) {
    String normalized = "p3".equals(next) ? "p3" : "rec2020";
    if (format == EXR && java.util.Arrays.asList(EXR_CODES).contains(next)) normalized = next;
    if (format == 0) normalized = "p3";
    gamut = normalized;
    if (gainmap()) {
      if (format != 0) gainmapGamut = normalized;
    } else {
      directGamut = normalized;
    }
  }
  void applyTransfer(int nextTransfer) {
    if (gainmap()) gainmapGamut = effectiveGamut();
    else directGamut = effectiveGamut();
    String oldDefault = automaticSuffix();
    transfer = nextTransfer;
    gamut = gainmap() ? gainmapGamut : directGamut;
    if (suffix.equals(oldDefault)) {
      suffix = automaticSuffix();
    }
  }
  void carryCustomSuffixFrom(Options previous) {
    if (previous != null && !previous.suffix.equals(previous.automaticSuffix())) {
      suffix = previous.suffix;
    }
  }
  boolean gainmap() {
    return format == 0 || ((format == 3 || format == 5 || format == HEIF) && transfer == 2);
  }
  private String effectiveGamut() {
    if (format == EXR && java.util.Arrays.asList(EXR_CODES).contains(gamut)) return gamut;
    if (format == 0 || "p3".equals(gamut)) return "p3";
    if ("rec2020".equals(gamut)) return "rec2020";
    return gainmap() ? "p3" : "rec2020";
  }
  JSONObject json() throws JSONException {
    JSONObject j = new JSONObject();
    j.put("mode", MODES[format]);
    if (hasEncoding()) {
      j.put("bit_depth", depth());
      j.put("gainmap_bit_depth", depth());
      j.put("chroma", CHROMA[chromaIndex()].replace(":", ""));
    }
    j.put("lossless", compressionFormat() || ((format == 3 || format == 4) && lossless));
    j.put("image_quality", quality / 100.0);
    j.put("base_quality", quality);
    j.put("gainmap_quality", quality);
    j.put("png_compression_level",
        format == 1 ? Math.max(1, Math.min(9, quality)) : 4);
    if (format == 2) {
      j.put("tiff_compression_level", quality);
      j.put("tiff_compressed", compressed);
    } else if (format == EXR) {
      j.put("exr_float", transfer == 1);
      j.put("exr_compressed", compressed);
      j.put("exr_compression_level", quality);
    }
    j.put("gainmap_scale", scale);
    j.put("multi_channel_gainmap", format == 0 ? channels == 1 : gainmap());
    j.put("output_gamut", effectiveGamut());
    boolean supportsHlg = format == 1 || format == 3 || format == 5 || format == HEIF;
    boolean supportsGainmapRep = format == 3 || format == 5 || format == HEIF;
    j.put("output_transfer", (supportsHlg && transfer == 1) ? "hlg" : "pq");
    j.put("output_representation", (supportsGainmapRep && transfer == 2) ? "gainmap" : "direct");
    j.put("gainmap_export_format", new String[] {"original", "png", "tiff", "jpeg"}[extraction]);
    boolean pf = photoFrame && format != 6;
    frame.write(j);
    j.put("photo_frame", pf);
    j.put("luma_mode", format == 6 ? "identity" : lumaMode);
    j.put("luma_target_nits", lumaTargetNits);
    j.put("luma_multiplier", lumaMultiplier);
    j.put("luma_midtone_follow", lumaMidtoneFollow);
    j.put("luma_color_boost", lumaColorBoost);
    j.put("copy_exif", format != 6 && !pf && exif);
    j.put("copy_xmp", format != 6 && !pf && xmp);
    return j;
  }
  JSONObject save() throws JSONException {
    JSONObject j = json();
    j.put("format", format);
    j.put("quality", quality);
    j.put("photoFrame", photoFrame);
    j.put("lumaMode", lumaMode);
    j.put("lumaTargetNits", lumaTargetNits);
    j.put("lumaMultiplier", lumaMultiplier);
    j.put("lumaMidtoneFollow", lumaMidtoneFollow);
    j.put("lumaColorBoost", lumaColorBoost);
    j.put("directDepth", directDepth);
    j.put("mapDepth", mapDepth);
    j.put("directChroma", directChroma);
    j.put("mapChroma", mapChroma);
    j.put("directGamut", directGamut);
    j.put("gainmapGamut", gainmapGamut);
    j.put("transferIndex", transfer);
    j.put("scaleIndex", scale);
    j.put("channelsIndex", channels);
    j.put("extractionIndex", extraction);
    j.put("useSuffix", useSuffix);
    j.put("suffix", suffix);
    j.put("rawExif", exif);
    j.put("rawXmp", xmp);
    return j;
  }
  static Options from(JSONObject j) {
    int rawFormat = j.optInt("format", 0);
    if (!validFormat(rawFormat)) {
      return defaults(0);
    }
    Options o = defaults(rawFormat);
    o.frame.read(j);
    o.photoFrame = j.optBoolean("photoFrame", j.optBoolean("photo_frame", false));
    o.lumaMode = j.optString("lumaMode", j.optString("luma_mode", j.optString("luma_adjust_mode", "identity")));
    o.lumaTargetNits = j.optDouble("lumaTargetNits", j.optDouble("luma_target_nits", 1000.0));
    o.lumaMultiplier = j.optDouble("lumaMultiplier", j.optDouble("luma_multiplier", 1.0));
    o.lumaMidtoneFollow = j.optDouble("lumaMidtoneFollow", j.optDouble("luma_midtone_follow", 0.50));
    o.lumaColorBoost = j.optDouble("lumaColorBoost", j.optDouble("luma_color_boost", 0.0));
    if (o.format == 6) {
      o.photoFrame = false;
      o.lumaMode = "identity";
    }
    o.quality = j.optInt("quality", o.quality);
    o.transfer = j.optInt("transferIndex", 0);
    o.directDepth = j.optInt("directDepth", 10) == 12 ? 12 : 10;
    int bits = j.optInt("mapDepth", 10);
    o.mapDepth = bits == 12 || (bits == 8 && rawFormat == HEIF) ? bits : 10;
    o.directChroma = Math.max(0, Math.min(2, j.optInt("directChroma", o.directChroma)));
    o.mapChroma = Math.max(0, Math.min(2, j.optInt("mapChroma", o.mapChroma)));
    o.scale = j.optInt("scaleIndex", o.scale);
    o.channels = j.optInt("channelsIndex", o.channels);
    o.extraction = j.optInt("extractionIndex", 0);
    if (o.format == 3 || o.format == 4) o.lossless = j.optBoolean("lossless", o.lossless);
    if (o.format == 2 || o.format == EXR) {
      o.compressed = j.optBoolean("tiff_compressed", o.compressed);
      if (o.format == EXR) o.compressed = j.optBoolean("exr_compressed", o.compressed);
    }
    o.exif = j.optBoolean("rawExif", j.optBoolean("copy_exif", true));
    o.xmp = j.optBoolean("rawXmp", j.optBoolean("copy_xmp", true));
    o.gamut = j.optString("output_gamut", o.gamut);
    o.gamut = o.effectiveGamut();
    String fallbackDirect = !o.gainmap() ? o.gamut : "rec2020";
    String fallbackGainmap = o.gainmap() ? o.gamut : "p3";
    o.directGamut = "p3".equals(j.optString("directGamut", fallbackDirect)) ? "p3" : "rec2020";
    o.gainmapGamut = "rec2020".equals(j.optString("gainmapGamut", fallbackGainmap)) ? "rec2020" : "p3";
    o.useSuffix = j.optBoolean("useSuffix", true);
    o.suffix = j.optString("suffix", o.automaticSuffix());
    return o;
  }
  static Options load(SharedPreferences p, int f) {
    if (!validFormat(f)) {
      return defaults(0);
    }
    try {
      return from(new JSONObject(p.getString("options_" + f, defaults(f).save().toString())));
    } catch (Exception e) {
      return defaults(f);
    }
  }
  Options copy() {
    try {
      return from(save());
    } catch (Exception e) {
      throw new IllegalStateException(e);
    }
  }
  String filename(String source) {
    return filename(source, "");
  }
  String filename(String source, String gainMapExtension) {
    int d = source.lastIndexOf('.');
    String base = d > 0 ? source.substring(0, d) : source;
    String ext = new String[] {".jpg", ".png", ".tif", ".jxl", ".jxr", ".avif", ".png", "", "", ".exr", gainmap() ? ".heic" : ".hif"}[format];
    if (format == 6) {
      if (extraction == 1)
        ext = ".png";
      else if (extraction == 2)
        ext = ".tif";
      else if (extraction == 3)
        ext = ".jpg";
      else if (!gainMapExtension.isEmpty())
        ext = gainMapExtension;
      else {
        String x = d < 0 ? "" : source.substring(d).toLowerCase(java.util.Locale.ROOT);
        ext = (x.equals(".jpg") || x.equals(".jpeg") || x.equals(".jpe") || x.equals(".jfif")) ? ".jpg"
            : x.equals(".jxl")                                            ? ".jxl"
            : (x.equals(".tif") || x.equals(".tiff"))                     ? ".tif"
                                                                          : ".png";
      }
    }
    return base + (useSuffix ? suffix : "") + ext;
  }
}
