#include "edit_panel.h"

#include "win32-test.h"

using namespace win32_test;

int main() {
  InitCommonControls();
  HWND parent = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 900, 600,
                              nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  hdrbridge::desktop::EditWorkbench panel;
  CHECK(parent && panel.create(parent));
  for (int w : {236, 295}) {
    const int h = w * 128 / 236;
    Gdiplus::Bitmap plot(w, h, PixelFormat32bppARGB);
    {
      Gdiplus::Graphics g(&plot);
      g.Clear(Gdiplus::Color(0, 0, 0, 0));
      g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
      hdrbridge::desktop::draw_plot_border(g, w, h, Gdiplus::Color(140, 110, 120, 138));
    }
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        Gdiplus::Color pixel;
        CHECK(plot.GetPixel(x, y, &pixel) == Gdiplus::Ok);
        const bool edge = x == 0 || x == w - 1 || y == 0 || y == h - 1;
        CHECK(pixel.GetA() == (edge ? 140 : 0));
      }
    }
  }
  panel.set_bounds(0, 0, 900, 600, 96);
  panel.show(true);
  hdrbridge::PreviewImage image;
  image.width = image.height = 1;
  image.rgba_fp16.assign(4, 0x3c00);
  using hdrbridge::desktop::brightness_text;
  CHECK(brightness_text(500000) == L"500000" && brightness_text(1e6) == L"1E+06");
  image.linear_fp32 = true;
  image.rgba_fp32 = {1e34f, 0.f, 0.f, 1.f};
  image.reference_nits = std::numeric_limits<float>::max();
  panel.set_image(image);
  panel.set_params("mult", 1000, 50, .5, 0, false);
  CHECK(brightness_text(panel.eff_target()) == L"3.4E+38");
  image.linear_fp32 = false;
  image.rgba_fp32.clear();
  image.reference_nits = 357.68;
  panel.set_image(image);
  panel.set_params("identity", 1000, 1, .5, 0, false);
  int updates = 0;
  panel.on_changed = [&] { ++updates; };
  HWND root = FindWindowExW(parent, nullptr, L"HDRBridgeEditRoot", nullptr);
  HWND edit = FindWindowExW(root, nullptr, L"EDIT", nullptr);
  CHECK(root && edit);
  HWND curve = FindWindowExW(root, nullptr, L"HDRBridgeEditCurve", nullptr);
  CHECK(curve);
  RECT plotRect{};
  GetClientRect(curve, &plotRect);
  const int pw = plotRect.right, ph = plotRect.bottom;
  Surface plotSurface(pw, ph);
  const auto plotDC = plotSurface.dc;
  for (bool dark : {false, true}) {
    panel.set_theme(dark, 0, 0, 0, 0);
    PatBlt(plotDC, 0, 0, pw, ph, dark ? WHITENESS : BLACKNESS);
    plotSurface.paint(curve);
    const auto background = dark ? RGB(18, 20, 24) : RGB(250, 252, 254);
    const auto border = GetPixel(plotDC, 0, 5);
    CHECK(border != CLR_INVALID && border != background);
    for (int i = 0; i < 2; ++i) {
      const auto expected = i == 0 ? border : background;
      CHECK(GetPixel(plotDC, i, 5) == expected);
      CHECK(GetPixel(plotDC, pw - 1 - i, 5) == expected);
      CHECK(GetPixel(plotDC, 5, i) == expected);
      CHECK(GetPixel(plotDC, 5, ph - 1 - i) == expected);
    }
  }
  namespace ui = hdrbridge::desktop::i18n;
  const auto latin = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  const auto cjk = static_cast<HFONT>(GetStockObject(SYSTEM_FONT));
  auto language = [&](ui::Language selected) {
    ui::language = selected;
    ui::refresh();
    panel.set_fonts(latin, cjk);
    panel.set_bounds(0, 0, 900, 600, 96);
  };
  HWND zoom = FindWindowExW(root, nullptr, WC_COMBOBOXW, nullptr);
  CHECK(zoom);
  HWND fullscreen = GetDlgItem(root, GetDlgCtrlID(zoom) + 1);
  CHECK(fullscreen);
  HWND canvas = FindWindowExW(root, nullptr, L"HDRBridgeEditCanvas", nullptr);
  CHECK(canvas);
  auto visible = [](HWND h) { return (GetWindowLongPtrW(h, GWL_STYLE) & WS_VISIBLE) != 0; };
  for (int dpi : {96, 120, 144, 192, 96}) {
    panel.set_bounds(0, 0, 900, 800, dpi);
    for (bool full : {true, false}) {
      panel.set_fullscreen_state(full);
      RECT a{}, b{};
      CHECK(GetWindowRect(zoom, &a) && GetWindowRect(fullscreen, &b));
      CHECK(a.top == b.top && a.bottom == b.bottom);
      CHECK(visible(zoom) == !full && visible(fullscreen) == !full);
      if (full) {
        RECT before{}, after{};
        CHECK(GetClientRect(canvas, &before) && before.bottom == 800);
        SendMessageW(canvas, WM_MOUSEMOVE, 0, MAKELPARAM(400, 799));
        CHECK(visible(zoom) && visible(fullscreen));
        CHECK(GetClientRect(canvas, &after) && EqualRect(&before, &after));
        SendMessageW(canvas, WM_MOUSEMOVE, 0, MAKELPARAM(400, 200));
        CHECK(!visible(zoom) && !visible(fullscreen));
      }
    }
  }
  language(ui::Language::simplifiedChinese);
  for (auto text : {L"预览", L"目标峰值", L"亮度倍数", L"中灰跟随", L"色彩增强", L"相框"}) {
    HWND label = FindWindowExW(root, nullptr, nullptr, text);
    CHECK(label && SendMessageW(label, WM_GETFONT, 0, 0) == reinterpret_cast<LRESULT>(cjk));
  }
  wchar_t fit[64]{};
  CHECK(SendMessageW(zoom, CB_GETLBTEXT, 0, reinterpret_cast<LPARAM>(fit)) > 0);
  CHECK(std::wstring(fit) == L"适应");
  GetWindowTextW(zoom, fit, 64);
  CHECK(std::wstring(fit).starts_with(L"适应"));
  language(ui::Language::russian);
  CHECK(FindWindowExW(root, nullptr, nullptr, L"Рамка"));
  CHECK(SendMessageW(zoom, CB_GETLBTEXT, 0, reinterpret_cast<LPARAM>(fit)) > 0);
  CHECK(std::wstring(fit) == L"Вписать");
  language(ui::Language::english);
  CHECK(SendMessageW(zoom, CB_GETLBTEXT, 0, reinterpret_cast<LPARAM>(fit)) > 0);
  CHECK(std::wstring(fit) == L"Fit" && updates == 0);
  COMBOBOXINFO combo{sizeof(combo)};
  CHECK(GetComboBoxInfo(zoom, &combo));
  auto typed_zoom = [&](const wchar_t* text) {
    SetWindowTextW(combo.hwndItem, text);
    SendMessageW(root, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(zoom), CBN_EDITCHANGE), reinterpret_cast<LPARAM>(zoom));
    SendMessageW(combo.hwndItem, WM_KEYDOWN, VK_RETURN, 0);
    GetWindowTextW(zoom, fit, 64);
    return std::wstring(fit);
  };
  CHECK(typed_zoom(L"125,75%") == L"126%");
  CHECK(typed_zoom(L"12,3.5") == L"126%");
  CHECK(typed_zoom(L"100.25%") == L"100%");
  HWND frame = FindWindowExW(root, nullptr, L"BUTTON", L"Frame");
  HWND number = FindWindowExW(root, nullptr, L"STATIC", L"358 nit");
  CHECK(frame && number);
  Surface button(80, 26);
  const auto dc = button.dc;
  auto face = [&](UINT state) {
    DRAWITEMSTRUCT draw{ODT_BUTTON, static_cast<UINT>(GetDlgCtrlID(frame)), 0,
                        ODA_DRAWENTIRE, state, frame, dc, {0, 0, 80, 26}, 0};
    SendMessageW(root, WM_DRAWITEM, draw.CtlID, reinterpret_cast<LPARAM>(&draw));
    return GetPixel(dc, 4, 4);
  };
  for (bool dark : {false, true}) {
    panel.set_theme(dark, 0, dark ? RGB(35,39,45) : RGB(255,255,255), 0, 0);
    PatBlt(dc, 0, 0, 80, 26, BLACKNESS);
    const auto normal = face(0);
    CHECK(GetPixel(dc, 0, 0) == 0);
    CHECK(GetPixel(dc, 40, 0) != normal);
    SendMessageW(frame, WM_MOUSEMOVE, 0, MAKELPARAM(4, 4));
    const auto hover = face(0);
    const auto pressed = face(ODS_SELECTED);
    CHECK(hover != normal && pressed != hover && pressed != normal);
    CHECK(face(ODS_DISABLED) == normal);
    SendMessageW(frame, WM_MOUSELEAVE, 0, 0);
    CHECK(face(0) == normal);
    auto number_brush = [&] {
      return SendMessageW(root, WM_CTLCOLORSTATIC, reinterpret_cast<WPARAM>(dc),
                          reinterpret_cast<LPARAM>(number));
    };
    const auto idle = number_brush();
    SendMessageW(number, WM_MOUSEMOVE, 0, MAKELPARAM(4, 4));
    CHECK(number_brush() != idle);
    SendMessageW(number, WM_MOUSELEAVE, 0, 0);
    CHECK(number_brush() == idle);
  }
  auto open = [&](const wchar_t* text) {
    HWND label = FindWindowExW(root, nullptr, L"STATIC", text);
    if (!label) return false;
    click(label, 4, 4);
    return (GetWindowLongPtrW(edit, GWL_STYLE) & WS_VISIBLE) != 0;
  };
  auto key = [&](WPARAM code) { SendMessageW(edit, WM_KEYDOWN, code, 0); };
  auto type = [&](const wchar_t* text) {
    SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(text));
  };
  auto enter = [&](const wchar_t* label, const wchar_t* value, WPARAM finish = VK_RETURN) {
    if (!open(label)) return false;
    type(value);
    key(finish);
    return true;
  };
  CHECK(open(L"358 nit"));
  key(VK_RETURN);
  CHECK(updates == 0 && panel.mode() == "identity" && panel.eff_target() == 357.68);
  CHECK(open(L"358 nit"));
  for (wchar_t c : std::wstring(L"6000")) {
    SendMessageW(edit, WM_CHAR, c, 0);
    CHECK(updates == 0 && panel.eff_target() == 357.68);
  }
  key(VK_UP);
  key(VK_DOWN);
  CHECK(updates == 0);
  key(VK_RETURN);
  CHECK(updates == 1 && panel.mode() == "nits" && panel.target_nits() == 6000);
  CHECK(enter(L"6000 nit↑", L"10001x"));
  CHECK(updates == 1 && panel.target_nits() == 6000);
  CHECK(enter(L"6000 nit↑", L"0", VK_ESCAPE));
  CHECK(updates == 1 && panel.target_nits() == 6000);
  CHECK(open(L"16.77×↑"));
  type(L"55");
  SetFocus(FindWindowExW(root, nullptr, L"HDRBridgeEditCanvas", nullptr));
  CHECK(updates == 2 && panel.multiplier() == 50 && panel.eff_target() == 10000);
  CHECK(open(L"0.50"));
  type(L".001");
  panel.commit_value_if_outside(root);
  CHECK(updates == 3 && panel.midtone_follow() == .05);
  CHECK(enter(L"0%", L"74.5"));
  CHECK(updates == 4 && panel.color_boost() == .75);
  CHECK(enter(L"50.00×↑", L"-1"));
  CHECK(updates == 5 && panel.multiplier() == 0 && panel.eff_target() == 0);
  panel.set_params("identity", 1000, 1, .5, 0, false);
  CHECK(enter(L"358 nit", L"358"));
  CHECK(updates == 6 && panel.mode() == "nits" && panel.eff_target() == 358);
  CHECK(open(L"358 nit"));
  type(L"201.2");
  CHECK(updates == 6 && panel.eff_target() == 358);
  key(VK_RETURN);
  CHECK(updates == 7 && panel.eff_target() == 201);
  CHECK(enter(L"201 nit", L"12000"));
  CHECK(updates == 8 && panel.eff_target() == 10000);
  for (auto text : {L"0.05", L"0.20", L"0.50", L"0.80", L"0.95"}) {
    HWND preset = FindWindowExW(root, nullptr, L"BUTTON", text);
    CHECK(preset && (GetWindowLongPtrW(preset, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW);
    SendMessageW(preset, BM_CLICK, 0, 0);
    CHECK(panel.midtone_follow() == std::stod(text));
  }
  panel.set_params("mult", 1000, .5, .5, .1, false);
  language(ui::Language::simplifiedChinese);
  CHECK(FindWindowExW(root, nullptr, L"STATIC", L"增强仅限提亮"));
  panel.set_extraction(true, "identity", false);
  CHECK(FindWindowExW(root, nullptr, L"STATIC", L"提取 Gain Map"));
  CHECK(!open(L"0.50"));
  DestroyWindow(parent);
  return 0;
}
