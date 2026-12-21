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
  panel.set_extraction(true, "identity", false);
  CHECK(!open(L"0.50"));
  DestroyWindow(parent);
  return 0;
}
