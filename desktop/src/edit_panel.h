#pragma once
#include "frame_presets.h"

#include "hdrbridge_core.h"
#include "finite_float.h"
#include <format>
#include <optional>
#include <memory>
#include "hdr_preview_tiles.h"
#include "hdr_rgb_scope.h"
#include "lucide_icons.h"
#include "ui_language.h"
#include "slider_steps.h"

#include <Windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <uxtheme.h>
#include <vsstyle.h>
#include <objidl.h>
#include <gdiplus.h>
#include <wrl/client.h>
#pragma comment(lib, "gdiplus.lib")

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace hdrbridge::desktop {

inline void theme_combo_list(HWND combo, bool dark) {
  COMBOBOXINFO info{sizeof(info)};
  if (GetComboBoxInfo(combo, &info) && info.hwndList)
    SetWindowTheme(info.hwndList, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
}

inline std::wstring brightness_text(double value, bool decimal = false) {
  if (std::abs(value) >= 1e6 && std::isfinite(value)) {
    auto s = std::format(L"{:.2E}", value);
    const auto exponent = s.find(L'E');
    auto end = exponent;
    while (s[end - 1] == L'0') --end;
    if (s[end - 1] == L'.') --end;
    return s.erase(end, exponent - end);
  }
  if (decimal) return std::format(L"{:.2f}", value);
  if (value > 0 && value < 1) return std::format(L"{:.3g}", value);
  return std::format(L"{:.0f}", value);
}

// Paint each border pixel once to keep translucent edges and corners equally opaque.
inline void draw_plot_border(Gdiplus::Graphics& g, int w, int h, Gdiplus::Color color) {
  if (w < 2 || h < 2) return;
  const auto smoothing = g.GetSmoothingMode();
  g.SetSmoothingMode(Gdiplus::SmoothingModeNone);
  Gdiplus::SolidBrush brush(color);
  g.FillRectangle(&brush, 0, 0, w, 1);
  g.FillRectangle(&brush, 0, h - 1, w, 1);
  if (h > 2) {
    g.FillRectangle(&brush, 0, 1, 1, h - 2);
    g.FillRectangle(&brush, w - 1, 1, 1, h - 2);
  }
  g.SetSmoothingMode(smoothing);
}

inline double ep_nits_to_pq(double nits, bool extended = false) {
  const double y = extended ? std::max(0.0, nits / 10000.0) : std::clamp(nits / 10000.0, 0.0, 1.0);
  const double ym = std::pow(y, 2610.0 / 16384.0);
  return std::pow((3424.0 / 4096.0 + (2413.0 / 4096.0 * 32.0) * ym) /
                      (1.0 + (2392.0 / 4096.0 * 32.0) * ym),
                  (2523.0 / 4096.0) * 128.0);
}
inline double ep_schlick_bias(double u, double b) {
  const double uc = std::clamp(u, 0.0, 1.0);
  const double bc = std::clamp(b, 0.005, 0.995);
  return uc / (((1.0 / bc) - 2.0) * (1.0 - uc) + 1.0);
}
inline double ep_map_pq(double x, double P, double T, double b) {
  if (T == P) return x;
  if (T > P) return x + (T - P) * ep_schlick_bias(std::clamp(x / P, 0.0, 1.0), b);
  if (x <= P) {
    const double bc = std::clamp(b, 0.005, 0.995);
    const double k = 1.0 / bc - 2.0;
    const double A = T * k, Q = P + (T + x) * k, C = x * (k + 1.0);
    const double u = (2.0 * C) / std::max(Q + std::sqrt(std::max(Q * Q - 4.0 * A * C, 0.0)), 1e-12);
    return T * std::clamp(u, 0.0, 1.0);
  }
  return std::clamp(x - (P - T), 0.0, 1.0);
}
inline float ep_half_to_float(uint16_t bits) {
  return hdrbridge::preview::detail::half_to_float_finite(bits);
}
struct FlatSliderState : SliderScale {
  explicit FlatSliderState(SliderScale scale) : SliderScale(scale) {}
  double value = 0.0;
  double neutral_v = 0.0;
  bool has_neutral = false;
  bool dragging = false;
  float drag_offset_x = 0.0f;
  bool dark = true;
  COLORREF bg = RGB(24, 27, 31);
  int dpi = 96;
  std::function<void(double)> on_change;
  std::function<void()> on_drag_end;
};

class EditWorkbench {
 public:
  std::function<void()> on_changed;
  std::function<void(HWND)> on_frame_menu;
  std::function<void(bool)> on_frame_changed;
  std::function<void()> on_toggle_left;
  std::function<void()> on_toggle_right;
  std::function<void()> on_toggle_fullscreen;
  std::function<void(const std::wstring&)> on_error;

  bool create(HWND parent) {
    parent_ = parent;
    if (!gdip_token_) {
      Gdiplus::GdiplusStartupInput gi{};
      Gdiplus::GdiplusStartup(&gdip_token_, &gi, nullptr);
    }
    static std::once_flag registered;
    std::call_once(registered, [] {
      WNDCLASSEXW wc{sizeof(wc)};
      wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
      wc.hInstance = GetModuleHandleW(nullptr);
      wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
      wc.lpfnWndProc = &EditWorkbench::root_proc;
      wc.lpszClassName = L"HDRBridgeEditRoot";
      RegisterClassExW(&wc);
      wc.lpfnWndProc = &EditWorkbench::canvas_proc;
      wc.lpszClassName = L"HDRBridgeEditCanvas";
      RegisterClassExW(&wc);
      wc.lpfnWndProc = &EditWorkbench::curve_proc;
      wc.lpszClassName = L"HDRBridgeEditCurve";
      RegisterClassExW(&wc);
      wc.lpfnWndProc = &EditWorkbench::hist_proc;
      wc.lpszClassName = L"HDRBridgeEditHist";
      RegisterClassExW(&wc);
      wc.lpfnWndProc = &EditWorkbench::slider_proc;
      wc.lpszClassName = L"HDRBridgeFlatSlider";
      RegisterClassExW(&wc);
    });

    root_ = CreateWindowExW(
        0, L"HDRBridgeEditRoot", L"",
        WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0, 0, 100, 100, parent_, nullptr, GetModuleHandleW(nullptr), this);
    if (!root_) return false;

    auto mk = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
      HWND control = CreateWindowExW(0, cls, L"", WS_CHILD | WS_VISIBLE | style,
                             0, 0, 10, 10, root_,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                             GetModuleHandleW(nullptr), nullptr);
      i18n::set_text(control, text);
      return control;
    };

    toggle_left_btn_ = mk(L"BUTTON", L"", BS_OWNERDRAW, kIdToggleLeft);
    header_label_ = mk(L"STATIC", HB_UI("PREVIEW"), SS_LEFT | SS_CENTERIMAGE, 0);
    readout_top_ = mk(L"STATIC", L"P99.95 —", SS_RIGHT | SS_CENTERIMAGE | SS_PATHELLIPSIS, 0);
    frame_btn_ = mk(L"BUTTON", HB_UI("Frame"), BS_OWNERDRAW, kIdFrameBtn);
    hist_btn_ = mk(L"BUTTON", L"", BS_OWNERDRAW, kIdHistBtn);
    probe_btn_ = mk(L"BUTTON", L"", BS_OWNERDRAW, kIdProbeBtn);
    probe_row_ = mk(L"STATIC", L"", SS_OWNERDRAW, kIdProbeRow);
    reset_btn_ = mk(L"BUTTON", L"", BS_OWNERDRAW, kIdResetBtn);
    toggle_right_btn_ = mk(L"BUTTON", L"", BS_OWNERDRAW, kIdToggleRight);

    canvas_ = CreateWindowExW(
        0, L"HDRBridgeEditCanvas", L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0, 0, 100, 100, root_, nullptr, GetModuleHandleW(nullptr), this);
    hist_ = CreateWindowExW(
        0, L"HDRBridgeEditHist", L"",
        WS_CHILD | WS_CLIPSIBLINGS,
        0, 0, 100, 100, canvas_, nullptr, GetModuleHandleW(nullptr), this);

    zoom_combo_ = mk(WC_COMBOBOXW, L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL, kIdZoomCombo);
    for (const wchar_t* item : {HB_UI("Fit"), L"25%", L"50%", L"100%", L"200%", L"400%"}) {
      i18n::send(zoom_combo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
    }
    SendMessageW(zoom_combo_, CB_SETCURSEL, 0, 0);
    SetWindowSubclass(zoom_combo_, zoom_combo_subclass, 1, reinterpret_cast<DWORD_PTR>(this));
    COMBOBOXINFO cbi{sizeof(cbi)};
    if (GetComboBoxInfo(zoom_combo_, &cbi) && cbi.hwndItem) {
      zoom_edit_ = cbi.hwndItem;
      SetWindowSubclass(zoom_edit_, zoom_edit_subclass, 1, reinterpret_cast<DWORD_PTR>(this));
    }
    fullscreen_btn_ = mk(L"BUTTON", L"", BS_OWNERDRAW, kIdFullscreen);
    sliders_toggle_btn_ = mk(L"BUTTON", L"", BS_OWNERDRAW, kIdToggleSliders);

    auto mk_slider = [&](FlatSliderState& st, double val, bool has_neutral = false, double neutral_v = 0.0) {
      st.value = val;
      st.has_neutral = has_neutral; st.neutral_v = neutral_v;
      return CreateWindowExW(0, L"HDRBridgeFlatSlider", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                             0, 0, 10, 10, root_, nullptr, GetModuleHandleW(nullptr), &st);
    };

    lbl_nits_ = mk(L"STATIC", HB_UI("Target peak"), SS_LEFT | SS_CENTERIMAGE, 0);
    sl_nits_ = mk_slider(st_nits_, 1000.0);
    readout_nits_ = mk(L"STATIC", L"1000 nit", SS_LEFT | SS_CENTERIMAGE | SS_NOTIFY, 0);
    eye_lift_ = mk(L"BUTTON", L"", BS_OWNERDRAW, kIdEyeLift);
    SetWindowSubclass(eye_lift_, eye_subclass, 1, reinterpret_cast<DWORD_PTR>(this));

    lbl_mult_ = mk(L"STATIC", HB_UI("Multiplier"), SS_LEFT | SS_CENTERIMAGE, 0);
    sl_mult_ = mk_slider(st_mult_, 1.0, true, 1.0);
    readout_mult_ = mk(L"STATIC", L"1.00×", SS_LEFT | SS_CENTERIMAGE | SS_NOTIFY, 0);

    lbl_bias_ = mk(L"STATIC", HB_UI("Midtone Follow"), SS_LEFT | SS_CENTERIMAGE, 0);
    sl_bias_ = mk_slider(st_bias_, 0.50, true, 0.50);
    readout_bias_ = mk(L"STATIC", L"0.50", SS_LEFT | SS_CENTERIMAGE | SS_NOTIFY, 0);
    for (int i = 0; i < 5; ++i) {
      static const wchar_t* kLabels[5] = {L"0.05", L"0.20", L"0.50", L"0.80", L"0.95"};
      presets_[i] = mk(L"BUTTON", kLabels[i], BS_OWNERDRAW, kIdPresetBase + i);
    }

    lbl_color_ = mk(L"STATIC", HB_UI("Color Boost"), SS_LEFT | SS_CENTERIMAGE, 0);
    sl_color_ = mk_slider(st_color_, 0.0);
    readout_color_ = mk(L"STATIC", L"0%", SS_LEFT | SS_CENTERIMAGE | SS_NOTIFY, 0);
    value_edit_ = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_BORDER | ES_AUTOHSCROLL,
        0, 0, 0, 0, root_, nullptr, GetModuleHandleW(nullptr), nullptr);
    SetWindowSubclass(value_edit_, value_edit_subclass, 1, reinterpret_cast<DWORD_PTR>(this));
    eye_color_ = mk(L"BUTTON", L"", BS_OWNERDRAW, kIdEyeColor);
    SetWindowSubclass(eye_color_, eye_subclass, 1, reinterpret_cast<DWORD_PTR>(this));

    for (HWND control : feedback_controls())
      SetWindowSubclass(control, feedback_subclass, 1, reinterpret_cast<DWORD_PTR>(this));

    st_nits_.on_change = [this](double v) {
      mode_ = "nits"; target_nits_ = v; mult_ = ref_peak() > 0.0 ? std::clamp(v / ref_peak(), 0.0, 50.0) : 1.0;
      sync_controls(); notify();
    };
    st_mult_.on_change = [this](double v) {
      mode_ = "mult"; mult_ = v; target_nits_ = std::clamp(ref_peak() * v, 0.0, 10000.0);
      sync_controls(); notify();
    };
    st_bias_.on_change = [this](double v) {
      bias_ = std::clamp(v, 0.05, 0.95); sync_controls(); notify();
    };
    st_color_.on_change = [this](double v) {
      color_boost_ = std::clamp(v / 100.0, 0.0, 1.0);
      if (mode_ == "identity" && color_boost_ > 0.0) { mode_ = "mult"; mult_ = 1.0; }
      sync_controls(); notify();
    };
    auto bind_drag_end = [this](FlatSliderState& st) {
      st.on_drag_end = [this] { flush_notify(true); };
    };
    bind_drag_end(st_nits_);
    bind_drag_end(st_mult_);
    bind_drag_end(st_bias_);
    bind_drag_end(st_color_);

    curve_ = CreateWindowExW(
        0, L"HDRBridgeEditCurve", L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, 100, 100, root_, nullptr, GetModuleHandleW(nullptr), this);

    init_d3d();
    if (!dev_ || !ctx_ || !sc_ || !vs_ || !ps_ || !smp_ || !cb_)
      gpu_error_ = L"HDR preview unavailable (Direct3D initialization failed)";
    sync_controls();
    return true;
  }

  ~EditWorkbench() {
    for (HWND control : feedback_controls())
      if (control) RemoveWindowSubclass(control, feedback_subclass, 1);
    if (value_edit_) RemoveWindowSubclass(value_edit_, value_edit_subclass, 1);
    if (zoom_edit_) RemoveWindowSubclass(zoom_edit_, zoom_edit_subclass, 1);
    if (zoom_combo_) RemoveWindowSubclass(zoom_combo_, zoom_combo_subclass, 1);
    if (eye_lift_) RemoveWindowSubclass(eye_lift_, eye_subclass, 1);
    if (eye_color_) RemoveWindowSubclass(eye_color_, eye_subclass, 1);
    if (bg_brush_) DeleteObject(bg_brush_);
    if (surface_brush_) DeleteObject(surface_brush_);
    if (gdip_token_) Gdiplus::GdiplusShutdown(gdip_token_);
  }

  void set_fonts(HFONT font, HFONT cjk, HFONT small_font = nullptr) {
    plot_font_ = small_font;
    scope_labels_.clear();
    hist_dirty_ = true;
    font_ = font;
    label_font_ = i18n::label_font(font, cjk);
    for (HWND h : {header_label_, frame_btn_, zoom_combo_, zoom_edit_,
                   lbl_nits_, lbl_mult_, lbl_bias_, lbl_color_}) {
      if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(label_font_), TRUE);
    }
    sync_controls();
    if (!zoom_edit_dirty_) sync_zoom_combo();
  }

  void set_theme(bool dark, COLORREF bg, COLORREF surf, COLORREF fg, COLORREF muted) {
    dark_ = dark; bg_ = bg; surf_ = surf; fg_ = fg; muted_ = muted;
    if (bg_brush_) DeleteObject(bg_brush_);
    if (surface_brush_) DeleteObject(surface_brush_);
    bg_brush_ = CreateSolidBrush(bg_);
    surface_brush_ = CreateSolidBrush(surf_);
    for (auto* st : {&st_nits_, &st_mult_, &st_bias_, &st_color_}) { st->dark = dark; st->bg = bg; }
    if (zoom_combo_) {
      SetWindowTheme(zoom_combo_, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
      theme_combo_list(zoom_combo_, dark);
      InvalidateRect(zoom_combo_, nullptr, TRUE);
    }
    if (zoom_edit_) {
      SetWindowTheme(zoom_edit_, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
      InvalidateRect(zoom_edit_, nullptr, TRUE);
    }
    if (fullscreen_btn_) {
      SetWindowTheme(fullscreen_btn_, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
      InvalidateRect(fullscreen_btn_, nullptr, TRUE);
    }
    if (root_) InvalidateRect(root_, nullptr, TRUE);
    for (HWND h : {sl_nits_, sl_mult_, sl_bias_, sl_color_, curve_, hist_,
                   eye_lift_, eye_color_, frame_btn_, hist_btn_, probe_btn_, reset_btn_,
                   toggle_left_btn_, toggle_right_btn_, sliders_toggle_btn_}) {
      if (h) InvalidateRect(h, nullptr, TRUE);
    }
  }

  void commit_value_if_outside(HWND target) {
    if (editing_readout_ && target != value_edit_) finish_value_edit(true);
  }

  void show(bool visible) {
    if (!visible) finish_value_edit(true);
    if (root_) ShowWindow(root_, visible ? SW_SHOW : SW_HIDE);
    if (visible) render();
  }

  void set_collapsed_states(bool left_collapsed, bool right_collapsed, bool sliders_collapsed) {
    left_collapsed_ = left_collapsed;
    right_collapsed_ = right_collapsed;
    sliders_collapsed_ = sliders_collapsed;
    if (root_) {
      RECT rc{}; GetClientRect(root_, &rc);
      layout(std::max(100, static_cast<int>(rc.right)), std::max(100, static_cast<int>(rc.bottom)));
      InvalidateRect(toggle_left_btn_, nullptr, TRUE);
      InvalidateRect(toggle_right_btn_, nullptr, TRUE);
      InvalidateRect(sliders_toggle_btn_, nullptr, TRUE);
    }
  }
  bool sliders_collapsed() const { return sliders_collapsed_; }
  void set_frame_assets(std::string font_path, std::string logo_dir) {
    frame_font_path_ = std::move(font_path);
    frame_logo_dir_ = std::move(logo_dir);
  }
  void set_fullscreen_state(bool fs) {
    if (fs) cursor_.reset();
    if (fs == fullscreen_) return;
    if (zoom_combo_) SendMessageW(zoom_combo_, CB_SHOWDROPDOWN, FALSE, 0);
    commit_zoom_edit();
    fullscreen_ = fs;
    if (root_) {
      SetFocus(canvas_);
      set_fullscreen_bar(false);
      RECT rc{}; GetClientRect(root_, &rc);
      layout(std::max(100, static_cast<int>(rc.right)), std::max(100, static_cast<int>(rc.bottom)));
      resize_swapchain();
      clamp_pan();
      sync_zoom_combo();
      render();
    }
    if (fullscreen_btn_) InvalidateRect(fullscreen_btn_, nullptr, TRUE);
  }
  bool is_fullscreen() const { return fullscreen_; }

  void set_bounds(int x, int y, int w, int h, int dpi) {
    if (!root_) return;
    dpi_ = dpi > 0 ? dpi : 96;
    for (auto* st : {&st_nits_, &st_mult_, &st_bias_, &st_color_}) st->dpi = dpi_;
    MoveWindow(root_, x, y, std::max(100, w), std::max(100, h), TRUE);
    layout(std::max(100, w), std::max(100, h));
    resize_swapchain();
    clamp_pan();
    if (!zoom_edit_dirty_) sync_zoom_combo();
    render();
  }

  void set_image(const hdrbridge::PreviewImage& img,
                 std::vector<hdrbridge::preview::MipLevel> mips = {}) {
    finish_value_edit(false);
    clear_probe();
    fp32_ = img.linear_fp32;
    img_w_ = img.width;
    img_h_ = img.height;
    reference_nits_ = img.reference_nits;
    sparse_highlights_ = img.peak_p9995_nits == 0.0 && reference_nits_ > 0.0;
    is_sdr_ = img.is_sdr;
    has_camera_ = img.frame_has_logo || !img.frame_caption1.empty();
    has_parameters_ = !img.frame_caption2.empty();
    exif_ = img.exif;
    xmp_ = img.xmp;
    overlay_ready_ = false;
    cap_srv_.Reset();
    hist_dirty_ = true;
    fit_ = true; zoom_ = 1.0f; pan_x_ = pan_y_ = 0.0f;
    auto upload = [&](const auto& pixels) {
      sample_frame_background(pixels, img.width, img.height);
      upload_texture(pixels, img.width, img.height, mips);
    };
    if (fp32_) upload(img.rgba_fp32);
    else upload(img.rgba_fp16);
    if (frame_visible()) { ensure_frame_overlay(); rebuild_frame_bg(); }
    sync_controls();
    sync_zoom_combo();
    if (curve_) InvalidateRect(curve_, nullptr, TRUE);
    if (hist_) InvalidateRect(hist_, nullptr, TRUE);
    render();
  }

  bool unpin_probe() {
    if (!pinned_) return false;
    pinned_.reset();
    render();
    return true;
  }

  void release_scope() {
    clear_probe();
    probe_slots_ = {};
    marker_srv_.Reset();
    scope_ = {};
    scope_buffers_[0] = {};
    scope_buffers_[1] = {};
    hist_srv_.Reset();
    has_hist_ = false;
    hist_dirty_ = true;
  }

  void clear_image() {
    clear_probe();
    finish_value_edit(false);
    if (ctx_) {
      ID3D11ShaderResourceView* nulls[5]{};
      ctx_->PSSetShaderResources(0, 5, nulls);
    }
    srv_.Reset(); bg_srv_.Reset(); cap_srv_.Reset(); hist_srv_.Reset();
    bg_gen_++;
    bg_cache_valid_ = false;
    levels_.clear(); level_extents_.clear();
    if (ctx_) ctx_->Flush();
    img_w_ = img_h_ = 0; has_hist_ = false;
    reference_nits_ = 203.0;
    sparse_highlights_ = false;
    is_sdr_ = false;
    sync_controls();
    if (curve_) InvalidateRect(curve_, nullptr, TRUE);
    upload_error_.clear();
    hist_dirty_ = true;
    overlay_ready_ = false; frame_ov_ = {}; exif_.clear(); xmp_.clear();
    scope_.invalidate(); bg_src_20_.clear(); bg_w_ = bg_h_ = 0;
    has_camera_ = has_parameters_ = false;
    if (hist_) InvalidateRect(hist_, nullptr, TRUE);
    render();
  }

  void set_params(const std::string& mode, double target_nits, double mult,
                  double bias, double color_boost, bool frame_on) {
    finish_value_edit(false);
    mode_ = extracting_ ? "identity" : mode;
    target_nits_ = std::clamp(target_nits, 0.0, 10000.0);
    mult_ = std::clamp(mult, 0.0, 50.0);
    bias_ = std::clamp(bias, 0.005, 0.995);
    color_boost_ = std::clamp(color_boost, 0.0, 1.0);
    frame_on_ = !extracting_ && frame_on;
    if (frame_visible()) { ensure_frame_overlay(); rebuild_frame_bg(); }
    clamp_pan();
    sync_zoom_combo();
    if (frame_btn_) InvalidateRect(frame_btn_, nullptr, TRUE);
    hist_dirty_ = true;
    sync_controls();
    if (curve_) InvalidateRect(curve_, nullptr, TRUE);
    render();
  }

  void set_scope_resolution(int resolution) {
    if (scope_resolution_ == resolution) return;
    scope_resolution_ = resolution;
    scope_.invalidate();
    hist_dirty_ = true;
    if (img_w_) render();
  }

  void set_extraction(bool extract, const std::string& mode, bool frame_on) {
    if (extracting_ == extract) return;
    extracting_ = extract;
    set_params(mode, target_nits_, mult_, bias_, color_boost_, frame_on);
  }

  void frame_options(const hdrbridge::ConversionOptions& o) {
    if(frame_options_.frame_style==o.frame_style && frame_options_.frame_background==o.frame_background &&
       frame_options_.frame_camera==o.frame_camera && frame_options_.frame_parameters==o.frame_parameters &&
       frame_options_.frame_caption1==o.frame_caption1 && frame_options_.frame_caption2==o.frame_caption2) return;
    const bool surface_changed=frame_options_.frame_background!=o.frame_background;
    if(surface_changed) bg_cache_valid_=false;
    const bool was_visible=frame_visible();
    frame_options_=o;
    overlay_ready_=false;
    if (frame_visible()) {
      ensure_frame_overlay();
      if (surface_changed || !was_visible) rebuild_frame_bg();
    }
    if (was_visible || frame_visible()) { clamp_pan(); sync_zoom_combo(); render(); }
  }
  void set_frame_preview(bool frame_on) {
    if (extracting_) return;
    if (frame_on_ == frame_on) return;
    frame_on_ = frame_on;
    if (frame_visible()) { ensure_frame_overlay(); rebuild_frame_bg(); }
    clamp_pan();
    sync_zoom_combo();
    if (frame_btn_) InvalidateRect(frame_btn_, nullptr, TRUE);
    render();
  }

  const std::string& mode() const { return mode_; }
  double target_nits() const { return target_nits_; }
  double multiplier() const { return mult_; }
  double midtone_follow() const { return bias_; }
  double color_boost() const { return color_boost_; }
  bool frame_enabled() const { return frame_on_; }
  double ref_peak() const { return reference_nits_; }
  double eff_target() const {
    const double ref = ref_peak();
    if (ref <= 0.0) return 0.0;
    if (mode_ == "nits") return std::clamp(target_nits_, 0.0, 10000.0);
    if (mode_ == "mult") return fp32_ ? std::min(ref * mult_, double(std::numeric_limits<float>::max())) : std::clamp(ref * mult_, 0.0, 10000.0);
    return ref;
  }

 private:
  enum Id : int {
    kIdHistBtn = 7101, kIdResetBtn, kIdFrameBtn,
    kIdToggleLeft, kIdToggleRight, kIdToggleSliders,
    kIdZoomCombo, kIdFullscreen,
    kIdEyeLift, kIdEyeColor, kIdProbeBtn, kIdProbeRow, kIdPresetBase = 7120,
    kTimerRender = 7201, kTimerFullscreenBar, kTimerProbe,
  };
  struct ShaderCB {
    float map0[4];  // ref_peak, target_nits, bias, color_boost
    float map1[4];  // bypass_lift, frame_on, frame_aspect, img_aspect
    float rect[4];  // u_scale, v_scale, u_off, v_off
    float fbox[4];  // ox_norm, oy_norm, w_norm, h_norm
    float fprm[4];  // radius_norm, shadow_sigma_norm, has_overlay, unused
    float hrect[4]; // hist x0, y0, w, h in viewport UV (w <= 0 hides)
    float uv0[4];   // tile0 sub-rect scale.xy, offset.zw
    float uv1[4];   // tile1 sub-rect scale.xy, offset.zw
    float lod[4];   // x=lod_blend, y=use_tile_mode
  };
  struct TileTex {
    hdrbridge::preview::Tile tile;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
  };
  struct MipTexLevel {
    uint32_t width = 0, height = 0;
    std::vector<hdrbridge::preview::TileSpan> cols, rows;
    std::vector<TileTex> textures;
  };

  bool frame_visible() const {
    return frame_on_ && hdrbridge::frame::visible(frame_options_, has_camera_, has_parameters_);
  }
  float frame_ratio() const {
    return frame_visible() && frame_ov_.width ? frame_ov_.w_norm/frame_ov_.h_norm : 1.f;
  }
  float fitted_scale(const RECT& rc) const {
    if (!img_w_ || !img_h_ || rc.right <= 0 || rc.bottom <= 0) return 1.0f;
    return std::min(static_cast<float>(rc.right) / img_w_,
                    static_cast<float>(rc.bottom) / (img_h_*frame_ratio()));
  }

  void place_zoom(int x, int y, int width, int height) {
    MoveWindow(zoom_combo_, x, y, width, MulDiv(220, dpi_, 96), TRUE);
    RECT bounds{};
    GetWindowRect(zoom_combo_, &bounds);
    const int delta = height - (bounds.bottom - bounds.top);
    if (delta != 0) {
      constexpr WPARAM selection = static_cast<WPARAM>(-1);
      const int item = static_cast<int>(SendMessageW(zoom_combo_, CB_GETITEMHEIGHT, selection, 0));
      if (item > 0 && item + delta > 0)
        SendMessageW(zoom_combo_, CB_SETITEMHEIGHT, selection, item + delta);
    }
  }

  int fullscreen_bar_height() const { return MulDiv(38, dpi_, 96); }

  void set_fullscreen_bar(bool visible) {
    fullscreen_bar_ = visible;
    // Clip only the exposed area. Fit, pan and the swap chain keep the full viewport.
    if (visible) {
      RECT rc{};
      GetClientRect(canvas_, &rc);
      HRGN region = CreateRectRgn(0, 0, rc.right, rc.bottom - fullscreen_bar_height());
      if (!SetWindowRgn(canvas_, region, TRUE)) DeleteObject(region);
      SetTimer(root_, kTimerFullscreenBar, 50, nullptr);
    } else {
      KillTimer(root_, kTimerFullscreenBar);
      SetWindowRgn(canvas_, nullptr, TRUE);
    }
    const int show = visible || !fullscreen_ ? SW_SHOWNA : SW_HIDE;
    ShowWindow(zoom_combo_, show);
    ShowWindow(fullscreen_btn_, show);
    InvalidateRect(canvas_, nullptr, FALSE);
  }

  void update_fullscreen_bar(POINT pt) {
    if (!fullscreen_ || dragging_) return;
    RECT bar{};
    GetClientRect(root_, &bar);
    bar.top = bar.bottom - fullscreen_bar_height();
    const bool inside = PtInRect(&bar, pt);
    if (inside == fullscreen_bar_) return;
    if (!inside) {
      if (GetCapture() || zoom_edit_dirty_ || SendMessageW(zoom_combo_, CB_GETDROPPEDSTATE, 0, 0)) return;
      HWND focus = GetFocus();
      if (focus == zoom_edit_ || focus == zoom_combo_ || focus == fullscreen_btn_) SetFocus(canvas_);
    }
    set_fullscreen_bar(inside);
  }

  void layout(int w, int h) {
    if (fullscreen_ || sliders_collapsed_) finish_value_edit(true);
    const int d = dpi_;
    const int btn_s = MulDiv(26, d, 96);
    const int bar_h = MulDiv(30, d, 96);
    ShowWindow(probe_row_, show_probe_ && !fullscreen_ ? SW_SHOW : SW_HIDE);
    if (fullscreen_) {
      for (HWND ctl : {toggle_left_btn_, header_label_, readout_top_, frame_btn_,
                       hist_btn_, probe_btn_, reset_btn_, toggle_right_btn_, sliders_toggle_btn_, hist_,
                       curve_, lbl_nits_, sl_nits_, readout_nits_, eye_lift_,
                       lbl_mult_, sl_mult_, readout_mult_,
                       lbl_bias_, sl_bias_, readout_bias_,
                       presets_[0], presets_[1], presets_[2], presets_[3], presets_[4],
                       lbl_color_, sl_color_, readout_color_, eye_color_}) {
        if (ctl) ShowWindow(ctl, SW_HIDE);
      }
      MoveWindow(canvas_, 0, 0, w, h, TRUE);
      const int by = h - fullscreen_bar_height() + MulDiv(4, d, 96);
      const int pad = MulDiv(10, d, 96);
      MoveWindow(fullscreen_btn_, w - btn_s - pad, by, btn_s, btn_s, TRUE);
      place_zoom(w - btn_s - pad - MulDiv(122, d, 96), by, MulDiv(116, d, 96), btn_s);
      if (fullscreen_bar_) set_fullscreen_bar(true);
      return;
    }
    for (HWND ctl : {toggle_left_btn_, header_label_, readout_top_, frame_btn_,
                     hist_btn_, probe_btn_, reset_btn_, toggle_right_btn_, sliders_toggle_btn_}) {
      if (ctl) ShowWindow(ctl, SW_SHOW);
    }
    const int row = show_probe_ ? btn_s : 0;
    const int hdr_h = MulDiv(28, d, 96) + row;
    if (row) MoveWindow(probe_row_, 0, hdr_h - row, w, row, TRUE);
    const int frame_w = MulDiv(76, d, 96);
    const int row_h = MulDiv(26, d, 96);
    const int row_gap = MulDiv(4, d, 96);
    const int panel_h = sliders_collapsed_ ? 0 : (row_h * 5 + row_gap * 4 + MulDiv(10, d, 96));
    const int canvas_h = std::max(MulDiv(120, d, 96), h - hdr_h - bar_h - panel_h - MulDiv(8, d, 96));

    MoveWindow(toggle_left_btn_, 0, 0, btn_s, btn_s, TRUE);
    constexpr int title_height = 26;
    constexpr int title_width = 76;
    MoveWindow(header_label_, btn_s + MulDiv(6, d, 96), (btn_s - title_height) / 2,
               MulDiv(title_width, d, 96), title_height, TRUE);
    MoveWindow(toggle_right_btn_, w - btn_s, 0, btn_s, btn_s, TRUE);
    MoveWindow(reset_btn_, w - btn_s * 2 - MulDiv(4, d, 96), 0, btn_s, btn_s, TRUE);
    MoveWindow(probe_btn_, w - btn_s * 3 - MulDiv(8, d, 96), 0, btn_s, btn_s, TRUE);
    MoveWindow(hist_btn_, w - btn_s * 4 - MulDiv(12, d, 96), 0, btn_s, btn_s, TRUE);
    MoveWindow(frame_btn_, w - btn_s * 4 - frame_w - MulDiv(16, d, 96), 0, frame_w, btn_s, TRUE);
    MoveWindow(readout_top_, btn_s + MulDiv(title_width + 6, d, 96), 0,
               std::max(20, w - btn_s * 5 - frame_w - MulDiv(title_width + 28, d, 96)), btn_s, TRUE);

    MoveWindow(canvas_, 0, hdr_h, w, canvas_h, TRUE);
    // Keep child hist_ HWND hidden; histogram is composited directly in D3D11.
    if (hist_) ShowWindow(hist_, SW_HIDE);
    hist_dirty_ = true;

    const int by = hdr_h + canvas_h + MulDiv(4, d, 96);
    MoveWindow(sliders_toggle_btn_, 0, by, btn_s, btn_s, TRUE);
    MoveWindow(fullscreen_btn_, w - btn_s, by, btn_s, btn_s, TRUE);
    place_zoom(w - btn_s - MulDiv(118, d, 96), by, MulDiv(112, d, 96), btn_s);

    const int sw_vis = sliders_collapsed_ ? SW_HIDE : SW_SHOW;
    for (HWND ctl : {curve_, lbl_nits_, sl_nits_, readout_nits_, eye_lift_,
                     lbl_mult_, sl_mult_, readout_mult_,
                     lbl_bias_, sl_bias_, readout_bias_,
                     presets_[0], presets_[1], presets_[2], presets_[3], presets_[4],
                     lbl_color_, sl_color_, readout_color_, eye_color_}) {
      if (ctl) ShowWindow(ctl, sw_vis);
    }
    if (!sliders_collapsed_) {
      const int py = by + bar_h + MulDiv(4, d, 96);
      const int curve_w = std::clamp(panel_h + MulDiv(24, d, 96), MulDiv(140, d, 96),
                                     std::max(MulDiv(140, d, 96), w * 36 / 100));
      const int left_w = std::max(MulDiv(220, d, 96), w - curve_w - MulDiv(12, d, 96));
      MoveWindow(curve_, left_w + MulDiv(12, d, 96), py, w - left_w - MulDiv(12, d, 96),
                 panel_h - MulDiv(6, d, 96), TRUE);

      const int gap = MulDiv(4, d, 96);
      const int lbl_w = MulDiv(98, d, 96);
      const int eye_w = MulDiv(28, d, 96);
      const int val_w = MulDiv(64, d, 96);
      const int eye_x = left_w - eye_w;
      const int val_x = eye_x - gap - val_w;
      const int sx = lbl_w + gap;
      const int sw = std::max(MulDiv(40, d, 96), val_x - gap - sx);

      int y = py;
      MoveWindow(lbl_nits_, 0, y, lbl_w, row_h, TRUE);
      MoveWindow(sl_nits_, sx, y, sw, row_h, TRUE);
      MoveWindow(readout_nits_, val_x, y, val_w, row_h, TRUE);
      MoveWindow(eye_lift_, eye_x, y, eye_w, row_h, TRUE);

      y += row_h + row_gap;
      MoveWindow(lbl_mult_, 0, y, lbl_w, row_h, TRUE);
      MoveWindow(sl_mult_, sx, y, sw, row_h, TRUE);
      MoveWindow(readout_mult_, val_x, y, val_w, row_h, TRUE);

      y += row_h + row_gap;
      MoveWindow(lbl_bias_, 0, y, lbl_w, row_h, TRUE);
      MoveWindow(sl_bias_, sx, y, sw, row_h, TRUE);
      MoveWindow(readout_bias_, val_x, y, val_w, row_h, TRUE);

      y += row_h + row_gap;
      const int p_area = std::max(MulDiv(120, d, 96), left_w - sx);
      const int pw = std::max(MulDiv(24, d, 96), (p_area - gap * 4) / 5);
      int px = sx;
      for (int i = 0; i < 5; ++i) {
        MoveWindow(presets_[i], px, y, pw, row_h - MulDiv(2, d, 96), TRUE);
        px += pw + gap;
      }

      y += row_h + row_gap;
      MoveWindow(lbl_color_, 0, y, lbl_w, row_h, TRUE);
      MoveWindow(sl_color_, sx, y, sw, row_h, TRUE);
      MoveWindow(readout_color_, val_x, y, val_w, row_h, TRUE);
      MoveWindow(eye_color_, eye_x, y, eye_w, row_h, TRUE);
      if (editing_readout_) position_value_edit();
    }
    resize_swapchain();
  }

  bool any_slider_dragging() const {
    return st_nits_.dragging || st_mult_.dragging || st_bias_.dragging || st_color_.dragging;
  }

  static void set_text_if_changed(HWND h, const wchar_t* text) {
    if (!h || !text) return;
    wchar_t cur[192]{};
    GetWindowTextW(h, cur, 192);
    if (std::wcscmp(cur, text) != 0) SetWindowTextW(h, text);
  }

  void sync_controls() {
    const bool editable = img_w_ && img_h_ && !extracting_;
    if (!editable && readout_slider(hover_)) set_hover(nullptr);
    for (HWND control : {frame_btn_, sl_nits_, sl_mult_, sl_bias_, sl_color_,
                         reset_btn_, eye_lift_, eye_color_})
      if (control) EnableWindow(control, editable);
    for (HWND control : presets_) if (control) EnableWindow(control, editable);
    const double ref = ref_peak(), tgt = eff_target();
    // Keep the user's multiplier even when the resulting peak hits the PQ ceiling.
    const double m = mode_ == "mult" ? mult_ : (ref > 0.0 ? tgt / ref : 1.0);
    const double n_val = std::clamp(tgt, st_nits_.min_v, st_nits_.max_v);
    const double m_val = std::clamp(m, st_mult_.min_v, st_mult_.max_v);
    const double b_val = std::clamp(bias_, 0.05, 0.95);  // slider thumb range; computation uses [0.005, 0.995]
    const double c_val = std::clamp(color_boost_ * 100.0, 0.0, 100.0);
    auto update_sl = [](HWND h, FlatSliderState& st, double nv) {
      if (std::abs(st.value - nv) > 1e-6) {
        st.value = nv;
        if (h) InvalidateRect(h, nullptr, FALSE);
      }
    };
    update_sl(sl_nits_, st_nits_, n_val);
    update_sl(sl_mult_, st_mult_, m_val);
    update_sl(sl_bias_, st_bias_, b_val);
    update_sl(sl_color_, st_color_, c_val);
    wchar_t buf[160]{};
    const auto source = is_sdr_ ? L"SDR" : sparse_highlights_ ? L"Max" : L"P99.95";
    const auto ratio = brightness_text(m, true);
    const auto target = brightness_text(tgt);
    const auto summary = std::format(L"{} {} → {} nit ({}×)", source, brightness_text(ref), target, ratio);
    const bool extraction_label = img_w_ && extracting_;
    const HFONT top_font = extraction_label ? label_font_ : font_;
    if (top_font && SendMessageW(readout_top_, WM_GETFONT, 0, 0) != reinterpret_cast<LRESULT>(top_font))
      SendMessageW(readout_top_, WM_SETFONT, reinterpret_cast<WPARAM>(top_font), TRUE);
    set_text_if_changed(readout_top_, !img_w_ ? L"" : extracting_
        ? i18n::render(HB_UI("Extract Gain Map")).c_str() : summary.c_str());
    std::wstring nt = target;
    if (target.find_first_of(L"eE") == std::wstring::npos &&
        (target.size() < 6 || target.find(L'.') != std::wstring::npos)) nt += L" nit";
    if (tgt > st_nits_.max_v) nt += L"↑";
    set_text_if_changed(readout_nits_, nt.c_str());
    const auto multiplier = ratio + (m > st_mult_.max_v ? L"×↑" : L"×");
    set_text_if_changed(readout_mult_, multiplier.c_str());
    swprintf_s(buf, L"%.2f", bias_);
    set_text_if_changed(readout_bias_, buf);
    swprintf_s(buf, L"%d%%", static_cast<int>(std::llround(color_boost_ * 100.0)));
    set_text_if_changed(readout_color_, buf);
    const auto color_title = editable && color_boost_ > 0.0 && tgt <= ref
        ? HB_UI("Boost (↑ only)") : HB_UI("Color Boost");
    if (i18n::captions[lbl_color_] != color_title) i18n::set_text(lbl_color_, color_title);
  }

  void flush_notify(bool force = false) {
    if (render_timer_armed_ && root_) {
      KillTimer(root_, kTimerRender);
      render_timer_armed_ = false;
    }
    if (!force && !render_dirty_) return;
    render_dirty_ = false;
    if (frame_bg_dirty_) {
      frame_bg_dirty_ = false;
      if (frame_visible()) rebuild_frame_bg();
    }
    if (curve_) InvalidateRect(curve_, nullptr, FALSE);
    last_render_ms_ = GetTickCount64();
    render();
  }

  void notify() {
    if (on_changed) on_changed();
    hist_dirty_ = true;
    render_dirty_ = true;
    if (frame_visible()) frame_bg_dirty_ = true;
    if (!any_slider_dragging()) {
      flush_notify(true);
      return;
    }
    const ULONGLONG now = GetTickCount64();
    if (now - last_render_ms_ >= 16) {
      flush_notify(true);
    } else if (!render_timer_armed_ && root_) {
      SetTimer(root_, kTimerRender, 16, nullptr);
      render_timer_armed_ = true;
    }
  }

  void init_d3d() {
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, &fl, 1,
                                   D3D11_SDK_VERSION, &dev_, nullptr, &ctx_);
    if (FAILED(hr)) {
      hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                             D3D11_CREATE_DEVICE_BGRA_SUPPORT, &fl, 1,
                             D3D11_SDK_VERSION, &dev_, nullptr, &ctx_);
    }
    if (FAILED(hr)) return;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_dev;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    if (FAILED(dev_.As(&dxgi_dev)) || FAILED(dxgi_dev->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2; desc.SampleDesc.Count = 1;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(factory->CreateSwapChainForHwnd(dev_.Get(), canvas_, &desc, nullptr, nullptr, &sc_))) return;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> sc3;
    if (SUCCEEDED(sc_.As(&sc3))) {
      UINT sup = 0;
      if (SUCCEEDED(sc3->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709, &sup)) &&
          (sup & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) {
        sc3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
      }
    }
    static constexpr char kVS[] = R"(
      struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
      VSOut main(uint id : SV_VertexID) {
        float2 p[3] = { float2(-1,-1), float2(-1,3), float2(3,-1) };
        VSOut o; o.pos = float4(p[id],0,1); o.uv = float2((p[id].x+1)*0.5, 1-(p[id].y+1)*0.5); return o;
      })";
    static constexpr char kColor[] = R"(
      Texture2D tex0 : register(t0);
      Texture2D tex_bg : register(t1);
      Texture2D tex_cap : register(t2);
      Texture2D tex_hist : register(t3);
      Texture2D tex1 : register(t4);
      SamplerState smp0 : register(s0);
      cbuffer CB : register(b0) { float4 map0; float4 map1; float4 rect; float4 fbox; float4 fprm; float4 hrect; float4 uv0; float4 uv1; float4 lod; };
      float nits_to_pq(float nits) {
        float y = lod.w > 0.5 ? max(nits / 10000.0, 0.0) : saturate(nits / 10000.0);
        if (y <= 0.0) return 0.0;
        float ym = pow(y, 0.1593017578125);
        return pow((0.8359375 + 18.8515625 * ym) / (1.0 + 18.6875 * ym), 78.84375);
      }
      float pq_to_nits(float pq) {
        float p = max(pq, 0.0);
        if (p <= 0.0) return 0.0;
        float pm = pow(p, 1.0 / 78.84375);
        float num = max(pm - 0.8359375, 0.0);
        if (num <= 0.0) return 0.0;
        float den = 18.8515625 - 18.6875 * pm;
        if (den <= 0.0) return 3.4028234e38;
        return min(pow(max(num / den, 0.0), 1.0 / 0.1593017578125) * 10000.0, 3.4028234e38);
      }
      float3 to20(float3 c) {
        return float3(dot(c,float3(0.627403896,0.329283038,0.043313066)),
                      dot(c,float3(0.069097289,0.919540395,0.011362316)),
                      dot(c,float3(0.016391439,0.088013308,0.895595253)));
      }
      float3 to709(float3 c) {
        return float3(dot(c,float3(1.660491002,-0.587641139,-0.072849863)),
                      dot(c,float3(-0.124550475,1.132899897,-0.008349423)),
                      dot(c,float3(-0.018150763,-0.100578898,1.118729661)));
      }
      float3 to_ictcp(float3 r) {
        r = max(r, 0.0);
        float3 lms = float3(dot(r,float3(0.412109375,0.523925781,0.063964844)),
                            dot(r,float3(0.166748047,0.720458984,0.112792969)),
                            dot(r,float3(0.024169922,0.075439453,0.900390625)));
        float3 lp = float3(nits_to_pq(lms.x), nits_to_pq(lms.y), nits_to_pq(lms.z));
        return float3(0.5*lp.x+0.5*lp.y,
                      1.61376953125*lp.x-3.323486328125*lp.y+1.709716796875*lp.z,
                      4.378173828125*lp.x-4.24560546875*lp.y-0.132568359375*lp.z);
      }
      float3 from_ictcp(float3 ic) {
        float3 lp = saturate(float3(ic.x+0.008609037*ic.y+0.111029625*ic.z,
                                    ic.x-0.008609037*ic.y-0.111029625*ic.z,
                                    ic.x+0.560031336*ic.y-0.320627175*ic.z));
        float3 lms = float3(pq_to_nits(lp.x), pq_to_nits(lp.y), pq_to_nits(lp.z));
        return float3(dot(lms,float3(3.436606694,-2.50645212,0.06984542)),
                      dot(lms,float3(-0.79132956,1.98360045,-0.19227090)),
                      dot(lms,float3(-0.02594990,-0.09891371,1.12486361)));
      }
      float3 input20(float3 sampleRGB) {
        return lod.w > 0.5 ? clamp(sampleRGB * 128.0, -3.4028234e38, 3.4028234e38)
                           : max(to20(sampleRGB) * 80.0, 0.0);
      }
      float3 adjust20(float3 c20) {
        float p_n = map0.x, t_n = map0.y;
        float bias = clamp(map0.z, 0.005, 0.995), boost = max(map0.w, 0.0);
        float y = dot(c20, float3(0.2627, 0.6780, 0.0593));
        if (y <= 0.0) return lod.w > 0.5 ? c20 : float3(0,0,0);
        float y_out = y, dp = 0.0;
        {
          float P = nits_to_pq(p_n), T = nits_to_pq(t_n), x = nits_to_pq(y), y_pq = x;
          if (t_n > p_n) {
            float u = clamp(x / P, 0.0, 1.0);
            y_pq = x + (T - P) * (u / (((1.0/bias)-2.0)*(1.0-u)+1.0));
          } else if (x <= P) {
            float k = 1.0/bias - 2.0, A = T*k, Q = P + (T+x)*k, C = x*(k+1.0);
            float u = (2.0*C) / max(Q + sqrt(max(Q*Q - 4.0*A*C, 0.0)), 1e-6);
            y_pq = T * clamp(u, 0.0, 1.0);
          } else y_pq = max(x - (P - T), 0.0);
          dp = y_pq - x; y_out = pq_to_nits(y_pq);
        }
        float3 original = clamp(c20 * min(y_out / y, 3.4028234e38), -3.4028234e38, 3.4028234e38);
        float3 bounded = clamp(original, 0.0, 10000.0);
        float3 m = bounded;
        if (boost > 0.0 && dp > 0.0) {
          float3 ic = to_ictcp(m); float g = 1.0 + boost * 4.0 * dp; ic.yz *= g;
          float3 er = max(from_ictcp(ic), 0.0);
          float3 weights = float3(0.2627, 0.6780, 0.0593);
          float ey = dot(er, weights);
          if (ey > 0.0) m = min(er * (dot(m, weights) / ey), 10000.0);
        }
        return lod.w < 0.5 ? m : original + (m - bounded);
      }
    )";
    static const std::string kPS = std::string(kColor) + R"(
      float3 map_sc(float3 sampleRGB) {
        float3 sc = lod.w > 0.5 ? clamp(to709(sampleRGB) * 1.6, -65504.0, 65504.0) : sampleRGB;
        if (map1.x > 0.5 || map0.x <= 0.0 || map0.y == map0.x) return sc;
        float3 rgb = adjust20(input20(sampleRGB));
        if (lod.w < 0.5) return to709(rgb) / 80.0;
        float3 display = any(abs(rgb) > 1e38) ? to709(rgb / 80.0) : to709(rgb) / 80.0;
        return clamp(display, -65504.0, 65504.0);
      }
      float rounded_sdf(float2 p, float2 half_sz, float r) {
        float2 q = abs(p) - (half_sz - r);
        return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
      }
      float4 composite_hist(float2 screen_uv, float3 base_col) {
        if (hrect.z <= 0.0) return float4(base_col, 1.0);
        float2 huv = (screen_uv - hrect.xy) / hrect.zw;
        if (huv.x < 0.0 || huv.x > 1.0 || huv.y < 0.0 || huv.y > 1.0) return float4(base_col, 1.0);
        float4 hc = tex_hist.Sample(smp0, huv);
        float3 hrgb = max(hc.rgb, 0.0);
        float3 hlin = float3(hrgb.r > 0.0 ? pow(hrgb.r, 2.2) : 0.0,
                             hrgb.g > 0.0 ? pow(hrgb.g, 2.2) : 0.0,
                             hrgb.b > 0.0 ? pow(hrgb.b, 2.2) : 0.0) * (203.0 / 80.0);
        return float4(lerp(base_col, hlin, hc.a), 1.0);
      }
      // A half-footprint spans at most one texel. Encode its overlap
      // across the nearest texel boundary in a single bilinear tap.
      float2 areaTap(float2 mid, float2 span) {
        float2 edge = floor(mid + 0.5);
        return edge - 0.5 + clamp((mid - edge) / span + 0.5, 0.0, 1.0);
      }
      float4 areaSample(float2 uv) {
        uint tw, th; tex0.GetDimensions(tw, th);
        float2 sizePx = float2(tw, th);
        float2 footprint = fwidth(uv) * sizePx;
        float4 result = 0;
        if (max(footprint.x, footprint.y) <= 1.00001) {
          result = tex0.SampleLevel(smp0, uv, 0.0);
        } else {
          float2 span = clamp(footprint, 1.0, 2.0) * 0.5;
          float2 lo = areaTap(uv * sizePx - span * 0.5, span) / sizePx;
          float2 hi = areaTap(uv * sizePx + span * 0.5, span) / sizePx;
          result = 0.25 * (tex0.SampleLevel(smp0, lo, 0.0) + tex0.SampleLevel(smp0, hi, 0.0)
                       + tex0.SampleLevel(smp0, float2(lo.x, hi.y), 0.0)
                       + tex0.SampleLevel(smp0, float2(hi.x, lo.y), 0.0));
        }
        return result;
      }
      struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
      float4 main(VSOut inp) : SV_TARGET {
        if (lod.y > 0.5) {
          float4 c0 = areaSample(inp.uv * uv0.xy + uv0.zw);
          if (lod.x > 0.0) {
            float4 c1 = tex1.Sample(smp0, inp.uv * uv1.xy + uv1.zw);
            c0 = lerp(c0, c1, lod.x);
          }
          float a = saturate(c0.a);
          float3 mapped = map_sc(a > 0.0 ? c0.rgb / a : float3(0, 0, 0));
          if (lod.z > 0.5) {
            // Blend the rounded photo over the blurred background and shadow.
            float2 puv = inp.uv * rect.xy + rect.zw;
            float ia = max(map1.w, 0.1);
            float2 metric = float2(ia, 1.0);
            float2 half_sz = float2(0.5, 0.5) * metric;
            float rad = max(fprm.x / max(fbox.w, 0.01), 0.001);
            float d = rounded_sdf((puv - float2(0.5, 0.5)) * metric, half_sz, rad);
            float mask = fprm.x==0 ? 1.0 : 1.0 - smoothstep(-0.0018, 0.0018, d);
            return float4(mapped, mask * a);
          }
          // Lift straight RGB before compositing over black.
          return float4(mapped * a, 1.0);
        }
        float2 uv = inp.uv * rect.xy + rect.zw;
        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
          return composite_hist(inp.uv, float3(0, 0, 0));
        if (map1.y < 0.5) {
          float4 s = tex0.Sample(smp0, uv);
          return composite_hist(inp.uv, s.a > 0.0 ? map_sc(s.rgb / s.a) * saturate(s.a) : float3(0,0,0));
        }
        // Draw the background and shadow before the tiled photo and captions.
        float3 bg = tex_bg.Sample(smp0, float2(uv.x,fprm.x==0 ? (uv.y-(uv.y>=fbox.w ? 1-fbox.w : 0))/fbox.w : uv.y)).rgb;
        float2 bmin = fbox.xy;
        float2 bmax = fbox.xy + fbox.zw;
        float fa = max(map1.z, 0.1);
        float2 metric = float2(fa, 1.0);
        float2 half_sz = fbox.zw * 0.5 * metric;
        float2 p = (uv - (bmin + bmax) * 0.5) * metric;
        float rad = max(fprm.x, 0.001);
        float sig = max(fprm.y, 0.002);
        float d = rounded_sdf(p, half_sz, rad);
        float dist=max(d,0.0)/sig;
        if(fprm.y>0) bg*=pow(saturate(1-0.5*fprm.w*exp(-dist*(0.8+0.35*dist))),2.4);
        return float4(clamp(bg, -65504.0, 65504.0), 1.0);
      })";
    Microsoft::WRL::ComPtr<ID3DBlob> vsb, psb, eb;
    if (FAILED(D3DCompile(kVS, std::strlen(kVS), "vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsb, &eb))) return;
    if (FAILED(D3DCompile(kPS.data(), kPS.size(), "ps", nullptr, nullptr, "main", "ps_5_0", 0, 0, &psb, &eb))) return;
    dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs_);
    dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps_);
    static const std::string kScope = std::string(kColor) + R"(
      RWBuffer<uint> bins : register(u0);
      float4 readPixel(uint2 pos) {
        float4 s = tex0.Load(int3(pos, 0));
        float a = saturate(s.a);
        float3 rgb = input20(a > 0.0 ? s.rgb / a : float3(0,0,0));
        if (map0.x > 0.0 && map0.x != map0.y) rgb = adjust20(rgb);
        return float4(rgb, a);
      }
      [numthreads(1,1,1)]
      void probe() {
        uint4 v = asuint(readPixel(uint2(rect.xy)));
        bins[0] = v.x; bins[1] = v.y; bins[2] = v.z; bins[3] = v.w;
      }
      uint scopeMix(uint col, uint row) {
        uint h = col * 0x9E3779B9u + row * 0x85EBCA6Bu;
        h ^= h >> 16;
        h *= 0x7FEB352Du;
        h ^= h >> 15;
        h *= 0x846CA68Bu;
        return h ^ (h >> 16);
      }
      // Keep in sync with ScopeAxis::pixel.
      uint scopePixel(uint i, uint n, uint m, uint fraction, uint seed) {
        uint stride = n / m, rem = n % m;
        if (rem == 0u) return i * stride + ((fraction * stride) >> 16);
        uint span = n - m;
        uint drop = (seed >> 16) % (min(span, 0xffffffffu / m) + 1u);
        uint limit = min(drop, span - drop);
        uint f = seed & 65535u;
        uint phase = f * (n >> 16) + ((f * (n & 65535u)) >> 16);
        uint offset = (phase + n - i * drop % n + ((fraction * (limit + 1u)) >> 16)) % n;
        return i * stride + (i * rem + offset) / m;
      }
      #ifdef HISTOGRAM
      groupshared uint localBins[768];
      #endif
      void accumulatePixel(uint2 id) {
        if (any(id.xy >= uint2(rect.xy))) return;
        uint2 sampleId = id.xy + uint2(rect.zw);
        uint2 sourceSize = uint2(fbox.xy), sampleSize = uint2(fbox.zw);
        uint4 bounds = uint4(hrect);
        uint2 pos = sampleId;
        if (any(sourceSize != sampleSize)) {
          uint h = scopeMix(sampleId.x, sampleId.y);
          pos.x = scopePixel(sampleId.x, sourceSize.x, sampleSize.x, h & 65535u, scopeMix(sampleId.y, 726u));
          pos.y = scopePixel(sampleId.y, sourceSize.y, sampleSize.y, h >> 16, scopeMix(pos.x, 1726u));
        }
        if (any(pos < bounds.xy) || any(pos >= bounds.zw)) return;
        float4 value = readPixel(pos - uint2(fprm.xy));
        float3 rgb = value.rgb;
        float a = value.a;
        uint col = (pos.x * 1024u) / sourceSize.x;
        [unroll] for (uint c = 0; c < 3; ++c) {
          uint code = uint(saturate(nits_to_pq(rgb[c] * a)) * 1020.0);
          if (code == 1020u) code = 1023u;
          #ifdef HISTOGRAM
          InterlockedAdd(localBins[c * 256u + code / 4u], 1u);
          #else
          InterlockedAdd(bins[(c * 1024u + code) * 1024u + col], 1u);
          #endif
        }
      }
      [numthreads(16,8,1)]
      void main(uint3 id : SV_DispatchThreadID, uint lane : SV_GroupIndex) {
        #ifdef HISTOGRAM
        for (uint i = lane; i < 768u; i += 128u) localBins[i] = 0;
        GroupMemoryBarrierWithGroupSync();
        for (uint i = 0; i < 8u; ++i) accumulatePixel(uint2((id.x / 16u) * 128u + id.x % 16u + i * 16u, id.y));
        GroupMemoryBarrierWithGroupSync();
        for (uint i = lane; i < 768u; i += 128u)
          if (localBins[i]) InterlockedAdd(bins[i], localBins[i]);
        #else
        accumulatePixel(id.xy);
        #endif
      })";
    const D3D_SHADER_MACRO histDefines[] = {{"HISTOGRAM", "1"}, {nullptr, nullptr}};
    for (bool wave : {false, true}) {
      Microsoft::WRL::ComPtr<ID3DBlob> cs;
      if (SUCCEEDED(D3DCompile(kScope.data(), kScope.size(), "scope", wave ? nullptr : histDefines,
                               nullptr, "main", "cs_5_0", 0, 0, &cs, &eb)))
        dev_->CreateComputeShader(cs->GetBufferPointer(), cs->GetBufferSize(), nullptr, &scope_cs_[wave]);
    }
    Microsoft::WRL::ComPtr<ID3DBlob> probe;
    if (SUCCEEDED(D3DCompile(kScope.data(), kScope.size(), "probe", nullptr, nullptr, "probe",
                             "cs_5_0", 0, 0, &probe, &eb)))
      dev_->CreateComputeShader(probe->GetBufferPointer(), probe->GetBufferSize(), nullptr, &probe_cs_);
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    dev_->CreateSamplerState(&sd, &smp_);
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = sizeof(ShaderCB); bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    dev_->CreateBuffer(&bd, nullptr, &cb_);
    resize_swapchain();
  }

  void resize_swapchain() {
    if (!sc_ || !canvas_) return;
    RECT rc{}; GetClientRect(canvas_, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    if (!ctx_ || !gpu_error_.empty()) return;
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    rtv_.Reset();
    if (FAILED(sc_->ResizeBuffers(0, static_cast<UINT>(rc.right), static_cast<UINT>(rc.bottom),
                       DXGI_FORMAT_R16G16B16A16_FLOAT, 0))) {
      if (on_error) on_error(L"Failed to resize HDR preview");
      return;
    }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> bb;
    if (SUCCEEDED(sc_->GetBuffer(0, IID_PPV_ARGS(&bb)))) dev_->CreateRenderTargetView(bb.Get(), nullptr, &rtv_);
  }

  template<class T>
  bool upload_level_tiles(uint32_t w, uint32_t h, const std::vector<T>& rgba, MipTexLevel& out) {
    constexpr uint32_t kMaxTex = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    out.width = w; out.height = h;
    out.cols = hdrbridge::preview::split_texture_axis(w, kMaxTex);
    out.rows = hdrbridge::preview::split_texture_axis(h, kMaxTex);
    out.textures.reserve(out.cols.size() * out.rows.size());
    for (const auto& y : out.rows) {
      for (const auto& x : out.cols) {
        TileTex tt{{x, y}, {}};
        D3D11_TEXTURE2D_DESC td{};
        td.Width = x.sample_length; td.Height = y.sample_length;
        td.MipLevels = 1; td.ArraySize = 1;
        td.Format = fp32_ ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const T* ptr = rgba.data() + (static_cast<size_t>(y.sample_offset) * w + x.sample_offset) * 4u;
        D3D11_SUBRESOURCE_DATA init{ptr, UINT(w * 4u * sizeof(T)), 0};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        // Some drivers truncate source row pitches above the maximum texture width.
        // Repack wide, horizontally tiled uploads in bounded strips.
        if (init.SysMemPitch >= 256u * 1024u && td.Width < w) {
          td.Usage = D3D11_USAGE_DEFAULT;
          if (FAILED(dev_->CreateTexture2D(&td, nullptr, &tex))) return false;
          const UINT pitch = td.Width * 4u * sizeof(T);
          const UINT rows = std::min(td.Height, std::max(1u, (4u << 20) / pitch));
          std::vector<T> strip(size_t(rows) * td.Width * 4);
          for (UINT top = 0; top < td.Height; top += rows) {
            const UINT n = std::min(td.Height - top, rows);
            for (UINT row = 0; row < n; ++row)
              std::memcpy(strip.data() + size_t(row) * td.Width * 4, ptr + size_t(top + row) * w * 4, pitch);
            D3D11_BOX box{0, top, 0, td.Width, top + n, 1};
            ctx_->UpdateSubresource(tex.Get(), 0, &box, strip.data(), pitch, 0);
          }
        } else if (FAILED(dev_->CreateTexture2D(&td, &init, &tex))) return false;
        if (FAILED(dev_->CreateShaderResourceView(tex.Get(), nullptr, &tt.srv))) {
          return false;
        }
        out.textures.push_back(std::move(tt));
      }
    }
    return true;
  }

  template<class T>
  void upload_texture(const std::vector<T>& rgba, uint32_t w, uint32_t h,
                      std::vector<hdrbridge::preview::MipLevel>& mips) {
    srv_.Reset(); levels_.clear(); level_extents_.clear();
    upload_error_.clear();
    if (!gpu_error_.empty()) {
      if (on_error) on_error(gpu_error_);
      return;
    }
    if (!dev_ || !w || !h || rgba.empty()) return;
    MipTexLevel base;
    if (!upload_level_tiles(w, h, rgba, base)) {
      upload_error_ = L"Failed to upload preview texture to GPU";
      if (on_error) on_error(upload_error_);
      return;
    }
    if (base.textures.size() == 1) srv_ = base.textures[0].srv;
    levels_.push_back(std::move(base));
    level_extents_.push_back({w, h});
    // Use background-generated mip levels; do not block the UI thread building them.
    for (auto& m : mips) {
      MipTexLevel lvl;
      if (!upload_level_tiles(m.width, m.height, m.pixels<T>(), lvl)) break;
      if (!srv_ && lvl.textures.size() == 1) srv_ = lvl.textures[0].srv;
      level_extents_.push_back({m.width, m.height});
      levels_.push_back(std::move(lvl));
    }
    mips.clear();
  }

  void ensure_frame_overlay() {
    if (overlay_ready_ || !dev_ || !img_w_ || !img_h_ || frame_font_path_.empty()) return;
    overlay_ready_ = true;
    cap_srv_.Reset();
    // Full native resolution (capped only so padded frame stays within D3D11 16384 limit).
    const uint32_t max_src = std::min<uint32_t>(std::max(img_w_, img_h_), 13000u);
    frame_ov_ = hdrbridge::render_preview_frame_overlay(
        img_w_, img_h_, exif_, xmp_, frame_font_path_, frame_logo_dir_, max_src, frame_options_);
    if (!frame_ov_.width || !frame_ov_.height || frame_ov_.text_alpha.empty()) return;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = frame_ov_.width; td.Height = UINT(frame_ov_.text_alpha.size()/(2*frame_ov_.width));
    cap_scale_=float(frame_ov_.height)/td.Height;
    td.MipLevels = 0; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    if (SUCCEEDED(dev_->CreateTexture2D(&td, nullptr, &tex))) {
      ctx_->UpdateSubresource(tex.Get(), 0, nullptr, frame_ov_.text_alpha.data(), 2*frame_ov_.width, 0);
      D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
      srvd.Format = DXGI_FORMAT_R8G8_UNORM;
      srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
      srvd.Texture2D.MipLevels = static_cast<UINT>(-1);
      srvd.Texture2D.MostDetailedMip = 0;
      if (SUCCEEDED(dev_->CreateShaderResourceView(tex.Get(), &srvd, &cap_srv_))) {
        ctx_->GenerateMips(cap_srv_.Get());
        std::vector<uint8_t>().swap(frame_ov_.text_alpha);
      }
    }
  }

  struct ScopeBuffers {
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> uav;
    Microsoft::WRL::ComPtr<ID3D11Buffer> buffer, read;
  } scope_buffers_[2];
  bool ensure_buffers(ScopeBuffers& buffers, UINT elements) {
    if (!buffers.uav) {
      D3D11_BUFFER_DESC desc{};
      desc.ByteWidth = elements * sizeof(uint32_t);
      desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
      D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
      view.Format = DXGI_FORMAT_R32_UINT;
      view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
      view.Buffer.NumElements = elements;
      if (FAILED(dev_->CreateBuffer(&desc, nullptr, buffers.buffer.ReleaseAndGetAddressOf()))) return false;
      desc.BindFlags = 0;
      desc.Usage = D3D11_USAGE_STAGING;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      if (FAILED(dev_->CreateBuffer(&desc, nullptr, buffers.read.ReleaseAndGetAddressOf())) ||
          FAILED(dev_->CreateUnorderedAccessView(buffers.buffer.Get(), &view, &buffers.uav))) return false;
    }
    return true;
  }

  std::array<float, 4> adjustment_key() const {
    const float ref = finite_float(ref_peak());
    return {ref, bypass_lift_ || mode_ == "identity" ? ref : finite_float(eff_target()),
            float(bias_), bypass_color_ ? 0.f : float(color_boost_)};
  }

  bool update_scope() {
    using Scope = hdrbridge::preview::RgbScope;
    auto& buffers = scope_buffers_[waveform_];
    if (!scope_cs_[waveform_] || levels_.empty() || !cb_) return false;
    const auto key = adjustment_key();
    if (scope_.matches(key, scope_resolution_, waveform_)) return true;
    if (!ensure_buffers(buffers, waveform_ ? Scope::count : Scope::bins)) return false;
    const UINT zeros[4]{};
    ctx_->ClearUnorderedAccessViewUint(buffers.uav.Get(), zeros);
    ctx_->CSSetShader(scope_cs_[waveform_].Get(), nullptr, 0);
    ctx_->CSSetUnorderedAccessViews(0, 1, buffers.uav.GetAddressOf(), nullptr);
    ctx_->CSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const auto grid = hdrbridge::preview::ScopeGrid::make(img_w_, img_h_, scope_resolution_);
    bool ok = true;
    for (const auto& tex : levels_.front().textures) {
      const auto& [x,y] = tex.tile;
      const unsigned sx = grid.x.first(x.offset), sy = grid.y.first(y.offset);
      const unsigned nx = grid.x.end(x.offset + x.length) - sx, ny = grid.y.end(y.offset + y.length) - sy;
      if (!nx || !ny) continue;
      if (FAILED(ctx_->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) { ok = false; break; }
      auto* cb = static_cast<ShaderCB*>(mapped.pData);
      std::copy(key.begin(), key.end(), cb->map0);
      cb->rect[0] = float(nx); cb->rect[1] = float(ny);
      cb->rect[2] = float(sx); cb->rect[3] = float(sy);
      cb->fbox[0] = float(grid.x.length); cb->fbox[1] = float(grid.y.length);
      cb->fbox[2] = float(grid.x.size); cb->fbox[3] = float(grid.y.size);
      cb->fprm[0] = float(x.sample_offset); cb->fprm[1] = float(y.sample_offset);
      cb->hrect[0] = float(x.offset); cb->hrect[1] = float(y.offset);
      cb->hrect[2] = float(x.offset + x.length); cb->hrect[3] = float(y.offset + y.length);
      cb->lod[3] = fp32_ ? 1.f : 0.f;
      ctx_->Unmap(cb_.Get(), 0);
      ctx_->CSSetShaderResources(0, 1, tex.srv.GetAddressOf());
      const unsigned groupWidth = waveform_ ? 16 : 128;
      ctx_->Dispatch((nx + groupWidth - 1) / groupWidth, (ny + 7) / 8, 1);
    }
    ID3D11ShaderResourceView* noSrv = nullptr;
    ID3D11UnorderedAccessView* noUav = nullptr;
    ctx_->CSSetShaderResources(0, 1, &noSrv);
    ctx_->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
    if (!ok) return false;
    ctx_->CopyResource(buffers.read.Get(), buffers.buffer.Get());
    if (FAILED(ctx_->Map(buffers.read.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
    scope_.update(static_cast<const uint32_t*>(mapped.pData), grid.x.size * grid.y.size, key, scope_resolution_, waveform_);
    ctx_->Unmap(buffers.read.Get(), 0);
    return true;
  }

  void ensure_hist_texture() {
    if (!dev_ || !show_hist_ || fullscreen_) return;
    if (!hist_dirty_ && hist_srv_) return;
    hist_dirty_ = false;
    hist_srv_.Reset();
    has_hist_ = update_scope();
    if (!has_hist_) return;
    const int hw = std::max(64, MulDiv(236, dpi_, 96));
    const int hh = std::max(40, MulDiv(140, dpi_, 96));
    std::vector<uint32_t> px(static_cast<size_t>(hw) * hh, 0);
    {
      Gdiplus::Bitmap bmp(hw, hh, hw * 4, PixelFormat32bppARGB, reinterpret_cast<BYTE*>(px.data()));
      Gdiplus::Graphics g(&bmp);
      RECT rc{0, 0, hw, hh};
      draw_histogram_gp(g, rc);
    }
    apply_scope_labels(px, hw, hh);
    hist_srv_ = overlay_texture(px, hw, hh);
    hist_w_ = hw; hist_h_ = hh;
  }

  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> overlay_texture(std::vector<uint32_t>& px, int hw, int hh) {
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    // GDI+ ARGB (BGRA bytes) -> DXGI_FORMAT_R8G8B8A8_UNORM (RGBA bytes)
    for (auto& v : px) {
      const uint32_t a = (v >> 24) & 0xFF, r = (v >> 16) & 0xFF, gr = (v >> 8) & 0xFF, b = v & 0xFF;
      v = (a << 24) | (b << 16) | (gr << 8) | r;
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = hw; td.Height = hh; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{px.data(), static_cast<UINT>(hw * 4), 0};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    if (SUCCEEDED(dev_->CreateTexture2D(&td, &init, &tex))) {
      dev_->CreateShaderResourceView(tex.Get(), nullptr, &view);
    }
    return view;
  }

  void draw_preview_error(const wchar_t* message) {
    RECT rc{};
    GetClientRect(canvas_, &rc);
    if (HDC dc = GetDC(canvas_)) {
      FillRect(dc, &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, RGB(230, 120, 120));
      HGDIOBJ old = label_font_ ? SelectObject(dc, label_font_) : nullptr;
      DrawTextW(dc, message, -1, &rc, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
      if (old) SelectObject(dc, old);
      ReleaseDC(canvas_, dc);
    }
  }

  struct Probe {
    unsigned x, y;
    std::array<float, 4> adjustment;
    bool operator==(const Probe&) const = default;
  };
  std::optional<POINT> cursor_, pinned_;
  struct ProbeSlot {
    ScopeBuffers buffers;
    std::optional<Probe> pending;
  };
  std::array<ProbeSlot, 2> probe_slots_;
  unsigned latest_slot_ = 0;
  bool probe_timer_ = false;
  std::chrono::steady_clock::time_point last_probe_{};
  std::optional<Probe> shown_probe_;
  Microsoft::WRL::ComPtr<ID3D11ComputeShader> probe_cs_;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> marker_srv_;
  int marker_size_ = 0;
  std::optional<std::array<float,4>> reading_;
  struct PhotoRect { float x, y, w, h, radius; } photo_{};

  void set_probe_timer(bool active) {
    if (active == probe_timer_ || !canvas_) return;
    if (active) probe_timer_ = SetTimer(canvas_, kTimerProbe, USER_TIMER_MINIMUM, nullptr) != 0;
    else {
      KillTimer(canvas_, kTimerProbe);
      probe_timer_ = false;
    }
  }

  void stop_probe_reads() {
    set_probe_timer(false);
    for (auto& slot : probe_slots_) slot.pending.reset();
  }

  void clear_probe() {
    stop_probe_reads();
    cursor_.reset();
    pinned_.reset();
    last_probe_ = {};
    shown_probe_.reset();
    set_reading({});
  }

  RECT scope_box() const {
    if (!show_hist_ || !hist_srv_) return {};
    RECT rc{}; GetClientRect(canvas_, &rc);
    const int pad = MulDiv(10, dpi_, 96);
    const LONG left = std::max(0L, rc.right - hist_w_ - pad);
    return {left, pad, left + hist_w_, pad + hist_h_};
  }

  bool inside_photo(float u, float v) const {
    if (u < 0 || v < 0 || u >= 1 || v >= 1) return false;
    if (photo_.radius <= 0) return true;
    const float x = std::max(0.f, photo_.radius - std::min(u, 1-u) * std::max(.1f, float(img_w_)/img_h_));
    const float y = std::max(0.f, photo_.radius - std::min(v, 1-v));
    return x*x + y*y <= photo_.radius * photo_.radius;
  }

  std::optional<POINT> image_pixel(POINT pt) const {
    if (photo_.w <= 0 || photo_.h <= 0 || !img_w_ || !img_h_) return {};
    const float u = (pt.x + .5f - photo_.x) / photo_.w;
    const float v = (pt.y + .5f - photo_.y) / photo_.h;
    if (!inside_photo(u, v)) return {};
    return POINT{LONG(u * img_w_), LONG(v * img_h_)};
  }

  std::optional<Probe> current_probe() const {
    if (!show_probe_ || fullscreen_ || levels_.empty() || !probe_cs_) return {};
    auto pos = pinned_;
    if (pos && !inside_photo((pos->x + .5f) / img_w_, (pos->y + .5f) / img_h_)) return {};
    if (!pos && cursor_) pos = image_pixel(*cursor_);
    if (!pos) return {};
    return Probe{unsigned(pos->x), unsigned(pos->y), adjustment_key()};
  }

  void set_reading(std::optional<std::array<float,4>> value) {
    if (reading_ == value) return;
    reading_ = value;
    if (probe_row_) InvalidateRect(probe_row_, nullptr, FALSE);
  }

  void draw_probe(HDC dc, RECT rc) const {
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bitmap = mem ? CreateCompatibleBitmap(dc, rc.right, rc.bottom) : nullptr;
    HGDIOBJ old = bitmap ? SelectObject(mem, bitmap) : nullptr;
    if (old) {
      paint_probe(mem, rc);
      BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
      SelectObject(mem, old);
    } else paint_probe(dc, rc);
    if (bitmap) DeleteObject(bitmap);
    if (mem) DeleteDC(mem);
  }

  void paint_probe(HDC dc, RECT rc) const {
    const int saved = SaveDC(dc);
    SetDCBrushColor(dc, RGB(20,20,20));
    FillRect(dc, &rc, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    if (reading_) {
      const auto& [r,g,b,a] = *reading_;
      const double values[]{r,g,b,.2627*r+.6780*g+.0593*b,a};
      const COLORREF colors[]{RGB(255,133,133),RGB(128,229,162),RGB(130,186,255),
                              RGB(237,242,250),RGB(196,204,216)};
      SelectObject(dc, font_);
      SetBkMode(dc, TRANSPARENT);
      const int count = a < 1 ? 5 : 4;
      std::wstring fields[5];
      int widths[5]{}, total = 0;
      for (int i = 0; i < count; ++i) {
        double v = values[i], m = std::abs(v);
        auto number = m >= 1e6 || (m > 0 && m < .001) ? std::format(L"{:.2e}", v)
            : std::format(L"{:.{}f}", v, m < 1 ? 3 : m < 100 ? 2 : m < 10000 ? 1 : 0);
        fields[i] = std::format(L"{} {}{}", L"RGBYA"[i], number, i == 3 ? L" nit" : L"");
        SIZE size{};
        GetTextExtentPoint32W(dc, fields[i].c_str(), int(fields[i].size()), &size);
        widths[i] = std::max(MulDiv(i == 3 ? 90 : 72, dpi_, 96), int(size.cx) + MulDiv(6, dpi_, 96));
        total += widths[i];
      }
      if (total > rc.right && plot_font_) {
        SelectObject(dc, plot_font_);
        total = 0;
        for (int i = 0; i < count; ++i) {
          SIZE size{};
          GetTextExtentPoint32W(dc, fields[i].c_str(), int(fields[i].size()), &size);
          widths[i] = int(size.cx) + MulDiv(4, dpi_, 96);
          total += widths[i];
        }
      }
      rc.left = (rc.right - total)/2;
      for (int i = 0; i < count; ++i) {
        rc.right = rc.left + widths[i];
        SetTextColor(dc, colors[i]);
        DrawTextW(dc, fields[i].c_str(), -1, &rc, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        rc.left = rc.right;
      }
    }
    RestoreDC(dc, saved);
  }

  void request_probe(bool presenting = false) {
    const auto next = current_probe();
    if (!next) {
      stop_probe_reads();
      shown_probe_.reset();
      if ((cursor_ || pinned_) && img_w_ && show_probe_ && !fullscreen_) set_reading(std::array<float,4>{0,0,0,1});
      else set_reading({});
      return;
    }
    // Read the newest available result without waiting for either GPU copy.
    for (unsigned index : {latest_slot_, latest_slot_ ^ 1u}) {
      auto& slot = probe_slots_[index];
      if (!slot.pending) continue;
      D3D11_MAPPED_SUBRESOURCE mapped{};
      HRESULT hr = ctx_->Map(slot.buffers.read.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
      if (hr == DXGI_ERROR_WAS_STILL_DRAWING) continue;
      const Probe done = *slot.pending;
      slot.pending.reset();
      if (FAILED(hr)) {
        stop_probe_reads();
        return;
      }
      std::array<float,4> rgba;
      std::memcpy(rgba.data(), mapped.pData, sizeof(rgba));
      ctx_->Unmap(slot.buffers.read.Get(), 0);
      if (index == latest_slot_) probe_slots_[index ^ 1u].pending.reset();
      if (!pinned_ || (next->x == done.x && next->y == done.y)) {
        set_reading(rgba);
        shown_probe_ = done;
      }
      break;
    }
    if (shown_probe_ == next) {
      stop_probe_reads();
      return;
    }
    if (probe_slots_[latest_slot_].pending == next) return;
    auto& slot = probe_slots_[latest_slot_ ^ 1u];
    if (slot.pending) return;
    const auto now = std::chrono::steady_clock::now();
    if (!presenting && now - last_probe_ < std::chrono::milliseconds(12)) {
      set_probe_timer(true);
      return;
    }
    if (!submit_probe(slot.buffers, *next, presenting)) {
      stop_probe_reads();
      return;
    }
    latest_slot_ ^= 1u;
    slot.pending = next;
    last_probe_ = now;
    set_probe_timer(true);
  }

  bool submit_probe(ScopeBuffers& buffers, const Probe& next, bool presenting) {
    if (!ensure_buffers(buffers, 4)) return false;
    for (const auto& tex : levels_.front().textures) {
      const auto& [x,y] = tex.tile;
      if (next.x - x.offset >= x.length || next.y - y.offset >= y.length) continue;
      D3D11_MAPPED_SUBRESOURCE mapped{};
      if (FAILED(ctx_->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
      auto* cb = static_cast<ShaderCB*>(mapped.pData);
      std::copy(next.adjustment.begin(), next.adjustment.end(), cb->map0);
      cb->rect[0] = float(next.x - x.sample_offset);
      cb->rect[1] = float(next.y - y.sample_offset);
      cb->lod[3] = fp32_ ? 1.f : 0.f;
      ctx_->Unmap(cb_.Get(), 0);
      ctx_->CSSetConstantBuffers(0, 1, cb_.GetAddressOf());
      ctx_->CSSetShader(probe_cs_.Get(), nullptr, 0);
      ctx_->CSSetShaderResources(0, 1, tex.srv.GetAddressOf());
      ctx_->CSSetUnorderedAccessViews(0, 1, buffers.uav.GetAddressOf(), nullptr);
      ctx_->Dispatch(1, 1, 1);
      ID3D11ShaderResourceView* noSrv = nullptr;
      ID3D11UnorderedAccessView* noUav = nullptr;
      ctx_->CSSetShaderResources(0, 1, &noSrv);
      ctx_->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
      ctx_->CopyResource(buffers.read.Get(), buffers.buffer.Get());
      if (!presenting) ctx_->Flush();
      return true;
    }
    return false;
  }

  void render() {
    if (!canvas_) return;
    if (!gpu_error_.empty()) return draw_preview_error(gpu_error_.c_str());
    if (!ctx_ || !rtv_) return draw_preview_error(L"HDR preview unavailable");
    RECT rc{}; GetClientRect(canvas_, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    if (show_hist_ && !fullscreen_) ensure_hist_texture();
    const float bgc[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    ctx_->OMSetRenderTargets(1, rtv_.GetAddressOf(), nullptr);
    ctx_->ClearRenderTargetView(rtv_.Get(), bgc);
    if ((srv_ || !levels_.empty()) && img_w_ && img_h_) {
      D3D11_VIEWPORT vp{0, 0, static_cast<float>(rc.right), static_cast<float>(rc.bottom), 0, 1};
      ctx_->RSSetViewports(1, &vp);
      const bool framed = frame_visible();
      const float fs = fitted_scale(rc);
      const float sc = fit_ ? fs : zoom_;
      const float dw = img_w_ * sc, dh = img_h_ * sc * frame_ratio();
      const float dx = (vp.Width - dw) * 0.5f + pan_x_;
      const float dy = (vp.Height - dh) * 0.5f + pan_y_;
      const float us = vp.Width / std::max(1.0f, dw);
      const float vs = vp.Height / std::max(1.0f, dh);
      const float uo = -dx / std::max(1.0f, dw);
      const float vo = -dy / std::max(1.0f, dh);
      D3D11_MAPPED_SUBRESOURCE ms{};
      if (SUCCEEDED(ctx_->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        auto* cb = static_cast<ShaderCB*>(ms.pData);
        cb->map0[0] = static_cast<float>(ref_peak());
        cb->map0[1] = finite_float(eff_target());
        cb->map0[2] = static_cast<float>(bias_);
        cb->map0[3] = bypass_color_ ? 0.0f : static_cast<float>(color_boost_);
        cb->map1[0] = (bypass_lift_ || mode_ == "identity") ? 1.0f : 0.0f;
        cb->map1[1] = framed ? 1.0f : 0.0f;
        cb->map1[2] = (framed && frame_ov_.height > 0)
            ? static_cast<float>(frame_ov_.width) / static_cast<float>(frame_ov_.height)
            : static_cast<float>(img_w_) / static_cast<float>(img_h_);
        cb->map1[3] = static_cast<float>(img_w_) / static_cast<float>(img_h_);
        cb->rect[0] = us; cb->rect[1] = vs; cb->rect[2] = uo; cb->rect[3] = vo;
        if (frame_ov_.width > 0 && frame_ov_.height > 0) {
          cb->fbox[0] = frame_ov_.ox_norm; cb->fbox[1] = frame_ov_.oy_norm;
          cb->fbox[2] = frame_ov_.w_norm; cb->fbox[3] = frame_ov_.h_norm;
          cb->fprm[0] = frame_ov_.radius_norm; cb->fprm[1] = frame_ov_.shadow_sigma_norm;
          cb->fprm[2] = cap_srv_ ? 1.0f : 0.0f;
        } else {
          const float hf = 1.0f / 1.185f;
          cb->fbox[0] = (1.0f - hf) * 0.5f; cb->fbox[1] = 0.04f * hf;
          cb->fbox[2] = hf; cb->fbox[3] = hf;
          cb->fprm[0] = 0.013f * hf; cb->fprm[1] = 0.025f * hf;
          cb->fprm[2] = 0.0f;
        }
        cb->fprm[3] = hdrbridge::frame::strength;
        if (show_hist_ && !fullscreen_ && hist_srv_ && hist_w_ > 0 && hist_h_ > 0) {
          const float pad = static_cast<float>(MulDiv(10, dpi_, 96));
          const float hw = static_cast<float>(hist_w_);
          const float hh = static_cast<float>(hist_h_);
          cb->hrect[0] = std::max(0.0f, vp.Width - hw - pad) / vp.Width;
          cb->hrect[1] = pad / vp.Height;
          cb->hrect[2] = hw / vp.Width;
          cb->hrect[3] = hh / vp.Height;
        } else {
          cb->hrect[0] = cb->hrect[1] = cb->hrect[2] = cb->hrect[3] = 0.0f;
        }
        cb->uv0[0] = cb->uv0[1] = 1.0f; cb->uv0[2] = cb->uv0[3] = 0.0f;
        cb->uv1[0] = cb->uv1[1] = 1.0f; cb->uv1[2] = cb->uv1[3] = 0.0f;
        cb->lod[0] = cb->lod[1] = cb->lod[2] = 0.0f; cb->lod[3] = fp32_ ? 1.0f : 0.0f;
        ctx_->Unmap(cb_.Get(), 0);
      }
      ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      ctx_->VSSetShader(vs_.Get(), nullptr, 0);
      ctx_->PSSetShader(ps_.Get(), nullptr, 0);
      ctx_->PSSetConstantBuffers(0, 1, cb_.GetAddressOf());
      ctx_->PSSetSamplers(0, 1, smp_.GetAddressOf());
      auto ensure_alpha_blend = [&]() {
        if (!hist_blend_) {
          D3D11_BLEND_DESC bdesc{};
          bdesc.RenderTarget[0].BlendEnable = TRUE;
          bdesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
          bdesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
          bdesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
          bdesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
          bdesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
          bdesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
          bdesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
          dev_->CreateBlendState(&bdesc, &hist_blend_);
        }
      };
      auto draw_tiled_layer = [&](float layer_dx, float layer_dy, float layer_sc_x, float layer_sc_y,
                                  bool rounded_frame_fg, float fbox_ox, float fbox_oy, float fbox_w, float fbox_h,
                                  float f_rad, float f_sig) {
        const float sel_sc = std::max(layer_sc_x, layer_sc_y);
        const auto sel = hdrbridge::preview::select_trilinear_levels(img_w_, img_h_, sel_sc, level_extents_);
        const auto& l0 = levels_[sel.level0];
        const auto& l1 = levels_[sel.level1];
        const auto xs = hdrbridge::preview::trilinear_axis_spans(img_w_, l0.width, l0.cols, l1.width, l1.cols, sel.blend);
        const auto ys = hdrbridge::preview::trilinear_axis_spans(img_h_, l0.height, l0.rows, l1.height, l1.rows, sel.blend);
        const float sx0 = layer_sc_x * (static_cast<float>(img_w_) / l0.width);
        const float sy0 = layer_sc_y * (static_cast<float>(img_h_) / l0.height);
        const float sx1 = layer_sc_x * (static_cast<float>(img_w_) / l1.width);
        const float sy1 = layer_sc_y * (static_cast<float>(img_h_) / l1.height);
        const float full_w = std::max(1.0f, static_cast<float>(img_w_) * layer_sc_x);
        const float full_h = std::max(1.0f, static_cast<float>(img_h_) * layer_sc_y);
        if (rounded_frame_fg) {
          ensure_alpha_blend();
          if (hist_blend_) ctx_->OMSetBlendState(hist_blend_.Get(), nullptr, 0xFFFFFFFFu);
        }
        // Assign pixel centers to exactly one tile and clip viewport to screen bounds.
        const auto pixel_edge = [](float edge) { return std::ceil(edge - 0.5f); };
        for (const auto& ry : ys) {
          const float top = std::max(0.0f, pixel_edge(layer_dy + static_cast<float>(ry.base_start * layer_sc_y)));
          const float bottom = std::min(vp.Height, pixel_edge(layer_dy + static_cast<float>(ry.base_end * layer_sc_y)));
          if (bottom <= top) continue;
          for (const auto& rx : xs) {
            const float left = std::max(0.0f, pixel_edge(layer_dx + static_cast<float>(rx.base_start * layer_sc_x)));
            const float right = std::min(vp.Width, pixel_edge(layer_dx + static_cast<float>(rx.base_end * layer_sc_x)));
            if (right <= left) continue;
            const auto& t0 = l0.textures[ry.tile0 * l0.cols.size() + rx.tile0];
            const auto& t1 = l1.textures[ry.tile1 * l1.cols.size() + rx.tile1];
            const D3D11_VIEWPORT tvp{left, top, right - left, bottom - top, 0.0f, 1.0f};
            ctx_->RSSetViewports(1, &tvp);
            const float sw0 = static_cast<float>(t0.tile.x.sample_length) * sx0;
            const float sh0 = static_cast<float>(t0.tile.y.sample_length) * sy0;
            const float sw1 = static_cast<float>(t1.tile.x.sample_length) * sx1;
            const float sh1 = static_cast<float>(t1.tile.y.sample_length) * sy1;
            D3D11_MAPPED_SUBRESOURCE ms2{};
            if (SUCCEEDED(ctx_->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms2))) {
              auto* cb = static_cast<ShaderCB*>(ms2.pData);
              cb->map0[0] = static_cast<float>(ref_peak());
              cb->map0[1] = finite_float(eff_target());
              cb->map0[2] = static_cast<float>(bias_);
              cb->map0[3] = bypass_color_ ? 0.0f : static_cast<float>(color_boost_);
              cb->map1[0] = (bypass_lift_ || mode_ == "identity") ? 1.0f : 0.0f;
              cb->map1[1] = 0.0f;
              cb->map1[2] = static_cast<float>(img_w_) / static_cast<float>(img_h_);
              cb->map1[3] = cb->map1[2];
              cb->rect[0] = tvp.Width / full_w;
              cb->rect[1] = tvp.Height / full_h;
              cb->rect[2] = (left - layer_dx) / full_w;
              cb->rect[3] = (top - layer_dy) / full_h;
              cb->fbox[0] = fbox_ox; cb->fbox[1] = fbox_oy;
              cb->fbox[2] = fbox_w; cb->fbox[3] = fbox_h;
              cb->fprm[0] = f_rad; cb->fprm[1] = f_sig;
              cb->fprm[2] = 0.0f; cb->fprm[3] = 0.0f;
              cb->hrect[0] = cb->hrect[1] = cb->hrect[2] = cb->hrect[3] = 0.0f;
              cb->uv0[0] = tvp.Width / sw0;
              cb->uv0[1] = tvp.Height / sh0;
              cb->uv0[2] = (left - (layer_dx + static_cast<float>(t0.tile.x.sample_offset) * sx0)) / sw0;
              cb->uv0[3] = (top - (layer_dy + static_cast<float>(t0.tile.y.sample_offset) * sy0)) / sh0;
              cb->uv1[0] = tvp.Width / sw1;
              cb->uv1[1] = tvp.Height / sh1;
              cb->uv1[2] = (left - (layer_dx + static_cast<float>(t1.tile.x.sample_offset) * sx1)) / sw1;
              cb->uv1[3] = (top - (layer_dy + static_cast<float>(t1.tile.y.sample_offset) * sy1)) / sh1;
              cb->lod[0] = sel.blend; cb->lod[1] = 1.0f; cb->lod[2] = rounded_frame_fg ? 1.0f : 0.0f; cb->lod[3] = fp32_ ? 1.0f : 0.0f;
              ctx_->Unmap(cb_.Get(), 0);
            }
            ID3D11ShaderResourceView* srvs[5] = {
                t0.srv.Get(), bg_srv_ ? bg_srv_.Get() : t0.srv.Get(),
                cap_srv_ ? cap_srv_.Get() : t0.srv.Get(),
                hist_srv_ ? hist_srv_.Get() : t0.srv.Get(),
                t1.srv.Get()};
            ctx_->PSSetShaderResources(0, 5, srvs);
            ctx_->Draw(3, 0);
          }
        }
        if (rounded_frame_fg) ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        ctx_->RSSetViewports(1, &vp);
      };
      auto draw_overlays = [&]() {
        if (fullscreen_) return;
        if (show_probe_) request_probe(true);
        const bool draw_scope = show_hist_ && hist_srv_ && hist_w_ > 0 && hist_h_ > 0;
        if (!draw_scope && !pinned_) return;
        const float pad = static_cast<float>(MulDiv(10, dpi_, 96));
        D3D11_VIEWPORT hvp{std::max(0.0f, vp.Width - hist_w_ - pad), pad,
                           static_cast<float>(hist_w_), static_cast<float>(hist_h_), 0.0f, 1.0f};
        ensure_alpha_blend();
        if (!hist_ps_) {
          static constexpr char kHistPS[] = R"(
            Texture2D tex_hist : register(t3);
            SamplerState smp0 : register(s0);
            struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
            float4 main(VSOut inp) : SV_TARGET {
              float4 hc = tex_hist.Sample(smp0, inp.uv);
              float3 hrgb = max(hc.rgb, 0.0);
              float3 hlin = float3(hrgb.r > 0.0 ? pow(hrgb.r, 2.2) : 0.0,
                                   hrgb.g > 0.0 ? pow(hrgb.g, 2.2) : 0.0,
                                   hrgb.b > 0.0 ? pow(hrgb.b, 2.2) : 0.0) * (203.0 / 80.0);
              return float4(hlin, hc.a);
            })";
          Microsoft::WRL::ComPtr<ID3DBlob> hpb, heb;
          if (SUCCEEDED(D3DCompile(kHistPS, std::strlen(kHistPS), "hps", nullptr, nullptr, "main", "ps_5_0", 0, 0, &hpb, &heb))) {
            dev_->CreatePixelShader(hpb->GetBufferPointer(), hpb->GetBufferSize(), nullptr, &hist_ps_);
          }
        }
        if (hist_blend_ && hist_ps_) {
          ctx_->OMSetBlendState(hist_blend_.Get(), nullptr, 0xFFFFFFFFu);
          ctx_->PSSetShader(hist_ps_.Get(), nullptr, 0);
          if (pinned_) {
            const int side = MulDiv(23, dpi_, 96) | 1;
            if (!marker_srv_ || marker_size_ != side) {
              marker_size_ = side;
              std::vector<uint32_t> pixels(side * side);
              for (int j = 0; j < side; ++j) for (int i = 0; i < side; ++i) {
                const int x = std::abs(i - side/2), y = std::abs(j - side/2);
                const float ring = std::abs(std::hypot(float(x),float(y)) - .34f*side);
                const float distance = std::max(x,y) >= side/7 ? std::min(ring, float(std::min(x,y))) : ring;
                if (distance <= side*.07f) pixels[j*side+i] = distance <= side*.023f ? 0xffffffff : 0xff000000;
              }
              marker_srv_ = overlay_texture(pixels, side, side);
            }
            const float x = photo_.x + (pinned_->x + .5f) * photo_.w / img_w_;
            const float y = photo_.y + (pinned_->y + .5f) * photo_.h / img_h_;
            if (marker_srv_ && x >= 0 && y >= 0 && x < vp.Width && y < vp.Height) {
              D3D11_VIEWPORT marker{std::floor(x) - side/2, std::floor(y) - side/2, float(side), float(side), 0, 1};
              ctx_->RSSetViewports(1, &marker);
              ctx_->PSSetShaderResources(3, 1, marker_srv_.GetAddressOf());
              ctx_->Draw(3, 0);
            }
          }
          if (draw_scope) {
            ctx_->RSSetViewports(1, &hvp);
            ctx_->PSSetShaderResources(3, 1, hist_srv_.GetAddressOf());
            ctx_->Draw(3, 0);
          }
          ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
          ctx_->PSSetShader(ps_.Get(), nullptr, 0);
          ctx_->RSSetViewports(1, &vp);
        }
      };
      const bool has_tiles = !levels_.empty() && levels_.size() == level_extents_.size();
      if (!framed && has_tiles) {
        photo_ = {dx, dy, dw, dh, 0};
        draw_tiled_layer(dx, dy, sc, sc, false, 0, 0, 1, 1, 0, 0);
        draw_overlays();
      } else if (framed && has_tiles) {
        ID3D11ShaderResourceView* fallback_srv = srv_ ? srv_.Get() : levels_[0].textures[0].srv.Get();
        ID3D11ShaderResourceView* srvs[5] = {
            fallback_srv, bg_srv_ ? bg_srv_.Get() : fallback_srv,
            cap_srv_ ? cap_srv_.Get() : fallback_srv,
            hist_srv_ ? hist_srv_.Get() : fallback_srv,
            fallback_srv};
        ctx_->PSSetShaderResources(0, 5, srvs);
        ctx_->Draw(3, 0);

        const float hf = 1.0f / 1.185f;
        const bool has_ov = frame_ov_.width > 0 && frame_ov_.height > 0;
        const float oxN = has_ov ? frame_ov_.ox_norm : (1.0f - hf) * 0.5f;
        const float oyN = has_ov ? frame_ov_.oy_norm : 0.04f * hf;
        const float wN = has_ov ? frame_ov_.w_norm : hf;
        const float hN = has_ov ? frame_ov_.h_norm : hf;
        const float radN = has_ov ? frame_ov_.radius_norm : 0.013f * hf;
        const float sigN = has_ov ? frame_ov_.shadow_sigma_norm : 0.025f * hf;
        const float fx0 = dx + dw * oxN;
        const float fy0 = dy + dh * oyN;
        const float fw = dw * wN;
        const float fh = dh * hN;
        photo_ = {fx0, fy0, fw, fh, radN / std::max(hN, .01f)};
        draw_tiled_layer(fx0, fy0, fw / std::max(1.0f, static_cast<float>(img_w_)),
                         fh / std::max(1.0f, static_cast<float>(img_h_)),
                         true, oxN, oyN, wN, hN, radN, sigN);

        if (cap_srv_) {
          ensure_alpha_blend();
          if (!cap_ps_) {
            static constexpr char kCapPS[] = R"(
              Texture2D tex_cap : register(t2);
              SamplerState smp0 : register(s0);
              cbuffer CB : register(b0) { float4 map0; float4 map1; float4 rect; };
              struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
              float4 main(VSOut inp) : SV_TARGET {
                float2 uv = inp.uv * rect.xy + rect.zw;
                if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return float4(0, 0, 0, 0);
                uv.y=1-(1-uv.y)*map0.y;
                float2 dx=ddx(uv), dy=ddy(uv);
                if(uv.y<0) return 0;
                float2 c = tex_cap.SampleGrad(smp0, uv, dx, dy).rg;
                float alpha = c.x + c.y*(1-c.x);
                return float4(map0.xxx*c.x/max(alpha,0.000001), alpha);
              })";
            Microsoft::WRL::ComPtr<ID3DBlob> cpb, ceb;
            if (SUCCEEDED(D3DCompile(kCapPS, std::strlen(kCapPS), "cps", nullptr, nullptr, "main", "ps_5_0", 0, 0, &cpb, &ceb))) {
              dev_->CreatePixelShader(cpb->GetBufferPointer(), cpb->GetBufferSize(), nullptr, &cap_ps_);
            }
          }
          if (hist_blend_ && cap_ps_) {
            D3D11_MAPPED_SUBRESOURCE ms3{};
            if (SUCCEEDED(ctx_->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms3))) {
              auto* cb = static_cast<ShaderCB*>(ms3.pData);
              cb->map0[1]=cap_scale_;
              cb->map0[0] = (frame_options_.frame_style==1 ?
                  std::clamp(float(bypass_lift_ ? ref_peak() : eff_target()),203.f,hdrbridge::frame::max_white) :
                  203.f*hdrbridge::frame::ink(frame_options_.frame_style,frame_options_.frame_background))/80.f;
              cb->rect[0] = us; cb->rect[1] = vs; cb->rect[2] = uo; cb->rect[3] = vo;
              ctx_->Unmap(cb_.Get(), 0);
            }
            ctx_->RSSetViewports(1, &vp);
            ctx_->OMSetBlendState(hist_blend_.Get(), nullptr, 0xFFFFFFFFu);
            ctx_->PSSetShader(cap_ps_.Get(), nullptr, 0);
            ctx_->PSSetShaderResources(2, 1, cap_srv_.GetAddressOf());
            ctx_->Draw(3, 0);
            ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
            ctx_->PSSetShader(ps_.Get(), nullptr, 0);
          }
        }
        draw_overlays();
      } else if (srv_) {
        ID3D11ShaderResourceView* srvs[5] = {
            srv_.Get(), bg_srv_ ? bg_srv_.Get() : srv_.Get(),
            cap_srv_ ? cap_srv_.Get() : srv_.Get(),
            hist_srv_ ? hist_srv_.Get() : srv_.Get(),
            srv_.Get()};
        ctx_->PSSetShaderResources(0, 5, srvs);
        ctx_->Draw(3, 0);
      }
    }
    if (FAILED(sc_->Present(any_slider_dragging() ? 0 : 1, 0))) {
      gpu_error_ = L"HDR preview unavailable (presentation failed)";
      if (on_error) on_error(gpu_error_);
      draw_preview_error(gpu_error_.c_str());
    } else if (!upload_error_.empty()) {
      draw_preview_error(upload_error_.c_str());
    }
  }

  void rebuild_frame_bg() {
    if (!dev_ || !bg_w_ || !bg_h_ || bg_src_20_.empty()) {
      bg_srv_.Reset();
      bg_cache_valid_ = false;
      return;
    }
    const double ref = ref_peak(), tgt = eff_target();
    const double boost = bypass_color_ ? 0.0 : color_boost_;
    const bool bypass = bypass_lift_ || mode_ == "identity";
    if (bg_srv_ && bg_cache_valid_ && bg_cache_gen_ == bg_gen_ &&
        bg_cache_bypass_ == bypass &&
        bg_cache_ref_ == ref &&
        bg_cache_tgt_ == tgt &&
        std::abs(bg_cache_bias_ - bias_) <= 1e-6 &&
        std::abs(bg_cache_boost_ - boost) <= 1e-6) {
      return;
    }
    bg_srv_.Reset();
    const bool solid=hdrbridge::frame::solid(frame_options_.frame_background);
    const int bw = solid ? 1 : bg_w_, bh = solid ? 1 : bg_h_;
    const size_t n = static_cast<size_t>(bw) * bh;
    std::vector<float> buf(n * 3u), tmp(n * 3u);
    if (!solid) {
      constexpr float kInvHrSq = (203.0f / 10000.0f) * (203.0f / 10000.0f);
      for (size_t i = 0; i < n; ++i) {
        const auto& src = bg_src_20_[i];
        const auto m = hdrbridge::map_preview_rgb({src[0], src[1], src[2]}, ref, bypass ? ref : tgt, bias_, boost, fp32_);
        const float r = static_cast<float>(m[0] / 203.0), g = static_cast<float>(m[1] / 203.0), b = static_cast<float>(m[2] / 203.0);
        const float mh = std::max({r, g, b});
        const float ms = mh > 1e19f
            ? mh * ((1.0f + mh * kInvHrSq) / (1.0f + mh))
            : mh * (1.0f + mh * kInvHrSq) / (1.0f + mh);
        const float s = mh > 0.0f ? (ms / mh) * static_cast<float>(src[3]) : 0.0f;
        buf[i * 3u] = r * s; buf[i * 3u + 1] = g * s; buf[i * 3u + 2] = b * s;
      }
      const int rad = std::max(1, static_cast<int>(std::lround(std::max(bw, bh) * (68.0f / 1024.0f))));
      auto blur_axis = [&](bool vertical) {
        const int lines = vertical ? bw : bh, len = vertical ? bh : bw;
        const float inv = 1.0f / static_cast<float>(2 * rad + 1);
        auto idx = [&](int l, int p) -> size_t { return (vertical ? static_cast<size_t>(p) * bw + l : static_cast<size_t>(l) * bw + p) * 3u; };
        for (int l = 0; l < lines; ++l) {
          double sr = 0, sg = 0, sb = 0;
          for (int i = -rad; i <= rad; ++i) { size_t k = idx(l, std::clamp(i, 0, len - 1)); sr += buf[k]; sg += buf[k + 1]; sb += buf[k + 2]; }
          for (int x = 0; x < len; ++x) {
            size_t o = idx(l, x); tmp[o] = float(sr * inv); tmp[o + 1] = float(sg * inv); tmp[o + 2] = float(sb * inv);
            size_t k1 = idx(l, std::clamp(x - rad, 0, len - 1)), k2 = idx(l, std::clamp(x + rad + 1, 0, len - 1));
            sr += buf[k2] - buf[k1]; sg += buf[k2 + 1] - buf[k1 + 1]; sb += buf[k2 + 2] - buf[k1 + 2];
          }
        }
        buf.swap(tmp);
      };
      for (int pass = 0; pass < 2; ++pass) { blur_axis(false); blur_axis(true); }
    }
    for(auto& v:buf) v=hdrbridge::frame::surface(v,frame_options_.frame_background)*(203.f/80.f);
    std::vector<float> rgba(n * 4u);
    for (size_t i = 0; i < n; ++i) {
      const float r = buf[i * 3u], g = buf[i * 3u + 1], b = buf[i * 3u + 2];
      rgba[i * 4u + 0] = 1.660491f * r - 0.587641f * g - 0.072850f * b;
      rgba[i * 4u + 1] = -0.124550f * r + 1.132900f * g - 0.008349f * b;
      rgba[i * 4u + 2] = -0.018151f * r - 0.100579f * g + 1.118730f * b;
      rgba[i * 4u + 3] = 1.0f;
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = bw; td.Height = bh; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{rgba.data(), static_cast<UINT>(bw * 16), 0};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    if (SUCCEEDED(dev_->CreateTexture2D(&td, &init, &tex))) {
      dev_->CreateShaderResourceView(tex.Get(), nullptr, &bg_srv_);
      if (bg_srv_) {
        bg_cache_valid_ = true;
        bg_cache_gen_ = bg_gen_;
        bg_cache_ref_ = ref;
        bg_cache_tgt_ = tgt;
        bg_cache_bias_ = bias_;
        bg_cache_boost_ = boost;
        bg_cache_bypass_ = bypass;
      }
    }
  }

  template<class T>
  void sample_frame_background(const std::vector<T>& rgba, uint32_t w, uint32_t h) {
    scope_.invalidate(); bg_src_20_.clear(); bg_w_ = bg_h_ = 0; has_hist_ = false;
    bg_gen_++;
    bg_cache_valid_ = false;
    const size_t total = static_cast<size_t>(w) * h;
    if (!total || rgba.size() < total * 4u) return;
    const double s = std::min(1.0, 160.0 / std::max(w, h));
    bg_w_ = std::max(4, static_cast<int>(std::lround(w * s)));
    bg_h_ = std::max(4, static_cast<int>(std::lround(h * s)));
    bg_src_20_.resize(static_cast<size_t>(bg_w_) * bg_h_);
    const auto sample = [&](size_t idx) -> std::array<double, 4> {
      if constexpr (std::is_same_v<T, float>) {
        const double alpha = rgba[idx + 3];
        if (alpha <= 0) return {};
        const double scale = 128.0 / alpha;
        return {rgba[idx]*scale, rgba[idx+1]*scale, rgba[idx+2]*scale, alpha};
      } else {
        const double a = std::clamp(double(ep_half_to_float(rgba[idx + 3])), 0.0, 1.0);
        if (a == 0) return {};
        const double r = ep_half_to_float(rgba[idx]) * 80.0 / a;
        const double g = ep_half_to_float(rgba[idx + 1]) * 80.0 / a;
        const double b = ep_half_to_float(rgba[idx + 2]) * 80.0 / a;
        const auto component = [&](double v) { return fp32_ ? v : std::max(0.0, v); };
        return {component(0.627403896 * r + 0.329283038 * g + 0.043313066 * b),
                component(0.069097289 * r + 0.919540395 * g + 0.011362316 * b),
                component(0.016391439 * r + 0.088013308 * g + 0.895595253 * b), a};
      }
    };
    for (int y = 0; y < bg_h_; ++y) {
      const uint32_t sy = std::min(h - 1u, static_cast<uint32_t>((y + 0.5) * h / bg_h_));
      for (int x = 0; x < bg_w_; ++x) {
        const uint32_t sx = std::min(w - 1u, static_cast<uint32_t>((x + 0.5) * w / bg_w_));
        const size_t idx = (static_cast<size_t>(sy) * w + sx) * 4u;
        bg_src_20_[static_cast<size_t>(y) * bg_w_ + x] = sample(idx);
      }
    }
  }

  void draw_curve(HDC hdc, const RECT& rc) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    const float w = static_cast<float>(rc.right - rc.left), h = static_cast<float>(rc.bottom - rc.top);
    using Gdiplus::Color;
    // Clear fully so antialiasing leaves no stale pixels beneath the translucent border.
    g.Clear(dark_ ? Color(255, 18, 20, 24) : Color(255, 250, 252, 254));
    const float pad_l = static_cast<float>(MulDiv(34, dpi_, 96));
    const float pad_b = static_cast<float>(MulDiv(22, dpi_, 96));
    const float pad_t = static_cast<float>(MulDiv(12, dpi_, 96));
    const float pad_r = static_cast<float>(MulDiv(12, dpi_, 96));
    const float gx = pad_l, gy = pad_t, gw = std::max(10.0f, w - pad_l - pad_r), gh = std::max(10.0f, h - pad_t - pad_b);

    Gdiplus::Pen grid_pen(dark_ ? Color(70, 160, 172, 192) : Color(70, 72, 84, 104), 1.0f);
    grid_pen.SetDashStyle(Gdiplus::DashStyleDash);
    static constexpr double kTicks[4] = {0.0, 203.0, 1000.0, 10000.0};
    static const wchar_t* kTickLbls[4] = {L"0", L"203", L"1k", L"10k"};
    for (int i = 0; i < 4; ++i) {
      const float t = static_cast<float>(ep_nits_to_pq(kTicks[i]));
      const float tx = gx + t * gw, ty = gy + gh - t * gh;
      if (i > 0 && i < 3) { g.DrawLine(&grid_pen, tx, gy, tx, gy + gh); g.DrawLine(&grid_pen, gx, ty, gx + gw, ty); }
    }
    HDC labels = g.GetHDC();
    const int saved = SaveDC(labels);
    SelectObject(labels, plot_font_ ? plot_font_ : font_);
    SetBkMode(labels, TRANSPARENT);
    SetTextColor(labels, dark_ ? RGB(222,228,240) : RGB(35,46,62));
    for (int i = 0; i < 4; ++i) {
      const float t = float(ep_nits_to_pq(kTicks[i]));
      LONG x = std::lround(gx+t*gw), y = std::lround(gy+gh-t*gh);
      LONG half = MulDiv(12, dpi_, 96);
      RECT bottom{x-half, LONG(gy+gh), x+half, rc.bottom};
      RECT left{0,y-half,LONG(gx)-MulDiv(3,dpi_,96),y+half};
      DrawTextW(labels,kTickLbls[i],-1,&bottom,DT_SINGLELINE|DT_CENTER|DT_VCENTER);
      DrawTextW(labels,kTickLbls[i],-1,&left,DT_SINGLELINE|DT_RIGHT|DT_VCENTER);
    }
    RestoreDC(labels, saved);
    g.ReleaseHDC(labels);
    Gdiplus::Pen diag(dark_ ? Color(110, 190, 198, 212) : Color(110, 43, 57, 74), 1.0f);
    diag.SetDashStyle(Gdiplus::DashStyleDot);
    g.DrawLine(&diag, gx, gy + gh, gx + gw, gy);
    const double P = ep_nits_to_pq(ref_peak(), fp32_), T = ep_nits_to_pq(eff_target(), fp32_);
    Gdiplus::Pen guide(dark_ ? Color(165, 110, 180, 245) : Color(165, 22, 96, 165), 1.0f);
    guide.SetDashStyle(Gdiplus::DashStyleDash);
    const float px = gx + std::min(1.f, static_cast<float>(P)) * gw;
    const float ty = gy + gh - std::min(1.f, static_cast<float>(T)) * gh;
    if (ref_peak() <= 10000) g.DrawLine(&guide, px, gy, px, gy + gh);
    if (eff_target() <= 10000) g.DrawLine(&guide, gx, ty, gx + gw, ty);
    std::vector<Gdiplus::PointF> pts(129);
    for (int i = 0; i <= 128; ++i) {
      const double x = static_cast<double>(i) / 128.0;
      const double y = (mode_ == "identity" || bypass_lift_) ? x : ep_map_pq(x, P, T, bias_);
      pts[i] = {gx + static_cast<float>(x) * gw, gy + gh - static_cast<float>(y) * gh};
    }
    Gdiplus::Pen cp(dark_ ? Color(255, 110, 195, 255) : Color(255, 0, 94, 160),
                    static_cast<Gdiplus::REAL>(MulDiv(2, dpi_, 96)));
    auto clip = g.Save();
    g.SetClip(Gdiplus::RectF(gx, gy, gw, gh));
    g.DrawLines(&cp, pts.data(), static_cast<INT>(pts.size()));
    g.Restore(clip);
    Gdiplus::SolidBrush dot(dark_ ? Color(255, 255, 200, 175) : Color(255, 145, 45, 0));
    const float dr = static_cast<float>(MulDiv(3, dpi_, 96));
    if (ref_peak() <= 10000 && eff_target() <= 10000) g.FillEllipse(&dot, px - dr, ty - dr, dr * 2, dr * 2);
    draw_plot_border(g, rc.right - rc.left, rc.bottom - rc.top,
                     dark_ ? Color(140, 110, 120, 138) : Color(140, 115, 128, 146));
  }

  void draw_histogram(HDC hdc, const RECT& rc) {
    {
      Gdiplus::Graphics g(hdc);
      draw_histogram_gp(g, rc);
    }
    draw_scope_labels(hdc, rc.right, rc.bottom, false);
  }

  static constexpr int wave_ticks_[] = {0, 10, 203, 1000, 10000};
  void draw_scope_labels(HDC dc, int w, int h, bool mask) const {
    const int saved = SaveDC(dc);
    SelectObject(dc, plot_font_ ? plot_font_ : font_);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, mask ? RGB(255,255,255) : waveform_ ? RGB(222,228,240) : RGB(218,224,238));
    if (waveform_) {
      const int top = MulDiv(9, dpi_, 96);
      const int right = MulDiv(32, dpi_, 96) - MulDiv(3, dpi_, 96);
      for (int n : wave_ticks_) {
        const LONG y = std::lround(top + (h - 2 * top) * (1 - ep_nits_to_pq(n)));
        RECT r{0, y - top, right, y + top};
        auto label = n >= 1000 ? std::to_wstring(n / 1000) + L"k" : std::to_wstring(n);
        DrawTextW(dc, label.c_str(), -1, &r, DT_SINGLELINE | DT_RIGHT | DT_VCENTER);
      }
    } else {
      const LONG split = std::lround(ep_nits_to_pq(203) * w);
      const LONG top = h - 3 - MulDiv(22, dpi_, 96);
      RECT sdr{2, top, split, h-3}, hdr{split, top, w-2, h-3};
      DrawTextW(dc, L"SDR", -1, &sdr, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
      DrawTextW(dc, L"HDR", -1, &hdr, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }
    RestoreDC(dc, saved);
  }

  // GDI does not preserve texture alpha. Cache the ClearType coverage separately.
  void apply_scope_labels(std::vector<uint32_t>& pixels, int w, int h) {
    if (scope_labels_.empty() || w != hist_w_ || h != hist_h_ || labels_waveform_ != waveform_) {
      scope_labels_.clear();
      labels_waveform_ = waveform_;
      BITMAPINFO info{};
      info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
      void* bits = nullptr;
      HDC dc = CreateCompatibleDC(nullptr);
      if (!dc) return;
      HBITMAP bmp = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
      HGDIOBJ old = bmp ? SelectObject(dc, bmp) : nullptr;
      if (old) {
        auto* mask = static_cast<uint32_t*>(bits);
        std::fill_n(mask, pixels.size(), 0u);
        draw_scope_labels(dc, w, h, true);
        GdiFlush();
        for (size_t i = 0; i < pixels.size(); ++i)
          if (mask[i] & 0xffffff) scope_labels_.push_back({i, mask[i]});
        SelectObject(dc, old);
      }
      if (bmp) DeleteObject(bmp);
      DeleteDC(dc);
    }
    const uint32_t ink = waveform_ ? 0xdee4f0 : 0xdae0ee;
    for (const auto& [i, mask] : scope_labels_) {
      const uint32_t bg = pixels[i];
      uint32_t rgb = 0, coverage = 0;
      for (int shift : {0, 8, 16}) {
        const uint32_t a = (mask >> shift) & 255;
        coverage = std::max(coverage, a);
        rgb |= ((((ink >> shift) & 255) * a + ((bg >> shift) & 255) * (255-a) + 127) / 255) << shift;
      }
      const uint32_t alpha = 255 - ((255 - (bg >> 24)) * (255 - coverage) + 127) / 255;
      pixels[i] = (alpha << 24) | rgb;
    }
  }

  void draw_histogram_gp(Gdiplus::Graphics& g, const RECT& rc) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    const float w = static_cast<float>(rc.right - rc.left), h = static_cast<float>(rc.bottom - rc.top);
    g.Clear(Gdiplus::Color(215, 18, 20, 24));
    if (waveform_ && !scope_.waveform.empty()) {
      const float left = float(MulDiv(32, dpi_, 96)), top = float(MulDiv(9, dpi_, 96));
      const float gap = float(MulDiv(3, dpi_, 96));
      const float height = h - 2 * top;
      constexpr int side = hdrbridge::preview::RgbScope::side;
      Gdiplus::Bitmap wave(side, side, side * 4, PixelFormat32bppARGB, reinterpret_cast<BYTE*>(scope_.waveform.data()));
      g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
      g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
      g.DrawImage(&wave, Gdiplus::RectF(left, top, w - left - gap, height));
      Gdiplus::Pen grid(Gdiplus::Color(105, 190, 200, 218), 1.f);
      grid.SetDashStyle(Gdiplus::DashStyleDash);
      for (int n : wave_ticks_) {
        const float y = top + height * float(1 - ep_nits_to_pq(n));
        g.DrawLine(&grid, left, y, w - gap, y);
      }
      draw_plot_border(g, rc.right, rc.bottom, Gdiplus::Color(140, 110, 120, 138));
      return;
    }
    const float foot = static_cast<float>(MulDiv(22, dpi_, 96));
    const float gh = std::max(10.0f, h - foot - 3.0f);
    const float sdr_x = static_cast<float>(ep_nits_to_pq(203.0)) * w;
    Gdiplus::SolidBrush hdr_zone(Gdiplus::Color(105, 56, 62, 74));
    g.FillRectangle(&hdr_zone, sdr_x, 2.0f, w - sdr_x - 2.0f, gh - 2.0f);

    Gdiplus::Pen tick_pen(Gdiplus::Color(85, 190, 200, 218), 1.0f);
    tick_pen.SetDashStyle(Gdiplus::DashStyleDash);
    for (double tn : {400.0, 1000.0, 2000.0, 4000.0}) {
      const float tx = static_cast<float>(ep_nits_to_pq(tn)) * w;
      g.DrawLine(&tick_pen, tx, 2.0f, tx, gh);
    }

    const double tgt = eff_target(), t_pq = ep_nits_to_pq(tgt);
    if (has_hist_) {
      constexpr int kBins = 256;
      std::array<std::array<double, kBins>, 3> sm{};
      double max_v = 1.0;
      for (int c = 0; c < 3; ++c) {
        for (int i = 0; i < kBins; ++i) {
          const int* raw = scope_.histogram.data() + c * kBins;
          sm[c][i] = 0.25 * raw[std::max(0, i - 1)] + 0.50 * raw[i] + 0.25 * raw[std::min(kBins - 1, i + 1)];
          if (i > 1 && i < kBins - 2 && sm[c][i] > max_v) max_v = sm[c][i];
        }
      }
      const Gdiplus::Color fills[3] = {Gdiplus::Color(46, 240, 85, 85), Gdiplus::Color(46, 95, 220, 120), Gdiplus::Color(46, 90, 165, 255)};
      const Gdiplus::Color lines[3] = {Gdiplus::Color(232, 245, 112, 112), Gdiplus::Color(232, 112, 232, 138), Gdiplus::Color(232, 108, 185, 255)};
      for (int c = 0; c < 3; ++c) {
        std::vector<Gdiplus::PointF> poly(kBins + 2), line(kBins);
        poly[0] = {2.0f, gh};
        for (int i = 0; i < kBins; ++i) {
          const double f = std::min(1.0, std::sqrt(sm[c][i] / max_v));
          const float px = 2.0f + i * (w - 4.0f) / (kBins - 1);
          const float py = gh - static_cast<float>(f) * (gh - 6.0f);
          poly[i + 1] = {px, py}; line[i] = {px, py};
        }
        poly[kBins + 1] = {w - 2.0f, gh};
        Gdiplus::SolidBrush fb(fills[c]); g.FillPolygon(&fb, poly.data(), kBins + 2);
        Gdiplus::Pen lp(lines[c], 1.65f); g.DrawLines(&lp, line.data(), kBins);
      }
    }

    const float t_x = static_cast<float>(t_pq) * w;
    Gdiplus::Pen t_pen(Gdiplus::Color(235, 255, 200, 170), 1.3f);
    t_pen.SetDashStyle(Gdiplus::DashStyleDash);
    g.DrawLine(&t_pen, t_x, 2.0f, t_x, gh);

    draw_plot_border(g, rc.right - rc.left, rc.bottom - rc.top, Gdiplus::Color(140, 110, 120, 138));
  }

  static LRESULT CALLBACK slider_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<FlatSliderState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
      st = static_cast<FlatSliderState*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);
    auto range_span = [&] { return std::max(1e-6, st->max_v - st->min_v); };
    auto track_metrics = [&](RECT& rc, float& pad, float& span) {
      GetClientRect(hwnd, &rc);
      pad = static_cast<float>(MulDiv(8, st->dpi, 96));
      span = std::max(1.0f, static_cast<float>(rc.right) - pad * 2.0f);
    };
    auto thumb_x_for = [&](double val, float pad, float span) {
      const float norm = static_cast<float>(std::clamp((val - st->min_v) / range_span(), 0.0, 1.0));
      return pad + norm * span;
    };
    auto commit_value = [&](double v) {
      const double clamped = std::clamp(v, st->min_v, st->max_v);
      if (std::abs(clamped - st->value) < 1e-9) return;
      st->value = clamped;
      InvalidateRect(hwnd, nullptr, FALSE);
      UpdateWindow(hwnd);
      if (st->on_change) st->on_change(st->value);
    };
    auto set_from_x = [&](int x, float offset_x) {
      RECT rc{}; float pad = 0.0f, span = 1.0f;
      track_metrics(rc, pad, span);
      const double u = std::clamp((static_cast<double>(x) - offset_x - pad) / span, 0.0, 1.0);
      commit_value(st->snap(st->min_v + u * (st->max_v - st->min_v)));
    };
    const double major_step = st->major_step;
    switch (msg) {
      case WM_ERASEBKGND: return 1;
      case WM_GETDLGCODE: return DLGC_WANTARROWS;
      case WM_SETFOCUS:
      case WM_KILLFOCUS:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
      case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        RECT rc{}; float pad = 0.0f, span = 1.0f;
        track_metrics(rc, pad, span);
        const float tx = thumb_x_for(st->value, pad, span);
        const float cx = static_cast<float>(GET_X_LPARAM(lp));
        const float hit_r = static_cast<float>(MulDiv(10, st->dpi, 96));
        if (std::abs(cx - tx) <= hit_r) {
          st->dragging = true;
          st->drag_offset_x = cx - tx;
          SetCapture(hwnd);
        } else {
          commit_value(st->advance(st->value, cx > tx, st->step));
        }
        return 0;
      }
      case WM_MOUSEMOVE:
        if (st->dragging) { set_from_x(GET_X_LPARAM(lp), st->drag_offset_x); return 0; }
        break;
      case WM_LBUTTONUP:
      case WM_CAPTURECHANGED:
        if (st->dragging) {
          st->dragging = false;
          st->drag_offset_x = 0.0f;
          if (msg == WM_LBUTTONUP && GetCapture() == hwnd) ReleaseCapture();
          if (st->on_drag_end) st->on_drag_end();
          return 0;
        }
        break;
      case WM_KEYDOWN:
        if (const auto next = st->key_value(st->value, wp, (GetKeyState(VK_SHIFT) & 0x8000) != 0)) {
          commit_value(*next);
          return 0;
        }
        break;
      case WM_MOUSEWHEEL: {
        const short delta = GET_WHEEL_DELTA_WPARAM(wp);
        if (delta) commit_value(st->advance(st->value, delta > 0, st->step));
        return 0;
      }
      case WM_PAINT: {
        PAINTSTRUCT ps{}; HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{}; float pad = 0.0f, span = 1.0f;
        track_metrics(rc, pad, span);
        const int cw = std::max(1, static_cast<int>(rc.right - rc.left));
        const int ch = std::max(1, static_cast<int>(rc.bottom - rc.top));
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, cw, ch);
        HGDIOBJ old_bmp = SelectObject(mem, bmp);
        {
          Gdiplus::Graphics g(mem);
          g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
          g.Clear(icons::to_gp(st->bg));
          const float cy = ch * 0.5f;
          const float th = static_cast<float>(MulDiv(4, st->dpi, 96));
          const float tx = thumb_x_for(st->value, pad, span);
          Gdiplus::SolidBrush track(st->dark ? Gdiplus::Color(255, 58, 63, 72) : Gdiplus::Color(255, 205, 212, 222));
          Gdiplus::SolidBrush fill(st->dark ? Gdiplus::Color(255, 105, 180, 245) : Gdiplus::Color(255, 53, 111, 168));
          Gdiplus::SolidBrush thumb(st->dark ? Gdiplus::Color(255, 238, 242, 248) : Gdiplus::Color(255, 255, 255, 255));
          Gdiplus::Pen tpen(st->dark ? Gdiplus::Color(255, 95, 165, 230) : Gdiplus::Color(255, 53, 111, 168), 1.5f);

          const double tick_y0 = cy + th * 0.5f + static_cast<float>(MulDiv(2, st->dpi, 96));
          const float minor_h = static_cast<float>(MulDiv(2, st->dpi, 96));
          const float major_h = static_cast<float>(MulDiv(4, st->dpi, 96));
          Gdiplus::Pen minor_pen(st->dark ? Gdiplus::Color(65, 180, 192, 210) : Gdiplus::Color(70, 90, 102, 120), 1.0f);
          Gdiplus::Pen major_pen(st->dark ? Gdiplus::Color(125, 205, 215, 232) : Gdiplus::Color(125, 70, 82, 100), 1.0f);
          const int minor_count = static_cast<int>(std::floor((st->max_v - st->min_v) / std::max(1e-6, st->step) + 0.5));
          const bool draw_minor = minor_count > 0 && (span / static_cast<float>(minor_count)) >= static_cast<float>(MulDiv(4, st->dpi, 96));
          if (st->step > 0.0) {
            const long first_idx = static_cast<long>(std::ceil((st->min_v - 1e-7) / st->step));
            const long last_idx = static_cast<long>(std::floor((st->max_v + 1e-7) / st->step));
            for (long idx = first_idx; idx <= last_idx; ++idx) {
              const double tv = idx * st->step;
              const double m_rem = std::abs(tv - std::round(tv / major_step) * major_step);
              const bool is_major = m_rem < st->step * 1e-3;
              if (!is_major && !draw_minor) continue;
              const float gx = std::round(thumb_x_for(tv, pad, span)) + 0.5f;
              g.DrawLine(is_major ? &major_pen : &minor_pen,
                         gx, static_cast<float>(tick_y0),
                         gx, static_cast<float>(tick_y0) + (is_major ? major_h : minor_h));
            }
          }
          if (st->has_neutral && st->neutral_v >= st->min_v && st->neutral_v <= st->max_v) {
            const float nx = std::round(thumb_x_for(st->neutral_v, pad, span)) + 0.5f;
            Gdiplus::Pen npen(st->dark ? Gdiplus::Color(160, 220, 228, 240) : Gdiplus::Color(150, 53, 111, 168), 1.0f);
            const float ny0 = cy - th * 0.5f - static_cast<float>(MulDiv(3, st->dpi, 96));
            g.DrawLine(&npen, nx, ny0, nx, cy - th * 0.5f - 1.0f);
          }

          g.FillRectangle(&track, pad, cy - th * 0.5f, span, th);
          g.FillRectangle(&fill, pad, cy - th * 0.5f, std::max(0.0f, tx - pad), th);
          const float r = static_cast<float>(MulDiv(6, st->dpi, 96));
          if (GetFocus() == hwnd) {
            Gdiplus::Pen fpen(st->dark ? Gdiplus::Color(110, 105, 180, 245) : Gdiplus::Color(110, 53, 111, 168), 2.0f);
            const float fr = r + static_cast<float>(MulDiv(2, st->dpi, 96));
            g.DrawEllipse(&fpen, tx - fr, cy - fr, fr * 2, fr * 2);
          }
          g.FillEllipse(&thumb, tx - r, cy - r, r * 2, r * 2);
          g.DrawEllipse(&tpen, tx - r, cy - r, r * 2, r * 2);
        }
        BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old_bmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
      }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  void clamp_pan() {
    if (!canvas_ || !img_w_ || !img_h_) return;
    if (fit_) { pan_x_ = pan_y_ = 0.0f; return; }
    RECT rc{}; GetClientRect(canvas_, &rc);
    const float max_x = std::max(0.0f, (img_w_ * zoom_ - static_cast<float>(rc.right)) * 0.5f);
    const float max_y = std::max(0.0f, (img_h_ * frame_ratio() * zoom_ - static_cast<float>(rc.bottom)) * 0.5f);
    pan_x_ = std::clamp(pan_x_, -max_x, max_x);
    pan_y_ = std::clamp(pan_y_, -max_y, max_y);
  }

  void sync_zoom_combo() {
    if (!zoom_combo_ || !canvas_) return;
    zoom_edit_dirty_ = false;
    RECT rc{}; GetClientRect(canvas_, &rc);
    const float sc = fit_ ? fitted_scale(rc) : zoom_;
    updating_zoom_text_ = true;
    wchar_t buf[64]{};
    if (fit_) {
      if (img_w_ && img_h_) {
        swprintf_s(buf, L"%s (%.1f%%)", i18n::render(HB_UI("Fit")).c_str(), sc * 100.0f);
      } else {
        swprintf_s(buf, L"%s", i18n::render(HB_UI("Fit")).c_str());
      }
      SetWindowTextW(zoom_combo_, buf);
      if (zoom_edit_) SetWindowTextW(zoom_edit_, buf);
    } else {
      const int pct = static_cast<int>(std::lround(sc * 100.0f));
      swprintf_s(buf, L"%d%%", pct);
      SetWindowTextW(zoom_combo_, buf);
      if (zoom_edit_) SetWindowTextW(zoom_edit_, buf);
    }
    updating_zoom_text_ = false;
  }

  void set_zoom(float next, POINT anchor) {
    if (!canvas_ || !img_w_ || !img_h_) return;
    RECT rc{}; GetClientRect(canvas_, &rc);
    const float fit = fitted_scale(rc);
    const float old_s = fit_ ? fit : zoom_;
    next = std::clamp(next, std::min(0.01f, fit), std::max(16.0f, fit));
    const float cx = rc.right * 0.5f, cy = rc.bottom * 0.5f;
    const float ix = (anchor.x - cx - pan_x_) / old_s;
    const float iy = (anchor.y - cy - pan_y_) / old_s;
    fit_ = false; zoom_ = next;
    pan_x_ = anchor.x - cx - ix * next;
    pan_y_ = anchor.y - cy - iy * next;
    clamp_pan();
    sync_zoom_combo();
    render();
  }

  void set_fit() {
    fit_ = true; pan_x_ = pan_y_ = 0.0f;
    sync_zoom_combo();
    render();
  }

  bool apply_typed_zoom() {
    if (updating_zoom_text_ || !zoom_combo_) return false;
    wchar_t text[64]{};
    GetWindowTextW(zoom_edit_ ? zoom_edit_ : zoom_combo_, text, 64);
    std::wstring val(text);
    val.erase(std::remove_if(val.begin(), val.end(), [](wchar_t ch) { return iswspace(ch) != 0; }), val.end());
    if (!val.empty() && val.back() == L'%') val.pop_back();
    const std::wstring fit_lbl = i18n::render(HB_UI("Fit"));
    if (_wcsicmp(val.c_str(), L"fit") == 0 || val == fit_lbl) { set_fit(); return true; }
    wchar_t* end = nullptr;
    std::replace(val.begin(), val.end(), L',', L'.');
    const double pct = wcstod(val.c_str(), &end);
    RECT rc{}; GetClientRect(canvas_, &rc);
    const float fit = fitted_scale(rc);
    const double min_p = std::min(1.0, static_cast<double>(fit) * 100.0);
    const double max_p = std::max(1600.0, static_cast<double>(fit) * 100.0);
    if (end == val.c_str() || *end != L'\0' || !std::isfinite(pct) || pct < min_p || pct > max_p) return false;
    set_zoom(static_cast<float>(pct / 100.0), POINT{rc.right / 2, rc.bottom / 2});
    return true;
  }

  FlatSliderState* readout_slider(HWND readout) {
    if (!readout) return nullptr;
    if (readout == readout_nits_) return &st_nits_;
    if (readout == readout_mult_) return &st_mult_;
    if (readout == readout_bias_) return &st_bias_;
    if (readout == readout_color_) return &st_color_;
    return nullptr;
  }

  void position_value_edit() {
    RECT r{};
    GetWindowRect(editing_readout_, &r);
    MapWindowPoints(HWND_DESKTOP, root_, reinterpret_cast<POINT*>(&r), 2);
    ShowWindow(editing_readout_, SW_HIDE);
    SetWindowPos(value_edit_, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
  }

  void begin_value_edit(HWND readout) {
    if (!value_edit_ || !img_w_ || !img_h_ || extracting_) return;
    finish_value_edit(true);
    wchar_t text[96]{};
    GetWindowTextW(readout, text, 96);
    // Use the actual readout, including values beyond the slider travel.
    text[std::wcscspn(text, L" ×%↑")] = 0;
    editing_readout_ = readout;
    SetWindowTextW(value_edit_, text);
    SendMessageW(value_edit_, EM_SETMODIFY, FALSE, 0);
    position_value_edit();
    SetFocus(value_edit_);
    SendMessageW(value_edit_, EM_SETSEL, 0, -1);
  }

  void finish_value_edit(bool commit) {
    if (!editing_readout_) return;
    HWND readout = editing_readout_;
    editing_readout_ = nullptr;
    std::wstring text;
    if (commit && SendMessageW(value_edit_, EM_GETMODIFY, 0, 0)) {
      const int size = GetWindowTextLengthW(value_edit_) + 1;
      text.resize(size);
      text.resize(GetWindowTextW(value_edit_, text.data(), size));
    }
    ShowWindow(value_edit_, SW_HIDE);
    ShowWindow(readout, SW_SHOWNA);
    // Opening a rounded, derived value must not change the original mode or precision.
    if (text.empty() || !img_w_ || !img_h_ || extracting_) return;
    auto* slider = readout_slider(readout);
    if (const auto value = slider->parse_input(text)) slider->on_change(*value);
  }

  static LRESULT CALLBACK value_edit_subclass(HWND edit, UINT msg, WPARAM wp, LPARAM lp,
                                               UINT_PTR, DWORD_PTR data) {
    auto* self = reinterpret_cast<EditWorkbench*>(data);
    if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_TAB) {
      if (msg == WM_CHAR) return 0;
      if (msg == WM_KEYDOWN) {
        self->finish_value_edit(wp != VK_ESCAPE);
        SetFocus(self->canvas_);
        return 0;
      }
    }
    if (msg == WM_KILLFOCUS) self->finish_value_edit(true);
    return DefSubclassProc(edit, msg, wp, lp);
  }

  void commit_zoom_edit() {
    if (!zoom_edit_dirty_) return;
    zoom_edit_dirty_ = false;
    if (!apply_typed_zoom()) sync_zoom_combo();
  }

  static LRESULT CALLBACK zoom_edit_subclass(HWND edit, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto* self = reinterpret_cast<EditWorkbench*>(data);
    if (msg == WM_CHAR && (wp == L'\r' || wp == L'\n' || wp == VK_ESCAPE)) return 0;
    if (msg == WM_KEYDOWN && self) {
      if (wp == VK_ESCAPE && SendMessageW(self->zoom_combo_, CB_GETDROPPEDSTATE, 0, 0)) {
        SendMessageW(self->zoom_combo_, CB_SHOWDROPDOWN, FALSE, 0);
        return 0;
      }
      if (wp == VK_RETURN) { self->commit_zoom_edit(); if (self->canvas_) SetFocus(self->canvas_); return 0; }
      if (wp == VK_ESCAPE) { self->zoom_edit_dirty_ = false; self->sync_zoom_combo(); if (self->canvas_) SetFocus(self->canvas_); return 0; }
    }
    if (msg == WM_KILLFOCUS && self) {
      self->commit_zoom_edit();
    }
    return DefSubclassProc(edit, msg, wp, lp);
  }

  static LRESULT CALLBACK zoom_combo_subclass(HWND ctl, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto* self = reinterpret_cast<EditWorkbench*>(data);
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_MOUSEMOVE && !GetPropW(ctl, L"HBHot")) {
      SetPropW(ctl, L"HBHot", reinterpret_cast<HANDLE>(1));
      TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, ctl, 0};
      TrackMouseEvent(&tme);
      InvalidateRect(ctl, nullptr, FALSE);
    } else if (msg == WM_MOUSELEAVE) {
      RemovePropW(ctl, L"HBHot");
      InvalidateRect(ctl, nullptr, FALSE);
    } else if (msg == WM_NCDESTROY) {
      RemovePropW(ctl, L"HBHot");
    } else if (msg == WM_PAINT && self) {
      PAINTSTRUCT ps{}; HDC dc = BeginPaint(ctl, &ps);
      RECT rc{}; GetClientRect(ctl, &rc);
      const int d = self->dpi_;
      const int btn_w = MulDiv(22, d, 96);
      HBRUSH bgb = CreateSolidBrush(self->bg_); FillRect(dc, &rc, bgb); DeleteObject(bgb);
      const bool hot = GetPropW(ctl, L"HBHot") != nullptr || GetFocus() == ctl || GetFocus() == self->zoom_edit_;
      const bool dropped = SendMessageW(ctl, CB_GETDROPPEDSTATE, 0, 0) != 0;
      const COLORREF fill = dropped ? (self->dark_ ? RGB(45, 51, 59) : RGB(230, 236, 244))
                          : hot ? (self->dark_ ? RGB(42, 47, 55) : RGB(248, 250, 252))
                          : self->surf_;
      const COLORREF bdr = (dropped || hot) ? (self->dark_ ? RGB(105, 115, 128) : RGB(120, 140, 165))
                         : (self->dark_ ? RGB(68, 73, 81) : RGB(209, 215, 222));
      HBRUSH fb = CreateSolidBrush(fill); HPEN bp = CreatePen(PS_SOLID, 1, bdr);
      HGDIOBJ ob = SelectObject(dc, fb), op = SelectObject(dc, bp);
      const int r = 10;
      RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, r, r);
      SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(bp); DeleteObject(fb);
      const int cx = rc.right - btn_w / 2 - MulDiv(1, d, 96);
      const int cy = (rc.top + rc.bottom) / 2 + MulDiv(1, d, 96);
      const int arm = MulDiv(4, d, 96), drop = MulDiv(2, d, 96);
      HPEN ap = CreatePen(PS_SOLID, std::max(1, MulDiv(15, d, 960)), self->fg_);
      HGDIOBJ oap = SelectObject(dc, ap);
      POINT pts[3] = {{cx - arm, cy - drop}, {cx, cy + drop}, {cx + arm, cy - drop}};
      Polyline(dc, pts, 3);
      SelectObject(dc, oap); DeleteObject(ap);
      EndPaint(ctl, &ps);
      if (self->zoom_edit_) InvalidateRect(self->zoom_edit_, nullptr, FALSE);
      return 0;
    }
    return DefSubclassProc(ctl, msg, wp, lp);
  }

  std::array<HWND, 19> feedback_controls() const {
    return {toggle_left_btn_, toggle_right_btn_, sliders_toggle_btn_, fullscreen_btn_,
            frame_btn_, hist_btn_, probe_btn_, reset_btn_, eye_lift_, eye_color_,
            presets_[0], presets_[1], presets_[2], presets_[3], presets_[4],
            readout_nits_, readout_mult_, readout_bias_, readout_color_};
  }

  void set_hover(HWND control) {
    if (hover_ == control) return;
    if (hover_) InvalidateRect(hover_, nullptr, FALSE);
    hover_ = control;
    if (hover_) InvalidateRect(hover_, nullptr, FALSE);
  }

  static LRESULT CALLBACK feedback_subclass(HWND ctl, UINT msg, WPARAM wp, LPARAM lp,
                                            UINT_PTR, DWORD_PTR data) {
    auto* self = reinterpret_cast<EditWorkbench*>(data);
    if(ctl==self->frame_btn_ && (msg==WM_MOUSEMOVE || msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK)) {
      RECT r{}; GetClientRect(ctl,&r);
      const bool arrow=GET_X_LPARAM(lp)>=r.right-MulDiv(24,self->dpi_,96);
      if(msg!=WM_MOUSEMOVE) self->arrow_down_=arrow;
      if(arrow!=self->arrow_hot_) { self->arrow_hot_=arrow; InvalidateRect(ctl,nullptr,FALSE); }
    }
    if(ctl==self->frame_btn_ && msg==WM_KEYDOWN) self->arrow_down_=false;
    if (msg == WM_MOUSEMOVE && self->hover_ != ctl && IsWindowEnabled(ctl)) {
      RECT rect{};
      GetClientRect(ctl, &rect);
      if (PtInRect(&rect, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}) &&
          (!self->readout_slider(ctl) || (self->img_w_ && self->img_h_ && !self->extracting_))) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, ctl, 0};
        if (TrackMouseEvent(&track)) self->set_hover(ctl);
      }
    } else if (self->hover_ == ctl && (msg == WM_MOUSELEAVE || msg == WM_CANCELMODE ||
               (msg == WM_ENABLE && !wp) || (msg == WM_SHOWWINDOW && !wp))) {
      self->set_hover(nullptr);
    }
    return DefSubclassProc(ctl, msg, wp, lp);
  }

  HBRUSH feedback_brush(HDC dc, bool pressed) const {
    SetDCBrushColor(dc, dark_ ? (pressed ? RGB(65, 73, 84) : RGB(49, 55, 64))
                              : (pressed ? RGB(211, 220, 230) : RGB(231, 236, 242)));
    return static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
  }

  static LRESULT CALLBACK eye_subclass(HWND ctl, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto* self = reinterpret_cast<EditWorkbench*>(data);
    if (self) {
      const bool is_color = (GetDlgCtrlID(ctl) == kIdEyeColor);
      if (msg == WM_LBUTTONDOWN) {
        if (is_color) self->bypass_color_ = true; else self->bypass_lift_ = true;
        SetCapture(ctl); InvalidateRect(ctl, nullptr, TRUE);
        if (self->curve_) InvalidateRect(self->curve_, nullptr, FALSE);
        self->hist_dirty_ = true;
        self->render(); return 0;
      }
      if (msg == WM_LBUTTONUP || msg == WM_CAPTURECHANGED) {
        if (is_color) self->bypass_color_ = false; else self->bypass_lift_ = false;
        if (msg == WM_LBUTTONUP && GetCapture() == ctl) ReleaseCapture();
        InvalidateRect(ctl, nullptr, TRUE);
        if (self->curve_) InvalidateRect(self->curve_, nullptr, FALSE);
        self->hist_dirty_ = true;
        self->render(); return 0;
      }
    }
    return DefSubclassProc(ctl, msg, wp, lp);
  }

  static LRESULT CALLBACK root_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<EditWorkbench*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
      self = static_cast<EditWorkbench*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
      case WM_SETCURSOR:
        if (self->img_w_ && !self->extracting_ && self->readout_slider(reinterpret_cast<HWND>(wp))) {
          SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
          return TRUE;
        }
        break;
      case WM_TIMER:
        if (wp == kTimerFullscreenBar) {
          POINT pt{};
          if (self->fullscreen_bar_ && GetCursorPos(&pt) && ScreenToClient(hwnd, &pt))
            self->update_fullscreen_bar(pt);
          return 0;
        }
        if (wp == kTimerRender) {
          self->flush_notify();
          return 0;
        }
        break;
      case WM_ERASEBKGND: {
        RECT rc{}; GetClientRect(hwnd, &rc);
        FillRect(reinterpret_cast<HDC>(wp), &rc, self->bg_brush_ ? self->bg_brush_ : static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return 1;
      }
      case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, self->fg_);
        const HWND control = reinterpret_cast<HWND>(lp);
        if (control == self->hover_ && self->readout_slider(control))
          return reinterpret_cast<LRESULT>(self->feedback_brush(dc, false));
        return reinterpret_cast<LRESULT>(self->bg_brush_);
      }
      case WM_CTLCOLOREDIT:
      case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetBkColor(dc, self->surf_);
        SetTextColor(dc, self->fg_);
        return reinterpret_cast<LRESULT>(self->surface_brush_ ? self->surface_brush_ : self->bg_brush_);
      }
      case WM_DRAWITEM: {
        const auto* di = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (!di) break;
        HDC dc = di->hDC;
        if (di->CtlID == kIdProbeRow) { self->draw_probe(dc, di->rcItem); return TRUE; }
        const bool disabled = (di->itemState & ODS_DISABLED) != 0;
        const bool hot = !disabled && self->hover_ == di->hwndItem;
        // Eye buttons capture the mouse themselves for hold-to-compare.
        const bool pressed = !disabled && ((di->itemState & ODS_SELECTED) ||
            (di->CtlID == kIdEyeLift && self->bypass_lift_) ||
            (di->CtlID == kIdEyeColor && self->bypass_color_));
        HBRUSH face = self->surface_brush_ ? self->surface_brush_ : GetSysColorBrush(COLOR_BTNFACE);
        if (di->CtlID!=kIdFrameBtn && (hot || pressed)) face = self->feedback_brush(dc, pressed);
        FillRect(dc, &di->rcItem, self->bg_brush_ ? self->bg_brush_ : GetSysColorBrush(COLOR_WINDOW));
        HPEN bp = CreatePen(PS_SOLID, 1, self->dark_ ? RGB(68, 73, 81) : RGB(209, 215, 222));
        HGDIOBJ op = SelectObject(dc, bp), ob = SelectObject(dc, face);
        const auto& rc = di->rcItem;
        RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, 10, 10);
        SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(bp);
        const bool preset = di->CtlID >= kIdPresetBase && di->CtlID < kIdPresetBase + 5;
        const COLORREF active = self->dark_ ? RGB(100, 180, 250) : RGB(0, 112, 214);
        const COLORREF compare = self->dark_ ? RGB(230, 120, 80) : RGB(220, 78, 20);
        if (preset || di->CtlID == kIdFrameBtn) {
          if (preset) {
            // Keep the native fill, clipping out the theme's bright outer rim.
            if (HTHEME theme = OpenThemeData(di->hwndItem, L"BUTTON")) {
              RECT inside = di->rcItem;
              InflateRect(&inside, -1, -1);
              RECT bounds = di->rcItem;
              const int bleed = MulDiv(3, self->dpi_, 96);
              InflateRect(&bounds, bleed, bleed);
              const int state = disabled ? PBS_DISABLED : pressed ? PBS_PRESSED : hot ? PBS_HOT : PBS_NORMAL;
              const int saved = SaveDC(dc);
              HRGN mask = CreateRoundRectRgn(inside.left, inside.top, inside.right + 1, inside.bottom + 1, 8, 8);
              if (saved && mask) {
                ExtSelectClipRgn(dc, mask, RGN_AND);
                DrawThemeBackground(theme, dc, BP_PUSHBUTTON, state, &bounds, &inside);
              }
              if (saved) RestoreDC(dc, saved);
              if (mask) DeleteObject(mask);
              CloseThemeData(theme);
            }
          }
          const COLORREF text_col = disabled ? self->muted_
              : (!preset && self->frame_on_ ? active : self->fg_);
          wchar_t text[64]{};
          GetWindowTextW(di->hwndItem, text, 64);
          HFONT font = preset ? self->font_ : self->label_font_;
          HGDIOBJ of = font ? SelectObject(dc, font) : nullptr;
          SetBkMode(dc, TRANSPARENT);
          SetTextColor(dc, text_col);
          RECT tr = di->rcItem;
          if(!preset) {
            RECT arrow=tr;
            arrow.left=tr.right-MulDiv(24,self->dpi_,96);
            tr.right=arrow.left;
            if(hot || pressed) {
              RECT half=(pressed?self->arrow_down_:self->arrow_hot_)?arrow:tr;
              int saved=SaveDC(dc);
              IntersectClipRect(dc,half.left,half.top,half.right,half.bottom);
              SelectObject(dc,self->feedback_brush(dc,pressed));
              SelectObject(dc,GetStockObject(NULL_PEN));
              RoundRect(dc,rc.left+1,rc.top+1,rc.right-1,rc.bottom-1,9,9);
              RestoreDC(dc,saved);
            }
            int pad=MulDiv(6,self->dpi_,96);
            RECT line{arrow.left,pad,arrow.left+1,arrow.bottom-pad};
            SetDCBrushColor(dc,self->muted_);
            FillRect(dc,&line,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            InflateRect(&arrow,MulDiv(4,self->dpi_,96),0);
            icons::draw_lucide_chevron(dc,arrow,text_col,2,self->dpi_);
          }
          DrawTextW(dc, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
          if (of) SelectObject(dc, of);
          return TRUE;
        }
        if (di->CtlID == kIdEyeLift) icons::draw_lucide_eye(dc, di->rcItem, self->bypass_lift_ ? compare : self->fg_, self->bypass_lift_, self->dpi_);
        else if (di->CtlID == kIdEyeColor) icons::draw_lucide_eye(dc, di->rcItem, self->bypass_color_ ? compare : self->fg_, self->bypass_color_, self->dpi_);
        else if (di->CtlID == kIdHistBtn) icons::draw_lucide_histogram(dc, di->rcItem, self->show_hist_ ? active : self->fg_, self->dpi_);
        else if (di->CtlID == kIdProbeBtn) icons::draw_dropper(dc, di->rcItem, self->show_probe_ ? active : self->fg_);
        else if (di->CtlID == kIdResetBtn) icons::draw_lucide_reset(dc, di->rcItem, self->fg_, self->dpi_);
        else if (di->CtlID == kIdToggleLeft) icons::draw_lucide_chevron(dc, di->rcItem, self->fg_, self->left_collapsed_ ? 1 : 0, self->dpi_);
        else if (di->CtlID == kIdToggleRight) icons::draw_lucide_chevron(dc, di->rcItem, self->fg_, self->right_collapsed_ ? 0 : 1, self->dpi_);
        else if (di->CtlID == kIdToggleSliders) icons::draw_lucide_chevron(dc, di->rcItem, self->fg_, self->sliders_collapsed_ ? 3 : 2, self->dpi_);
        else if (di->CtlID == kIdFullscreen) icons::draw_lucide_maximize(dc, di->rcItem, self->fg_, self->fullscreen_, self->dpi_);
        return TRUE;
      }
      case WM_CONTEXTMENU:
        if(reinterpret_cast<HWND>(wp)==self->frame_btn_ && self->on_frame_menu) {
          self->on_frame_menu(self->frame_btn_);
          return 0;
        }
        break;
      case WM_COMMAND: {
        const int id = LOWORD(wp);
        if (HIWORD(wp) == STN_CLICKED && self->readout_slider(reinterpret_cast<HWND>(lp))) {
          self->begin_value_edit(reinterpret_cast<HWND>(lp));
          return 0;
        }
        if (id == kIdToggleLeft && self->on_toggle_left) { self->on_toggle_left(); return 0; }
        if (id == kIdToggleRight && self->on_toggle_right) { self->on_toggle_right(); return 0; }
        if (id == kIdToggleSliders) {
          self->sliders_collapsed_ = !self->sliders_collapsed_;
          RECT rc{}; GetClientRect(hwnd, &rc);
          self->layout(rc.right, rc.bottom);
          InvalidateRect(self->sliders_toggle_btn_, nullptr, TRUE);
          self->render(); return 0;
        }
        if (id == kIdZoomCombo && HIWORD(wp) == CBN_SELCHANGE) {
          const int idx = static_cast<int>(SendMessageW(self->zoom_combo_, CB_GETCURSEL, 0, 0));
          static constexpr float kZ[6] = {0.0f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
          if (idx == 0) { self->set_fit(); }
          else if (idx > 0 && idx < 6) {
            RECT rc{}; GetClientRect(self->canvas_, &rc);
            self->set_zoom(kZ[idx], POINT{rc.right / 2, rc.bottom / 2});
          }
          return 0;
        }
        if (id == kIdZoomCombo && HIWORD(wp) == CBN_EDITCHANGE) {
          if (!self->updating_zoom_text_) self->zoom_edit_dirty_ = true;
          return 0;
        }
        if (id == kIdFullscreen) {
          if (self->on_toggle_fullscreen) self->on_toggle_fullscreen();
          return 0;
        }
        if (id == kIdFrameBtn) {
          if(self->arrow_down_ && self->on_frame_menu) {
            self->arrow_down_=false;
            self->on_frame_menu(self->frame_btn_);
            return 0;
          }
          self->set_frame_preview(!self->frame_on_);
          if (self->on_frame_changed) self->on_frame_changed(self->frame_on_);
          return 0;
        }
        if (id == kIdProbeBtn) {
          self->show_probe_ = !self->show_probe_;
          self->clear_probe();
          RECT rc{}; GetClientRect(hwnd, &rc);
          self->layout(rc.right, rc.bottom);
          self->clamp_pan();
          self->sync_zoom_combo();
          InvalidateRect(self->probe_btn_, nullptr, TRUE);
          self->render();
          return 0;
        }
        if (id == kIdHistBtn) {
          self->show_hist_ = !self->show_hist_;
          self->hist_dirty_ = true;
          InvalidateRect(self->hist_btn_, nullptr, TRUE);
          self->render();
          return 0;
        }
        if (id == kIdResetBtn) {
          self->mode_ = "identity"; self->mult_ = 1.0; self->target_nits_ = self->ref_peak();
          self->bias_ = 0.50; self->color_boost_ = 0.0;
          self->sync_controls(); self->notify(); return 0;
        }
        if (id >= kIdPresetBase && id < kIdPresetBase + 5) {
          static constexpr double kVals[5] = {0.05, 0.20, 0.50, 0.80, 0.95};
          self->bias_ = kVals[id - kIdPresetBase];
          if (self->mode_ == "identity") { self->mode_ = "mult"; self->mult_ = 1.0; }
          self->sync_controls(); self->notify(); return 0;
        }
        break;
      }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  static LRESULT CALLBACK canvas_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<EditWorkbench*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
      self = static_cast<EditWorkbench*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) && self->show_hist_ &&
        !self->fullscreen_ && self->hist_srv_) {
      const RECT box = self->scope_box();
      if (PtInRect(&box, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)})) {
        self->waveform_ = !self->waveform_;
        self->hist_dirty_ = true;
        self->render();
        return 0;
      }
    }
    switch (msg) {
      case WM_SIZE:
        self->resize_swapchain();
        self->clamp_pan();
        if (!self->zoom_edit_dirty_) self->sync_zoom_combo();
        self->render();
        return 0;
      case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        RECT rc{}; GetClientRect(hwnd, &rc);
        const float old_s = self->fit_ ? self->fitted_scale(rc) : self->zoom_;
        const float factor = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1.2f : (1.0f / 1.2f);
        self->set_zoom(old_s * factor, pt);
        return 0;
      }
      case WM_LBUTTONDBLCLK: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (self->fit_) self->set_zoom(1.0f, pt);
        else self->set_fit();
        return 0;
      }
      case WM_LBUTTONDOWN:
        self->commit_zoom_edit();
        SetFocus(hwnd);
        self->dragging_ = true; self->drag_pt_ = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        self->drag_px_ = self->pan_x_; self->drag_py_ = self->pan_y_;
        SetCapture(hwnd); return 0;
      case WM_TIMER:
        if (wp == kTimerProbe) { if (self->probe_timer_) self->request_probe(); return 0; }
        break;
      case WM_MOUSELEAVE:
        self->cursor_.reset();
        if (!self->pinned_) self->request_probe();
        return 0;
      case WM_RBUTTONDOWN:
        if (self->show_probe_ && !self->fullscreen_) {
          self->commit_zoom_edit();
          SetFocus(hwnd);
          if (self->unpin_probe()) return 0;
          const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
          const RECT box = self->scope_box();
          if (!PtInRect(&box, pt)) {
            self->pinned_ = self->image_pixel(pt);
            if (self->pinned_) self->render();
          }
          return 0;
        }
        [[fallthrough]];
      case WM_MBUTTONDOWN:
        self->commit_zoom_edit();
        SetFocus(hwnd);
        return 0;
      case WM_MOUSEMOVE:
        if (self->fullscreen_)
          self->update_fullscreen_bar({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (self->show_probe_ && !self->fullscreen_) {
          const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
          const RECT box = self->scope_box();
          if (!self->cursor_) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
          }
          if (!PtInRect(&box, pt)) self->cursor_ = pt;
          else self->cursor_.reset();
          if (!self->dragging_ && !self->pinned_) self->request_probe();
        }
        if (self->dragging_) {
          const int cx = GET_X_LPARAM(lp), cy = GET_Y_LPARAM(lp);
          const float raw_x = self->drag_px_ + (cx - self->drag_pt_.x);
          const float raw_y = self->drag_py_ + (cy - self->drag_pt_.y);
          self->pan_x_ = raw_x;
          self->pan_y_ = raw_y;
          self->clamp_pan();
          // Re-anchor drag origin on boundary hit to avoid dead-zone lag when reversing direction.
          if (self->pan_x_ != raw_x) { self->drag_px_ = self->pan_x_; self->drag_pt_.x = cx; }
          if (self->pan_y_ != raw_y) { self->drag_py_ = self->pan_y_; self->drag_pt_.y = cy; }
          self->render(); return 0;
        }
        break;
      case WM_LBUTTONUP:
      case WM_CAPTURECHANGED:
        if (self->dragging_) { self->dragging_ = false; if (msg == WM_LBUTTONUP && GetCapture() == hwnd) ReleaseCapture(); return 0; }
        break;
      case WM_PAINT: {
        PAINTSTRUCT ps{}; BeginPaint(hwnd, &ps); self->render(); EndPaint(hwnd, &ps); return 0;
      }
      case WM_ERASEBKGND: return 1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  static LRESULT CALLBACK curve_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<EditWorkbench*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
      self = static_cast<EditWorkbench*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (msg == WM_PRINTCLIENT && self) {
      RECT rc{};
      GetClientRect(hwnd, &rc);
      self->draw_curve(reinterpret_cast<HDC>(wp), rc);
      return 0;
    }
    if (msg == WM_PAINT && self) {
      PAINTSTRUCT ps{}; HDC dc = BeginPaint(hwnd, &ps); RECT rc{}; GetClientRect(hwnd, &rc);
      const int cw = std::max(1, static_cast<int>(rc.right - rc.left));
      const int ch = std::max(1, static_cast<int>(rc.bottom - rc.top));
      HDC mem = CreateCompatibleDC(dc);
      HBITMAP bmp = CreateCompatibleBitmap(dc, cw, ch);
      HGDIOBJ old = SelectObject(mem, bmp);
      self->draw_curve(mem, rc);
      BitBlt(dc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
      SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem);
      EndPaint(hwnd, &ps); return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  static LRESULT CALLBACK hist_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<EditWorkbench*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
      self = static_cast<EditWorkbench*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (msg == WM_PAINT && self) {
      PAINTSTRUCT ps{}; HDC dc = BeginPaint(hwnd, &ps); RECT rc{}; GetClientRect(hwnd, &rc);
      const int cw = std::max(1, static_cast<int>(rc.right - rc.left));
      const int ch = std::max(1, static_cast<int>(rc.bottom - rc.top));
      HDC mem = CreateCompatibleDC(dc);
      HBITMAP bmp = CreateCompatibleBitmap(dc, cw, ch);
      HGDIOBJ old = SelectObject(mem, bmp);
      self->draw_histogram(mem, rc);
      BitBlt(dc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
      SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem);
      EndPaint(hwnd, &ps); return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  HWND parent_ = nullptr, root_ = nullptr, canvas_ = nullptr, curve_ = nullptr, hist_ = nullptr;
  HWND toggle_left_btn_ = nullptr, toggle_right_btn_ = nullptr, sliders_toggle_btn_ = nullptr;
  HWND header_label_ = nullptr, readout_top_ = nullptr, frame_btn_ = nullptr, hist_btn_ = nullptr, reset_btn_ = nullptr;
  HWND zoom_combo_ = nullptr, zoom_edit_ = nullptr, fullscreen_btn_ = nullptr;
  bool arrow_hot_=false, arrow_down_=false;
  HWND hover_ = nullptr;
  HWND value_edit_ = nullptr, editing_readout_ = nullptr;
  HWND lbl_nits_ = nullptr, sl_nits_ = nullptr, readout_nits_ = nullptr, eye_lift_ = nullptr;
  HWND lbl_mult_ = nullptr, sl_mult_ = nullptr, readout_mult_ = nullptr;
  HWND lbl_bias_ = nullptr, sl_bias_ = nullptr, readout_bias_ = nullptr, presets_[5]{};
  HWND lbl_color_ = nullptr, sl_color_ = nullptr, readout_color_ = nullptr, eye_color_ = nullptr;
  FlatSliderState st_nits_{kNitsScale}, st_mult_{kMultiplierScale};
  FlatSliderState st_bias_{kMidtoneScale}, st_color_{kBoostScale};
  HBRUSH bg_brush_ = nullptr, surface_brush_ = nullptr;
  std::vector<std::pair<size_t, uint32_t>> scope_labels_;
  bool labels_waveform_ = false;
  HFONT plot_font_ = nullptr;
  HFONT font_ = nullptr, label_font_ = nullptr;
  ULONG_PTR gdip_token_ = 0;
  bool dark_ = false;
  COLORREF bg_ = RGB(244, 246, 248), surf_ = RGB(255, 255, 255), fg_ = RGB(28, 35, 43), muted_ = RGB(92, 104, 116);
  int dpi_ = 96;
  HWND probe_row_ = nullptr, probe_btn_ = nullptr;
  bool show_probe_ = false;
  bool show_hist_ = false, left_collapsed_ = false, right_collapsed_ = false, sliders_collapsed_ = false;
  bool extracting_ = false;
  bool fp32_ = false;
  bool bypass_lift_ = false, bypass_color_ = false, frame_on_ = false, is_sdr_ = false, has_hist_ = false;
  std::wstring upload_error_, gpu_error_;
  bool fit_ = true, dragging_ = false, fullscreen_ = false, fullscreen_bar_ = false;
  bool updating_zoom_text_ = false, zoom_edit_dirty_ = false;
  float zoom_ = 1.0f, pan_x_ = 0.0f, pan_y_ = 0.0f, drag_px_ = 0.0f, drag_py_ = 0.0f;
  POINT drag_pt_{};
  double reference_nits_ = 203.0;
  bool sparse_highlights_ = false;
  std::string mode_ = "identity";
  double target_nits_ = 1000.0, mult_ = 1.0, bias_ = 0.50, color_boost_ = 0.0;
  bool has_camera_ = false, has_parameters_ = false;
  std::vector<uint8_t> exif_, xmp_;
  std::string frame_font_path_, frame_logo_dir_;
  float cap_scale_=1;
  hdrbridge::ConversionOptions frame_options_;
  hdrbridge::PreviewFrameOverlay frame_ov_;
  bool overlay_ready_ = false;
  uint32_t img_w_ = 0, img_h_ = 0;
  std::vector<std::array<double, 4>> bg_src_20_;
  int bg_w_ = 0, bg_h_ = 0;

  Microsoft::WRL::ComPtr<ID3D11Device> dev_;
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx_;
  Microsoft::WRL::ComPtr<IDXGISwapChain1> sc_;
  Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv_;
  Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
  Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
  Microsoft::WRL::ComPtr<ID3D11SamplerState> smp_;
  Microsoft::WRL::ComPtr<ID3D11Buffer> cb_;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv_, bg_srv_, cap_srv_, hist_srv_;
  Microsoft::WRL::ComPtr<ID3D11PixelShader> hist_ps_, cap_ps_;
  Microsoft::WRL::ComPtr<ID3D11BlendState> hist_blend_;
  std::vector<MipTexLevel> levels_;
  std::vector<hdrbridge::preview::LevelExtent> level_extents_;
  hdrbridge::preview::RgbScope scope_;
  Microsoft::WRL::ComPtr<ID3D11ComputeShader> scope_cs_[2];
  bool waveform_ = false;
  int scope_resolution_ = 0;
  bool hist_dirty_ = true;
  bool render_dirty_ = false, frame_bg_dirty_ = false, render_timer_armed_ = false;
  uint64_t bg_gen_ = 0, bg_cache_gen_ = 0;
  bool bg_cache_valid_ = false, bg_cache_bypass_ = false;
  double bg_cache_ref_ = 0.0, bg_cache_tgt_ = 0.0, bg_cache_bias_ = 0.0, bg_cache_boost_ = 0.0;
  ULONGLONG last_render_ms_ = 0;
  int hist_w_ = 0, hist_h_ = 0;
};

}  // namespace hdrbridge::desktop
