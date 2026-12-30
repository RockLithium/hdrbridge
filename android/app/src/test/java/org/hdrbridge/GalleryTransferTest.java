package org.hdrbridge;

import static org.junit.Assert.*;
import org.junit.Test;

public class GalleryTransferTest {
  @Test public void onlySameVolumeMovesCanSkipOriginalAccess() {
    String primary = "external_primary";
    assertFalse(GalleryTransfer.needsMediaStream(true, primary, primary));
    assertTrue(GalleryTransfer.needsMediaStream(false, primary, primary));
    assertTrue(GalleryTransfer.needsMediaStream(true, "sd-card", primary));
    assertTrue(GalleryTransfer.needsMediaStream(true, null, primary));
    assertTrue(GalleryTransfer.needsMediaStream(false, null, primary));
    assertTrue(GalleryTransfer.needsMediaStream(true, primary, null));
  }

  @Test public void extensionlessSourcesStillRequireAPublishedName() {
    assertTrue(GalleryTransfer.keepsExtension("image", ""));
    assertTrue(GalleryTransfer.keepsExtension("image (2)", ""));
    assertTrue(GalleryTransfer.keepsExtension("image.jpg", ""));
    assertFalse(GalleryTransfer.keepsExtension("", ""));
  }

  @Test public void renumberingIsSafeButAnAppendedExtensionIsNot() {
    assertTrue(GalleryTransfer.keepsExtension("IMG (2).HIF", "hif"));
    assertTrue(GalleryTransfer.keepsExtension("photo.test.jxr", "jxr"));
    assertFalse(GalleryTransfer.keepsExtension("IMG.hif.heic", "hif"));
    assertFalse(GalleryTransfer.keepsExtension("IMG.jfif.jpg", "jfif"));
    assertFalse(GalleryTransfer.keepsExtension("IMG.hsp.bin", "hsp"));
    assertFalse(GalleryTransfer.keepsExtension("", "exr"));
    assertFalse(GalleryTransfer.keepsExtension("exr", "exr"));
  }
}
