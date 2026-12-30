package org.hdrbridge;

import static org.junit.Assert.*;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

public class SourceSnapshotTest {
  @Rule public TemporaryFolder temp = new TemporaryFolder();

  final AppModel.Source source = new AppModel.Source(null, "image.png");
  final AppModel.Revision initial = new AppModel.Revision(3, 100);
  final AppModel.OpenSource first = () -> new ByteArrayInputStream(new byte[] {1, 2, 3});
  final AppModel.OpenSource changed = () -> new ByteArrayInputStream(new byte[] {1, 2, 4});
  final AppModel.OpenSource offline = () -> { throw new IOException("offline"); };

  @Test public void unchangedOrUnavailableMetadataReusesCache() throws Exception {
    File cache = temp.newFolder();
    try (AppModel.Snapshot a = source.snapshot(cache, initial, first);
         AppModel.Snapshot b = source.snapshot(cache, initial, offline);
         AppModel.Snapshot c = source.snapshot(cache, AppModel.Revision.UNKNOWN, offline)) {
      assertSame(a, b);
      assertSame(a, c);
    }
  }

  @Test public void sameSizeReplacementKeepsActiveReadersAlive() throws Exception {
    File cache = temp.newFolder();
    File old;
    try (AppModel.Snapshot a = source.snapshot(cache, initial, first);
         AppModel.Snapshot b = source.snapshot(cache, new AppModel.Revision(3, 101), changed)) {
      old = a.file;
      assertArrayEquals(new byte[] {1, 2, 3}, Files.readAllBytes(old.toPath()));
      assertArrayEquals(new byte[] {1, 2, 4}, Files.readAllBytes(b.file.toPath()));
    }
    assertFalse(old.exists());
    assertEquals(1, cache.list().length);
  }

  @Test public void sameSecondMediaReplacementInvalidatesInterpretation() throws Exception {
    File cache = temp.newFolder();
    try (AppModel.Snapshot a = source.snapshot(cache, new AppModel.Revision(3, 100, 7), first)) {
      assertTrue(source.applyColor(0, 0x101));
      try (AppModel.Snapshot b = source.snapshot(cache, new AppModel.Revision(3, 100, 8), changed)) {
        assertNotSame(a, b);
        assertEquals(0, source.color);
        assertFalse(source.applyColor(0, 0x101));
      }
    }
  }

  @Test public void missingCacheAcceptsNewContentsWithoutMetadata() throws Exception {
    File cache = temp.newFolder();
    try (AppModel.Snapshot a = source.snapshot(cache, initial, first)) {
      assertTrue(a.file.delete());
    }
    try (AppModel.Snapshot b = source.snapshot(cache, AppModel.Revision.UNKNOWN, changed)) {
      assertArrayEquals(new byte[] {1, 2, 4}, Files.readAllBytes(b.file.toPath()));
    }
  }

  @Test public void interpretationFollowsRevisionAcrossEviction() throws Exception {
    File cache = temp.newFolder();
    try (AppModel.Snapshot a = source.snapshot(cache, initial, first)) {
      assertTrue(source.applyColor(0, 0x101));
    }
    source.releaseCache();
    try (AppModel.Snapshot b = source.snapshot(cache, AppModel.Revision.UNKNOWN, first)) {
      assertEquals(0x101, source.color);
    }
    try (AppModel.Snapshot c = source.snapshot(cache, new AppModel.Revision(3, 101), changed)) {
      assertEquals(0, source.color);
      assertFalse(source.applyColor(0, 0x101));
    }
  }

  @Test public void releaseDuringReadKeepsOnlyActiveSnapshot() throws Exception {
    File cache = temp.newFolder();
    File old;
    try (AppModel.Snapshot a = source.snapshot(cache, initial, first)) {
      old = a.file;
      Thread cleanup = new Thread(source::releaseCache);
      cleanup.start();
      cleanup.join();
      try (AppModel.Snapshot b = source.snapshot(cache, initial, changed)) {
        assertNotSame(a, b);
        assertTrue(old.isFile());
        assertArrayEquals(new byte[] {1, 2, 4}, Files.readAllBytes(b.file.toPath()));
      }
    }
    assertFalse(old.exists());
    source.releaseCache();
    assertEquals(0, cache.list().length);
  }

  @Test public void failedRefreshDoesNotDestroyPreviousCopy() throws Exception {
    File cache = temp.newFolder();
    AppModel.Revision larger = new AppModel.Revision(4, 100);
    try (AppModel.Snapshot a = source.snapshot(cache, initial, first)) {
      assertThrows(IOException.class, () -> source.snapshot(cache, larger, offline));
      assertTrue(a.file.isFile());
      assertEquals(1, cache.list().length);
    }
  }
}
