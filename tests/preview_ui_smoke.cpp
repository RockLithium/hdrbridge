#include <Windows.h>

#include <chrono>
#include <cmath>
#include <iostream>
#include <string>
#include <thread>

namespace {
HWND wait_for_window(const wchar_t* class_name, DWORD process_id,
                     bool visible_only, int timeout_ms) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, class_name, nullptr))) {
      DWORD owner = 0;
      GetWindowThreadProcessId(window, &owner);
      if (owner == process_id && (!visible_only || IsWindowVisible(window))) return window;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return nullptr;
}

HWND child_with_text(HWND parent, const wchar_t* expected) {
  struct Search { const wchar_t* expected; HWND result = nullptr; } search{expected};
  EnumChildWindows(parent, [](HWND child, LPARAM parameter) -> BOOL {
    auto* search = reinterpret_cast<Search*>(parameter);
    wchar_t text[128]{};
    GetWindowTextW(child, text, 128);
    if (std::wstring(text) == search->expected) {
      search->result = child;
      return FALSE;
    }
    return TRUE;
  }, reinterpret_cast<LPARAM>(&search));
  return search.result;
}

HWND child_with_class(HWND parent, const wchar_t* expected) {
  struct Search { const wchar_t* expected; HWND result = nullptr; } search{expected};
  EnumChildWindows(parent, [](HWND child, LPARAM parameter) -> BOOL {
    auto* search = reinterpret_cast<Search*>(parameter);
    wchar_t cls[128]{};
    GetClassNameW(child, cls, 128);
    if (std::wstring(cls) == search->expected) {
      search->result = child;
      return FALSE;
    }
    return TRUE;
  }, reinterpret_cast<LPARAM>(&search));
  return search.result;
}

void click_button(HWND parent, HWND button) {
  SendMessageW(parent, WM_COMMAND,
               MAKEWPARAM(GetDlgCtrlID(button), BN_CLICKED),
               reinterpret_cast<LPARAM>(button));
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc != 3) return 2;
  std::wstring command = L"\"" + std::wstring(argv[1]) + L"\" \"" + argv[2] + L"\"";
  STARTUPINFOW startup{sizeof(startup)};
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0,
                      nullptr, nullptr, &startup, &process)) return 3;
  CloseHandle(process.hThread);
  const auto finish = [&] {
    HWND main = wait_for_window(L"HDRBridgeMainWindow", process.dwProcessId, false, 250);
    if (main) PostMessageW(main, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(process.hProcess, 5000) == WAIT_TIMEOUT) {
      TerminateProcess(process.hProcess, 9);
      WaitForSingleObject(process.hProcess, 1000);
    }
    CloseHandle(process.hProcess);
  };

  HWND main = wait_for_window(L"HDRBridgeMainWindow", process.dwProcessId, true, 8000);
  if (!main) { finish(); return 4; }
  HWND edit_root = child_with_class(main, L"HDRBridgeEditRoot");
  if (!edit_root) { finish(); return 5; }
  const bool initially_visible = IsWindowVisible(edit_root) != FALSE;
  HWND toggle_button = child_with_text(main, initially_visible ? L"Hide" : L"Preview");
  if (!toggle_button) { finish(); return 6; }
  SetWindowPos(main, nullptr, 40, 40, 1500, 900, SWP_NOZORDER);
  if (!initially_visible) {
    click_button(main, toggle_button);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    if (!IsWindowVisible(edit_root)) { finish(); return 7; }
  }
  HWND hide_button = child_with_text(main, L"Hide");
  if (!hide_button) { finish(); return 8; }
  HWND canvas = child_with_class(edit_root, L"HDRBridgeEditCanvas");
  HWND zoom = child_with_class(edit_root, L"ComboBox");
  if (!canvas || !zoom) { finish(); return 9; }

  std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  RECT client{};
  GetClientRect(canvas, &client);
  POINT anchor{client.right / 2, client.bottom / 2};
  ClientToScreen(canvas, &anchor);
  SendMessageW(canvas, WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, WHEEL_DELTA),
               MAKELPARAM(anchor.x, anchor.y));
  wchar_t zoom_before_drag[32]{}, zoom_after_drag[32]{};
  GetWindowTextW(zoom, zoom_before_drag, 32);
  SendMessageW(canvas, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(anchor.x - client.left, anchor.y - client.top));
  SendMessageW(canvas, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(client.right / 2 + 20, client.bottom / 2 + 15));
  SendMessageW(canvas, WM_LBUTTONUP, 0, MAKELPARAM(client.right / 2 + 20, client.bottom / 2 + 15));
  GetWindowTextW(zoom, zoom_after_drag, 32);
  if (std::wstring(zoom_before_drag) != zoom_after_drag) {
    finish(); return 10;
  }
  SendMessageW(canvas, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(client.right / 2, client.bottom / 2));
  if (SendMessageW(zoom, CB_GETCURSEL, 0, 0) != 0) {
    finish(); return 11;
  }

  HWND reset = child_with_text(main, L"Reset layout");
  if (!reset) { finish(); return 12; }
  click_button(main, reset);
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  if (!IsWindowVisible(edit_root)) { finish(); return 13; }

  click_button(main, hide_button);
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  if (IsWindowVisible(edit_root) || !child_with_text(main, L"Preview")) {
    finish(); return 14;
  }
  click_button(main, child_with_text(main, L"Preview"));
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  if (!IsWindowVisible(edit_root)) { finish(); return 15; }
  if (!initially_visible) {
    HWND current_hide = child_with_text(main, L"Hide");
    if (current_hide) {
      click_button(main, current_hide);
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
  }
  finish();
  std::cout << "preview UI smoke passed\n";
  return 0;
}
