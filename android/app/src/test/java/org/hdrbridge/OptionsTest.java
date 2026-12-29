package org.hdrbridge;

import static org.junit.Assert.*;

import org.json.JSONObject;
import org.junit.Test;

public class OptionsTest {
  @Test
  public void heifRepresentationControlsExtensionAndSurvivesTaskEditing() throws Exception {
    Options o = Options.defaults(Options.HEIF);
    assertEquals(90, o.quality);
    assertEquals("photo_direct-pq10.hif", o.filename("photo.png"));
    o.setDepth(1);
    o.setChroma(1);
    assertEquals("photo_direct-pq12.hif", o.filename("photo.png"));
    o.applyTransfer(2);
    assertEquals(10, o.depth());
    assertEquals("420", o.json().getString("chroma"));
    o.setDepth(0);
    Options saved = Options.from(o.save());
    assertEquals("heif-pq10", saved.json().getString("mode"));
    assertEquals("gainmap", saved.json().getString("output_representation"));
    assertEquals("photo_gainmap.heic", saved.filename("photo.png"));
    saved.applyTransfer(1);
    assertEquals("photo_direct-hlg12.hif", saved.filename("photo.png"));
    assertEquals("422", saved.json().getString("chroma"));
    saved.suffix = "_custom";
    saved.applyTransfer(2);
    assertEquals(8, saved.json().getInt("bit_depth"));
    assertEquals(8, saved.json().getInt("gainmap_bit_depth"));
    saved.setDepth(2);
    assertEquals("_custom", saved.suffix);
  }

  @Test
  public void defaultsMapToExpectedNativeFormatsAndQualities() throws Exception {
    String[] modes = {"ultrahdr", "png-pq16", "tiff-pq16", "jxl-pq16", "jxr-scrgb-fp16",
        "avif-pq10", "gainmap-extract"};
    int[] qualities = {95, 4, 6, 95, 100, 95, 95};
    for (int i = 0; i < modes.length; i++) {
      Options option = Options.defaults(i);
      JSONObject nativeOptions = option.json();
      assertEquals("mode at index " + i, modes[i], nativeOptions.getString("mode"));
      assertEquals(modes[i], qualities[i] / 100.0, nativeOptions.getDouble("image_quality"), 0.000001);
      assertEquals(i == 0 ? "p3" : "rec2020", nativeOptions.getString("output_gamut"));
      assertEquals("pq", nativeOptions.getString("output_transfer"));
      assertEquals("direct", nativeOptions.getString("output_representation"));
    }
    JSONObject jpeg = Options.defaults(0).json();
    assertEquals(95, jpeg.getInt("base_quality"));
    assertEquals(95, jpeg.getInt("gainmap_quality"));
    assertTrue(jpeg.getBoolean("copy_exif"));
    assertTrue(jpeg.getBoolean("copy_xmp"));
    assertEquals(4, Options.defaults(1).json().getInt("png_compression_level"));
    assertEquals(6, Options.defaults(2).json().getInt("tiff_compression_level"));
  }

  @Test
  public void originalGainMapFilenameUsesInspectedExtension() {
    Options options = Options.defaults(6);
    assertTrue(options.filename("source.heic", ".jpg").endsWith(".jpg"));
    assertTrue(options.filename("source.heic", ".png").endsWith(".png"));
    options.extraction = 1;
    assertTrue(options.filename("source.heic", ".jpg").endsWith(".png"));
  }

  @Test
  public void gainMapSnapshotsPreserveRequestedRepresentation() throws Exception {
    for (int format : new int[] {3, 5}) {
      Options o = Options.defaults(format);
      o.transfer = 2;
      o.gamut = "p3";
      o.scale = 4;
      JSONObject j = o.json();
      assertEquals("gainmap", j.getString("output_representation"));
      assertEquals("p3", j.getString("output_gamut"));
      assertTrue(j.getBoolean("multi_channel_gainmap"));
      assertEquals(4, j.getInt("gainmap_scale"));
      assertEquals("p3", Options.from(o.save().put("output_gamut", "rec709")).gamut);
      assertEquals("rec2020", Options.from(o.save().put("output_gamut", "rec2020")).gamut);
    }
    Options jpeg = Options.defaults(0);
    assertTrue(jpeg.json().getBoolean("multi_channel_gainmap"));
    assertEquals(1, jpeg.json().getInt("gainmap_scale"));
    jpeg.channels = 0;
    jpeg.scale = 2;
    assertFalse(jpeg.json().getBoolean("multi_channel_gainmap"));
    assertEquals("p3", Options.from(jpeg.save().put("output_gamut", "rec709")).gamut);
    assertEquals(2, jpeg.json().getInt("gainmap_scale"));
  }

