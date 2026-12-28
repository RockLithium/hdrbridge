#pragma once

#include <Windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <memory>
#pragma comment(lib, "gdiplus.lib")

// Lucide vector icons (ISC license).
namespace hdrbridge::desktop::icons {

inline Gdiplus::Color to_gp(COLORREF c, BYTE a = 255) {
  return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
}

inline std::unique_ptr<Gdiplus::Pen> make_pen(COLORREF c, float size, int dpi) {
  const float w = std::max(1.25f, (size / 24.0f) * 1.9f * std::max(1.0f, dpi / 96.0f * 0.85f));
  auto p = std::make_unique<Gdiplus::Pen>(to_gp(c), w);
  p->SetStartCap(Gdiplus::LineCapRound);
  p->SetEndCap(Gdiplus::LineCapRound);
  p->SetLineJoin(Gdiplus::LineJoinRound);
  return p;
}

inline void draw_lucide_eye(HDC dc, const RECT& rc, COLORREF color, bool off, int dpi) {
  Gdiplus::Graphics g(dc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  const float w = static_cast<float>(rc.right - rc.left);
  const float h = static_cast<float>(rc.bottom - rc.top);
  const float size = std::max(12.0f, std::min(w, h) - static_cast<float>(MulDiv(8, dpi, 96)));
  const float cx = (rc.left + rc.right) * 0.5f;
  const float cy = (rc.top + rc.bottom) * 0.5f;
  const float s = size / 24.0f;
  auto pen = make_pen(color, size, dpi);

  Gdiplus::GraphicsPath eye;
  eye.AddBezier(cx - 10 * s, cy, cx - 7 * s, cy - 6.5f * s, cx + 7 * s, cy - 6.5f * s, cx + 10 * s, cy);
  eye.AddBezier(cx + 10 * s, cy, cx + 7 * s, cy + 6.5f * s, cx - 7 * s, cy + 6.5f * s, cx - 10 * s, cy);
  g.DrawPath(pen.get(), &eye);
  g.DrawEllipse(pen.get(), cx - 3 * s, cy - 3 * s, 6 * s, 6 * s);
  if (off) {
    g.DrawLine(pen.get(), cx - 9 * s, cy - 9 * s, cx + 9 * s, cy + 9 * s);
  }
}

inline void draw_dropper(HDC dc, const RECT& rc, COLORREF color) {
  Gdiplus::Graphics g(dc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  g.TranslateTransform((rc.left + rc.right)*.5f, (rc.top + rc.bottom)*.5f);
  g.RotateTransform(45.f);
  const float scale = (rc.bottom-rc.top)/26.f;
  g.ScaleTransform(scale, scale);
  Gdiplus::Pen pen(to_gp(color), 1.6f);
  pen.SetLineJoin(Gdiplus::LineJoinRound);
  Gdiplus::SolidBrush bulb(to_gp(color));
  g.FillEllipse(&bulb, -3,-11,6,6);
  g.FillRectangle(&bulb,-3,-8,6,5);
  g.DrawLine(&pen,-5,-3,5,-3);
  Gdiplus::Point stem[]{{-2,-3},{-2,6},{0,10},{2,6},{2,-3}};
  g.DrawLines(&pen,stem,5);
}

inline void draw_lucide_histogram(HDC dc, const RECT& rc, COLORREF color, int dpi) {
  Gdiplus::Graphics g(dc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  const float w = static_cast<float>(rc.right - rc.left);
  const float h = static_cast<float>(rc.bottom - rc.top);
  const float size = std::max(12.0f, std::min(w, h) - static_cast<float>(MulDiv(8, dpi, 96)));
  const float cx = (rc.left + rc.right) * 0.5f;
  const float cy = (rc.top + rc.bottom) * 0.5f;
  const float s = size / 24.0f;
  auto pen = make_pen(color, size, dpi);
  g.DrawLine(pen.get(), cx - 6 * s, cy + 8 * s, cx - 6 * s, cy + 2 * s);
  g.DrawLine(pen.get(), cx, cy + 8 * s, cx, cy - 8 * s);
  g.DrawLine(pen.get(), cx + 6 * s, cy + 8 * s, cx + 6 * s, cy - 2 * s);
}

inline void draw_lucide_reset(HDC dc, const RECT& rc, COLORREF color, int dpi) {
  Gdiplus::Graphics g(dc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  const float w = static_cast<float>(rc.right - rc.left);
  const float h = static_cast<float>(rc.bottom - rc.top);
  const float size = std::max(12.0f, std::min(w, h) - static_cast<float>(MulDiv(8, dpi, 96)));
  const float cx = (rc.left + rc.right) * 0.5f;
  const float cy = (rc.top + rc.bottom) * 0.5f;
  const float s = size / 24.0f;
  auto pen = make_pen(color, size, dpi);
  g.DrawArc(pen.get(), cx - 7.5f * s, cy - 7.5f * s, 15 * s, 15 * s, -135.0f, 290.0f);
  Gdiplus::PointF arrow[3] = {
      {cx - 8.2f * s, cy - 4.0f * s},
      {cx - 5.2f * s, cy - 5.2f * s},
      {cx - 4.0f * s, cy - 8.2f * s},
  };
  g.DrawLines(pen.get(), arrow, 3);
}

inline void draw_lucide_chevron(HDC dc, const RECT& rc, COLORREF color, int dir, int dpi, float angle = 0) {
  // dir: 0=left, 1=right, 2=down, 3=up
  Gdiplus::Graphics g(dc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  const float w = static_cast<float>(rc.right - rc.left);
  const float h = static_cast<float>(rc.bottom - rc.top);
  const float size = std::max(10.0f, std::min(w, h) - static_cast<float>(MulDiv(10, dpi, 96)));
  const float cx = (rc.left + rc.right) * 0.5f;
  const float cy = (rc.top + rc.bottom) * 0.5f;
  const float s = size / 24.0f;
  auto pen = make_pen(color, size, dpi);
  if (angle != 0) {
    g.TranslateTransform(cx, cy);
    g.RotateTransform(angle);
    g.TranslateTransform(-cx, -cy);
  }
  Gdiplus::PointF pts[3]{};
  if (dir == 0) { pts[0] = {cx + 3 * s, cy - 6 * s}; pts[1] = {cx - 3 * s, cy}; pts[2] = {cx + 3 * s, cy + 6 * s}; }
  else if (dir == 1) { pts[0] = {cx - 3 * s, cy - 6 * s}; pts[1] = {cx + 3 * s, cy}; pts[2] = {cx - 3 * s, cy + 6 * s}; }
  else if (dir == 2) { pts[0] = {cx - 6 * s, cy - 3 * s}; pts[1] = {cx, cy + 3 * s}; pts[2] = {cx + 6 * s, cy - 3 * s}; }
  else { pts[0] = {cx - 6 * s, cy + 3 * s}; pts[1] = {cx, cy - 3 * s}; pts[2] = {cx + 6 * s, cy + 3 * s}; }
  g.DrawLines(pen.get(), pts, 3);
}

inline void draw_lucide_maximize(HDC dc, const RECT& rc, COLORREF color, bool exit_fs, int dpi) {
  Gdiplus::Graphics g(dc);
  g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
  const float w = static_cast<float>(rc.right - rc.left);
  const float h = static_cast<float>(rc.bottom - rc.top);
  const float size = std::max(12.0f, std::min(w, h) - static_cast<float>(MulDiv(10, dpi, 96)));
  const float cx = (rc.left + rc.right) * 0.5f;
  const float cy = (rc.top + rc.bottom) * 0.5f;
  const float s = size / 24.0f;
  auto pen = make_pen(color, size, dpi);
  if (!exit_fs) {
    Gdiplus::PointF tl[3] = {{cx - 8*s, cy - 3*s}, {cx - 8*s, cy - 8*s}, {cx - 3*s, cy - 8*s}};
    Gdiplus::PointF tr[3] = {{cx + 3*s, cy - 8*s}, {cx + 8*s, cy - 8*s}, {cx + 8*s, cy - 3*s}};
    Gdiplus::PointF br[3] = {{cx + 8*s, cy + 3*s}, {cx + 8*s, cy + 8*s}, {cx + 3*s, cy + 8*s}};
    Gdiplus::PointF bl[3] = {{cx - 3*s, cy + 8*s}, {cx - 8*s, cy + 8*s}, {cx - 8*s, cy + 3*s}};
    g.DrawLines(pen.get(), tl, 3); g.DrawLines(pen.get(), tr, 3);
    g.DrawLines(pen.get(), br, 3); g.DrawLines(pen.get(), bl, 3);
  } else {
    Gdiplus::PointF tl[3] = {{cx - 3*s, cy - 8*s}, {cx - 3*s, cy - 3*s}, {cx - 8*s, cy - 3*s}};
    Gdiplus::PointF tr[3] = {{cx + 8*s, cy - 3*s}, {cx + 3*s, cy - 3*s}, {cx + 3*s, cy - 8*s}};
    Gdiplus::PointF br[3] = {{cx + 3*s, cy + 8*s}, {cx + 3*s, cy + 3*s}, {cx + 8*s, cy + 3*s}};
    Gdiplus::PointF bl[3] = {{cx - 8*s, cy + 3*s}, {cx - 3*s, cy + 3*s}, {cx - 3*s, cy + 8*s}};
    g.DrawLines(pen.get(), tl, 3); g.DrawLines(pen.get(), tr, 3);
    g.DrawLines(pen.get(), br, 3); g.DrawLines(pen.get(), bl, 3);
  }
}

}  // namespace hdrbridge::desktop::icons
