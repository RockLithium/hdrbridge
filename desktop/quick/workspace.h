#pragma once
#include "preview_tools.h"
#include "reports.h"
#include "updates.h"
#include "shell_transfer.h"
#include <QQmlEngine>
#include <QCoreApplication>
#include <QFontDatabase>
#include <QProcess>
#include <QDateTime>
#include <QDirIterator>
#include <QtEndian>
#include <qfloat16.h>
#include "color/gamut.h"
#include "color/hdr_transfer.h"
#include "output_naming.h"
#include "slider_steps.h"
#include "infrastructure/source_revision.h"
#include <QClipboard>
#include <QCollator>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemModel>
#include "window_placement.h"
#include "color/luminance_mapping.h"
#include <QGuiApplication>
#include <QLocale>
#include <QMimeData>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVariant>
#include <QVector4D>
#include <map>

class Workspace : public QObject {
    Q_OBJECT
    Q_PROPERTY(QObject* updates READ updates CONSTANT)
    quick::Updates updates_;
    Q_PROPERTY(bool hdr READ hdr NOTIFY displayChanged)
    Q_PROPERTY(float sdrWhite READ sdrWhite NOTIFY displayChanged)
    Q_PROPERTY(QStringList places READ places CONSTANT)
    Q_PROPERTY(QStringList presets READ presets CONSTANT)
    Q_PROPERTY(QString initial READ initial CONSTANT)
    Q_PROPERTY(QVariantList jobs READ jobs NOTIFY jobsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY jobsChanged)
    Q_PROPERTY(bool fp32 READ fp32 NOTIFY workingFormatChanged)
    Q_PROPERTY(int language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(int progress READ progress NOTIFY jobsChanged)
    Q_PROPERTY(QString stage READ stage NOTIFY jobsChanged)
    using Path = std::filesystem::path;
    static bool supported(const QFileInfo& f) {
        static const auto formats = QString("hif heif heic hsp avif jxl jxr wdp hdp png tif tiff jpg jpeg jpe jfif webp bmp gif exr").split(' ');
        return formats.contains(f.suffix().toLower());
    }
    // Use on-disk casing for image keys without resolving junctions.
    static QString diskPath(const QString& path) {
        QString actual=QFileInfo(path).absoluteFilePath();
        if(actual.isEmpty()||actual.contains('*')||actual.contains('?'))return actual;
        qsizetype root=2;
        if(actual.startsWith("//")){
            const auto server=actual.indexOf('/',2);
            if(server<0||(root=actual.indexOf('/',server+1))<0)return actual;
        } else if(actual.size()>1&&actual[1]==':')actual[0]=actual[0].toUpper();
        for(auto end=actual.size();end>root+1;){
            const auto slash=actual.lastIndexOf('/',end-1);
            if(slash<root)break;
            const auto prefix=actual.startsWith("//") ? "//?/UNC/"+actual.mid(2,end-2) : "//?/"+actual.left(end);
            WIN32_FIND_DATAW data{};
            const auto find=FindFirstFileW(QDir::toNativeSeparators(prefix).toStdWString().c_str(),&data);
            if(find!=INVALID_HANDLE_VALUE){
                FindClose(find);
                actual.replace(slash+1,end-slash-1,QString::fromWCharArray(data.cFileName));
            }
            end=slash;
        }
        return actual;
    }
    static QVariantMap entry(const QFileInfo& f) {
        const auto path = f.absoluteFilePath();
        return {{"name",f.fileName()}, {"path",path}, {"dir",f.isDir()}, {"size",f.size()},
            {"stamp",f.lastModified().toMSecsSinceEpoch()},
            {"key",QString::fromLatin1(path.toUtf8().toBase64(QByteArray::Base64UrlEncoding))}};
    }
    // Protect against replacement before selection or deletion.
    static QVariantMap versionedEntry(const QFileInfo& f) {
        auto data=entry(f);
        data.insert("version",fileVersion(f));
        return data;
    }
    struct Job {
        QString source, name, label, state, output, error, proposed, savePath;
        QVariantMap config, draft;
        int preset=0;
        QString sourceVersion;
        hdrbridge::ConversionOptions options;
        hdrbridge::desktop::NamingRequest naming;
        int progress = 0;
        bool run = false;
    };
    QList<Job> queue;
    struct Processing { bool fp32, reinhard, keep; } batch{};
    Q_PROPERTY(QAbstractItemModel* folderTree READ folderTree CONSTANT)
    QFileSystemModel tree;
    static constexpr auto computer = "computer:";
    bool linear = false;
    float whiteLevel = 80;
    int running = -1;
    int ordinal=0, count=0, okCount=0, skipped=0, failed=0;
    int lang=0;
    bool workingFp32=false;
    QString currentStage;
    std::atomic_bool stop{false};
    QThreadPool browsing, fileOperations, infoPool, worker;
    std::atomic_bool closing{false};
    std::atomic_int navigation{0}, siblingScan{0}, inspection{0};
    static constexpr auto dropEffect="application/x-qt-windows-mime;value=\"Preferred DropEffect\"";
    Q_PROPERTY(bool transferring READ transferring NOTIFY transferChanged)
    bool transferring_=false;
    Q_PROPERTY(bool interpreting READ interpreting NOTIFY interpretingChanged)
    bool interpreting_=false;
    bool inputPending() const { return transferring_ || interpreting_; }
    unsigned pendingImports=0;
    quick::Pixels preview;
    QString previewKey;
    QThreadPool tools;
    std::atomic_int version{0};
    QQuickWindow* scopeWindow=nullptr;
    quick::PreviewFullscreen fullscreen;
    QMutex scopeMutex;
    std::optional<quick::ScopeRequest> requested;
    std::optional<quick::ScopeRequest> submitted;
    quick::Scopes scopes;
    // Keep finished plots during slider motion. Only a different image, scope
    // type or resolution invalidates an in-flight calculation.
    std::atomic_int scopeEpoch{0};
    int scopeMode=0,scopeQuality=-1,plotSerial=0;
    QThreadPool plotWorker;
    void finishScope(quick::ScopeRequest request,std::vector<uint32_t> counts={}) {
        plotWorker.clear();
        plotWorker.start([this,request,counts=std::move(counts)]() mutable {
            const int ticket=request.ticket;
            if (ticket!=scopeEpoch) return;
            try {
                auto img=quick::Scopes::render(request,std::move(counts),scopeEpoch);
                QMetaObject::invokeMethod(this,[=,this]{
                    if(ticket==scopeEpoch){images->put("scope",img);emit scopeReady(++plotSerial);}
                });
            } catch(const std::exception& ex) {
                const auto error=QString::fromUtf8(ex.what());
                QMetaObject::invokeMethod(this,[=,this]{
                    if(ticket==scopeEpoch){emit scopeReady(0);emit logLine(error);}
                });
            }
        });
    }
    void requestScope(quick::ScopeRequest request) {
        if (!scopeWindow) {
            if (request.pixels) finishScope(request);
            return;
        }
        {
            QMutexLocker lock(&scopeMutex);
            requested=std::move(request);
        }
        scopeWindow->update();
    }
    // The render thread exclusively owns submitted and the D3D context.
    void renderScopes(QQuickWindow* view) {
        auto again=[this] {
            QMetaObject::invokeMethod(this,[this]{if(scopeWindow)scopeWindow->update();},Qt::QueuedConnection);
        };
        try {
            if (submitted) {
                std::vector<uint32_t> counts;
                if (!scopes.poll(counts)) {again();return;}
                if (submitted->ticket==scopeEpoch) finishScope(*submitted,std::move(counts));
                submitted.reset();
            }
            {
                QMutexLocker lock(&scopeMutex);
                submitted=std::exchange(requested,std::nullopt);
            }
            if (!submitted) return;
            if (!submitted->pixels) {
                scopes.clear();
                submitted.reset();
                return;
            }
            scopes.submit(view->rhi(),*submitted);
            again();
        } catch (const std::exception& e) {
            qWarning()<<"Using CPU scopes:"<<e.what();
            scopes=quick::Scopes{};
            if (submitted && submitted->ticket==scopeEpoch) finishScope(*submitted);
            submitted.reset();
            again();
        }
    }
    std::optional<quick::FrameLayer> frame;
    QVariantMap frameKey;
    std::optional<QVariantMap> requestedFrame;
    QVector4D frameMapping;
    int maskId=0;
    std::weak_ptr<hdrbridge::PreviewImage> frameSource;
    quick::ToolImages* images=nullptr;
    quick::Backdrops* backgrounds=nullptr;
    quick::TileImages* tiles=nullptr;
    QSettings settings;
public:
    void attach(QQmlEngine* engine,QQuickWindow* view=nullptr) {
        scopeWindow=view;
        if (view) {
            connect(view,&QQuickWindow::afterFrameEnd,this,[this,view]{renderScopes(view);},Qt::DirectConnection);
            connect(view,&QQuickWindow::sceneGraphInvalidated,this,[this]{
                if (submitted && submitted->ticket==scopeEpoch) finishScope(*submitted);
                submitted.reset();
                scopes=quick::Scopes{};
            },Qt::DirectConnection);
            connect(view,&QObject::destroyed,this,[this]{scopeWindow=nullptr;});
        }
        backgrounds=new quick::Backdrops;
        engine->addImageProvider("backdrops",backgrounds);
        engine->addImageProvider("framecards",new quick::FrameCards);
        tiles=new quick::TileImages;
        engine->addImageProvider("tiles",tiles);
        images=new quick::ToolImages;
        engine->addImageProvider("tools",images);
        connect(engine,&QObject::destroyed,this,[this]{
            ++version;
            ++scopeEpoch;
            images=nullptr;
            backgrounds=nullptr;
            tiles=nullptr;
        });
    }
    quick::Updates* updates(){return &updates_;}
    QAbstractItemModel* folderTree() {
        if(!treeStarted) {
            treeStarted=true;
            tree.setRootPath(QString());
        }
        return &tree;
    }
    bool treeStarted=false;
    Workspace() {
        tree.setFilter(QDir::AllDirs|QDir::Drives|QDir::NoDotAndDotDot);
        tree.setOption(QFileSystemModel::DontUseCustomDirectoryIcons);
        tree.setReadOnly(true);
        tools.setMaxThreadCount(1);
        plotWorker.setMaxThreadCount(1);
        browsing.setMaxThreadCount(2);
        fileOperations.setMaxThreadCount(1);
        connect(qApp,&QCoreApplication::aboutToQuit,this,&Workspace::shutdown);
        infoPool.setMaxThreadCount(2);
        worker.setMaxThreadCount(1);
        workingFp32=settings.value("fp32",false).toBool();
        setLanguage(settings.value("language",systemLanguage()).toInt());
    }
    void shutdown() {
        if(closing.exchange(true))return;
        updates_.shutdown();
        stop = true;
        ++navigation;
        ++siblingScan;
        ++inspection;
        browsing.clear();
        infoPool.clear();
        ++version;
        ++scopeEpoch;
        plotWorker.clear();
        tools.clear();
    }
    ~Workspace() override {
        shutdown();
        plotWorker.waitForDone();
        tools.waitForDone();
        browsing.waitForDone();
        fileOperations.waitForDone();
        infoPool.waitForDone();
        worker.waitForDone();
    }
    Q_INVOKABLE void licenses(){
        auto path=QCoreApplication::applicationDirPath()+"/licenses";
        if(exists(path))open(path);
        else QDesktopServices::openUrl(QUrl("https://github.com/RockLithium/hdrbridge/blob/main/THIRD_PARTY_NOTICES.md"));
    }
    static int languageFor(const QLocale& locale) {
        switch(locale.language()) {
        case QLocale::Spanish:return 1;
        case QLocale::French:return 2;
        case QLocale::Russian:return 3;
        case QLocale::Japanese:return 4;
        case QLocale::Chinese:return locale.script()==QLocale::SimplifiedHanScript?5:0;
        default:return 0;
        }
    }
    Q_INVOKABLE int systemLanguage() const {
        const auto system=QLocale::system();
        return languageFor(QLocale(system.uiLanguages().value(0,system.name())));
    }
    // The stored format seeds new windows. Each window owns its preview and export precision.
    bool fp32() const {return workingFp32;}
    Q_INVOKABLE void setWorkingFormat(bool value) {
        if(busy() || inputPending() || workingFp32==value)return;
        workingFp32=value;
        settings.setValue("fp32",value);
        emit workingFormatChanged();
    }
    int language() const {return lang;}
    QString trKey(QString key) const {return quick::text(key,lang);}
    Q_INVOKABLE QString translate(QString key,int index) const {return quick::text(key,index);}
    Q_INVOKABLE QString updateMessage(const QString& message) const {
        const QString http="Release host returned HTTP ";
        auto detail=[&](const QString& value){
            return value.startsWith(http) ? trKey(http)+value.mid(http.size()) : trKey(value);
        };
        const QString api="GitHub API check failed (", fallback="); checksum fallback failed (";
        const auto split=message.indexOf(fallback);
        if(message.startsWith(api) && split>=api.size() && message.endsWith(").")){
            const auto start=split+fallback.size();
            return trKey(api)+detail(message.mid(api.size(),split-api.size()))+trKey(fallback)
                +detail(message.mid(start,message.size()-start-2))+trKey(").");
        }
        return detail(message);
    }
    void setLanguage(int index) {
        lang=std::clamp(index,0,5);
        emit languageChanged();
    }
    Q_INVOKABLE QVariant get(QString key,QVariant fallback) const {
        auto value=settings.value(key,fallback);
        // The registry stores booleans as strings. Preserve the type expected by QML.
        if(fallback.isValid() && !value.convert(fallback.metaType()))return fallback;
        return value;
    }
    Q_INVOKABLE void put(QString key,QVariant value) {settings.setValue(key,value);}
    Q_INVOKABLE bool exists(QString path) const {return !path.isEmpty() && QFileInfo::exists(path);}
    Q_INVOKABLE QVariantMap file(const QString& path,bool external=true) const {
        const QFileInfo f(external?diskPath(path):path);
        auto data=versionedEntry(f);
        data.insert("supported",supported(f));
        return data;
    }
    Q_INVOKABLE QVariantMap replacementPhoto(const QString& path) const {
        // A directory snapshot may already be stale when the viewer receives it.
        QFile input(path);
        if(!input.open(QIODevice::ReadOnly))return {};
        return file(path,false);
    }
    Q_INVOKABLE QString sourceVersion(const QString& path) const {return fileVersion(QFileInfo(path));}
    static QString fileVersion(const QFileInfo& f) {
        if (!f.isFile()) return {};
        const auto rev=hdrbridge::detail::source_revision(f.filePath().toStdWString());
        const auto id=QByteArray(reinterpret_cast<const char*>(rev.file_id.data()),rev.file_id.size()).toHex();
        return QString("%1_%2_%3_%4_%5").arg(f.size()).arg(f.lastModified().toMSecsSinceEpoch())
            .arg(rev.volume).arg(QString::fromLatin1(id)).arg(rev.change_time);
    }
    Q_INVOKABLE void reveal(QString path) {
        if (!exists(path) || !QProcess::startDetached("explorer.exe",{"/select,",QDir::toNativeSeparators(path)}))
            open(QFileInfo(path).absolutePath());
    }
    int progress() const {return busy() && count ? ((ordinal-1)*100+queue[running].progress)/count : 0;}
    QString stage() const {return currentStage;}
    bool hdr() const { return linear; }
    float sdrWhite() const { return whiteLevel; }
    void setHdr(bool value, float white=80) {
        linear = value;
        whiteLevel = white > 0 ? white : 80;
        emit displayChanged();
    }
    QString initial() const {
        auto folder = settings.value("folder", computer).toString();
        auto arg = folder;
        for(const auto& value:QCoreApplication::arguments().mid(1)) {
            if(!value.startsWith('-')) {arg=value; break;}
        }
        if (arg == computer) return arg;
        QFileInfo f(diskPath(arg));
        return f.isDir() ? f.absoluteFilePath() : f.isFile() ? f.absolutePath() : QDir::homePath();
    }
    QStringList places() const {
        QStringList out;
        for (auto place : {QStandardPaths::DesktopLocation,QStandardPaths::PicturesLocation,
                           QStandardPaths::DownloadLocation,QStandardPaths::DocumentsLocation})
            out << QStandardPaths::writableLocation(place);
        return out;
    }
    QStringList presets() const {
        QStringList out;
        for (auto p : hdrbridge::input_presets) out << QString::fromUtf8(p.name);
        return out;
    }
    Q_INVOKABLE QStringList choices(bool gamut) const {
        QStringList out;
        if(gamut)for(auto p:hdrbridge::input_gamuts)out<<QString::fromUtf8(p.name);
        else for(auto p:hdrbridge::input_transfers)out<<QString::fromUtf8(p.name);
        return out;
    }
    Q_INVOKABLE int presetFor(int gamut,int transfer) const {
        const hdrbridge::InputColor color{hdrbridge::InputGamut(gamut),hdrbridge::InputTransfer(transfer)};
        int i=0;
        for(auto item:hdrbridge::input_presets) {
            if(item.color==color)return i;
            ++i;
        }
        return 1000+100*gamut+transfer;
    }
    Q_INVOKABLE int componentFor(int preset,bool gamut) const {
        auto color=quick::inputColor(preset);
        return gamut?int(color.gamut):int(color.transfer);
    }
    Q_INVOKABLE QStringList arguments() const {
        QStringList out;
        for(const auto& arg:QCoreApplication::arguments().mid(1)) {
            QFileInfo f(arg);
            if(!arg.startsWith("-") && !f.isDir())out<<f.absoluteFilePath();
        }
        return out;
    }
    static QString viewerFile(const QStringList& args) {
        if(args.size()!=2 || args[1].startsWith('-'))return {};
        const QFileInfo f(args[1]);
        return supported(f) && !f.isDir() ? f.absoluteFilePath() : QString{};
    }
    Q_INVOKABLE void listSiblings(QString path) {
        const int ticket=++siblingScan;
        browsing.start([this,path,ticket] {
            const QFileInfo file(path);
            QDirIterator it(file.absolutePath(),QDir::Files|QDir::NoDotAndDotDot);
            QStringList names;
            while(ticket==siblingScan && it.hasNext()) {
                it.next();
                if(supported(it.fileInfo()))names.append(it.fileName());
            }
            if(ticket!=siblingScan)return;
            if(file.isFile()&&supported(file)&&!names.contains(file.fileName()))names.append(file.fileName());
            QCollator order;
            order.setNumericMode(true);
            order.setCaseSensitivity(Qt::CaseInsensitive);
            const auto less=[&](const QString& a,const QString& b) {
                const int result=order.compare(a,b);
                return result ? result<0 : a<b;
            };
            std::sort(names.begin(),names.end(),less);
            // A removed file's insertion point identifies its successor even on the first scan.
            const auto next=std::lower_bound(names.cbegin(),names.cend(),file.fileName(),less);
            const int slot=int(next-names.cbegin());
            const int index=next!=names.cend() && *next==file.fileName() ? slot : -1;
            QMetaObject::invokeMethod(this,[this,ticket,names,index,slot] {
                if(ticket==siblingScan)emit siblings(names,index,slot);
            });
        });
    }
    Q_INVOKABLE void enterWorkspace() { emit promoted(); }
    Q_INVOKABLE bool ctrlDown() const { return QGuiApplication::keyboardModifiers().testFlag(Qt::ControlModifier); }
    Q_INVOKABLE void editSingle(QString name) { emit singleEditing(name); }
    Q_INVOKABLE void returnToViewer() {
        clearTools();
        emit returnedToViewer();
    }
    Q_INVOKABLE QString parentOf(QString path) const {
        if (path==computer || QDir(path).isRoot()) return computer;
        return QFileInfo(path).absolutePath();
    }
    Q_INVOKABLE QVariantList breadcrumbs(QString path) const {
        QVariantList crumbs;
        while(!path.isEmpty() && path!=computer) {
            const QFileInfo f(path);
            crumbs.prepend(QVariantMap{{"name",f.fileName().isEmpty()?QDir::toNativeSeparators(path):f.fileName()},{"path",path}});
            auto parent=parentOf(path);
            if(parent==path)break;
            path=parent;
        }
        return crumbs;
    }
    Q_INVOKABLE void releaseInputs(QStringList files,bool empty) {
        if(empty) hdrbridge::clear_input_cache();
        else for(const auto& path:files) hdrbridge::discard_cached_input(path.toStdWString());
    }
    Q_INVOKABLE void setPreviewFullscreen(bool enter) {
        if(!scopeWindow)return;
        fullscreen.set(*scopeWindow,enter);
        if(enter)QTimer::singleShot(0,this,[this]{
            if(scopeWindow)fullscreen.ensureCoverage(*scopeWindow);
        });
    }
    Q_INVOKABLE QString local(QUrl url) { return url.toLocalFile(); }
    Q_INVOKABLE QUrl localUrl(QString path) const { return QUrl::fromLocalFile(path); }
    Q_INVOKABLE void open(QString path) { if(!path.isEmpty()&&!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) emit logLine(trKey("FAILED  ")+path); }
    Q_INVOKABLE void browse(QString path) {
        const int ticket = ++navigation;
        browsing.start([this,path,ticket] {
            if (ticket != navigation) return;
            if(path==computer) {
                QVariantList drives;
                for(const auto& f:QDir::drives()) {
                    const auto root=f.absoluteFilePath();
                    drives<<QVariantMap{{"path",root},{"key",root},{"dir",true},{"drive",true},{"name",QDir::toNativeSeparators(root)}};
                }
                QMetaObject::invokeMethod(this,[this,path,ticket,drives] {
                    if(ticket!=navigation)return;
                    settings.setValue("folder",path);
                    emit loaded(path,drives);
                });
                return;
            }
            QDir dir(diskPath(path));
            if (path.isEmpty() || !dir.exists() || !dir.isReadable()) {
                QMetaObject::invokeMethod(this,[=,this]{ if (ticket==navigation) emit logLine(trKey("Cannot open")+"  "+path); });
                return;
            }
            QVariantList list;
            for (const auto& f : dir.entryInfoList(QDir::AllDirs|QDir::Files|QDir::NoDotAndDotDot,QDir::Unsorted)) {
                if (ticket != navigation) return;
                if (f.isDir()) list << entry(f);
                else if (supported(f)) list << versionedEntry(f);
            }
            QMetaObject::invokeMethod(this,[this,dir,ticket,list] {
                if (ticket != navigation) return;
                settings.setValue("folder", dir.absolutePath());
                emit loaded(dir.absolutePath(),list);
            });
        });
    }
    Q_INVOKABLE void add(QStringList files, bool recursive=false, bool openInEditor=false) {
        if (transferring_) {emit logLine(trKey("File operation in progress"));return;}
        const bool importingDuringBatch=busy();
        ++pendingImports;
        browsing.start([=,this] {
            QVariantList list;
            QStringList unsupported, missing;
            for (auto path : files) {
                if(closing)return;
                QFileInfo f(diskPath(path));
                if (f.isDir()) {
                    if(f.isRoot()) { unsupported<<path; continue; }
                    QDirIterator it(f.absoluteFilePath(),QDir::Files|QDir::NoDotAndDotDot,
                        recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
                    while (!closing && it.hasNext()) {
                        it.next();
                        if (supported(it.fileInfo())) list << entry(it.fileInfo());
                    }
                } else if (!f.isFile()) missing<<path;
                else if (!supported(f)) unsupported<<path;
                else list << entry(f);
            }
            QMetaObject::invokeMethod(this,[this,list,unsupported,missing,openInEditor,importingDuringBatch]{
                --pendingImports;
                QStringList skipped;
                for(const auto& path:unsupported) skipped<<trKey("Skipped unsupported file: ")+path;
                for(const auto& path:missing) skipped<<trKey("Cannot open")+"  "+path;
                if(!skipped.isEmpty()) emit logLine(skipped.join('\n'));
                emit added(list,openInEditor,!openInEditor && (importingDuringBatch || busy()));
            });
        });
    }
    Q_INVOKABLE QVariantList sorted(QVariantList entries, int by, bool reverse) const {
        if (by == 0) {
            if (reverse) std::reverse(entries.begin(), entries.end());
            return entries;
        }
        QCollator collator;
        collator.setNumericMode(true);
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        std::stable_sort(entries.begin(),entries.end(),[&](auto& a, auto& b) {
            auto x=a.toMap(), y=b.toMap();
            if (x["dir"]!=y["dir"]) return x["dir"].toBool();
            auto key = by == 2 ? "stamp" : "size";
            if (by>1 && x[key]!=y[key]) return reverse ? x[key].toLongLong()>y[key].toLongLong() : x[key].toLongLong()<y[key].toLongLong();
            int cmp = collator.compare(x["name"].toString(),y["name"].toString());
            return reverse ? cmp>0 : cmp<0;
        });
        return entries;
    }
    Q_INVOKABLE void inspect(QString path, int preset, bool fp32) {
        int ticket = ++inspection;
        if (path.isEmpty()) return;
        infoPool.start([=,this] {
            if (ticket != inspection) return;
            QVariantMap fields;
            try {
                hdrbridge::DecodeOptions decode;
                decode.color=quick::inputColor(preset);
                if(fp32) decode.working=hdrbridge::WorkingFormat::linear_fp32;
                fields=quick::details(path.toStdWString(),decode);
            } catch (const std::exception& ex) { fields={{"error",QString::fromUtf8(ex.what())}}; }
            QMetaObject::invokeMethod(this,[=,this]{ if (ticket==inspection) emit inspected(path,fields); });
        });
    }
    void acceptPreview(QString key, quick::Pixels pixels) {
        if (key != previewKey || !tiles || closing) return;
        preview = pixels;
        emit measured(pixels->reference_nits, pixels->peak_p9995_nits, pixels->is_sdr,tiles->prepare(pixels));
    }
    Q_INVOKABLE void expect(QString key) {
        clearTools();
        previewKey=key;
        preview.reset();
    }
    void clearTools() {
        ++version;
        tools.clear();
        ++scopeEpoch;
        plotWorker.clear();
        requestScope({});
        requestedFrame.reset();
        tools.start([this]{frame.reset();});
        if(images) {
            images->put("scope",{});
            images->put("mask",{});
            backgrounds->put({});
        }
    }
    Q_INVOKABLE QStringList sample(double u,double v, QVector4D params) const {
        if (!preview) return {};
        const auto& p=*preview;
        if (!p.width || !p.height) return {};
        quick::Sample sample{{},1};
        if (u>=0 && u<1 && v>=0 && v<1) {
            const size_t x=std::min<size_t>(size_t(u*p.width),p.width-1);
            const size_t y=std::min<size_t>(size_t(v*p.height),p.height-1);
            sample=quick::pixel(p,y*p.width+x,params);
        }
        const auto& [c,alpha]=sample;
        const auto number=[](double value) {
            const double a=std::abs(value);
            if(a>=1e6 || (a>0 && a<.001))return QString::number(value,'e',2);
            return QString::number(value,'f',a<1?3:a<100?2:a<10000?1:0);
        };
        QStringList fields={"R "+number(c[0]),"G "+number(c[1]),"B "+number(c[2]),
                            "Y "+number(.2627*c[0]+.678*c[1]+.0593*c[2])+" nit"};
        if(alpha<1)fields<<"A "+number(alpha);
        return fields;
    }
    Q_INVOKABLE void refreshScope(QVector4D params,int display,int quality,QSize panelSize,double dpr) {
        if(!images||!preview)return;
        auto p=preview;
        if(display!=scopeMode||quality!=scopeQuality) {
            scopeMode=display;
            scopeQuality=quality;
            ++scopeEpoch;
        }
        requestScope({display?p:nullptr,params,quality,display==2,scopeEpoch.load(),panelSize,dpr});
    }
    Q_INVOKABLE void refreshFrame(QVariantMap d,QVector4D params) {
        if(!images||!preview)return;
        auto p=preview;
        for(auto k:{"mult","follow","boost","target","absolute"})d.remove(k);
        if(requestedFrame && *requestedFrame==d && frameMapping==params)return;
        requestedFrame=d;
        frameMapping=params;
        int ticket=++version;
        tools.start([=,this] {
            if(ticket!=version)return;
            try {
                auto options=quick::frameOptions(d);
                if(!frame||frameKey!=d||frameSource.lock()!=p) {
                    frame.emplace(*p,options);
                    frameKey=d; frameSource=p; maskId=ticket;
                }
                auto geo=frame->geometry;
                QImage mask=frame->mask;
                quick::Pixels bg;
                if(!geo.empty()) {
                    geo["mask"]=maskId;
                    bg=quick::backdrop(*p,params,options.frame_background);
                }
                if(ticket!=version)return;
                QMetaObject::invokeMethod(this,[=,this]{
                    if(ticket!=version)return;
                    images->put("mask",mask); backgrounds->put(bg);
                    emit frameReady(geo,ticket);
                });
            } catch(const std::exception& ex){
                QString error=QString::fromUtf8(ex.what());
                QMetaObject::invokeMethod(this,[=,this]{if(ticket==version){requestedFrame.reset();emit logLine(error);}});
            }
        });
    }
    static auto scale(int axis) {
        using namespace hdrbridge::desktop;
        constexpr SliderScale scales[]={kNitsScale,kMultiplierScale,kMidtoneScale,kBoostScale,kQualityScale,kCompressionScale};
        return scales[std::clamp(axis,0,5)];
    }
    Q_INVOKABLE double parse(int axis,QString entry,double fallback) const {
        return scale(axis).parse_input(entry.toStdWString()).value_or(fallback);
    }
    Q_INVOKABLE double advance(int axis,double value,int key,bool shift) const {
        int code=key==Qt::Key_Home?VK_HOME:key==Qt::Key_End?VK_END:key==Qt::Key_PageUp?VK_PRIOR:key==Qt::Key_PageDown?VK_NEXT:
            key==Qt::Key_Left||key==Qt::Key_Down?VK_DOWN:VK_UP;
        return scale(axis).key_value(value,code,shift).value_or(value);
    }
    Q_INVOKABLE double pq(double nits) const {return hdrbridge::transfer::nits_to_pq(nits);}
    // Keep the plot in PQ coordinates. Clip the polyline, not each sample.
    static double plotPq(double x, double P, double T, double b) {
      if (T == P) return x;
      if (T > P) return x + (T - P) * hdrbridge::detail::schlick_bias(std::clamp(x / P, 0.0, 1.0), b);
      if (x <= P) {
        const double bc = std::clamp(b, 0.005, 0.995);
        const double k = 1.0 / bc - 2.0;
        const double A = T * k, Q = P + (T + x) * k, C = x * (k + 1.0);
        const double u = (2.0 * C) / std::max(Q + std::sqrt(std::max(Q * Q - 4.0 * A * C, 0.0)), 1e-12);
        return T * std::clamp(u, 0.0, 1.0);
      }
      return std::clamp(x - (P - T), 0.0, 1.0);
    }
    Q_INVOKABLE QVariantList curve(QVector4D m,bool fp) const {
        const auto encode = fp ? hdrbridge::transfer::extended_nits_to_pq : hdrbridge::transfer::nits_to_pq;
        const bool bypass=!std::isfinite(m.x()) || m.x()<=0;
        const double P=bypass?0:encode(m.x()),T=bypass?0:encode(m.y());
        QVariantList data;
        for(int i=0;i<=128;++i) data<<plotPq(i/128.,P,T,m.z());
        return data;
    }
    Q_INVOKABLE void copy(QStringList files,bool move) {
        auto data=new QMimeData;
        QList<QUrl> urls;
        for (auto& file : files) urls << QUrl::fromLocalFile(file);
        data->setUrls(urls);
        if (move) data->setData(dropEffect,QByteArray("\x02\0\0\0",4));
        appClipboard()->setMimeData(data);
    }
    static QClipboard* appClipboard() { return QGuiApplication::clipboard(); }
    Q_INVOKABLE QStringList clipboard() {
        QStringList out;
        if (auto data=appClipboard()->mimeData())
            for (auto url : data->urls()) if (url.isLocalFile()) out << url.toLocalFile();
        return out;
    }
    Q_INVOKABLE QString firstProtectedFile(const QStringList& files,QStringList pool) const {
        if(files.isEmpty())return {};
        for(const auto& job:queue)pool.append(job.source);
        if(pool.isEmpty())return {};
        QSet<QString> paths;
        for(const auto& path:pool)paths.insert(QDir::cleanPath(path).toCaseFolded());
        for(const auto& path:files)
            if(paths.contains(QDir::cleanPath(path).toCaseFolded()))return path;

        // Resolve aliases once per batch. File identity survives changes to size and timestamps.
        using Revision=hdrbridge::detail::SourceRevision;
        using Identity=std::pair<decltype(Revision::volume),decltype(Revision::file_id)>;
        std::map<Identity,QString> ids;
        bool missingIdentity=false;
        for(const auto& path:files) {
            const auto rev=hdrbridge::detail::source_revision(path.toStdWString());
            if(rev.valid)ids.emplace(Identity{rev.volume,rev.file_id},path);
            else missingIdentity=true;
        }
        pool.removeDuplicates();
        QHash<QString,QString> canonical;
        bool resolvedFiles=false;
        for(const auto& path:pool) {
            const auto rev=hdrbridge::detail::source_revision(path.toStdWString());
            if(rev.valid) {
                const auto it=ids.find({rev.volume,rev.file_id});
                if(it!=ids.end())return it->second;
                if(!missingIdentity)continue;
            }
            // Some filesystems do not expose FileIdInfo. Only then resolve paths as a fallback.
            if(!resolvedFiles) {
                for(const auto& file:files) {
                    const auto resolved=QFileInfo(file).canonicalFilePath();
                    if(!resolved.isEmpty())canonical.insert(resolved.toCaseFolded(),file);
                }
                resolvedFiles=true;
            }
            const auto it=canonical.constFind(QFileInfo(path).canonicalFilePath().toCaseFolded());
            if(it!=canonical.cend())return it.value();
        }
        return {};
    }
    bool transferring() const { return transferring_; }
    // Check each source on the file worker immediately before its own shell operation.
    static QString recycleChecked(const QString& path,const QString& revision) {
        if(revision.isEmpty() || fileVersion(QFileInfo(path))!=revision)
            return "Source changed. Reopen the photo.";
        return QFile::moveToTrash(path) ? QString{} : QStringLiteral("File operation failed");
    }
    Q_INVOKABLE void recyclePhoto(QString path,QString revision) {
        if(busy()||inputPending()||pendingImports||revision.isEmpty()||!supported(QFileInfo(path))||
           !firstProtectedFile({path},{}).isEmpty()){
            emit recycleFinished(path,trKey("In use / unsupported"));
            return;
        }
        transferring_=true;
        emit transferChanged();
        fileOperations.start([this,path,revision]{
            const auto error=recycleChecked(path,revision);
            QMetaObject::invokeMethod(this,[this,path,error]{
                transferring_=false;
                emit transferChanged();
                emit recycleFinished(path,error.isEmpty()?QString{}:trKey(error));
            });
        });
    }
    Q_INVOKABLE void transfer(QStringList files, QString folder, QStringList pool, bool trash,
                              QVariantMap revisions={}) {
        if (busy() || inputPending() || files.isEmpty() || (!trash && folder==computer)) return;
        const auto* mime=trash ? nullptr : appClipboard()->mimeData();
        const auto effect=mime ? mime->data(dropEffect) : QByteArray{};
        const auto flags=effect.size()>=4 ? qFromLittleEndian<quint32>(effect.constData()) : 0u;
        // Never delete a source when the clipboard also allows copying or linking.
        const bool move=(flags & (DROPEFFECT_COPY|DROPEFFECT_MOVE|DROPEFFECT_LINK))==DROPEFFECT_MOVE
                        && clipboard()==files;
        if ((trash||move) && pendingImports) {emit logLine(trKey("File operation in progress"));return;}
        const auto sequence=GetClipboardSequenceNumber();
        files.removeDuplicates();
        if(trash||move) {
            const auto blocked=firstProtectedFile(files,pool);
            if(!blocked.isEmpty()) {emit logLine(trKey("In use / unsupported")+"  "+blocked);return;}
        }
        for (const auto& path:files) {
            const QFileInfo info(path);
            if (!info.isFile() || !supported(info)) {
                emit logLine(trKey("In use / unsupported")+"  "+path);
                return;
            }
        }
        const auto action=move ? quick::FileAction::Move : quick::FileAction::Copy;
        transferring_=true;
        emit transferChanged();
        fileOperations.start([=,this] {
            quick::TransferResult result;
            QList<QPair<QString,QString>> recycleErrors;
            if(trash){
                for(const auto& path:files){
                    const auto error=recycleChecked(path,revisions.value(path).toString());
                    if(error.isEmpty())result.changed << QFileInfo(path).absolutePath();
                    else recycleErrors.append({path,error});
                }
                result.changed.removeDuplicates();
            }else result=quick::transferFiles(files,folder,action);
            QMetaObject::invokeMethod(this,[=,this]{
                transferring_=false;
                emit transferChanged();
                if (move && quick::updateCutClipboard(sequence,GetClipboardSequenceNumber(),files.size(),result.failed.size())) {
                    if (result.failed.empty()) appClipboard()->clear();
                    else copy(result.failed,true);
                }
                for (const auto& [path,error]:recycleErrors) emit logLine(trKey(error)+"  "+path);
                for (const auto& path:result.failed) emit logLine(trKey("File operation failed")+"  "+path);
                for (const auto& dir:result.changed) emit refreshFolder(dir);
            });
        });
    }
    bool busy() const { return running>=0; }
    bool interpreting() const { return interpreting_; }
    Q_INVOKABLE bool interpret(QVariantList changes, bool fp32) {
        if(busy() || inputPending() || changes.isEmpty()) return false;
        stop=false;
        interpreting_=true;
        emit interpretingChanged();
        infoPool.start([this,changes,fp32]{
            QVariantList valid;
            QStringList invalid;
            for(const auto& change:changes) {
                if(stop)return;
                const auto row=change.toMap();
                const auto f=row["path"].toString();
                const auto preset=row["preset"].toInt();
                const auto stamp=row["version"].toString();
                if(stamp.isEmpty() || sourceVersion(f)!=stamp){invalid<<f;continue;}
                try {
                    if(preset) {
                        hdrbridge::DecodeOptions decode;
                        decode.color=quick::inputColor(preset);
                        if(fp32) decode.working=hdrbridge::WorkingFormat::linear_fp32;
                        const auto i=hdrbridge::inspect(f.toStdWString(),decode);
                        if(i.gain_map_present || i.color_model=="CMYK"){invalid<<f;continue;}
                    }
                    valid<<change;
                } catch(const std::exception&){invalid<<f;}
            }
            QMetaObject::invokeMethod(this,[=,this]{
                QVariantList applied;
                for(const auto& change:valid) {
                    auto row=change.toMap();
                    const auto path=row["path"].toString();
                    const auto fresh=file(path);
                    if(fresh["version"]!=row["version"]){emit logLine(trKey("SKIPPED  ")+path);continue;}
                    row.insert("file",fresh);
                    applied<<row;
                }
                for(const auto& path:invalid) emit logLine(trKey("SKIPPED  ")+path);
                emit interpreted(applied);
                interpreting_=false;
                emit interpretingChanged();
            });
        });
        return true;
    }
    QVariantList jobs() const {
        QVariantList rows;
        for (auto& job:queue) rows << QVariantMap{{"path",job.source},{"name",job.name},{"label",job.label},
            {"state",job.state},{"progress",job.progress},{"output",job.output},{"proposed",job.proposed},{"error",job.error}};
        return rows;
    }
    Q_INVOKABLE QVariantMap recipe(int i) const {
        if(i<0 || i>=queue.size()) return {};
        const auto& j=queue[i];
        const QFileInfo source(j.source);
        const bool changed=j.preset && sourceVersion(j.source)!=j.sourceVersion;
        return {{"cfg",j.config},{"draft",j.draft},{"file",entry(source)},{"preset",changed ? 0 : j.preset}};
    }
    Q_INVOKABLE void enqueueBatch(const QVariantList& inputs, const QVariantMap& cfg) {
        if(busy()||inputPending()||inputs.isEmpty()) return;
        try {
            hdrbridge::desktop::validate_output_suffix(cfg["suffix"].toString().toStdWString());
        } catch(const std::exception& e) {
            emit logLine(trKey("FAILED  ")+trKey(QString::fromUtf8(e.what())));
            return;
        }
        const auto before=queue.size();
        for (const auto& input:inputs) {
            const auto row=input.toMap();
            enqueue(row["path"].toString(),row["preset"].toInt(),cfg,row["draft"].toMap(),-1,inputs.size()>1,row["error"].toString());
        }
        if (before!=queue.size()) emit jobsChanged();
    }
    Q_INVOKABLE QString saveExtension(QString path,QVariantMap cfg,QString original) const {
        const auto mode=cfg["mode"].toString();
        const auto extract=cfg["extract"].toString();
        if(mode=="gainmap-extract"&&extract=="original"&&!original.isEmpty())return original;
        return QString::fromStdWString(hdrbridge::desktop::extension_for_mode(
            mode.toStdWString(),extract.toStdWString(),path.toStdWString(),cfg["gm"].toBool()));
    }
    Q_INVOKABLE QString savePhoto(QString path,QString revision,int preset,QVariantMap cfg,QVariantMap d,
                                  QString destination,QString original) {
        if(busy()||inputPending()||!queue.empty())return trKey("File operation in progress");
        if(revision.isEmpty()||sourceVersion(path)!=revision)return trKey("Source changed. Reopen the photo.");
        if(!firstProtectedFile({destination},{path}).isEmpty())
            return trKey("output path must not overwrite the source file");
        const auto ext=saveExtension(path,cfg,original);
        const QFileInfo target(destination);
        // The Windows dialog can append the selected filter's suffix to a mismatched one.
        if(!target.isAbsolute()||supported(QFileInfo(target.completeBaseName()))||
           !target.fileName().endsWith(ext,Qt::CaseInsensitive)||
           target.fileName().size()<=ext.size()||target.fileName().contains(':'))
            return trKey("Use this extension: ")+ext;
        auto job=makeJob(path,preset,cfg,d);
        job.savePath=destination;
        job.sourceVersion=revision;
        job.options.overwrite=target.exists();
        queue.append(std::move(job));
        start(0,true);
        return {};
    }
private:
    Job makeJob(QString path,int preset,QVariantMap cfg,QVariantMap d) {
        Job job;
        job.source=path;
        if(preset) job.sourceVersion=sourceVersion(path);
        job.preset=preset;
        job.config=cfg;
        job.draft=d;
        job.state="pending";
        auto &o=job.options;
        o=quick::frameOptions(d);
        auto& n=job.naming;
        o.decode.color=quick::inputColor(preset);
        n.source=path.toStdWString();
        n.suffix=cfg["suffix"].toString().toStdWString();
        n.base_name=cfg["base"].toString().toStdWString();
        n.selected_folder=cfg["folder"].toString().toStdWString();
        n.use_source_folder=n.selected_folder.empty();
        o.overwrite=cfg["overwrite"].toBool();
        if(o.overwrite)n.collision=hdrbridge::desktop::CollisionPolicy::overwrite;
        n.mode=cfg["mode"].toString().toStdWString();
        o.mode=cfg["mode"].toString().toStdString();
        o.output_gamut=cfg["gamut"].toString().toStdString();
        n.gainmap=cfg["gm"].toBool();
        o.output_representation=n.gainmap?"gainmap":"direct";
        o.output_transfer=cfg["hlg"].toBool()?"hlg":"pq";
        o.gainmap_scale=cfg["scale"].toInt();
        o.multi_channel_gainmap=!cfg["mono"].toBool();
        o.lossless=cfg["lossless"].toBool();
        o.base_quality=o.gainmap_quality=cfg["quality"].toInt();
        o.image_quality=o.base_quality/100.f;
        o.exr_float=cfg["float32"].toBool();
        o.bit_depth=o.gainmap_bit_depth=cfg["depth"].toInt();
        o.chroma=cfg["chroma"].toString().toStdString();
        o.gainmap_export_format=cfg["extract"].toString().toStdString();
        n.gainmap_export_format=cfg["extract"].toString().toStdWString();
        o.png_compression_level=o.tiff_compression_level=o.exr_compression_level=cfg["compression"].toInt();
        o.tiff_compressed=o.exr_compressed=!cfg["uncompressed"].toBool();
        if (o.mode=="gainmap-extract")o.photo_frame=false;
        o.copy_exif=!o.photo_frame && cfg["exif"].toBool();
        o.copy_xmp=!o.photo_frame && cfg["xmp"].toBool();
        o.luma_multiplier=d.value("mult",1.).toDouble();
        o.luma_target_nits=d.value("target",0.).toDouble();
        o.luma_mode=o.luma_target_nits>0||d.value("absolute").toBool()?"nits":o.luma_multiplier==1.?"identity":"mult";
        o.luma_midtone_follow=d.value("follow",.5).toDouble();
        o.luma_color_boost=d.value("boost",0.).toDouble();
        if (o.mode=="gainmap-extract") {
            o.decode={};
            o.luma_mode="identity";
            o.copy_exif=o.copy_xmp=false;
        }
        const QFileInfo file(path);
        job.name=file.fileName();
        const auto format=file.suffix().toUpper();
        job.label=(format.isEmpty()?trKey("Image"):format)+" → "+cfg["label"].toString();
        if(n.gainmap) job.label+=trKey(" (Gain Map)");
        if(o.photo_frame) job.label+=" + "+trKey("Photo Frame");
        if(o.luma_mode=="nits") job.label+=" · "+QString::number(o.luma_target_nits,'f',0)+" nit";
        if(o.luma_mode=="mult") job.label+=" · "+QString::number(o.luma_multiplier,'f',2)+"×";
        return job;
    }
public:
    Q_INVOKABLE bool enqueue(QString path,int preset, QVariantMap cfg, QVariantMap d, int replace,bool keepFailure=false,QString inspectionError={}) {
        if (busy() || inputPending() || replace>=queue.size()) return false;
        auto job=makeJob(path,preset,cfg,d);
        auto& n=job.naming;
        std::filesystem::path proposed;
        try {
            job.proposed=QString::fromStdWString(hdrbridge::desktop::resolve_output_path(n,&proposed).wstring());
        } catch(const std::exception& e) {
            job.state="failed";
            job.error=trKey(QString::fromUtf8(e.what()));
            emit logLine(trKey("FAILED  ")+path+" — "+job.error);
            if(!keepFailure||replace>=0)return false;
            job.proposed=QString::fromStdWString(proposed.wstring());
        }
        if (!inspectionError.isEmpty() && job.state=="pending") {
            job.state="failed";
            job.error=inspectionError;
            emit logLine(trKey("FAILED  ")+path+" — "+job.error);
        }
        if (replace<0) queue << job;
        else { queue[replace]=job; emit jobsChanged(); }
        return true;
    }
    Q_INVOKABLE void remove(int i) {
        if (busy()) return;
        if (i<0) queue.clear();
        else if (i<queue.size()) queue.removeAt(i);
        if(queue.isEmpty())currentStage.clear();
        emit jobsChanged();
    }
    Q_INVOKABLE void removeCompleted() {
        if(busy()) return;
        queue.removeIf([](const Job& j){return j.state=="done";});
        if(queue.isEmpty())currentStage.clear();
        emit jobsChanged();
    }
    Q_INVOKABLE void reorder(int from,int to) {
        if (busy()||from<0||to<0||from>=queue.size()||to>=queue.size()||from==to) return;
        queue.move(from,to);
        emit jobsChanged();
    }
    Q_INVOKABLE void resetStatus(int index) {
        if(busy() || index<0 || index>=queue.size()) return;
        auto& j=queue[index];
        j.progress=0;
        j.state="pending";
        j.error.clear();
        j.output.clear();
        emit jobsChanged();
    }
    Q_INVOKABLE void start(int first,bool single) {
        if (busy() || inputPending() || first<0 || first>=queue.size()) return;
        stop=false;
        ordinal=count=okCount=skipped=failed=0;
        for (int i=0;i<queue.size();++i) {
            queue[i].run=single ? i==first : i>=first && queue[i].state=="pending";
            if(queue[i].run) ++count;
        }
        if(count) {
            batch={workingFp32,settings.value("curve",0).toInt()==1,settings.value("keep",false).toBool()};
            next();
        }
    }
    Q_INVOKABLE void cancel() {
        if(busy()&&!stop.exchange(true))emit logLine(trKey("Cancellation requested"));
    }
private:
    void next() {
        running=-1;
        if (!stop) for(int i=0;i<queue.size();++i) if(queue[i].run){running=i;break;}
        if(!busy()) {
            const auto summary=QString::number(okCount)+trKey(" succeeded / ")+QString::number(skipped)+
                trKey(" skipped / ")+QString::number(failed)+trKey(" failed");
            currentStage=stop?trKey("Cancelled"):trKey("Complete — ")+summary;
            emit logLine(stop?trKey("CANCELLED  ")+trKey("conversion cancelled"):trKey("BATCH SUMMARY  ")+summary);
            emit jobsChanged();
            return;
        }
        ++ordinal;
        auto& current=queue[running];
        current.run=false;
        current.state="running";
        current.progress=0;
        current.output.clear();
        current.error.clear();
        currentStage=QString("[%1/%2] ").arg(ordinal).arg(count)+current.label;
        emit jobsChanged();
        worker.start([this,index=running,job=current,processing=batch]() mutable {
            hdrbridge::ConversionResult result;
            QString error;
            bool skip=false;
            try {
                auto& o=job.options;
                if(!job.savePath.isEmpty()&&sourceVersion(job.source)!=job.sourceVersion)
                    throw std::runtime_error("Source changed. Reopen the photo.");
                if(o.mode=="gainmap-extract") {
                    auto info=hdrbridge::inspect(job.naming.source);
                    skip=!info.gain_map_present;
                    job.naming.gainmap_default_export_extension=QString::fromStdString(info.gain_map_default_export_extension).toStdWString();
                } else {
                    if(job.preset && sourceVersion(job.source)!=job.sourceVersion)o.decode={};
                    else o.decode.color=quick::inputColor(job.preset);
                    o.reinhard_base=processing.reinhard;
                    o.preserve_sdr_base=processing.keep;
                    if(processing.fp32)o.decode.working=hdrbridge::WorkingFormat::linear_fp32;
                }
                if (!skip) {
                    const auto dest=job.savePath.isEmpty()?hdrbridge::desktop::resolve_output_path(job.naming):
                        std::filesystem::path(job.savePath.toStdWString());
                    result=hdrbridge::convert(job.naming.source,dest,o,[this,index](int value,const std::string& stage) {
                        QMetaObject::invokeMethod(this,[this,index,value,stage] {
                            if(running!=index) return;
                            const int percent=std::clamp(value,0,100);
                            const auto text=QString("[%1/%2] ").arg(ordinal).arg(count)+trKey(QString::fromStdString(stage));
                            if(queue[index].progress==percent && currentStage==text)return;
                            queue[index].progress=percent;
                            currentStage=text;
                            emit jobsChanged();
                        });
                    },&stop);
                    if(!result.success)error="Export failed";
                }
            } catch(const std::exception& ex) { error=QString::fromUtf8(ex.what()); }
            QMetaObject::invokeMethod(this,[this,index,result=std::move(result),error,skip]{
                auto& j=queue[index];
                if(skip || !error.isEmpty()) {
                    j.state=skip?"skipped":stop?"cancelled":"failed";
                    j.progress=skip?100:0;
                    j.error=trKey(skip?"No gain map":error);
                    if(skip)++skipped;
                    else if(!stop)++failed;
                    if(!stop) emit logLine(trKey(skip?"SKIPPED  ":"FAILED  ")+j.name+"  — "+j.error);
                } else {
                    ++okCount;
                    j.output=QString::fromStdWString(result.output_path.wstring());
                    j.state="done";
                    j.progress=100;
                    for(const auto& line:quick::report(result,lang)) emit logLine(line);
                    emit refreshFolder(QFileInfo(j.output).absolutePath());
                }
                if(!j.savePath.isEmpty()){
                    const QString saved=j.output, failure=j.error;
                    queue.clear();
                    running=-1;
                    currentStage.clear();
                    emit jobsChanged();
                    emit photoSaved(saved,failure);
                } else next();
            });
        });
    }
signals:
    void promoted();
    void singleEditing(QString name);
    void photoSaved(QString path,QString error);
    void returnedToViewer();
    void siblings(QStringList names,int index,int slot);
    void transferChanged();
    void recycleFinished(QString path,QString error);
    void interpretingChanged();
    void workingFormatChanged();
    void languageChanged();
    void displayChanged();
    void jobsChanged();
    void interpreted(QVariantList changes);
    void frameReady(QVariantMap geometry,int ticket);
    void scopeReady(int ticket);
    void measured(double reference,double p9995,bool sdr,QVariantList tiles);
    void loaded(QString path,QVariantList rows);
    void added(QVariantList rows,bool openInEditor,bool keepSelection);
    void inspected(QString path,QVariantMap fields);
    void logLine(QString line);
    void refreshFolder(QString folder);
};
