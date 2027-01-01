#include "settings_migration.h"
#include "shell_transfer.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr << "Failed at " << __LINE__ << ": " #x "\n"; return 1; } } while (0)

int main(int argc, char** argv) {
    QCoreApplication app(argc,argv);
    QTemporaryDir src, dest(QDir::current().filePath("transfer-XXXXXX"));
    CHECK(src.isValid() && dest.isValid());
    const auto file=src.filePath("sample.png");
    auto contents=[](QString path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    auto write=[](QString path,QByteArray bytes) {
        QFile f(path);
        return f.open(QIODevice::WriteOnly) && f.write(bytes)==bytes.size();
    };
    CHECK(!quick::updateCutClipboard(1,2,2,0));
    CHECK(!quick::updateCutClipboard(1,1,2,2));
    CHECK(!quick::updateCutClipboard(0,0,2,0));
    CHECK(quick::updateCutClipboard(1,1,2,1));
    CHECK(quick::updateCutClipboard(1,1,2,0));
    using enum quick::FileAction;
    CHECK(write(file,"source"));
    CHECK(quick::transferFiles({file},src.path(),Copy).failed.isEmpty());
    auto duplicates=QDir(src.path()).entryList(QDir::Files);
    CHECK(duplicates.size()==2 && contents(src.filePath(duplicates.first()))=="source");
    CHECK(quick::transferFiles({file},src.path(),Move).failed.isEmpty());
    CHECK(contents(file)=="source");
    const auto existing=dest.filePath("sample.png");
    CHECK(write(existing,"original"));
    const auto missing=src.filePath("gone.png");
    const auto partial=quick::transferFiles({missing,file},dest.path(),Move);
    CHECK(partial.failed==QStringList{missing});
    CHECK(!QFile::exists(file) && contents(existing)=="original");
    auto copies=QDir(dest.path()).entryList(QDir::Files);
    copies.removeAll("sample.png");
    CHECK(copies.size()==1 && contents(dest.filePath(copies.front()))=="source");
    std::cout<<"Move "<<src.path().left(2).toStdString()<<" -> "<<dest.path().left(2).toStdString()<<" passed\n";

    QSettings settings(src.filePath("new.ini"),QSettings::IniFormat);
    QSettings old(src.filePath("legacy.ini"),QSettings::IniFormat);
    QSettings beta(src.filePath("beta.ini"),QSettings::IniFormat);
    beta.setValue("window/maximized",false);
    beta.setValue("language",1);
    beta.setValue("overwrite",1);
    beta.setValue("outFolder","old-test-folder");
    old.setValue("Language/Language","ja");
    old.setValue("BaseSettings",3);
    old.setValue("SettingsSchemaVersion",3);
    old.setValue("FormatSettingsJson",R"({"activeFormat":10,"formats":[{},{},{},{},{},{},{},{},{},{},{"transfer":2,"quality":88,"gainmapDepth":8,"gainmapChroma":"422","directDepth":12,"scaleIndex":1,"suffix":"_test"}]})");
    int prefs[]={2,0,1,4,0,0,0,1,0};
    old.setValue("FramePresets",QByteArray(reinterpret_cast<char*>(prefs),sizeof(prefs)));
    quick::migrateSettings(settings,old,beta);
    CHECK(settings.value("language").toInt()==4 && !settings.value("window/maximized",true).toBool());
    CHECK(!settings.contains("overwrite") && !settings.contains("outFolder"));
    CHECK(settings.value("curve").toInt()==1 && settings.value("keep").toBool());
    auto cfg=QJsonDocument::fromJson(settings.value("formats").toString().toUtf8()).object()["5"].toObject();
    CHECK(settings.value("format").toInt()==5 && cfg["depth"].toInt()==8 && cfg["chroma"]=="422");
    CHECK(cfg["direct"].toObject()["depth"].toInt()==12 && cfg["gm"].toBool() && cfg["scale"].toInt()==2);
    const auto frame=QJsonDocument::fromJson(settings.value("frame").toString().toUtf8()).object();
    CHECK(frame["style"].toInt()==3 && frame["bg"].toInt()==4 && !frame["camera"].toBool(true));
    QSettings native(src.filePath("registry.ini"),QSettings::IniFormat);
    old.setValue("FramePresets",QString::fromUtf16(reinterpret_cast<const char16_t*>(prefs),sizeof(prefs)/2));
    quick::migrateSettings(native,old,beta);
    CHECK(native.value("frame")==settings.value("frame"));
    settings.setValue("language",3);
    quick::migrateSettings(settings,old,beta);
    CHECK(settings.value("language").toInt()==3);
    QSettings betaOnly(src.filePath("beta-only.ini"),QSettings::IniFormat);
    old.clear();
    beta.setValue("frame","broken");
    beta.setValue("formats",R"({"1":{"quality":94}})");
    quick::migrateSettings(betaOnly,old,beta);
    CHECK(!betaOnly.contains("frame") && betaOnly.contains("formats"));
    CHECK(betaOnly.value("language").toInt()==1 && betaOnly.value("overwrite").toInt()==1);
    return 0;
}
