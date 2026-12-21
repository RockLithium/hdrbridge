#pragma once

#include <windows.h>
#include <iostream>

#define CHECK(expr) do { if (!(expr)) { std::cerr << "Failed line " << __LINE__ << ": " #expr "\n"; return 1; } } while (false)

namespace win32_test {

struct Surface {
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP bitmap;
  HGDIOBJ previous;

  Surface(int w, int h) : bitmap(CreateBitmap(w, h, 1, 32, nullptr)), previous(SelectObject(dc, bitmap)) {}
  Surface(const Surface&) = delete;
  Surface& operator=(const Surface&) = delete;
  ~Surface() {
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
  }

  void paint(HWND window) const {
    SendMessageW(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
  }
};

inline void mouse(HWND window, UINT message, int x, int y, int keys = 0) {
  if (message != WM_LBUTTONUP) keys |= MK_LBUTTON;
  SendMessageW(window, message, keys, MAKELPARAM(x, y));
}

inline void click(HWND window, int x, int y, int keys = 0) {
  mouse(window, WM_LBUTTONDOWN, x, y, keys);
  mouse(window, WM_LBUTTONUP, x, y, keys);
}

}  // namespace win32_test
