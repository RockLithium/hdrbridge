package org.hdrbridge;

import static org.junit.Assert.*;
import java.util.Locale;
import org.junit.Test;

public class UiStringsTest {
  @Test public void signalWarningsIncludeIccFallback() {
    String warning = "PNG cICP chunk CRC mismatch; fell back to ICC profile";
    assertEquals(warning, UiStrings.translate("en", warning));
    assertEquals("PNG 的 cICP 数据块 CRC 校验失败，已改用 ICC 配置文件", UiStrings.translate("zh-CN", warning));
    for (String tag : new String[]{"es", "fr", "ru", "ja", "zh-CN"}) {
      assertNotEquals(warning, UiStrings.translate(tag, warning));
      assertNotEquals("CMYK profile required", UiStrings.translate(tag, "CMYK profile required"));
    }
  }

  @Test public void languageVariants() {
    for (String tag : new String[] {"es-MX", "fr-CA", "ja-JP"})
      assertEquals(tag.substring(0, 2), UiStrings.defaultLanguage(Locale.forLanguageTag(tag)));
    assertEquals("Español", UiStrings.LANGUAGE_NAMES[UiStrings.indexOf("es")]);
    assertEquals("Paramètres", UiStrings.translate("fr", "Settings"));
    assertEquals("設定", UiStrings.translate("ja", "Settings"));
    assertEquals("Ajustes", UiStrings.translate("es", "Settings"));
  }

  @Test public void russianLanguageAndStatus() {
    assertEquals("ru", UiStrings.defaultLanguage(Locale.forLanguageTag("ru-KZ")));
    assertEquals("en", UiStrings.defaultLanguage(Locale.forLanguageTag("zh-TW")));
    assertEquals("Повторная проверка через 59 с.",
        UiStrings.translate("ru", "Please wait 59 seconds before checking again."));
    assertEquals("Ошибка загрузки: Время загрузки истекло",
        UiStrings.translate("ru", "Download failed: Download timed out"));
    assertEquals("Фото.jpg", UiStrings.translate("ru", "Фото.jpg"));
  }

  @Test public void onlySimplifiedSystemLocalesChooseChinese() {
    for (String tag : new String[] {"zh-CN", "zh-SG", "zh-MY", "zh-Hans", "zh-Hans-CN", "zh-Hans-TW"})
      assertTrue(tag, UiStrings.isSimplifiedChinese(Locale.forLanguageTag(tag)));
    for (String tag : new String[] {"zh-TW", "zh-HK", "zh-MO", "zh-Hant", "zh-Hant-CN",
        "zh", "zh-US", "zh-Latn-CN", "en", "en-US", "ja-JP", "fr-FR", "ar", "de-DE"})
      assertFalse(tag, UiStrings.isSimplifiedChinese(Locale.forLanguageTag(tag)));
    assertFalse(UiStrings.isSimplifiedChinese(null));
  }

  @Test public void ordinaryStatusAndUpdateMessagesArePresentationOnly() {
    assertEquals("已完成", UiStrings.translate("zh-CN", "Completed"));
    assertEquals("正在下载更新", UiStrings.translate("zh-CN", "Downloading update"));
    assertEquals("请等待 59 秒后再检查。",
        UiStrings.translate("zh-CN", "Please wait 59 seconds before checking again."));
    assertEquals("数值必须介于 1 和 100 之间",
        UiStrings.translate("zh-CN", "Value must be between 1 and 100"));
    assertEquals("已保存 • 3000 × 2000 • 16 bit • 临时缓存待清理",
        UiStrings.translate("zh-CN", "Saved • 3000 × 2000 • 16 bit • Temporary cache cleanup pending"));
    assertEquals("下载失败：下载超时", UiStrings.translate("zh-CN", "Download failed: Download timed out"));
  }

  @Test public void technicalDataIsPreservedAndEnglishIsExact() {
    for (String raw : new String[] {"rec2020", "p3", "_gainmap", "PQ / ST2084", "JPEG XL",
        "IMG_2026.jpg", "content://media/external/images/media/42", "jxrlib: unsupported pixel format",
        "Saved custom caption", "gainMapMetadata", "10-bit RGB 4:4:4"}) {
      assertEquals(raw, UiStrings.translate("zh-CN", raw));
      assertEquals(raw, UiStrings.translate("en", raw));
    }
    assertEquals("Completed", UiStrings.translate("en", "Completed"));
    assertEquals("Download failed: Download timed out",
        UiStrings.translate("en", "Download failed: Download timed out"));
  }
}
