package org.hdrbridge;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.res.Resources;
import android.widget.EditText;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;
import java.util.WeakHashMap;

/** Presentation-only language selection. Never changes a process locale or task option. */
final class UiStrings {
  static final String PREFERENCES = "ui_language_v1";
  static final String LANGUAGE = "language";
  static final String[] LANGUAGE_NAMES = {"English", "Español", "Français", "Русский", "日本語", "简体中文"};
  private static final String[] TAGS = {"en", "es", "fr", "ru", "ja", "zh-CN"};
  private static final Map<String, String[]> TEXT = new LinkedHashMap<>();
  private static final Map<TextView, Binding> BINDINGS = new WeakHashMap<>();
  private static final class Binding {
    final String key;
    final Object[] args;
    Binding(String key, Object[] args) { this.key = key; this.args = args; }
    String render(Context context) {
      String translated = get(context, key);
      return args.length == 0 ? translated : String.format(Locale.ROOT, translated, args);
    }
  }
  static {
    for (String[] row : Translations.ROWS) TEXT.put(row[0], row);
  }
  static int indexOf(String tag) {
    for (int i = 0; i < TAGS.length; ++i) if (TAGS[i].equals(tag)) return i;
    return -1;
  }
  static String tagAt(int index) { return TAGS[index]; }
  static String defaultLanguage(Locale locale) {
    if (isSimplifiedChinese(locale)) return "zh-CN";
    return locale != null && indexOf(locale.getLanguage()) >= 0 ? locale.getLanguage() : "en";
  }
  static boolean isSimplifiedChinese(Locale locale) {
    if (locale == null || !"zh".equalsIgnoreCase(locale.getLanguage())) return false;
    String script = locale.getScript(), region = locale.getCountry();
    if ("Hant".equalsIgnoreCase(script)) return false;
    if ("Hans".equalsIgnoreCase(script)) return true;
    if (!script.isEmpty()) return false;
    return "CN".equalsIgnoreCase(region) || "SG".equalsIgnoreCase(region)
        || "MY".equalsIgnoreCase(region);
  }
  static synchronized String language(Context context) {
    if (context instanceof MainActivity) {
      String preview = ((MainActivity) context).previewLanguage;
      if (preview != null) return preview;
    }
    SharedPreferences prefs = context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE);
    String saved = prefs.getString(LANGUAGE, "");
    if (indexOf(saved) >= 0) return saved;
    Locale system = Resources.getSystem().getConfiguration().getLocales().get(0);
    saved = defaultLanguage(system);
    prefs.edit().putString(LANGUAGE, saved).commit();
    return saved;
  }
  static String get(Context context, String english) { return translate(language(context), english); }
  static String format(Context context, String english, Object... args) {
    return String.format(Locale.ROOT, get(context, english), args);
  }
  static String[] choices(Context context, String... values) {
    String[] translated = new String[values.length];
    for (int i = 0; i < values.length; i++) translated[i] = get(context, values[i]);
    return translated;
  }
  /** Only known presentation phrases are translated; codec errors and raw data pass through. */
  static String translate(String tag, String english) {
    if (english == null) return "";
    int index = indexOf(tag);
    if (index <= 0) return english;
    String[] exact = TEXT.get(english);
    if (exact != null) return exact[index];
    for (String[] row : TEXT.values()) {
      String key = row[0];
      if (key.endsWith(": ") && english.startsWith(key))
        return row[index] + translate(tag, english.substring(key.length()));
    }
    if (english.startsWith("Value must be between 1 and "))
      return String.format(Locale.ROOT, TEXT.get("Value must be between 1 and %s")[index],
          english.substring("Value must be between 1 and ".length()));
    if (english.startsWith("Please wait ") && english.endsWith(" seconds before checking again."))
      return String.format(Locale.ROOT, TEXT.get("Please wait %s seconds before checking again.")[index],
          english.substring("Please wait ".length(), english.length() - " seconds before checking again.".length()));
    String suffix = " • Temporary cache cleanup pending";
    if (english.endsWith(suffix))
      return translate(tag, english.substring(0, english.length() - suffix.length())) + TEXT.get(suffix)[index];
    if (english.startsWith("Saved • ")) return TEXT.get("Saved • ")[index] + english.substring(8);
    return english;
  }
  static void bind(TextView view, String english, Object... args) {
    // Editable content is user data and must never participate in language refresh.
    if (view instanceof EditText) throw new IllegalArgumentException("Cannot bind editable content");
    Binding binding = new Binding(english, args);
    BINDINGS.put(view, binding);
    view.setText(binding.render(view.getContext()));
  }
  static void refresh(Activity activity) {
    for (Map.Entry<TextView, Binding> entry : new ArrayList<>(BINDINGS.entrySet())) {
      TextView view = entry.getKey();
      if (view != null && view.getContext() == activity)
        view.setText(entry.getValue().render(activity));
    }
  }
  private UiStrings() { }
}
