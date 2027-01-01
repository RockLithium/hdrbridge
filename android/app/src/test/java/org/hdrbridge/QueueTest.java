package org.hdrbridge;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import java.util.Arrays;
import java.util.List;
import org.junit.Test;

public class QueueTest {
  @Test public void colorEditsBlockSubmissionUntilTheLatestDecodeOrRollback() {
    HdrPreviewActivity.DecodeRequests requests = new HdrPreviewActivity.DecodeRequests();
    assertFalse(requests.ready());
    int initial = requests.invalidate();
    requests.confirm(initial);
    assertTrue(requests.ready());
    int first = requests.invalidate();
    assertFalse(requests.ready());
    int second = requests.invalidate();
    requests.confirm(first);
    assertFalse(requests.ready());
    requests.confirm(second);
    assertTrue(requests.ready());
    requests.confirm(first);
    assertTrue(requests.ready());
    requests.invalidate();
    requests.confirm(second);
    assertFalse(requests.ready());
  }

  @Test public void interpretationBelongsToTheQueuedTaskAndSourceRevision() {
    AppModel.Source image = new AppModel.Source(null, "example.png");
    image.applyColor(0, 0x101);
    AppModel.Task first = new AppModel.Task(image, Options.defaults(0), null);
    image.applyColor(0, 0x202);
    AppModel.Task second = new AppModel.Task(image, Options.defaults(1), null);
    first.updateOptions(Options.defaults(2));
    assertEquals(0x101, first.interpretation.forSource(image));
    assertEquals(0x202, second.interpretation.forSource(image));
    first.interpretation = new AppModel.Interpretation(0, 0x303);
    assertEquals(0x202, image.color);
    assertEquals(0x202, second.interpretation.forSource(image));
    image.version++;
    assertEquals(0, first.interpretation.forSource(image));
    assertEquals(0, second.interpretation.forSource(image));
  }

  @Test public void exportStartsOnlyItsOwnReadyTasksInQueueOrder() {
    AppModel.Source image = new AppModel.Source(null, "example.png");
    AppModel.Task old = new AppModel.Task(image, Options.defaults(0), null);
    AppModel.Task first = new AppModel.Task(image, Options.defaults(1), null);
    AppModel.Task second = new AppModel.Task(image, Options.defaults(2), null);
    AppModel.Task done = new AppModel.Task(image, Options.defaults(3), null);
    done.status = "Completed";
    AppModel.Task cancelled = new AppModel.Task(image, Options.defaults(1), null);
    cancelled.status = "Cancelled";
    List<AppModel.Task> queue = Arrays.asList(old, first, done, second, cancelled);
    assertEquals(Arrays.asList(first, second),
        AppModel.readyBatch(queue, Arrays.asList(second, done, first, first)));
    assertEquals(Arrays.asList(old, first, second), AppModel.readyBatch(queue, null));
  }
}
