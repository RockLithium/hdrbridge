#pragma once

#include <QFontDatabase>
#include <QGuiApplication>
#include <QLocale>

namespace quick {
inline void installFonts(QGuiApplication& app) {
    for (const char* name : {":/Ubuntu-R.ttf", ":/Ubuntu-B.ttf"}) {
        if (QFontDatabase::addApplicationFont(name) < 0) qFatal("Bundled Ubuntu font missing");
    }
    QFont font("Ubuntu");
    font.setPixelSize(14);
    app.setFont(font);
    const auto ja = QLocale::system().language() == QLocale::Japanese;
    QStringList han{"Microsoft YaHei UI", "Yu Gothic UI", "Meiryo"};
    if (ja) han.swapItemsAt(0, 1);
    QFontDatabase::setApplicationFallbackFontFamilies(QChar::Script_Han, han);
    for (auto script : {QChar::Script_Katakana, QChar::Script_Hiragana})
        QFontDatabase::setApplicationFallbackFontFamilies(script, {"Yu Gothic UI","Meiryo"});
    QFontDatabase::setApplicationFallbackFontFamilies(QChar::Script_Latin, {"Segoe UI Symbol"});
}
} // namespace quick
