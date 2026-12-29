#pragma once

#include "hdrbridge_core.h"
#include "ui_language.h"
#include <vector>

namespace hdrbridge::desktop {

struct InputDialog {
  std::vector<InputColor> draft;
  AppState* state{};
  bool settings = false;
  FramePreferences frame;
  HWND picker=nullptr;
  int page=0, page_top=0;
  void select_page(HWND w,int i) {
    page=i;
    for(int id:{heading,language,appearanceLabel,appearance}) ShowWindow(GetDlgItem(w,id),i==0?SW_SHOWNA:SW_HIDE);
    for(int id:{formatLabel,format,resolutionLabel,resolution,baseLabel,baseCurve,keepBase}) ShowWindow(GetDlgItem(w,id),i==1?SW_SHOWNA:SW_HIDE);
    for(int id:{version,updates,github,licenses}) ShowWindow(GetDlgItem(w,id),i==3?SW_SHOWNA:SW_HIDE);
    ShowWindow(picker,i==2?SW_SHOWNA:SW_HIDE);
    for(int k=0;k<4;k++) InvalidateRect(GetDlgItem(w,9800+k),nullptr,FALSE);
    InvalidateRect(w,nullptr,TRUE);
  }
  enum class Prompt { none, save, reset_output, reset_settings };
  Prompt prompt_type = Prompt::none;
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
  enum { preset = 101, gamut, curve, separate, heading, language, format, appearance, appearanceLabel, formatLabel, resolutionLabel, resolution, hint, version, updates, github, licenses, discard, reset, baseLabel, baseCurve, keepBase };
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
      const auto* label = custom.empty() ? i18n::tr(L"Mixed") : custom.c_str();
      SendDlgItemMessageW(w, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    }
    if (selected(w, id) != index) select(w, id, index);
  }
  void refresh(HWND w, bool split, int changed = 0) {
    const auto values = InputSelection::read(draft);
    if (!changed) {
      ShowWindow(GetDlgItem(w, preset), split ? SW_HIDE : SW_SHOW);
      for (int id : {gamut, curve}) ShowWindow(GetDlgItem(w, id), split ? SW_SHOW : SW_HIDE);
      SetDlgItemTextW(w, heading, split ? i18n::tr(L"Color gamut and transfer function")
                                      : i18n::tr(L"Input color space"));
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
        custom = !g ? i18n::tr(L"Auto") : gamuts[g];
        custom += L" / ";
        custom += !t ? i18n::tr(L"Auto") : curves[t];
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
      if (h == picker) {
        for (HWND item = GetWindow(h, GW_CHILD); item; item = GetWindow(item, GW_HWNDNEXT))
          SetWindowTheme(item, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        continue;
      }
      SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(i18n::label_font(state->font, state->cjk_font)), TRUE);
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

  i18n::Language original_language = i18n::language;
  DWORD original_appearance = 0;
  DWORD base_settings(HWND w) const {
    return (selected(w, baseCurve) == 1 ? 1u : 0u) |
           (IsDlgButtonChecked(w, keepBase) == BST_CHECKED ? 2u : 0u);
  }
  bool dirty(HWND w) const {
    if (base_settings(w) != state->base_settings) return true;
    return frame!=state->frame_defaults || i18n::language != original_language || state->appearance != original_appearance ||
           selected(w, format) != static_cast<int>(working) ||
           selected(w, resolution) != static_cast<int>(state->scope_resolution);
  }

  void finish(HWND w, int action) {
    if (!dirty(w)) {
      EndDialog(w, action == IDOK ? IDOK : IDCANCEL);
      return;
    }
    if (!action) {
      InputDialog prompt;
      prompt.state = state;
      prompt.prompt_type = Prompt::save;
      action = static_cast<int>(prompt.run(w));
      if (action != IDOK && action != IDNO) {
        if (state->install_after_settings) log_update_ready(state);
        state->install_after_settings = false;
        return;
      }
    }
    if (action == IDOK) {
      state->frame_defaults=frame;
      frame.save();
      if(state->editing_task<0) sync_frame(state);
      working = static_cast<WorkingFormat>(selected(w, format));
      const DWORD base = base_settings(w);
      state->base_settings = base;
      RegSetKeyValueW(HKEY_CURRENT_USER, kLayoutRegistryPath, L"BaseSettings", REG_DWORD, &base, sizeof(base));
      state->scope_resolution = selected(w, resolution);
      state->edit_workbench->set_scope_resolution(state->scope_resolution);
      RegSetKeyValueW(HKEY_CURRENT_USER, kLayoutRegistryPath, L"ScopeResolution", REG_DWORD,
                      &state->scope_resolution, sizeof(state->scope_resolution));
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

  void labels(HWND w) {
    SetWindowTextW(w, i18n::tr(L"Settings"));
    int tab=9800;
    for(auto title:{L"General",L"Processing",L"Photo Frame",L"About"})
      SetDlgItemTextW(w,tab++,i18n::tr(title));
    if(picker) DestroyWindow(picker);
    picker=FramePicker::create(state,&frame,w,true,MulDiv(166,GetDpiForWindow(w),96),page_top);
    select_page(w,page);
    SetDlgItemTextW(w, reset, i18n::tr(L"Reset settings"));
    SetDlgItemTextW(w, heading, i18n::tr(L"Language"));
    SetDlgItemTextW(w, appearanceLabel, i18n::tr(L"Appearance"));
    SetDlgItemTextW(w, formatLabel, i18n::tr(L"Working format"));
    SetDlgItemTextW(w, resolutionLabel, i18n::tr(L"Scope resolution"));
    SetDlgItemTextW(w, baseLabel, i18n::tr(L"SDR base"));
    SetDlgItemTextW(w, keepBase, i18n::tr(L"Preserve SDR base"));
    const int curveIndex = selected(w, baseCurve);
    SendDlgItemMessageW(w, baseCurve, CB_RESETCONTENT, 0, 0);
    for (auto* item : {i18n::tr(L"Adaptive"), L"Reinhard"})
      SendDlgItemMessageW(w, baseCurve, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
    select(w, baseCurve, curveIndex < 0 ? int(state->base_settings & 1) : curveIndex);
    const int current = selected(w, resolution);
    SendDlgItemMessageW(w, resolution, CB_RESETCONTENT, 0, 0);
    for (auto* item : {i18n::tr(L"Auto"), i18n::tr(L"Low"), i18n::tr(L"Medium"), i18n::tr(L"High")})
      SendDlgItemMessageW(w, resolution, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
    select(w, resolution, current < 0 ? static_cast<int>(state->scope_resolution) : current);
    SetDlgItemTextW(w, updates, i18n::tr(L"Check for updates"));
    SetDlgItemTextW(w, licenses, i18n::tr(L"Third-party licenses"));
    SetDlgItemTextW(w, IDOK, i18n::tr(L"Save"));
    SetDlgItemTextW(w, discard, i18n::tr(L"Cancel"));
    SendDlgItemMessageW(w, appearance, CB_RESETCONTENT, 0, 0);
    for (auto* item : {i18n::tr(L"System"), i18n::tr(L"Light"), i18n::tr(L"Dark")})
      SendDlgItemMessageW(w, appearance, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
    select(w, appearance, state->appearance);
  }

  void init(HWND w) {
    const bool confirmation = prompt_type != Prompt::none;
    const bool reset_output = prompt_type == Prompt::reset_output;
    const bool reset_settings = prompt_type == Prompt::reset_settings;
    const auto title = reset_output ? i18n::tr(L"Reset output settings?") :
                       reset_settings ? i18n::tr(L"Reset settings?") :
                       (settings || confirmation) ? i18n::tr(L"Settings") : i18n::tr(L"Interpret Image");
    SetWindowTextW(w, title);
    const auto px = [w](int x) { return MulDiv(x, GetDpiForWindow(w), 96); };
    RECT combo_bounds{};
    GetWindowRect(state->format, &combo_bounds);
    const int row = combo_bounds.bottom - combo_bounds.top;
    const int step = row + px(6);
    page_top = px(16) + step;
    const int close_y = px(268) + step;
    const int check_y = px(36) + row + px(4);
    const int apply_y = check_y + px(54);
    RECT r{0, 0, px(confirmation ? 358 : settings ? 590 : 442), confirmation ? px(80) + 30 : settings ? close_y + 30 + px(20) : apply_y + 30 + px(16)};
    AdjustWindowRectExForDpi(&r, GetWindowLongW(w, GWL_STYLE), FALSE, GetWindowLongW(w, GWL_EXSTYLE), GetDpiForWindow(w));
    RECT parent{};
    GetWindowRect(GetWindow(w, GW_OWNER), &parent);
    int width = r.right - r.left, height = r.bottom - r.top;
    SetWindowPos(w, nullptr, (parent.left + parent.right - width)/2, (parent.top + parent.bottom - height)/2,
                 width, height, SWP_NOZORDER);
    auto control = [&](int id, const wchar_t* type, const wchar_t* text, DWORD style, int x, int y, int cx, int cy) {
      HWND h = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, px(x+(settings && id<9800?148:0)), y, px(cx), cy,
                               w, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
      const auto data = reinterpret_cast<DWORD_PTR>(state);
      if (!lstrcmpW(type, L"STATIC")) SetWindowSubclass(h, mixed_static_subclass, 1, data);
      else if (!lstrcmpW(type, L"COMBOBOX")) {
        SetWindowSubclass(h, combo_mixed_subclass, 1, data);
      } else if(id<9800) SetWindowSubclass(h, button_feedback, 1, 0);
    };
    auto combo = [&](int id, int x, int y, int cx) {
      control(id, L"COMBOBOX", L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_TABSTOP | WS_VSCROLL, x, y, cx, 30);
    };
    auto add = [&](int id, const wchar_t* label) {
      SendDlgItemMessageW(w, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    };
    if (confirmation) {
      if (reset_output || reset_settings) {
        control(heading, L"STATIC", reset_output ? i18n::tr(L"Restore defaults for all output formats.")
                                                 : i18n::tr(L"Restore defaults for all settings tabs."),
                SS_LEFT, 18, px(10), 322, px(48));
        control(IDCANCEL, L"BUTTON", i18n::tr(L"Cancel"), BS_DEFPUSHBUTTON | WS_TABSTOP, 92, px(60), 120, 30);
        control(reset, L"BUTTON", i18n::tr(L"Reset"), WS_TABSTOP, 220, px(60), 120, 30);
        SendMessageW(w, DM_SETDEFID, IDCANCEL, 0);
        theme(w);
        return;
      }
      control(heading, L"STATIC", i18n::tr(L"Save changes to settings?"),
              SS_CENTERIMAGE, 18, px(14), 322, px(32));
      control(IDCANCEL, L"BUTTON", i18n::tr(L"Cancel"), WS_TABSTOP, 54, px(60), 90, 30);
      control(IDNO, L"BUTTON", i18n::tr(L"Discard"), WS_TABSTOP, 152, px(60), 90, 30);
      control(IDOK, L"BUTTON", i18n::tr(L"Save"), BS_DEFPUSHBUTTON | WS_TABSTOP, 250, px(60), 90, 30);
      SendMessageW(w, DM_SETDEFID, IDOK, 0);
    } else if (settings) {
      frame=state->frame_defaults;
      control(reset, L"BUTTON", L"", WS_TABSTOP, 280, px(10), 144, 30);
      state->reset_settings_control = GetDlgItem(w, reset);
      EnableWindow(state->reset_settings_control, !state->running);
      for(int i=0;i<4;i++) control(9800+i,L"BUTTON",L"",WS_TABSTOP|BS_OWNERDRAW,10,px(16)+i*step,142,row);
      auto setting = [&](int label, int field, int index) {
        const int y = page_top + step * index;
        control(label, L"STATIC", L"", SS_CENTERIMAGE, 18, y, 145, row);
        combo(field, 168, y, 256);
      };
      setting(heading, language, 0);
      setting(appearanceLabel, appearance, 1);
      setting(formatLabel, format, 0);
      state->working_format_control = GetDlgItem(w, format);
      EnableWindow(state->working_format_control, !state->running);
      setting(resolutionLabel, resolution, 1);
      setting(baseLabel, baseCurve, 2);
      control(keepBase, L"BUTTON", L"", BS_AUTOCHECKBOX | WS_TABSTOP, 18, page_top + 3 * step, 406, row);
      CheckDlgButton(w, keepBase, (state->base_settings & 2) ? BST_CHECKED : BST_UNCHECKED);
      state->settings_window = w;
      original_appearance = state->appearance;
      control(version, L"STATIC", L"HDR Bridge  " HDRBRIDGE_VERSION_WIDE, SS_CENTERIMAGE, 18, page_top, 254, 30);
      control(updates, L"BUTTON", L"", WS_TABSTOP, 286, page_top, 138, 30);
      control(github, L"BUTTON", L"GitHub", WS_TABSTOP, 18, page_top + 34, 62, 26);
      control(licenses, L"BUTTON", L"", WS_TABSTOP, 86, page_top + 34, 164, 26);
      for (int id : {github, licenses}) SetPropW(GetDlgItem(w, id), L"SettingsLink", reinterpret_cast<HANDLE>(1));
      control(discard, L"BUTTON", L"", WS_TABSTOP, 244, close_y, 86, 30);
      control(IDOK, L"BUTTON", L"", BS_DEFPUSHBUTTON | WS_TABSTOP, 338, close_y, 86, 30);
      for (const auto& item : i18n::languages) add(language, item.name);
      add(format, L"Rec.2020 PQ16");
      add(format, L"Rec.2020 Linear FP32");
      select(w, language, static_cast<int>(i18n::language));
      select(w, format, static_cast<int>(working));
    } else {
      control(heading, L"STATIC", L"", 0, 18, px(14), 406, px(22));
      combo(preset, 18, px(36), 406);
      combo(gamut, 18, px(36), 199);
      combo(curve, 225, px(36), 199);
      for (const auto& item : input_presets) {
        const std::wstring name(item.name.begin(), item.name.end());
        add(preset, i18n::tr(name.c_str()));
      }
      for (auto label : gamuts) add(gamut, i18n::tr(label));
      for (auto label : curves) add(curve, i18n::tr(label));
      control(separate, L"BUTTON", i18n::tr(L"Separate color gamut and transfer function"),
              BS_AUTOCHECKBOX | WS_TABSTOP, 18, check_y, 406, px(22));
      control(hint, L"STATIC", i18n::tr(L"Images with gain maps and CMYK images will be skipped."),
              SS_CENTERIMAGE, 18, check_y + px(23), 406, px(21));
      SetPropW(GetDlgItem(w, hint), L"HBMuted", reinterpret_cast<HANDLE>(1));
      const bool split = read_layout_value(L"SeparateInputColor").value_or(0) != 0;
      CheckDlgButton(w, separate, split ? BST_CHECKED : BST_UNCHECKED);
      refresh(w, split);
      control(IDOK, L"BUTTON", i18n::tr(L"Apply"), BS_DEFPUSHBUTTON | WS_TABSTOP, 226, apply_y, 94, 30);
      control(IDCANCEL, L"BUTTON", i18n::tr(L"Cancel"), WS_TABSTOP, 330, apply_y, 94, 30);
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
      s->reset_settings_control = nullptr;
      s->working_format_control = nullptr;
      s->settings_window = nullptr;
    }
    if (msg == WM_CLOSE && self->settings) { self->finish(w, 0); return TRUE; }
    if (msg == WM_PAINT && self->settings) {
      PAINTSTRUCT ps{};
      HDC dc = BeginPaint(w, &ps);
      auto brush = CreateSolidBrush(tint(s->background_color, s->text_color, 15));
      for (int id : {IDOK}) {
        RECT line{};
        GetWindowRect(GetDlgItem(w, id), &line);
        MapWindowPoints(nullptr, w, reinterpret_cast<POINT*>(&line), 2);
        line.top -= MulDiv(11, GetDpiForWindow(w), 96);
        line.left = MulDiv(18, GetDpiForWindow(w), 96);
        line.right = MulDiv(572, GetDpiForWindow(w), 96);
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
    if (msg == WM_DRAWITEM && self->settings && wp>=9800 && wp<9804) {
      auto& item=*reinterpret_cast<DRAWITEMSTRUCT*>(lp);
      RECT r=item.rcItem;
      const bool selected=int(wp)-9800==self->page;
      auto dc=item.hDC;
      FillRect(dc,&r,selected || (item.itemState&ODS_SELECTED) ? s->surface_brush : s->background_brush);
      if(selected) {
        RECT marker=r;
        marker.right=MulDiv(3,GetDpiForWindow(w),96);
        auto brush=CreateSolidBrush(s->dark?RGB(109,190,255):RGB(0,104,180));
        FillRect(dc,&marker,brush);
        DeleteObject(brush);
      }
      if((item.itemState&ODS_FOCUS) && !(SendMessageW(w,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)) DrawFocusRect(dc,&r);
      r.left+=MulDiv(11,GetDpiForWindow(w),96);
      SetBkMode(dc,TRANSPARENT); SetTextColor(dc,s->text_color);
      auto old=SelectObject(dc,i18n::label_font(s->font, s->cjk_font));
      DrawTextW(dc,control_text(item.hwndItem).c_str(),-1,&r,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
      SelectObject(dc,old);
      return TRUE;
    }
    if (msg == WM_DRAWITEM)
      return draw_combobox_item(reinterpret_cast<DRAWITEMSTRUCT*>(lp), w, s->font, s->cjk_font,
                                s->dark, s->text_color, s->muted_text_color, s->surface_color);
    if (msg != WM_COMMAND) return FALSE;
    combo_notification(wp, lp);
    const int id = LOWORD(wp);
    if (id == reset && (self->prompt_type == Prompt::reset_output || self->prompt_type == Prompt::reset_settings)) {
      EndDialog(w, IDOK);
      return TRUE;
    }
    if (self->settings && id == reset && !s->running) {
      InputDialog prompt;
      prompt.state = s;
      prompt.prompt_type = Prompt::reset_settings;
      if (!prompt.show(w) || s->running) return TRUE;
      wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
      LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0);
      const auto lang = i18n::default_language(name);
      select(w, language, static_cast<int>(lang));
      select(w, format, static_cast<int>(WorkingFormat::pq16));
      select(w, resolution, 0);
      select(w, baseCurve, 0);
      CheckDlgButton(w, keepBase, BST_UNCHECKED);
      self->frame = FramePreferences{};
      s->appearance = 0;
      change_language(s, lang);
      apply_theme(s);
      self->labels(w);
      self->theme(w);
      return TRUE;
    }
    if(self->settings && id>=9800 && id<9804) { self->select_page(w,id-9800);return TRUE; }
    if (self->prompt_type == Prompt::save && id == IDNO) { EndDialog(w, IDNO); return TRUE; }
    if (id == IDOK || id == IDCANCEL || id == discard) {
      if (self->settings) self->finish(w, id == IDCANCEL ? 0 : id);
      else EndDialog(w, id);
      return TRUE;
    }
    if (self->settings) {
      if (HIWORD(wp) == CBN_SELCHANGE) {
        if (id == language) {
          const int index = selected(w, language);
          if (index < 0 || index >= static_cast<int>(i18n::Language::count)) return TRUE;
          change_language(s, static_cast<i18n::Language>(index));
          self->labels(w);
          self->theme(w);
        } else if (id == appearance) {
          s->appearance = selected(w, appearance);
          apply_theme(s);
          self->theme(w);
        }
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