  @Test
  public void copyIsDetachedAndPreservesOverrides() throws Exception {
    Options original = Options.defaults(5);
    original.transfer = 1;
    original.gamut = "p3";
    original.quality = 73;
    original.lossless = false;
    original.exif = false;
    original.xmp = false;
    original.suffix = "_custom";
    original.useSuffix = false;
    Options copy = original.copy();
    original.quality = 20;
    original.gamut = "rec2020";
    original.suffix = "_changed";
    JSONObject j = copy.json();
    assertEquals("hlg", j.getString("output_transfer"));
    assertEquals("p3", j.getString("output_gamut"));
    assertEquals(0.73, j.getDouble("image_quality"), 0.000001);
    assertFalse(j.getBoolean("copy_exif"));
    assertFalse(j.getBoolean("copy_xmp"));
    assertEquals("photo.avif", copy.filename("photo.heic"));
    copy.useSuffix = true;
    assertEquals("photo_custom.avif", copy.filename("photo.heic"));
    assertEquals("rec2020", Options.from(copy.save().put("output_gamut", "rec709")).gamut);
  }

  @Test
  public void rasterMimeTypesIgnoreCase() {
    assertEquals("image/jpeg", AppModel.mime("a.JFIF"));
    assertEquals("image/webp", AppModel.mime("a.WebP"));
    assertEquals("image/gif", AppModel.mime("a.GIF"));
    assertEquals("image/bmp", AppModel.mime("a.BMP"));
  }

  @Test
  public void outputNamesFollowFormatAndTransfer() throws Exception {
    Options o = Options.defaults(6);
    assertEquals("frame_gainmap.jpg", o.filename("frame.JPEG"));
    assertEquals("frame_gainmap.jpg", o.filename("frame.JFIF"));
    assertEquals("frame_gainmap.jxl", o.filename("frame.jxl"));
    assertEquals("frame_gainmap.png", o.filename("frame.avif"));
    o.extraction = 2;
    assertEquals("tiff", o.json().getString("gainmap_export_format"));
    assertEquals("frame_gainmap.tif", o.filename("frame.heic"));
    o.extraction = 3;
    assertEquals("jpeg", o.json().getString("gainmap_export_format"));
    assertEquals("frame_gainmap.jpg", o.filename("frame.heic"));

    assertTransferSuffixes(1, "_hdr-pq16", "_hdr-hlg");
    assertTransferSuffixes(3, "_pq16", "_hlg16", "_gainmap");
    assertTransferSuffixes(5, "_direct-pq10", "_direct-hlg10", "_gainmap");

    Options hlg = Options.defaults(1);
    hlg.suffix = "_HDR";
    hlg.applyTransfer(1);
    assertEquals("photo_HDR.png", hlg.filename("photo.heic"));

    Options avif = Options.defaults(5);
    avif.carryCustomSuffixFrom(Options.defaults(1));
    assertEquals("_direct-pq10", avif.suffix);
    Options custom = Options.defaults(1);
    custom.suffix = "_HDR";
    avif.carryCustomSuffixFrom(custom);
    assertEquals("photo_HDR.avif", avif.filename("photo.png"));
  }

  private static void assertTransferSuffixes(int format, String... suffixes) {
    Options option = Options.defaults(format);
    for (int transfer = 1; transfer < suffixes.length; transfer++) {
      option.applyTransfer(transfer);
      assertEquals(Options.LABELS[format], suffixes[transfer], option.suffix);
    }
    option.applyTransfer(0);
    assertEquals(Options.LABELS[format], suffixes[0], option.suffix);
  }

