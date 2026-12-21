#pragma once

#include <Windows.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace hdrbridge::desktop {

class PixelList {
 public:
  enum class Event { select, open, edit, remove, reorder, select_all };
  std::function<void(Event, int, int)> on_event;

  HWND create(HWND parent, int id, bool multi) {
    multi_ = multi;
    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"HDRBridgePixelList";
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    return CreateWindowExW(0, wc.lpszClassName, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), wc.hInstance, this);
  }

  void detach() {
    if (hwnd_) {
      cancel();
      stop();
      SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
      hwnd_ = nullptr;
    }
  }

  void theme(COLORREF bg, COLORREF surface, COLORREF border, COLORREF muted, COLORREF accent) {
    bg_ = bg; surface_ = surface; border_ = border; muted_ = muted; accent_ = accent;
    invalidate();
  }
  int action_width() const { return action_width_; }
  void set_height(int height) {
    row_ = std::max(1, height);
    resize();
  }
  void set_count(size_t count) {
    cancel();
    selected_.resize(count);
    caret_ = std::min(caret_, size() - 1);
    anchor_ = std::min(anchor_, size() - 1);
    if (!multi_) select(caret_);
    resize();
  }
  int caret() const { return caret_; }
  int scroll() const { return offset_; }
  bool selected(int i) const { return valid(i) && selected_[i]; }
  std::vector<int> selection() const {
    std::vector<int> result;
    for (int i = 0; i < size(); ++i) if (selected_[i]) result.push_back(i);
    return result;
  }
  void select(int i, bool reveal = false, bool keep = false) {
    if (!keep) std::fill(selected_.begin(), selected_.end(), false);
    caret_ = anchor_ = valid(i) ? i : -1;
    if (valid(i)) selected_[i] = true;
    if (reveal) ensure_visible();
    invalidate();
  }
  void refresh(int i) const {
    if (!valid(i) || !hwnd_) return;
    RECT r = rect(i);
    InvalidateRect(hwnd_, &r, FALSE);
  }
  int hit(POINT p) const {
    if (p.x < 1 || p.x >= right() || p.y < 1 || p.y > height_) return -1;
    const int i = (offset_ + p.y - 1) / row_;
    return valid(i) ? i : -1;
  }

 private:
  HWND hwnd_{};
  bool multi_ = false, keyboard_ = false;
  std::vector<bool> selected_;
  int caret_ = -1, anchor_ = -1, hot_ = -1;
  int row_ = 30, width_ = 0, height_ = 0, gutter_ = 12, action_width_ = 36;
  int offset_ = 0, target_ = 0, grip_ = -1;
  int down_ = -1, action_ = 0;
  POINT start_{};
  bool dragging_ = false, animating_ = false;
  COLORREF bg_{}, surface_{}, border_{}, muted_{}, accent_{};
  static constexpr UINT_PTR wheel_timer = 1, drag_timer = 2;
  int size() const { return static_cast<int>(selected_.size()); }
  bool valid(int i) const { return i >= 0 && i < size(); }
  int limit() const { return std::max(0, size() * row_ - height_); }
  int right() const { return width_ - 1 - (limit() ? gutter_ : 0); }
  RECT rect(int i) const {
    const int y = 1 + i * row_ - offset_;
    return {1, y, right(), y + row_};
  }
  int action(POINT p) const {
    if (multi_ || hit(p) < 0 || p.x < right() - 2 * action_width_) return 0;
    return p.x < right() - action_width_ ? 1 : 2;
  }
  void invalidate() const { if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE); }
  void stop() {
    if (animating_) KillTimer(hwnd_, wheel_timer);
    animating_ = false;
    target_ = offset_;
  }
  void cancel() {
    KillTimer(hwnd_, drag_timer);
    grip_ = down_ = -1;
    dragging_ = false;
    if (GetCapture() == hwnd_) ReleaseCapture();
  }
  void resize() {
    RECT r{};
    GetClientRect(hwnd_, &r);
    width_ = r.right;
    height_ = std::max(0L, r.bottom - 2);
    gutter_ = MulDiv(12, GetDpiForWindow(hwnd_), 96);
    action_width_ = MulDiv(36, GetDpiForWindow(hwnd_), 96);
    offset_ = std::clamp(offset_, 0, limit());
    stop();
    hot_ = -1;
    invalidate();
  }
  void move(int pixels) {
    offset_ = std::clamp(pixels, 0, limit());
    stop();
    hot_ = -1;
    invalidate();
  }
  void ensure_visible() {
    if (!valid(caret_)) return;
    const int y = caret_ * row_;
    if (y < offset_) move(y);
    else if (y + row_ > offset_ + height_) move(y + row_ - height_);
  }
  int track() const { return std::max(0, height_ - 6); }
  int thumb() const {
    return std::min(track(), std::max(gutter_ * 2, MulDiv(track(), height_, std::max(1, row_ * size()))));
  }
  int thumb_y() const { return 4 + MulDiv(track() - thumb(), offset_, std::max(1, limit())); }

  void paint(HDC dest, RECT dirty) {
    if (width_ < 3 || height_ < 1) return;
    HDC dc = CreateCompatibleDC(dest);
    HBITMAP bitmap = CreateCompatibleBitmap(dest, width_, height_ + 2);
    if (!dc || !bitmap) {
      if (dc) DeleteDC(dc);
      if (bitmap) DeleteObject(bitmap);
      return;
    }
    auto old = SelectObject(dc, bitmap);
    auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    RECT area{0, 0, width_, height_ + 2};
    SetDCBrushColor(dc, bg_);
    FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetDCBrushColor(dc, surface_);
    SetDCPenColor(dc, GetFocus() == hwnd_ && keyboard_ ? accent_ : border_);
    RoundRect(dc, 0, 0, width_, height_ + 2, 12, 12);
    const int saved = SaveDC(dc);
    HRGN clip = CreateRoundRectRgn(1, 1, width_, height_ + 2, 10, 10);
    SelectClipRgn(dc, clip);
    DeleteObject(clip);
    const UINT id = GetDlgCtrlID(hwnd_);
    for (int i = offset_ / row_; i < size(); ++i) {
      RECT r = rect(i);
      if (r.top > height_ || r.top >= dirty.bottom) break;
      if (r.bottom <= dirty.top) continue;
      UINT flags = selected_[i] ? ODS_SELECTED : 0;
      if (i == hot_) flags |= ODS_HOTLIGHT;
      if (keyboard_ && i == caret_ && GetFocus() == hwnd_) flags |= ODS_FOCUS;
      DRAWITEMSTRUCT item{ODT_LISTBOX, id, static_cast<UINT>(i), ODA_DRAWENTIRE,
                          flags, hwnd_, dc, r, 0};
      const int state = SaveDC(dc);
      IntersectClipRect(dc, r.left, r.top, r.right, r.bottom);
      SendMessageW(GetParent(hwnd_), WM_DRAWITEM, id, reinterpret_cast<LPARAM>(&item));
      RestoreDC(dc, state);
    }
    RestoreDC(dc, saved);
    if (limit()) {
      const int x = right() + gutter_ / 2, y = thumb_y();
      const int radius = std::max(2, gutter_ / 5);
      const COLORREF color = grip_ >= 0 ? accent_ : muted_;
      SetDCPenColor(dc, color);
      SetDCBrushColor(dc, color);
      RoundRect(dc, x - radius, y, x + radius, y + thumb(), radius * 2, radius * 2);
    }
    BitBlt(dest, dirty.left, dirty.top, dirty.right - dirty.left, dirty.bottom - dirty.top,
           dc, dirty.left, dirty.top, SRCCOPY);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
  }

  void choose(int i, bool ctrl, bool shift) {
    if (!valid(i)) return;
    if (multi_ && shift && valid(anchor_)) {
      if (!ctrl) std::fill(selected_.begin(), selected_.end(), false);
      for (int n = std::min(anchor_, i); n <= std::max(anchor_, i); ++n) selected_[n] = true;
      caret_ = i;
    } else if (multi_ && ctrl) {
      caret_ = anchor_ = i;
      selected_[i] = !selected_[i];
    } else select(i);
    invalidate();
  }

  void key(int key) {
    if (down_ >= 0 || grip_ >= 0) return;
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    keyboard_ = true;
    stop();
    invalidate();
    if (!size()) return;
    if (key == VK_DELETE) {
      if (valid(caret_)) on_event(Event::remove, caret_, 0);
      return;
    }
    if (key == VK_RETURN && valid(caret_)) {
      on_event(Event::open, caret_, 0);
      return;
    }
    if (multi_ && ctrl && key == 'A') {
      std::fill(selected_.begin(), selected_.end(), true);
      if (!valid(caret_)) caret_ = anchor_ = 0;
      on_event(Event::select_all, caret_, 0);
      return;
    }
    int i = caret_;
    const int page = std::max(1, height_ / row_);
    switch (key) {
      case VK_HOME: i = 0; break;
      case VK_END: i = size() - 1; break;
      case VK_UP: --i; break;
      case VK_DOWN: ++i; break;
      case VK_PRIOR: i -= page; break;
      case VK_NEXT: i += page; break;
      case VK_SPACE: break;
      default: return;
    }
    i = std::clamp(i, 0, size() - 1);
    if (multi_ && ctrl && !shift && key != VK_SPACE) caret_ = i;
    else choose(i, ctrl, shift);
    ensure_visible();
    if (multi_ && !(ctrl && !shift && key != VK_SPACE)) on_event(Event::select, i, 0);
  }

  void press(POINT p, WPARAM keys, bool twice) {
    stop();
    cancel();
    keyboard_ = false;
    SetFocus(hwnd_);
    if (limit() && p.x >= right()) {
      if (p.y < thumb_y()) move(offset_ - height_);
      else if (p.y >= thumb_y() + thumb()) move(offset_ + height_);
      else {
        grip_ = p.y - thumb_y();
        SetCapture(hwnd_);
        invalidate();
      }
      return;
    }
    const int i = hit(p);
    if (i < 0) return;
    if (twice) {
      if (!action(p) && caret_ == i) on_event(Event::open, i, 0);
      return;
    }
    start_ = p;
    down_ = i;
    action_ = action(p);
    choose(i, keys & MK_CONTROL, keys & MK_SHIFT);
    SetCapture(hwnd_);
  }

  bool past_threshold(POINT p) const {
    return std::abs(p.x - start_.x) >= GetSystemMetrics(SM_CXDRAG) ||
           std::abs(p.y - start_.y) >= GetSystemMetrics(SM_CYDRAG);
  }

  void motion(POINT p) {
    if (grip_ >= 0) {
      move(MulDiv(p.y - grip_ - 4, limit(), std::max(1, track() - thumb())));
      return;
    }
    if (down_ >= 0 && !dragging_ && past_threshold(p)) {
      dragging_ = true;
      if (!action_) SetTimer(hwnd_, drag_timer, 30, nullptr);
    }
    const int i = hit(p);
    if (hot_ != i) {
      refresh(hot_);
      hot_ = i;
      refresh(i);
    }
    if (multi_ && dragging_ && valid(i) && i != caret_) choose(i, false, true);
  }

  void release(POINT p) {
    const int from = down_, to = hit(p), part = action_;
    const bool drag = dragging_ || past_threshold(p);
    cancel();
    invalidate();
    if (!valid(from)) return;
    if (multi_ && valid(caret_)) on_event(Event::select, caret_, 0);
    else if (part && !drag && from == to && action(p) == part && caret_ == from)
      on_event(part == 1 ? Event::edit : Event::remove, from, 0);
    else if (!multi_ && !part && drag && valid(to) && from != to && !action(p))
      on_event(Event::reorder, from, to);
  }

  void wheel(int delta) {
    if (down_ >= 0 || grip_ >= 0 || !limit()) return;
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    const int distance = lines == WHEEL_PAGESCROLL ? height_
        : std::min(height_, static_cast<int>(std::min(lines, 100u)) * row_);
    target_ = std::clamp(target_ - MulDiv(delta, distance, WHEEL_DELTA), 0, limit());
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    if (animate && !animating_) animating_ = SetTimer(hwnd_, wheel_timer, 15, nullptr) != 0;
    if (!animate || !animating_) move(target_);
  }

  void tick(UINT_PTR id) {
    if (id == wheel_timer) {
      const int distance = target_ - offset_;
      offset_ += std::abs(distance) <= 2 ? distance : (distance + (distance > 0 ? 2 : -2)) / 3;
      if (target_ == offset_) stop();
      hot_ = -1;
      invalidate();
    } else if (id == drag_timer && dragging_) {
      POINT p{};
      GetCursorPos(&p);
      ScreenToClient(hwnd_, &p);
      if (p.y < 1 || p.y > height_) {
        move(offset_ + (p.y < 1 ? -1 : 1) * std::max(1, row_ / 5));
        p.y = std::clamp(p.y, 1L, static_cast<LONG>(std::max(1, height_)));
        motion(p);
      }
    }
  }

  static LRESULT CALLBACK proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
      auto* self = static_cast<PixelList*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      self->hwnd_ = window;
      SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<PixelList*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self) return self->handle(msg, wp, lp);
    return DefWindowProcW(window, msg, wp, lp);
  }

  LRESULT handle(UINT msg, WPARAM wp, LPARAM lp) {
    const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    switch (msg) {
      case WM_ERASEBKGND: return 1;
      case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd_, &ps);
        paint(dc, ps.rcPaint);
        EndPaint(hwnd_, &ps);
        return 0;
      }
      case WM_PRINTCLIENT: {
        RECT r{};
        GetClientRect(hwnd_, &r);
        paint(reinterpret_cast<HDC>(wp), r);
        return 0;
      }
      case WM_SIZE: resize(); return 0;
      case WM_SETFOCUS: invalidate(); return 0;
      case WM_KILLFOCUS: cancel(); invalidate(); return 0;
      case WM_CAPTURECHANGED: case WM_CANCELMODE: cancel(); invalidate(); return 0;
      case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
      case WM_KEYDOWN: key(static_cast<int>(wp)); return 0;
      case WM_MOUSEWHEEL: wheel(GET_WHEEL_DELTA_WPARAM(wp)); return 0;
      case WM_TIMER: tick(wp); return 0;
      case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: press(p, wp, msg == WM_LBUTTONDBLCLK); return 0;
      case WM_LBUTTONUP: release(p); return 0;
      case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT track_event{sizeof(track_event), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&track_event);
        motion(p);
        return 0;
      }
      case WM_MOUSELEAVE: refresh(hot_); hot_ = -1; return 0;
      case WM_RBUTTONDOWN: stop(); cancel(); keyboard_ = false; SetFocus(hwnd_); return 0;
      case WM_CONTEXTMENU: {
        POINT at = p;
        if (at.x == -1 && at.y == -1 && valid(caret_)) {
          ensure_visible();
          at = {12, rect(caret_).top + row_ / 2};
          ClientToScreen(hwnd_, &at);
        }
        return SendMessageW(GetParent(hwnd_), WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd_),
                            MAKELPARAM(at.x, at.y));
      }
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
  }
};

}  // namespace hdrbridge::desktop
