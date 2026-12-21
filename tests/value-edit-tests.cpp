#include "edit_panel.h"

#include <iostream>

#define CHECK(expr) do { if (!(expr)) { std::cerr << "Failed: " #expr "\n"; return 1; } } while (false)

int main() {
  InitCommonControls();
  HWND parent = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 900, 600,
                              nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  hdrbridge::desktop::EditWorkbench panel;
  CHECK(parent && panel.create(parent));
  panel.set_bounds(0, 0, 900, 600, 96);
  panel.show(true);
  hdrbridge::PreviewImage image;
  image.width = image.height = 1;
  image.rgba_fp16.assign(4, 0x3c00);
  image.reference_nits = 357.68;
  panel.set_image(image);
  panel.set_params("identity", 1000, 1, .5, 0, false);
  int updates = 0;
  panel.on_changed = [&] { ++updates; };
  HWND root = FindWindowExW(parent, nullptr, L"HDRBridgeEditRoot", nullptr);
  HWND edit = FindWindowExW(root, nullptr, L"EDIT", nullptr);
  CHECK(root && edit);
  namespace ui = hdrbridge::desktop::i18n;
  const auto latin = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  const auto cjk = static_cast<HFONT>(GetStockObject(SYSTEM_FONT));
  auto language = [&](bool chinese) {
    ui::chinese = chinese;
    ui::refresh();
    panel.set_fonts(latin, cjk);
    panel.set_bounds(0, 0, 900, 600, 96);
  };
  HWND zoom = FindWindowExW(root, nullptr, WC_COMBOBOXW, nullptr);
  CHECK(zoom);
  language(true);
  for (auto text : {L"预览", L"目标峰值", L"亮度倍数", L"中灰跟随", L"色彩增强", L"相框"}) {
    HWND label = FindWindowExW(root, nullptr, nullptr, text);
    CHECK(label && SendMessageW(label, WM_GETFONT, 0, 0) == reinterpret_cast<LRESULT>(cjk));
  }
  wchar_t fit[64]{};
  CHECK(SendMessageW(zoom, CB_GETLBTEXT, 0, reinterpret_cast<LPARAM>(fit)) > 0);
  CHECK(std::wstring(fit) == L"适应");
  GetWindowTextW(zoom, fit, 64);
  CHECK(std::wstring(fit).starts_with(L"适应"));
  language(false);
  CHECK(FindWindowExW(root, nullptr, L"BUTTON", L"Frame"));
  CHECK(SendMessageW(zoom, CB_GETLBTEXT, 0, reinterpret_cast<LPARAM>(fit)) > 0);
  CHECK(std::wstring(fit) == L"Fit" && updates == 0);
  HWND frame = FindWindowExW(root, nullptr, L"BUTTON", L"Frame");
  HWND number = FindWindowExW(root, nullptr, L"STATIC", L"358 nit");
  CHECK(frame && number);
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP bitmap = CreateBitmap(80, 26, 1, 32, nullptr);
  HGDIOBJ previous = SelectObject(dc, bitmap);
  auto face = [&](UINT state) {
    DRAWITEMSTRUCT draw{ODT_BUTTON, static_cast<UINT>(GetDlgCtrlID(frame)), 0,
                        ODA_DRAWENTIRE, state, frame, dc, {0, 0, 80, 26}, 0};
    SendMessageW(root, WM_DRAWITEM, draw.CtlID, reinterpret_cast<LPARAM>(&draw));
    return GetPixel(dc, 4, 4);
  };
  for (bool dark : {false, true}) {
    panel.set_theme(dark, 0, dark ? RGB(35,39,45) : RGB(255,255,255), 0, 0);
    const auto normal = face(0);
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
  SelectObject(dc, previous);
  DeleteObject(bitmap);
  DeleteDC(dc);
  auto open = [&](const wchar_t* text) {
    HWND label = FindWindowExW(root, nullptr, L"STATIC", text);
    if (!label) return false;
    SendMessageW(label, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4));
    SendMessageW(label, WM_LBUTTONUP, 0, MAKELPARAM(4, 4));
    return (GetWindowLongPtrW(edit, GWL_STYLE) & WS_VISIBLE) != 0;
  };
  auto key = [&](WPARAM code) { SendMessageW(edit, WM_KEYDOWN, code, 0); };
  auto type = [&](const wchar_t* text) {
    SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(text));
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
  CHECK(open(L"6000 nit↑"));
  type(L"10001x");
  key(VK_RETURN);
  CHECK(updates == 1 && panel.target_nits() == 6000);
  CHECK(open(L"6000 nit↑"));
  type(L"0");
  key(VK_ESCAPE);
  CHECK(updates == 1 && panel.target_nits() == 6000);
  CHECK(open(L"16.77×↑"));
  type(L"55");
  SetFocus(FindWindowExW(root, nullptr, L"HDRBridgeEditCanvas", nullptr));
  CHECK(updates == 2 && panel.multiplier() == 50 && panel.eff_target() == 10000);
  CHECK(open(L"0.50"));
  type(L".001");
  panel.commit_value_if_outside(root);
  CHECK(updates == 3 && panel.midtone_follow() == .05);
  CHECK(open(L"0%"));
  type(L"74.5");
  key(VK_RETURN);
  CHECK(updates == 4 && panel.color_boost() == .75);
  CHECK(open(L"50.00×↑"));
  type(L"-1");
  key(VK_RETURN);
  CHECK(updates == 5 && panel.multiplier() == 0 && panel.eff_target() == 0);
  panel.set_params("identity", 1000, 1, .5, 0, false);
  CHECK(open(L"358 nit"));
  type(L"358");
  key(VK_RETURN);
  CHECK(updates == 6 && panel.mode() == "nits" && panel.eff_target() == 358);
  CHECK(open(L"358 nit"));
  type(L"201.2");
  CHECK(updates == 6 && panel.eff_target() == 358);
  key(VK_RETURN);
  CHECK(updates == 7 && panel.eff_target() == 201);
  CHECK(open(L"201 nit"));
  type(L"12000");
  key(VK_RETURN);
  CHECK(updates == 8 && panel.eff_target() == 10000);
  for (auto text : {L"0.05", L"0.20", L"0.50", L"0.80", L"0.95"}) {
    HWND preset = FindWindowExW(root, nullptr, L"BUTTON", text);
    CHECK(preset && (GetWindowLongPtrW(preset, GWL_STYLE) & BS_TYPEMASK) == BS_OWNERDRAW);
    SendMessageW(preset, BM_CLICK, 0, 0);
    CHECK(panel.midtone_follow() == std::stod(text));
  }
  panel.set_params("mult", 1000, .5, .5, .1, false);
  language(true);
  CHECK(FindWindowExW(root, nullptr, L"STATIC", L"增强仅限提亮"));
  panel.set_extraction(true, "identity", false);
  CHECK(FindWindowExW(root, nullptr, L"STATIC", L"提取 Gain Map"));
  CHECK(!open(L"0.50"));
  DestroyWindow(parent);
  return 0;
}
