#pragma once

#include <Windows.h>
#include <commctrl.h>
#include <algorithm>
#include <map>
#include <cwctype>
#include <string>
#include <string_view>
#include <vector>

// Only presentation literals are marked. Paths, metadata, editable values and
// messages received from the conversion engine remain ordinary, untouched text.
#define HB_UI(text) L"\xE000" L##text L"\xE001"

namespace hdrbridge::desktop::i18n {

enum class Language { english, spanish, french, russian, japanese, simplifiedChinese, count };
enum class LabelScript { latinOrCyrillic, japanese, chinese };
struct LanguageInfo {
  const wchar_t* tag;
  const wchar_t* name;
  const wchar_t* locale;
  LabelScript script = LabelScript::latinOrCyrillic;
};
inline constexpr LanguageInfo languages[] = {
    {L"en", L"English", L"en-US\0"},
    {L"es", L"Español", L"es-ES\0"},
    {L"fr", L"Français", L"fr-FR\0"},
    {L"ru", L"Русский", L"ru-RU\0"},
    {L"ja", L"日本語", L"ja-JP\0", LabelScript::japanese},
    {L"zh-CN", L"简体中文", L"zh-CN\0", LabelScript::chinese},
};
static_assert(std::size(languages) == static_cast<size_t>(Language::count));
inline Language language = Language::english;
inline const LanguageInfo& current_language() { return languages[static_cast<size_t>(language)]; }

inline HFONT label_font(HFONT primary, HFONT cjk) {
  return cjk && current_language().script != LabelScript::latinOrCyrillic ? cjk : primary;
}

struct Translation {
  const wchar_t* text[static_cast<size_t>(Language::count)];
};
inline constexpr Translation translations[] = {
#include "ui_translations.inc"
};

inline const Translation* lookup(std::wstring_view key) {
  for (const auto& entry : translations) if (key == entry.text[0]) return &entry;
  return nullptr;
}

inline const wchar_t* tr(const wchar_t* key) {
  if (language != Language::english)
    if (const auto* entry = lookup(key)) return entry->text[static_cast<size_t>(language)];
  return key;
}

inline constexpr wchar_t registry_path[] = L"Software\\HDR Bridge\\Desktop\\Language";

inline void save_language() {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, registry_path, 0, nullptr, 0,
                      KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
    const auto* tag = current_language().tag;
    RegSetValueExW(key, L"Language", 0, REG_SZ, reinterpret_cast<const BYTE*>(tag),
                   static_cast<DWORD>((wcslen(tag) + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
  }
}

inline void apply_dialog_language() {
  ULONG count = 0;
  SetThreadPreferredUILanguages(MUI_LANGUAGE_NAME, current_language().locale, &count);
}

inline bool is_simplified_chinese(std::wstring_view value) {
  if (value.rfind(L"zh-", 0) != 0) return false;
  const auto has_part = [&](std::wstring_view part) {
    size_t begin = 3;
    while (begin < value.size()) {
      const auto end = value.find(L'-', begin);
      if (std::wstring_view(value).substr(begin, end == std::wstring::npos ? end : end - begin) == part) return true;
      if (end == std::wstring::npos) break;
      begin = end + 1;
    }
    return false;
  };
  if (has_part(L"hans")) return true;
  if (has_part(L"hant")) return false;
  return has_part(L"cn") || has_part(L"sg") || has_part(L"my");
}

inline Language default_language(std::wstring_view name) {
  std::wstring locale(name);
  std::transform(locale.begin(), locale.end(), locale.begin(), [](wchar_t ch) {
    return ch == L'_' ? L'-' : static_cast<wchar_t>(towlower(ch));
  });
  if (is_simplified_chinese(locale)) return Language::simplifiedChinese;
  const auto tag = locale.substr(0, locale.find(L'-'));
  for (size_t i = 0; i < std::size(languages); ++i)
    if (tag == languages[i].tag) return static_cast<Language>(i);
  return Language::english;
}

inline void load_language() {
  wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
  DWORD size = sizeof(name);
  if (RegGetValueW(HKEY_CURRENT_USER, registry_path, L"Language", RRF_RT_REG_SZ,
                   nullptr, name, &size) == ERROR_SUCCESS) {
    for (size_t i = 0; i < std::size(languages); ++i) {
      if (std::wstring_view(name) == languages[i].tag) {
        language = static_cast<Language>(i);
        apply_dialog_language();
        return;
      }
    }
  }
  DWORD value = 0, bytes = sizeof(value);
  if (RegGetValueW(HKEY_CURRENT_USER, registry_path, L"SimplifiedChinese", RRF_RT_REG_DWORD,
                   nullptr, &value, &bytes) == ERROR_SUCCESS && value <= 1) {
    language = value ? Language::simplifiedChinese : Language::english;
  } else {
    if (LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0))
      language = default_language(name);
    else
      language = Language::english;
  }
  save_language();
  apply_dialog_language();
}

inline std::wstring render(std::wstring_view text) {
  std::wstring result;
  size_t cursor = 0;
  while (cursor < text.size()) {
    const auto begin = text.find(L'\xE000', cursor);
    if (begin == std::wstring_view::npos) { result.append(text.substr(cursor)); break; }
    result.append(text.substr(cursor, begin - cursor));
    const auto end = text.find(L'\xE001', begin + 1);
    if (end == std::wstring_view::npos) { result.append(text.substr(begin)); break; }
    const auto english = text.substr(begin + 1, end - begin - 1);
    auto translated = english;
    if (language != Language::english)
      if (const auto* entry = lookup(english)) translated = entry->text[static_cast<size_t>(language)];
    result.append(translated);
    cursor = end + 1;
  }
  return result;
}

// Exact matching is used only at explicit UI boundaries for worker stages and
// updater messages. Unknown diagnostics remain verbatim, including file paths.
inline std::wstring mark_known(std::wstring_view text) {
  if (lookup(text)) {
    return L"\xE000" + std::wstring(text) + L"\xE001";
  }
  return std::wstring(text);
}

inline std::wstring mark_dialog_text(std::wstring_view text) {
  constexpr std::wstring_view prefix = L"GitHub API check failed (";
  constexpr std::wstring_view middle = L"); checksum fallback failed (";
  if (text.starts_with(prefix) && text.ends_with(L").")) {
    const auto split = text.find(middle, prefix.size());
    if (split != std::wstring_view::npos)
      return mark_known(prefix) + mark_dialog_text(text.substr(prefix.size(), split - prefix.size())) +
          mark_known(middle) + mark_dialog_text(text.substr(split + middle.size(), text.size() - split - middle.size() - 2)) +
          mark_known(L").");
  }
  constexpr std::wstring_view http = L"Release host returned HTTP ";
  if (text.starts_with(http)) return mark_known(http) + std::wstring(text.substr(http.size()));
  return mark_known(text);
}

inline std::wstring mark_progress(std::wstring_view text) {
  if (!text.empty() && text.front() == L'[') {
    const auto end = text.find(L"] ");
    if (end != std::wstring_view::npos)
      return std::wstring(text.substr(0, end + 2)) + mark_known(text.substr(end + 2));
  }
  return mark_known(text);
}

inline std::map<HWND, std::wstring> captions;
inline std::map<HWND, std::vector<std::wstring>> items;

inline BOOL set_text(HWND control, const wchar_t* text) {
  if (!control) return FALSE;
  const std::wstring canonical = text ? text : L"";
  if (canonical.find(L'\xE000') != std::wstring::npos) captions[control] = canonical;
  else captions.erase(control);
  return SetWindowTextW(control, render(canonical).c_str());
}

inline LRESULT send(HWND control, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_SETTEXT) return set_text(control, reinterpret_cast<const wchar_t*>(lparam));
  if (message == CB_RESETCONTENT || message == LB_RESETCONTENT) items[control].clear();
  if (message == CB_DELETESTRING || message == LB_DELETESTRING) {
    auto& list = items[control];
    if (wparam < list.size()) list.erase(list.begin() + wparam);
  }
  if (message == CB_ADDSTRING || message == CB_INSERTSTRING ||
      message == LB_ADDSTRING || message == LB_INSERTSTRING) {
    const std::wstring canonical = reinterpret_cast<const wchar_t*>(lparam);
    const auto visible = render(canonical);
    const auto index = SendMessageW(control, message, wparam, reinterpret_cast<LPARAM>(visible.c_str()));
    auto& list = items[control];
    if (index >= 0 && static_cast<size_t>(index) <= list.size()) list.insert(list.begin() + index, canonical);
    return index;
  }
  return SendMessageW(control, message, wparam, lparam);
}

inline int draw(HDC dc, const wchar_t* text, int length, RECT* rect, UINT format) {
  const auto visible = render(std::wstring_view(text, length < 0 ? wcslen(text) : length));
  return DrawTextW(dc, visible.c_str(), static_cast<int>(visible.size()), rect, format);
}

inline BOOL append_menu(HMENU menu, UINT flags, UINT_PTR id, const wchar_t* text) {
  return AppendMenuW(menu, flags, id, text ? render(text).c_str() : nullptr);
}

inline int message_box(HWND owner, const wchar_t* text, const wchar_t* caption, UINT flags) {
  const auto visible = render(mark_dialog_text(text ? text : L""));
  const auto title = render(caption ? caption : L"HDR Bridge");
  const auto yes = render(HB_UI("Yes")), no = render(HB_UI("No")), ok = render(HB_UI("OK"));
  const TASKDIALOG_BUTTON buttons[] = {{IDYES, yes.c_str()}, {IDNO, no.c_str()}, {IDOK, ok.c_str()}};
  TASKDIALOGCONFIG config{sizeof(config)};
  config.hwndParent = owner;
  config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
  config.pszWindowTitle = title.c_str();
  config.pszContent = visible.c_str();
  config.pszMainIcon = (flags & MB_ICONMASK) == MB_ICONERROR ? TD_ERROR_ICON :
      (flags & MB_ICONMASK) == MB_ICONWARNING ? TD_WARNING_ICON : TD_INFORMATION_ICON;
  const bool question = (flags & MB_TYPEMASK) == MB_YESNO;
  config.pButtons = question ? buttons : buttons + 2;
  config.cButtons = question ? 2 : 1;
  config.nDefaultButton = question ? IDNO : IDOK;
  int result = 0;
  if (SUCCEEDED(TaskDialogIndirect(&config, &result, nullptr, nullptr))) return result;
  return MessageBoxExW(owner, visible.c_str(), title.c_str(), flags,
      LANGIDFROMLCID(LocaleNameToLCID(current_language().locale, 0)));
}

// Refresh existing controls without running option handlers. Selection, item
// data, typed combo values and list scroll positions survive the language change.
inline void refresh() {
  for (const auto& [control, canonical] : captions) {
    if (!IsWindow(control)) continue;
    wchar_t cls[64]{};
    GetClassNameW(control, cls, 64);
    // An editable preview combo may contain an uncommitted typed zoom value.
    // Its list refresh below owns both the selection and displayed text.
    if (_wcsicmp(cls, L"ComboBox") == 0) continue;
    const bool edit = _wcsicmp(cls, L"Edit") == 0;
    DWORD start = 0, end = 0;
    const auto first_line = edit ? SendMessageW(control, EM_GETFIRSTVISIBLELINE, 0, 0) : 0;
    if (edit) SendMessageW(control, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
    SetWindowTextW(control, render(canonical).c_str());
    if (edit) {
      SendMessageW(control, EM_SETSEL, start, end);
      SendMessageW(control, EM_LINESCROLL, 0, first_line - SendMessageW(control, EM_GETFIRSTVISIBLELINE, 0, 0));
    }
  }
  for (const auto& [control, list] : items) {
    if (!IsWindow(control) || list.empty()) continue;
    wchar_t cls[64]{};
    GetClassNameW(control, cls, 64);
    const bool combo = _wcsicmp(cls, L"ComboBox") == 0;
    const UINT get_data = combo ? CB_GETITEMDATA : LB_GETITEMDATA;
    const UINT set_data = combo ? CB_SETITEMDATA : LB_SETITEMDATA;
    const auto selection = SendMessageW(control, combo ? CB_GETCURSEL : LB_GETCURSEL, 0, 0);
    const auto top = SendMessageW(control, combo ? CB_GETTOPINDEX : LB_GETTOPINDEX, 0, 0);
    const auto caret = combo ? 0 : SendMessageW(control, LB_GETCARETINDEX, 0, 0);
    const auto anchor = combo ? 0 : SendMessageW(control, LB_GETANCHORINDEX, 0, 0);
    const auto style = GetWindowLongPtrW(control, GWL_STYLE);
    const bool multi = !combo && (style & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL));
    const int text_length = GetWindowTextLengthW(control);
    std::wstring typed(static_cast<size_t>(text_length) + 1, L'\0');
    GetWindowTextW(control, typed.data(), text_length + 1);
    typed.resize(text_length);
    std::vector<LPARAM> data;
    std::vector<bool> selected;
    for (size_t index = 0; index < list.size(); ++index) {
      data.push_back(SendMessageW(control, get_data, index, 0));
      selected.push_back(multi && SendMessageW(control, LB_GETSEL, index, 0) > 0);
    }
    const bool visible_control = (style & WS_VISIBLE) != 0;
    // WM_SETREDRAW(TRUE) can add WS_VISIBLE; do not send it to hidden options.
    if (visible_control) SendMessageW(control, WM_SETREDRAW, FALSE, 0);
    SendMessageW(control, combo ? CB_RESETCONTENT : LB_RESETCONTENT, 0, 0);
    for (size_t index = 0; index < list.size(); ++index) {
      const auto visible = render(list[index]);
      const auto inserted = SendMessageW(control, combo ? CB_ADDSTRING : LB_ADDSTRING, 0,
          reinterpret_cast<LPARAM>(visible.c_str()));
      SendMessageW(control, set_data, inserted, data[index]);
      if (selected[index]) SendMessageW(control, LB_SETSEL, TRUE, inserted);
    }
    if (!multi) SendMessageW(control, combo ? CB_SETCURSEL : LB_SETCURSEL, selection, 0);
    if (combo && selection == CB_ERR && (style & CBS_DROPDOWNLIST) != CBS_DROPDOWNLIST)
      SetWindowTextW(control, typed.c_str());
    if (!combo) {
      SendMessageW(control, LB_SETCARETINDEX, caret, FALSE);
      if (multi) SendMessageW(control, LB_SETANCHORINDEX, anchor, 0);
    }
    SendMessageW(control, combo ? CB_SETTOPINDEX : LB_SETTOPINDEX, top, 0);
    if (visible_control) SendMessageW(control, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(control, nullptr, TRUE);
  }
}

} // namespace hdrbridge::desktop::i18n
