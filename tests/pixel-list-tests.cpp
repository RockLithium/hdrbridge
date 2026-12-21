#include "pixel_list.h"

#include "win32-test.h"
#include <tuple>

using namespace win32_test;

using hdrbridge::desktop::PixelList;
using Event = PixelList::Event;

static std::vector<RECT> painted;
static LRESULT CALLBACK test_parent(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_DRAWITEM) {
    const auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
    painted.push_back(item->rcItem);
    FillRect(item->hDC, &item->rcItem, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    return TRUE;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

int main() {
  WNDCLASSW wc{};
  wc.lpfnWndProc = test_parent;
  wc.lpszClassName = L"PixelListTestHost";
  wc.hInstance = GetModuleHandleW(nullptr);
  CHECK(RegisterClassW(&wc));
  HWND parent = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 600, 600,
                              nullptr, nullptr, wc.hInstance, nullptr);
  CHECK(parent);
  PixelList tasks, files;
  HWND t = tasks.create(parent, 1, false);
  HWND f = files.create(parent, 2, true);
  CHECK(t && f);
  std::vector<std::tuple<Event, int, int>> events;
  tasks.on_event = files.on_event = [&](Event e, int a, int b) { events.emplace_back(e, a, b); };
  const auto drag = [](HWND window, int x, int from, int to) {
    mouse(window, WM_LBUTTONDOWN, x, from);
    mouse(window, WM_MOUSEMOVE, x, to);
    mouse(window, WM_LBUTTONUP, x, to);
  };
  MoveWindow(t, 0, 0, 500, 236, FALSE);
  tasks.set_height(52);
  tasks.set_count(9);
  const int dpi = GetDpiForWindow(t);
  const int right = 499 - MulDiv(12, dpi, 96);
  const int edit = right - MulDiv(54, dpi, 96);
  const int remove = right - MulDiv(18, dpi, 96);
  click(t, 30, 220);
  CHECK(tasks.caret() == 4 && tasks.scroll() == 0 && events.empty());
  click(t, right - MulDiv(80, dpi, 96), 220);
  CHECK(events.empty());
  click(t, edit, 220);
  click(t, remove, 220);
  CHECK(events.size() == 2);
  CHECK(events[0] == std::make_tuple(Event::edit, 4, 0));
  CHECK(events[1] == std::make_tuple(Event::remove, 4, 0));
  CHECK(tasks.scroll() == 0);
  events.clear();
  mouse(t, WM_LBUTTONDOWN, edit, 220);
  mouse(t, WM_LBUTTONUP, remove, 220);
  mouse(t, WM_LBUTTONDOWN, remove, 220);
  mouse(t, WM_LBUTTONUP, remove, 160);
  mouse(t, WM_LBUTTONDOWN, remove, 220);
  SendMessageW(t, WM_CANCELMODE, 0, 0);
  mouse(t, WM_LBUTTONUP, remove, 220);
  CHECK(events.empty());
  drag(t, 30, 220, 80);
  CHECK(events.size() == 1 && events.front() == std::make_tuple(Event::reorder, 4, 1));
  SendMessageW(t, WM_KEYDOWN, VK_UP, 0);
  SendMessageW(t, WM_KEYDOWN, VK_DOWN, 0);
  CHECK(tasks.caret() == 4 && tasks.scroll() == 26);
  SendMessageW(t, WM_KEYDOWN, VK_END, 0);
  CHECK(tasks.scroll() == 9 * 52 - 234 && tasks.hit({30,234}) == 8);
  SendMessageW(t, WM_KEYDOWN, VK_HOME, 0);
  CHECK(tasks.scroll() == 0);
  drag(t, 495, 10, 300);
  CHECK(tasks.scroll() == 9 * 52 - 234);

  Surface surface(500, 320);
  tasks.set_count(5);
  surface.paint(t);
  CHECK(painted.size() == 5 && painted.back().right == right && painted.back().bottom == 235);
  painted.clear();
  MoveWindow(t, 0, 0, 500, 320, FALSE);
  surface.paint(t);
  CHECK(tasks.scroll() == 0 && painted.size() == 5);
  for (const RECT& row : painted) CHECK(row.right == 499);
  CHECK(GetPixel(surface.dc, right + 2, 30) == RGB(255,255,255));
  events.clear();
  click(t, 475, 300);
  CHECK(events.empty() && tasks.hit({475,300}) == -1);

  MoveWindow(f, 0, 0, 500, 137, FALSE);
  files.set_height(30);
  files.set_count(12);
  click(f, 50, 130);
  CHECK(files.caret() == 4 && files.scroll() == 0);
  click(f, 50, 65, MK_CONTROL);
  CHECK(files.selection() == std::vector<int>({2,4}));
  click(f, 50, 130, MK_SHIFT);
  CHECK(files.selection() == std::vector<int>({2,3,4}));
  click(f, 50, 65, MK_CONTROL);
  CHECK(files.selection() == std::vector<int>({3,4}));
  events.clear();
  mouse(f, WM_LBUTTONDOWN, 50, 35);
  mouse(f, WM_MOUSEMOVE, 50, 100);
  mouse(f, WM_MOUSEMOVE, 50, 160);
  CHECK(events.empty());
  mouse(f, WM_LBUTTONUP, 50, 160);
  CHECK(files.selection() == std::vector<int>({1,2,3}) && files.caret() == 3);
  CHECK(events.size() == 1 && events.front() == std::make_tuple(Event::select, 3, 0));
  BYTE original[256]{}, keys[256]{};
  CHECK(GetKeyboardState(original));
  keys[VK_CONTROL] = 0x80;
  CHECK(SetKeyboardState(keys));
  SendMessageW(f, WM_KEYDOWN, 'A', 0);
  CHECK(SetKeyboardState(original));
  CHECK(files.selection().size() == 12 && files.scroll() == 0);
  CHECK(std::get<0>(events.back()) == Event::select_all);
  UINT lines = 3;
  SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
  SendMessageW(f, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA / 2), 0);
  for (int i = 0; i < 30; ++i) SendMessageW(f, WM_TIMER, 1, 0);
  const int step = lines >= 5 ? 135 : static_cast<int>(lines) * 30;
  CHECK(files.scroll() == MulDiv(step, 1, 2));
  CHECK(files.selection().size() == 12);
  files.detach();
  tasks.detach();
  DestroyWindow(parent);
  return 0;
}