  @Test public void photoFrameAndLuminanceOptionsRoundTrip() throws Exception {
    Options o = Options.defaults(0);
    o.photoFrame = true;
    o.exif = true;
    o.xmp = true;
    o.lumaMode = "nits";
    o.lumaTargetNits = 1200.0;
    o.lumaMultiplier = 2.0;
    o.lumaMidtoneFollow = 0.25;
    o.lumaColorBoost = 0.15;
    Options copy = o.copy();
    JSONObject j = copy.json();
    assertTrue(j.getBoolean("photo_frame"));
    assertFalse(j.getBoolean("copy_exif"));
    assertFalse(j.getBoolean("copy_xmp"));
    assertEquals("nits", j.getString("luma_mode"));
    assertEquals(1200.0, j.getDouble("luma_target_nits"), 1e-6);
    assertEquals(0.25, j.getDouble("luma_midtone_follow"), 1e-6);
    assertEquals(0.15, j.getDouble("luma_color_boost"), 1e-6);

    copy.photoFrame = false;
    JSONObject restored = copy.json();
    assertFalse(restored.getBoolean("photo_frame"));
    assertTrue(restored.getBoolean("copy_exif"));
    assertTrue(restored.getBoolean("copy_xmp"));

    Options ext = Options.defaults(6);
    ext.photoFrame = true;
    assertFalse(ext.json().getBoolean("photo_frame"));

    Options avif = Options.defaults(5);
    avif.setGamut("p3");
    avif.applyTransfer(2);
    assertEquals("p3", avif.gamut);
    avif.setGamut("rec2020");
    avif.applyTransfer(0);
    assertEquals("p3", avif.gamut);
    avif.applyTransfer(2);
    assertEquals("rec2020", avif.gamut);
  }

  @Test public void frameRoundTripRestoresEachMetadataPreference() throws Exception {
    for (int f = 0; f < 6; ++f) {
      for (int mask = 0; mask < 4; ++mask) {
        Options o = Options.defaults(f);
        boolean exif = (mask & 1) != 0, xmp = (mask & 2) != 0;
        o.setFrameFromControls(true, exif, xmp);
        Options task = o.copy();
        assertFalse(task.json().getBoolean("copy_exif"));
        assertFalse(task.json().getBoolean("copy_xmp"));
        task.setFrameFromControls(false, false, false);
        assertEquals(exif, task.json().getBoolean("copy_exif"));
        assertEquals(xmp, task.json().getBoolean("copy_xmp"));
      }
    }
  }

  @Test public void taskEditsKeepCustomNameAndChangeOnlyExtension() {
    AppModel.Task task = new AppModel.Task(new AppModel.Source(null, "camera.heic"), Options.defaults(1), null);
    task.customStem = "My.edit";
    task.updateOptions(Options.defaults(5));
    assertEquals("My.edit.avif", task.filename);
  }

  @Test public void extractionAndLossyOptionsIgnoreStaleFlags() throws Exception {
    Options ext = Options.defaults(6);
    ext.lumaMode = "nits";
    ext.photoFrame = true;
    assertEquals("identity", ext.copy().lumaMode);
    assertFalse(ext.copy().photoFrame);
    assertFalse(ext.json().getBoolean("copy_exif"));
    for (int f : new int[] {0, 5}) {
      Options o = Options.defaults(f);
      o.lossless = true;
      assertFalse(o.copy().lossless);
      o.suffix = "/invalid";
      assertFalse(o.validSuffix());
      o.useSuffix = false;
      assertTrue(o.validSuffix());
    }
  }

  @Test public void exrSettingsSurviveTaskEditing() throws Exception {
    Options o = Options.defaults(Options.EXR);
    o.setGamut("acescg");
    o.transfer = 1;
    o.compressed = false;
    Options saved = o.copy();
    assertEquals(Options.EXR, Options.formatId(Options.formatRow(saved.format)));
    assertEquals("acescg", saved.json().getString("output_gamut"));
    assertTrue(saved.json().getBoolean("exr_float"));
    assertFalse(saved.json().getBoolean("exr_compressed"));
    JSONObject settings = saved.save();
    assertFalse(settings.has("tiff_compressed"));
    assertFalse(Options.from(settings.put("tiff_compressed", true)).compressed);
    settings.remove("exr_compressed");
    assertFalse(Options.from(settings.put("tiff_compressed", false)).compressed);
    assertEquals("test_linear.exr", saved.filename("test.png"));
  }

  @Test public void legacyPhotoFrameFormatMigratesToUltraHdrDefaults() throws Exception {
    JSONObject legacy = new JSONObject()
        .put("format", 7)
        .put("mode", "photo-frame")
        .put("suffix", "_frame")
        .put("quality", 82)
        .put("frame_format", "png")
        .put("photoFrame", true);
    Options migrated = Options.from(legacy);
    assertEquals(0, migrated.format);
    assertEquals("ultrahdr", migrated.json().getString("mode"));
    assertFalse(migrated.photoFrame);
    assertEquals("_ultrahdr", migrated.suffix);
    assertEquals(95, migrated.quality);
    assertEquals(0, migrated.save().getInt("format"));
  }

}
