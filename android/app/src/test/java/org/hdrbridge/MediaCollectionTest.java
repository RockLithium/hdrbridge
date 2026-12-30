package org.hdrbridge;

import java.util.*;
import org.junit.Test;
import static org.junit.Assert.*;
import org.hdrbridge.MediaCollection.Ref;
import org.hdrbridge.PickerFiles.Item;

public class MediaCollectionTest {
  private final Ref first = new Ref("media:12","content://photos/12",123,456);
  private final Ref second = new Ref("doc:1","content://test/a?b=1",0,0);

  @Test public void aliasesDoNotDuplicateOrReorderReferences() {
    MediaCollection c = new MediaCollection("[]");
    c.add(first);
    c.add(second);
    c.add(new Ref(first.key(),"content://other/12",0,0));
    assertEquals(Arrays.asList(first,second),new MediaCollection(c.encode()).snapshot());
  }

  @Test public void movesKeepPositionAndDeletionDropsOnlyMatchingReference() {
    MediaCollection c = new MediaCollection("[]");
    c.add(first);
    c.add(second);
    Map<String,Ref> changes = new HashMap<>();
    changes.put(first.key(),new Ref("doc:3","content://test/b",0,0));
    changes.put(second.key(),null);
    c.changed(changes);
    assertEquals(Collections.singletonList(new Ref("doc:3","content://test/b",123,456)),c.snapshot());
  }

  @Test public void removingAndClearingPersist() {
    MediaCollection c = new MediaCollection("[]");
    c.add(first);
    c.add(second);
    c.remove(Collections.singleton(first.uri()));
    assertEquals(Collections.singletonList(second),new MediaCollection(c.encode()).snapshot());
    c.clear();
    assertEquals(0,new MediaCollection(c.encode()).size());
  }

  @Test public void sortingUsesIndependentDisplayOrder() {
    Item a = new Item(null,"B",false,0,10,null,null);
    Item b = new Item(null,"a",false,0,20,null,null);
    a.taken=50;
    List<Item> items = Arrays.asList(a,b);
    MediaCollection.sort(items,0);
    assertSame(a,items.get(0));
    MediaCollection.sort(items,1);
    assertSame(b,items.get(0));
    MediaCollection.sort(items,2);
    assertSame(a,items.get(0));
    MediaCollection.sort(items,3);
    assertSame(b,items.get(0));
  }
}
