package org.hdrbridge;

import static org.junit.Assert.assertEquals;
import java.util.Arrays;
import java.util.List;
import org.junit.Test;

public class QueueTest {
  @Test public void exportStartsOnlyItsOwnReadyTasksInQueueOrder() {
    AppModel.Source image = new AppModel.Source(null, "example.png");
    AppModel.Task old = new AppModel.Task(image, Options.defaults(0), null);
    AppModel.Task first = new AppModel.Task(image, Options.defaults(1), null);
    AppModel.Task second = new AppModel.Task(image, Options.defaults(2), null);
    AppModel.Task done = new AppModel.Task(image, Options.defaults(3), null);
    done.status = "Completed";
    List<AppModel.Task> queue = Arrays.asList(old, first, done, second);
    assertEquals(Arrays.asList(first, second),
        AppModel.readyBatch(queue, Arrays.asList(second, done, first, first)));
    assertEquals(Arrays.asList(old, first, second), AppModel.readyBatch(queue, null));
  }
}
