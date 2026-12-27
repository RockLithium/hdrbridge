#pragma once

#include "hdrbridge_core.h"
#include "ui_language.h"
#include <vector>

namespace hdrbridge::desktop {

struct InputDialog {
  std::vector<InputColor> draft;
  AppState* state{};
  bool settings = false;
  bool confirmation = false;
  bool chinese = i18n::chinese;
  WorkingFormat working = WorkingFormat::pq16;

  static constexpr const wchar_t* gamuts[] = {
      L"Auto", L"Rec.2020", L"ACES", L"ACEScg", L"Adobe RGB (1998)", L"DaVinci Wide Gamut", L"DCI-P3", L"P3-D65", L"ProPhoto RGB", L"sRGB / Rec.709"};
  static constexpr const wchar_t* curves[] = {
      L"Auto", L"ST2084", L"HLG", L"ACEScc", L"ACEScct", L"Adobe RGB (1998)", L"DaVinci Intermediate", L"Gamma 1.8",
      L"Gamma 2.2", L"Gamma 2.4", L"Gamma 2.6", L"Linear (80 nit)", L"Linear (203 nit)", L"ProPhoto RGB", L"Rec.709 (OETF)", L"Rec.2020 (OETF)", L"sRGB"};

  bool show(HWND owner) { return run(owner) == IDOK; }

  INT_PTR run(HWND owner) {
    struct alignas(4) Template {
      DLGTEMPLATE dialog;
      WORD menu = 0, window_class = 0, title = 0;
    } data{};
    data.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER;
    data.dialog.cx = 250;
    data.dialog.cy = 100;
    return DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &data.dialog, owner, proc,
                                   reinterpret_cast<LPARAM>(this));
  }

