#pragma once
#include "hdrbridge_core.h"
#include "metadata/capture_info.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QVariant>

namespace quick {
inline QString text(const QString& key, int language) {
    static const auto catalogs=[]{
        QHash<QString,QJsonArray> table;
        for(auto name : {"shared","windows","quick"}) {
            QFile f(QString(":/i18n/%1.json").arg(name));
            if (!f.open(QFile::ReadOnly)) continue;
            for (auto row:QJsonDocument::fromJson(f.readAll()).array()) {
                auto a=row.toArray();
                if(a.size()==6) table.insert(a.at(0).toString(),a);
            }
        }
        return table;
    }();
    if(!language) return key;
    return catalogs.value(key).at(language).toString(key);
}

inline QVariantMap details(const std::filesystem::path& path, hdrbridge::DecodeOptions decode) {
    using namespace hdrbridge;
    auto info=inspect(path,decode);
    auto fields=QJsonDocument::fromJson(QByteArray::fromStdString(to_json(info))).object().toVariantMap();
    try {
        const auto capture=capture_info(path);
        for (const auto& [key,value]:capture.items())
            fields[QString::fromStdString(key)]=QString::fromStdString(value.get_ref<const std::string&>()).trimmed();
    } catch(const std::exception&) {
        // Optional camera fields never invalidate the technical report.
    }
    return fields;
}

inline QStringList report(const hdrbridge::ConversionResult& r, int lang) {
    const auto t=[lang](QString s){return text(s,lang);};
    const auto n=[](double v){return QString::number(v,'g',6);};
    const auto fixed=[](double v){return QString::number(v,'f',6);};
    const auto ms=[](double v){return QString::number(v,'f',1);};
    const auto& v=r.verification;
    QStringList out;
    out << t("PASS  ")+QString::fromStdWString(r.output_path.wstring())+"  •  "+
        QString::number(v.width)+"×"+QString::number(v.height)+"  "+QString::fromStdString(v.pixel_format)+
        "  •  "+QString::number(r.output_bytes)+t(" bytes  •  SHA-256 ")+QString::fromStdString(r.sha256);
    if(v.hdr_stats_measured) {
        auto line=t("HDR NUMBERS  max channel ")+n(v.max_channel_nits)+t(" nit  •  max luminance ")+
            n(v.max_luminance_nits)+" nit  •  P99.9 "+n(v.percentile_99_9_nits)+" nit  •  P99.99 "+n(v.percentile_99_99_nits);
        if(v.chosen_target_peak_nits>0) line+=t(" nit  •  chosen peak ")+n(v.chosen_target_peak_nits);
        out << line+" nit";
        if(!v.peak_choice_reason.empty()) out << t("PEAK REASON  ")+QString::fromStdString(v.peak_choice_reason);
    }
    if(v.hdr_capacity_max>0 || !v.reconstruction_space.empty()) {
        auto line=v.hdr_capacity_max>0 ? t("GAIN MAP  capacity ")+fixed(v.hdr_capacity_max)+t("×  •  linear RMSE ") :
            (r.mode=="heif-pq10"?"HIF  ":"AVIF  ")+t(QString::fromStdString(v.reconstruction_space))+" RMSE ";
        out << line+(v.reconstruction_space.empty()?QString("N/A"):
            fixed(v.reconstruction_rmse)+t("  •  max abs error ")+fixed(v.reconstruction_max_abs_error));
    }
    const auto& m=r.timings;
    out << t("TIMING ms  decode ")+ms(m.decode_ms)+t(" • orientation ")+ms(m.orientation_ms)+
        t(" • color ")+ms(m.color_conversion_ms)+t(" • gain map ")+ms(m.gain_map_ms)+
        t(" • encode ")+ms(m.encode_ms)+t(" • verify ")+ms(m.verification_ms)+t(" • total ")+ms(m.total_ms)+
        t(m.canonical_cache_hit?" • canonical cache HIT":" • canonical cache MISS");
    return out;
}
}
