#pragma once

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QtEndian>
#include <algorithm>

namespace quick {

// Old format IDs were persisted independently of their position in the menu.
// IDs 7 and 8 were retired. Never copy them into the Quick combo by index.
inline void importFormats(QSettings& dest,const QJsonObject& old) {
    const auto list=old["formats"].toArray();
    if (list.isEmpty()) return;
    constexpr int ids[]={0,1,2,3,5,10,4,9,6};
    QJsonObject formats;
    for (int i=0;i<int(std::size(ids));++i) {
        const int id=ids[i];
        if (old["activeFormat"].toInt()==id) dest.setValue("format",i);
        if (!list.at(id).isObject()) continue;
        const auto o=list.at(id).toObject();
        const int transfer=o["transfer"].toInt();
        const bool gm=(i==3||i==4||i==5) && transfer==2;
        auto encoding=[&](QString prefix){
            const bool gain=prefix=="gainmap";
            int depth=o[prefix+"Depth"].toInt();
            if (depth!=12 && !(depth==8 && gain && i==5)) depth=10;
            auto chroma=o[prefix+"Chroma"].toString();
            if (chroma!="444" && chroma!="422" && chroma!="420") chroma=gain&&i==5?"420":"444";
            auto gamut=o[prefix+"Gamut"].toString(gain?"p3":"rec2020");
            return QJsonObject{{"depth",depth},{"chroma",chroma},{"gamut",gamut=="p3"?1:0}};
        };
        const auto direct=encoding("direct"),gain=encoding("gainmap");
        const auto active=gm?gain:direct;
        QJsonObject cfg{{"idx",i},{"gm",gm},{"hlg",i!=7&&transfer==1},{"float32",i==7&&transfer==1},
            {"direct",direct},{"gain",gain},{"depth",active["depth"]},{"chroma",active["chroma"]},
            {"gamut",o[gm?"gainmapGamut":"directGamut"]},{"useSuffix",old["useSuffix"].toBool(true)},
            {"suffixText",o["suffix"]},{"lossless",o["lossless"]},{"uncompressed",!o["compressed"].toBool(true)},
            {"exif",o["exif"]},{"xmp",o["xmp"]},{"mono",o["channels"].toInt(1)==0},
            {"scale",4>>std::clamp(o["scaleIndex"].toInt(2),0,2)},
            {"extract",QJsonArray{"original","png","tiff","jpeg"}.at(o["extraction"].toInt())}};
        if (i==1||i==2||i==7) cfg["compression"]=std::clamp(o["quality"].toInt(i==2?6:4),1,9);
        else cfg["quality"]=std::clamp(o["quality"].toInt(i==5?90:95),1,100);
        formats[QString::number(i)]=cfg;
    }
    dest.setValue("formats",QString::fromUtf8(QJsonDocument(formats).toJson(QJsonDocument::Compact)));
}

inline void importFrames(QSettings& dest,const QByteArray& bytes) {
    // One little-endian style ID followed by parallel background and hidden-field arrays.
    if (bytes.size()<12 || bytes.size()>36 || (bytes.size()-4)%8) return;
    const int n=int(bytes.size()-4)/8;
    auto get=[&](int i){return qFromLittleEndian<int>(bytes.constData()+4*i);};
    const int style=get(0);
    if (style<0||style>=n) return;
    QJsonObject variants;
    for (int i=0;i<n;++i) {
        const int bg=get(i+1),hidden=get(i+n+1);
        if (bg<(i==2?1:0)||bg>(i==2?4:i==3?0:2)||hidden<0||hidden>3) return;
        variants[QString::number(i+1)]=QJsonObject{{"bg",bg},{"camera",!(hidden&1)},{"parameters",!(hidden&2)}};
    }
    auto draft=variants[QString::number(style+1)].toObject();
    draft["style"]=style+1;
    draft["variants"]=variants;
    dest.setValue("frame",QString::fromUtf8(QJsonDocument(draft).toJson(QJsonDocument::Compact)));
}

inline void migrateSettings(QSettings& dest,QSettings& legacy,QSettings& beta) {
    if (!dest.contains("separateInputColor")) {
        if (legacy.contains("SeparateInputColor"))
            dest.setValue("separateInputColor",legacy.value("SeparateInputColor").toBool());
        else if (beta.contains("separateInputColor"))
            dest.setValue("separateInputColor",beta.value("separateInputColor").toBool());
    }
    if (dest.contains("quickSchema")) return;
    if (!dest.contains("language")) {
        const QStringList tags={"en","es","fr","ru","ja","zh-CN"};
        const int index=int(tags.indexOf(legacy.value("Language/Language").toString()));
        if (index>=0) dest.setValue("language",index);
    }
    if (legacy.contains("Appearance")&&!dest.contains("appearance"))
        dest.setValue("appearance",std::clamp(legacy.value("Appearance").toInt(),0,2));
    if (legacy.contains("ScopeResolution")&&!dest.contains("resolution"))
        dest.setValue("resolution",std::clamp(legacy.value("ScopeResolution").toInt(),0,3));
    if (legacy.contains("LinearFP32")&&!dest.contains("fp32"))
        dest.setValue("fp32",legacy.value("LinearFP32").toBool());
    if (legacy.contains("BaseSettings")) {
        const int flags=legacy.value("BaseSettings").toInt();
        if (!dest.contains("curve")) dest.setValue("curve",flags&1);
        if (!dest.contains("keep")) dest.setValue("keep",bool(flags&2));
    }
    if (!dest.contains("frame")) {
        const auto value=legacy.value("FramePresets");
        // QSettings can expose the old REG_BINARY struct as a QString of
        // UTF-16 code units with embedded zeros. Keep both bytes of each unit.
        if (value.metaType().id()==QMetaType::QString) {
            const auto units=value.toString();
            importFrames(dest,QByteArray::fromRawData(reinterpret_cast<const char*>(units.utf16()),units.size()*2));
        } else {
            importFrames(dest,value.toByteArray());
        }
    }
    if (!dest.contains("formats") && legacy.value("SettingsSchemaVersion").toInt()==3)
        importFormats(dest,QJsonDocument::fromJson(legacy.value("FormatSettingsJson").toString().toUtf8()).object());
    // Prefer released preferences. Only Quick has meaningful splitter and screen geometry.
    const bool existingFormats=dest.contains("formats");
    for (const auto& key:beta.allKeys()) {
        if (existingFormats && (key=="overwrite" || key=="outFolder" || key=="format")) continue;
        if ((key=="formats" || key=="frame") && !QJsonDocument::fromJson(beta.value(key).toString().toUtf8()).isObject()) continue;
        static const QStringList keys={"language","appearance","resolution","fp32","curve","keep",
            "frame","folder","formats","format","outFolder","overwrite"};
        if (!dest.contains(key) && (keys.contains(key)||key.startsWith("layout/")||key.startsWith("window/")))
            dest.setValue(key,beta.value(key));
    }
    dest.setValue("quickSchema",1);
}
} // namespace quick