 private:
  enum { preset = 101, gamut, curve, separate, heading, language, format, appearance, appearanceLabel, formatLabel, hint, version, updates, github, licenses, discard };
  static int selected(HWND w, int id) {
    return static_cast<int>(SendDlgItemMessageW(w, id, CB_GETCURSEL, 0, 0));
  }
  static void select(HWND w, int id, int index) {
    SendDlgItemMessageW(w, id, CB_SETCURSEL, index, 0);
  }
  void choice(HWND w, int id, int index, int count, const std::wstring& custom = {}) const {
    const bool extra = SendDlgItemMessageW(w, id, CB_GETCOUNT, 0, 0) > count;
    if (extra) SendDlgItemMessageW(w, id, CB_DELETESTRING, count, 0);
    if (index == count) {
      const auto* label = custom.empty() ? (chinese ? L"混合" : L"Mixed") : custom.c_str();
      SendDlgItemMessageW(w, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    }
    if (selected(w, id) != index) select(w, id, index);
  }
  void refresh(HWND w, bool split, int changed = 0) {
    const auto values = InputSelection::read(draft);
    if (!changed) {
      ShowWindow(GetDlgItem(w, preset), split ? SW_HIDE : SW_SHOW);
      for (int id : {gamut, curve}) ShowWindow(GetDlgItem(w, id), split ? SW_SHOW : SW_HIDE);
      SetDlgItemTextW(w, heading, split ? (chinese ? L"色域和传递函数" : L"Color gamut and transfer function")
                                      : (chinese ? L"输入色彩空间" : L"Input color space"));
    }
    if (split) {
      if (!changed || changed == gamut)
        choice(w, gamut, values.gamut ? static_cast<int>(*values.gamut) : int(std::size(gamuts)), int(std::size(gamuts)));
      if (!changed || changed == curve)
        choice(w, curve, values.transfer ? static_cast<int>(*values.transfer) : int(std::size(curves)), int(std::size(curves)));
    } else {
      const bool uniform = values.gamut && values.transfer;
      const auto* item = uniform ? input_preset(draft.front()) : nullptr;
      std::wstring custom;
      if (uniform && !item) {
        const auto g = static_cast<size_t>(*values.gamut);
        const auto t = static_cast<size_t>(*values.transfer);
        custom = chinese && !g ? L"自动" : gamuts[g];
        custom += L" / ";
        custom += chinese && !t ? L"自动" : curves[t];
      }
      const int count = int(std::size(input_presets));
      choice(w, preset, item ? int(item - input_presets) : count, count, custom);
    }
  }

  void theme(HWND w) {
    BOOL dark = state->dark;
    DwmSetWindowAttribute(w, 20, &dark, sizeof(dark));
    for (HWND h = GetWindow(w, GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT)) {
      SetWindowTheme(h, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
      SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(state->font), TRUE);
      wchar_t cls[32]{};
      GetClassNameW(h, cls, 32);
      if (!_wcsicmp(cls, WC_COMBOBOXW)) {
        theme_combo_list(h, dark);
        size_combo_items(h, SendMessageW(state->format, CB_GETITEMHEIGHT, static_cast<WPARAM>(-1), 0),
                         SendMessageW(state->format, CB_GETITEMHEIGHT, 0, 0));
        RECT r{};
        GetWindowRect(h, &r);
        SetWindowPos(h, nullptr, 0, 0, r.right - r.left, combo_full_height(h),
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
      }
    }
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
  }

  bool original_language = chinese;
  DWORD original_appearance = 0;
  bool dirty(HWND w) const {
    return chinese != original_language || state->appearance != original_appearance ||
           selected(w, format) != static_cast<int>(working);
  }

  void finish(HWND w, int action) {
    if (!action && dirty(w)) {
      InputDialog prompt;
      prompt.state = state;
      prompt.confirmation = true;
      action = static_cast<int>(prompt.run(w));
      if (action != IDOK && action != IDNO) {
        state->install_after_settings = false;
        return;
      }
    }
    if (action == IDOK) {
      working = static_cast<WorkingFormat>(selected(w, format));
      ui::save_language();
      RegSetKeyValueW(HKEY_CURRENT_USER, kLayoutRegistryPath, L"Appearance", REG_DWORD,
                      &state->appearance, sizeof(state->appearance));
    } else {
      change_language(state, original_language);
      if (state->appearance != original_appearance) {
        state->appearance = original_appearance;
        apply_theme(state);
      }
    }
    EndDialog(w, action == IDOK ? IDOK : IDCANCEL);
  }

  void describe(HWND w) {
    const bool fp = selected(w, format) == 1;
    SetDlgItemTextW(w, hint, fp
        ? (chinese ? L"保留负值和超范围 RGB，工作像素占用双倍内存。" : L"Retains extended RGB. Uses twice the pixel memory.")
        : (chinese ? L"使用 16 位 PQ 工作像素，内存占用较低。" : L"16-bit PQ pixels use less memory."));
    EnableWindow(GetDlgItem(w, IDOK), dirty(w));
  }

  void labels(HWND w) {
    SetWindowTextW(w, chinese ? L"设置" : L"Settings");
    SetDlgItemTextW(w, heading, chinese ? L"语言" : L"Language");
    SetDlgItemTextW(w, appearanceLabel, chinese ? L"外观" : L"Appearance");
    SetDlgItemTextW(w, formatLabel, chinese ? L"工作格式" : L"Working format");
    SetDlgItemTextW(w, updates, chinese ? L"检查更新" : L"Check for updates");
    SetDlgItemTextW(w, licenses, chinese ? L"第三方许可" : L"Third-party licenses");
    SetDlgItemTextW(w, IDOK, chinese ? L"保存" : L"Save");
    SetDlgItemTextW(w, discard, chinese ? L"取消" : L"Cancel");
    SendDlgItemMessageW(w, appearance, CB_RESETCONTENT, 0, 0);
    for (auto* item : {chinese ? L"跟随系统" : L"System", chinese ? L"浅色" : L"Light", chinese ? L"深色" : L"Dark"})
      SendDlgItemMessageW(w, appearance, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
    select(w, appearance, state->appearance);
    describe(w);
  }

  void init(HWND w) {
    const auto title = (settings || confirmation) ? (chinese ? L"设置" : L"Settings") : (chinese ? L"解释素材" : L"Interpret Image");
    SetWindowTextW(w, title);
    const auto px = [w](int x) { return MulDiv(x, GetDpiForWindow(w), 96); };
    RECT combo_bounds{};
    GetWindowRect(state->format, &combo_bounds);
    const int row = combo_bounds.bottom - combo_bounds.top;
    const int step = row + px(6);
    const int hint_y = px(16) + step * 3;
    const int about_y = hint_y + px(38);
    const int close_y = about_y + 60 + px(22);
    const int check_y = px(36) + row + px(4);
    const int apply_y = check_y + px(54);
    RECT r{0, 0, px(confirmation ? 358 : 442), confirmation ? px(80) + 30 : settings ? close_y + 30 + px(20) : apply_y + 30 + px(16)};
    AdjustWindowRectExForDpi(&r, GetWindowLongW(w, GWL_STYLE), FALSE, GetWindowLongW(w, GWL_EXSTYLE), GetDpiForWindow(w));
    RECT parent{};
    GetWindowRect(GetWindow(w, GW_OWNER), &parent);
    int width = r.right - r.left, height = r.bottom - r.top;
    SetWindowPos(w, nullptr, (parent.left + parent.right - width)/2, (parent.top + parent.bottom - height)/2,
                 width, height, SWP_NOZORDER);
    auto control = [&](int id, const wchar_t* type, const wchar_t* text, DWORD style, int x, int y, int cx, int cy) {
      HWND h = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, px(x), y, px(cx), cy,
                               w, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
      const auto data = reinterpret_cast<DWORD_PTR>(state);
      if (!lstrcmpW(type, L"STATIC")) SetWindowSubclass(h, mixed_static_subclass, 1, data);
      else if (!lstrcmpW(type, L"COMBOBOX")) {
        SetWindowSubclass(h, combo_mixed_subclass, 1, data);
      } else SetWindowSubclass(h, button_feedback, 1, 0);
    };
    auto combo = [&](int id, int x, int y, int cx) {
      control(id, L"COMBOBOX", L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_TABSTOP | WS_VSCROLL, x, y, cx, 30);
    };
    auto add = [&](int id, const wchar_t* label) {
      SendDlgItemMessageW(w, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    };
    if (confirmation) {
      control(heading, L"STATIC", chinese ? L"保存设置更改？" : L"Save changes to settings?",
              SS_CENTERIMAGE, 18, px(14), 322, px(32));
      control(IDCANCEL, L"BUTTON", chinese ? L"取消" : L"Cancel", WS_TABSTOP, 54, px(60), 90, 30);
      control(IDNO, L"BUTTON", chinese ? L"不保存" : L"Discard", WS_TABSTOP, 152, px(60), 90, 30);
      control(IDOK, L"BUTTON", chinese ? L"保存" : L"Save", BS_DEFPUSHBUTTON | WS_TABSTOP, 250, px(60), 90, 30);
      SendMessageW(w, DM_SETDEFID, IDOK, 0);
    } else if (settings) {
      auto setting = [&](int label, int field, int index) {
        const int y = px(16) + step * index;
        control(label, L"STATIC", L"", SS_CENTERIMAGE, 18, y, 145, row);
        combo(field, 168, y, 256);
      };
      setting(heading, language, 0);
      setting(appearanceLabel, appearance, 1);
      setting(formatLabel, format, 2);
      state->working_format_control = GetDlgItem(w, format);
      EnableWindow(state->working_format_control, !state->running);
      control(hint, L"STATIC", L"", 0, 18, hint_y, 406, px(24));
      state->settings_window = w;
      original_appearance = state->appearance;
      control(version, L"STATIC", L"HDR Bridge  " HDRBRIDGE_VERSION_WIDE, SS_CENTERIMAGE, 18, about_y, 254, 30);
      control(updates, L"BUTTON", L"", WS_TABSTOP, 286, about_y, 138, 30);
      control(github, L"BUTTON", L"GitHub", WS_TABSTOP, 18, about_y + 34, 62, 26);
      control(licenses, L"BUTTON", L"", WS_TABSTOP, 86, about_y + 34, 164, 26);
      for (int id : {github, licenses}) SetPropW(GetDlgItem(w, id), L"SettingsLink", reinterpret_cast<HANDLE>(1));
      control(discard, L"BUTTON", L"", WS_TABSTOP, 244, close_y, 86, 30);
      control(IDOK, L"BUTTON", L"", BS_DEFPUSHBUTTON | WS_TABSTOP, 338, close_y, 86, 30);
      add(language, L"English");
      add(language, L"简体中文");
      add(format, L"Rec.2020 PQ16");
      add(format, L"Rec.2020 Linear FP32");
      select(w, language, chinese);
      select(w, format, static_cast<int>(working));
    } else {
      control(heading, L"STATIC", L"", 0, 18, px(14), 406, px(22));
      combo(preset, 18, px(36), 406);
      combo(gamut, 18, px(36), 199);
      combo(curve, 225, px(36), 199);
      for (const auto& item : input_presets) add(preset, std::wstring(item.name.begin(), item.name.end()).c_str());
      for (auto label : gamuts) add(gamut, label);
      for (auto label : curves) add(curve, label);
      for (int id : {preset, gamut, curve}) {
        if (chinese) {
          SendDlgItemMessageW(w, id, CB_DELETESTRING, 0, 0);
          SendDlgItemMessageW(w, id, CB_INSERTSTRING, 0, reinterpret_cast<LPARAM>(L"自动"));
        }
      }
      control(separate, L"BUTTON", chinese ? L"独立设置色域和传递函数" : L"Separate color gamut and transfer function",
              BS_AUTOCHECKBOX | WS_TABSTOP, 18, check_y, 406, px(22));
      control(hint, L"STATIC", chinese ? L"含增益图的图像和 CMYK 图像将被跳过。"
                                      : L"Images with gain maps and CMYK images will be skipped.",
              SS_CENTERIMAGE, 18, check_y + px(23), 406, px(21));
      SetPropW(GetDlgItem(w, hint), L"HBMuted", reinterpret_cast<HANDLE>(1));
      const bool split = read_layout_value(L"SeparateInputColor").value_or(0) != 0;
      CheckDlgButton(w, separate, split ? BST_CHECKED : BST_UNCHECKED);
      refresh(w, split);
      control(IDOK, L"BUTTON", chinese ? L"应用" : L"Apply", BS_DEFPUSHBUTTON | WS_TABSTOP, 226, apply_y, 94, 30);
      control(IDCANCEL, L"BUTTON", chinese ? L"取消" : L"Cancel", WS_TABSTOP, 330, apply_y, 94, 30);
    }
    if (settings) labels(w);
    theme(w);
  }

  static INT_PTR CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
      SetWindowLongPtrW(w, DWLP_USER, lp);
      reinterpret_cast<InputDialog*>(lp)->init(w);
      return TRUE;
    }
    auto* self = reinterpret_cast<InputDialog*>(GetWindowLongPtrW(w, DWLP_USER));
    if (!self) return FALSE;
    auto* s = self->state;
    if (msg == WM_DESTROY && self->settings) {
      s->working_format_control = nullptr;
      s->settings_window = nullptr;
    }
    if (msg == WM_CLOSE && self->settings) { self->finish(w, 0); return TRUE; }
    if (msg == WM_PAINT && self->settings) {
      PAINTSTRUCT ps{};
      HDC dc = BeginPaint(w, &ps);
      auto brush = CreateSolidBrush(tint(s->background_color, s->text_color, 15));
      for (int id : {int(version), IDOK}) {
        RECT line{};
        GetWindowRect(GetDlgItem(w, id), &line);
        MapWindowPoints(nullptr, w, reinterpret_cast<POINT*>(&line), 2);
        line.top -= MulDiv(11, GetDpiForWindow(w), 96);
        line.left = MulDiv(18, GetDpiForWindow(w), 96);
        line.right = MulDiv(424, GetDpiForWindow(w), 96);
        line.bottom = line.top + 1;
        FillRect(dc, &line, brush);
      }
      DeleteObject(brush);
      EndPaint(w, &ps);
      return TRUE;
    }
    if (msg == WM_SETTINGCHANGE || msg == WM_THEMECHANGED) {
      if (s->appearance == 0 && s->dark != system_prefers_dark()) apply_theme(s);
      self->theme(w);
      return TRUE;
    }
    if (msg == WM_CTLCOLOREDIT && buffered_combo_field(lp))
      return reinterpret_cast<INT_PTR>(GetStockObject(NULL_BRUSH));
    if (msg == WM_CTLCOLORDLG || msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN ||
        msg == WM_CTLCOLORLISTBOX || msg == WM_CTLCOLOREDIT) {
      const bool surface = msg == WM_CTLCOLORLISTBOX || msg == WM_CTLCOLOREDIT;
      auto dc = reinterpret_cast<HDC>(wp);
      SetTextColor(dc, s->text_color);
      SetBkColor(dc, surface ? s->surface_color : s->background_color);
      return reinterpret_cast<INT_PTR>(surface ? s->surface_brush : s->background_brush);
    }
    if (msg == WM_NOTIFY && reinterpret_cast<NMHDR*>(lp)->code == NM_CUSTOMDRAW) {
      SetWindowLongPtrW(w, DWLP_MSGRESULT, SendMessageW(s->window, msg, wp, lp));
      return TRUE;
    }
    if (msg == WM_MEASUREITEM) {
      reinterpret_cast<MEASUREITEMSTRUCT*>(lp)->itemHeight = static_cast<UINT>(SendMessageW(s->format, CB_GETITEMHEIGHT, 0, 0));
      return TRUE;
    }
    if (msg == WM_DRAWITEM)
      return draw_combobox_item(reinterpret_cast<DRAWITEMSTRUCT*>(lp), w, s->font, s->cjk_font,
                                s->dark, s->text_color, s->muted_text_color, s->surface_color);
    if (msg != WM_COMMAND) return FALSE;
    combo_notification(wp, lp);
    const int id = LOWORD(wp);
    if (self->confirmation && id == IDNO) { EndDialog(w, IDNO); return TRUE; }
    if (id == IDOK || id == IDCANCEL || id == discard) {
      if (self->settings) self->finish(w, id == IDCANCEL ? 0 : id);
      else EndDialog(w, id);
      return TRUE;
    }
    if (self->settings) {
      if (HIWORD(wp) == CBN_SELCHANGE) {
        if (id == language) {
          self->chinese = selected(w, language) == 1;
          change_language(s, self->chinese);
          self->labels(w);
          self->theme(w);
        } else if (id == appearance) {
          s->appearance = selected(w, appearance);
          self->describe(w);
          apply_theme(s);
          self->theme(w);
        } else if (id == format) self->describe(w);
      } else if (id == updates) {
        start_update_check(s, true);
      } else if (id == github || id == licenses) {
        std::wstring target = L"https://github.com/RockLithium/hdrbridge";
        if (id == licenses) {
          wchar_t path[32768]{};
          GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
          auto dir = std::filesystem::path(path).parent_path() / L"licenses";
          std::error_code ec;
          if (std::filesystem::is_directory(dir, ec)) target = dir.wstring();
          else target += L"/blob/HEAD/THIRD_PARTY_NOTICES.md";
        }
        ShellExecuteW(w, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      }
      return TRUE;
    }
    const bool split = IsDlgButtonChecked(w, separate) == BST_CHECKED;
    if (id == separate && HIWORD(wp) == BN_CLICKED) {
      const DWORD value = split;
      RegSetKeyValueW(HKEY_CURRENT_USER, kLayoutRegistryPath, L"SeparateInputColor",
                      REG_DWORD, &value, sizeof(value));
      self->refresh(w, split);
      return TRUE;
    } else if (HIWORD(wp) == CBN_SELCHANGE) {
      const auto index = static_cast<size_t>(selected(w, id));
      const size_t count = id == preset ? std::size(input_presets) :
                           id == gamut ? std::size(gamuts) : std::size(curves);
      if (index >= count) return TRUE;
      for (auto& color : self->draft) {
        if (id == preset && index < std::size(input_presets)) color = input_presets[index].color;
        if (id == gamut && index < std::size(gamuts)) color.gamut = static_cast<InputGamut>(index);
        if (id == curve && index < std::size(curves)) color.transfer = static_cast<InputTransfer>(index);
      }
    } else return FALSE;
    self->refresh(w, split, id);
    return TRUE;
  }
};

}  // namespace hdrbridge::desktop
