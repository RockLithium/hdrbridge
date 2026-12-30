package org.hdrbridge;

import static org.junit.Assert.*;
import java.util.Calendar;
import java.util.ArrayList;
import java.util.Arrays;
import org.hdrbridge.PickerFiles.Item;
import org.junit.Test;

public class GalleryRowsTest {
  @Test public void importingAnOldPhotoChangesOnlyTheRecentOrder() {
    Item imported = new Item(null,"old.jpg",false,1,3_000,null,null);
    imported.mediaDates(1_234,20);
    Item shot = new Item(null,"shot.jpg",false,1,10_000,null,null);
    shot.mediaDates(9_876,10);
    Item edited = new Item(null,"edited.jpg",false,1,21_000,null,null);
    edited.mediaDates(5_000,6);
    ArrayList<Item> files = new ArrayList<>(Arrays.asList(imported,shot,edited));
    PickerFiles.sort(files,false);
    assertEquals(Arrays.asList(shot,edited,imported),files);
    PickerFiles.sort(files,true);
    assertEquals(Arrays.asList(edited,imported,shot),files);
    assertEquals(20_000,imported.time(true));
    assertEquals(3_000,imported.modified);
  }

  @Test public void undatedFilesUseAvailableDatesAndDirectoriesStayFirst() {
    Item copied = new Item(null,"copy.jpg",false,1,4_000,null,null);
    copied.mediaDates(0,12);
    Item edited = new Item(null,"edited.jpg",false,1,11_000,null,null);
    edited.mediaDates(0,5);
    Item folder = new Item(null,"folder",true,0,0,null,null);
    Item missing = new Item(null,"unknown.jxr",false,0,0,null,null);
    Item document = new Item(null,"file.exr",false,1,6_000,null,null);
    ArrayList<Item> files = new ArrayList<>(Arrays.asList(missing,copied,folder,document,edited));
    PickerFiles.sort(files,false);
    assertEquals(Arrays.asList(folder,document,edited,copied,missing),files);
    PickerFiles.sort(files,true);
    assertEquals(Arrays.asList(folder,copied,edited,document,missing),files);
  }

  @Test public void datesBreakPartialRowsAndKeepFileIndices() {
    Calendar local = Calendar.getInstance();
    local.set(2026, Calendar.JUNE, 12, 0, 0, 0);
    local.set(Calendar.MILLISECOND, 0);
    long midnight = local.getTimeInMillis();
    long[] time = {midnight + 5, midnight, midnight - 1, midnight - 2, midnight - 3, midnight - 4, 0};
    GalleryRows grid = new GalleryRows(time.length, 3, 308, 4, 0, 40, i -> time[i]);
    assertEquals(7, grid.rows.size());
    assertEquals(2, grid.rows.get(1).count());
    assertEquals(2, grid.dayEnd(0));
    assertEquals(6, grid.dayEnd(2));
    assertEquals(7, grid.dayEnd(5));
    assertTrue(grid.rows.get(grid.atPixel(144)).heading());
    assertEquals(3, grid.atFile(2));
    assertEquals(4, grid.atFile(5));
    assertEquals(6, grid.atFile(6));
    assertEquals(4 * 104 + 3 * 40, grid.height);
  }

  @Test public void albumShortcutsScrollWithoutBecomingFiles() {
    GalleryRows grid = new GalleryRows(3,2,310,10,44,0,null,78);
    assertTrue(grid.rows.get(grid.atPixel(77)).shortcuts());
    assertEquals(1, grid.atFile(0));
    assertEquals(78,grid.rows.get(grid.atFile(0)).top());
    assertEquals(2,grid.atFile(2));
  }

  @Test public void pinchCanReverseWithoutLiftingOrUndoingOvershoot() {
    GalleryRows grid = new GalleryRows(100,3,1080,8,0,40,null);
    GalleryRows.Pinch pinch = new GalleryRows.Pinch(grid,0,400,260,3,800);
    assertEquals(3, pinch.columns(3,760));
    assertEquals(4, pinch.columns(3,640));
    assertEquals(4, pinch.columns(4,690)); // jitter around the midpoint
    assertEquals(5, pinch.columns(4,500));
    assertEquals(5, pinch.columns(5,240));
    assertEquals(4, pinch.columns(5,300));
    assertEquals(3, pinch.columns(4,400));
    assertEquals(3, pinch.columns(3,960));
    assertEquals(4, pinch.columns(3,750));
    assertEquals(0, pinch.offset(grid));
  }

  @Test public void collectionPinchAnchorsTheImageAboveTheFilename() {
    GalleryRows start = new GalleryRows(30,3,560,10,24,0,null,0,8f/9f);
    assertEquals(180,start.side);
    assertEquals(160,start.imageHeight);
    assertEquals(194,start.rowHeight);
    int offset = start.rows.get(start.atFile(12)).top();
    GalleryRows.Pinch pinch = new GalleryRows.Pinch(start,offset,20,80,3,500);
    GalleryRows next = new GalleryRows(30,4,560,10,24,0,null,0,8f/9f);
    assertEquals(next.rows.get(next.atFile(12)).top()+Math.round(next.imageHeight/2f),pinch.offset(next)+80);
    assertEquals(offset,pinch.offset(start));
  }

  @Test public void pinchKeepsItsStartingPhotoAcrossDatedRows() {
    for (int factor : new int[]{1,2}) {
      GalleryRows start = new GalleryRows(300,3*factor,1080,8,0,40,i -> i < 17 ? 86400001 : 1);
      int y = start.rows.get(start.atFile(65)).top() + start.side/2 - 90;
      GalleryRows.Pinch pinch = new GalleryRows.Pinch(start,y,10,90,3,600);
      for (int columns : new int[]{4,5,4,3}) {
        GalleryRows next = new GalleryRows(300,columns*factor,1080,8,0,40,i -> i < 17 ? 86400001 : 1);
        int focus = pinch.offset(next) + 90;
        assertEquals(next.atFile(65),next.atPixel(focus));
        if (columns == 3) assertEquals(y,pinch.offset(next));
      }
    }
  }

  @Test public void fastScrollAndZoomResolveTheSameFile() {
    for (int columns : new int[]{2, 3, 4, 5, 6, 8, 10}) {
      GalleryRows grid = new GalleryRows(2177, columns, 1402, 15, columns == 2 ? 165 : 0, 150, null);
      for (int i = 0; i < 2177; ++i) {
        int row = grid.atFile(i);
        GalleryRows.Row data = grid.rows.get(row);
        assertTrue(i >= data.first() && i < data.first() + data.count());
        assertEquals(row, grid.atPixel(data.top()));
        assertEquals(row, grid.atPixel(data.top() + grid.rowHeight - 1));
      }
    }
  }
}
