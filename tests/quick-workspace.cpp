#include "workspace.h"
#include <QAbstractNativeEventFilter>
#include "fonts.h"
#include "window_placement.h"
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickView>
#include <QQuickItem>
#include <QQuickStyle>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QtTest/QTest>

static bool testSamples() {
    auto p=std::make_shared<hdrbridge::PreviewImage>();
    p->width=p->height=2;
    p->linear_fp32=true;
    p->rgba_fp32={1,0,0,1, 0,1,0,1, 0,0,1,1, 2,2,2,1};
    const auto bg=quick::backdrop(*p,{},2);
    const double charcoal=qFromUnaligned<qfloat16>(bg->rgba_fp16.data());
    if (std::abs(charcoal-.00699541)>.000005) return false;
    std::atomic_int version{1};
    for(double scale:{1.,1.5,2.}) {
        const QSize size=QSize(236,140)*scale;
        const auto plot=quick::Scopes::render({p,{},3,false,1,size,scale},{},version);
        const auto wave=quick::Scopes::render({p,{},3,true,1,size,scale},{},version);
        if(plot.size()!=size||wave.size()!=size||qAlpha(plot.pixel(8,10))!=215||
            qAlpha(wave.pixel(8,10))!=215||qAlpha(wave.pixel(0,0))<=215)return false;
    }
    QQmlEngine engine;
    Workspace workspace;
    workspace.attach(&engine);
    workspace.expect("test");
    workspace.acceptPreview("test",p);
    const double edge=std::nextafter(1.,0.);
    return workspace.sample(edge,edge,{}).value(0)=="R 256.0" &&
           workspace.sample(1.,edge,{}).value(0)=="R 0.000" &&
           workspace.sample(NAN,.5,{}).value(0)=="R 0.000";
}

static bool testWindowPlacement() {
    const QSize initial(1280,720);
    QRect restored;
    for (const auto state : {QWindow::Windowed, QWindow::Minimized, QWindow::FullScreen, QWindow::Maximized}) {
        QWindow window;
        quick::WindowPlacement placement(window);
        placement.show(initial);
        if (state==QWindow::Windowed) {
            if (window.visibility()!=QWindow::Maximized) return false;
            window.showNormal();
            const auto area=window.screen()->availableGeometry().marginsRemoved(window.frameMargins());
            const auto size=QSize(1112,674).boundedTo(area.size());
            restored=QRect(area.topLeft()+QPoint((area.width()-size.width())/4,
                                                  (area.height()-size.height())/4),size);
            window.setGeometry(restored);
        }
        if (!QTest::qWaitFor([&]{return window.visibility()==QWindow::Windowed && window.geometry()==restored;}))
            return false;
        QCoreApplication::processEvents();
        window.setVisibility(state);
        QCoreApplication::processEvents();
        window.close();
        placement.save();
    }
    QWindow window;
    quick::WindowPlacement placement(window);
    placement.show(initial);
    if (window.visibility()!=QWindow::Maximized) return false;
    window.showNormal();
    if (!QTest::qWaitFor([&]{return window.geometry()==restored;})) return false;
    if(QGuiApplication::platformName()=="windows"){
        quick::PreviewFullscreen fullscreen;
        fullscreen.set(window,true);
        const auto hwnd=reinterpret_cast<HWND>(window.winId());
        MONITORINFO monitor{sizeof(monitor)};
        if(!GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&monitor))return false;
        const auto r=monitor.rcMonitor;
        // Simulate a shell resize that left space for a taskbar.
        if(!SetWindowPos(hwnd,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top-48,SWP_NOZORDER|SWP_NOACTIVATE))return false;
        fullscreen.ensureCoverage(window);
        RECT client{};
        GetClientRect(hwnd,&client);
        MapWindowPoints(hwnd,nullptr,reinterpret_cast<POINT*>(&client),2);
        if(!EqualRect(&client,&r))return false;
        fullscreen.set(window,false);
        if(!QTest::qWaitFor([&]{return window.geometry()==restored;}))return false;
    }
    {
        QWindow viewer;
        quick::WindowPlacement viewerPlacement(viewer,true);
        viewerPlacement.show({640,420});
        if(viewer.visibility()!=QWindow::Windowed)return false;
        const auto viewerBounds=viewer.geometry();
        viewerPlacement.enterWorkspace(true);
        viewerPlacement.returnToViewer();
        if(viewer.geometry()!=viewerBounds)return false;
        viewerPlacement.enterWorkspace();
        const auto area=viewer.screen()->availableGeometry().marginsRemoved(viewer.frameMargins());
        if(viewer.minimumSize()!=QSize(1000,650).boundedTo(area.size()))return false;
        if(QSettings().value("window/normal").toRect().size()!=restored.size() ||
           QSettings().value("viewerWindow/normal").toRect().size()!=QSize(640,420).boundedTo(area.size()))return false;
        QSettings().remove("viewerWindow");
    }
    QSettings().remove("window");
    return true;
}

int main(int argc,char **argv) try {
    qputenv("QT_FORCE_STDERR_LOGGING","1");
    QGuiApplication app(argc,argv);
    quick::installFonts(app);
    app.setApplicationVersion("test");
    QTemporaryDir dir;
    if(!dir.isValid())return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
    QDir(dir.path()).mkdir("images");
    app.setOrganizationName("HDRBridgeTest");
    app.setApplicationName("Workspace");
    QQuickStyle::setStyle("Basic");
    if (!testSamples()) { qCritical()<<"Scope / sample fallback failed"; return 17; }
    if (!testWindowPlacement()) { qCritical()<<"Window placement failed"; return 13; }
    for (auto name:{"test one.png","test two.png"})
        if(!QFile::copy(TEST_IMAGE,dir.filePath(QString("images/")+name)))return 3;
    QSettings().setValue("folder",dir.filePath("images"));
    Workspace w;
    if(Workspace::languageFor(QLocale("zh_TW"))!=0||Workspace::languageFor(QLocale("zh_Hans_SG"))!=5||
        Workspace::languageFor(QLocale("ru_KZ"))!=3||Workspace::languageFor(QLocale("ja_JP"))!=4)return 16;
    w.setLanguage(0);
    QQuickView v;
    auto provider=new quick::Images;
    provider->previewReady=[&](QString k,quick::Pixels p) {
        QMetaObject::invokeMethod(&w,[&,k,p]{w.acceptPreview(k,p);});
    };
    w.attach(v.engine(),&v);
    v.engine()->addImageProvider("hdr",provider);
    v.rootContext()->setContextProperty("bridge",&w);
    v.setResizeMode(QQuickView::SizeRootObjectToView);
    v.setSource(QUrl("qrc:/ui/Main.qml"));
    if(!v.rootObject()||v.initialSize()!=QSize(1280,720))return 4;
    v.resize(1440,900);
    v.show();
    if(!QTest::qWaitForWindowExposed(&v))return 5;
    const bool gpu=qEnvironmentVariableIsSet("HDRBRIDGE_TEST_GPU");
    const bool hdr=gpu&&v.swapChain()&&v.swapChain()->format()==QRhiSwapChain::HDRExtendedSrgbLinear;
    if(hdr)w.setHdr(true,v.swapChain()->hdrInfo().sdrWhiteLevel);
    auto js=[&](const QString& code) {
        QQmlExpression e(qmlContext(v.rootObject()),v.rootObject(),code);
        auto result=e.evaluate();
        if(e.hasError())throw std::runtime_error(e.error().toString().toStdString());
        return result;
    };
    auto waitFor=[&](auto ready) {
        return QTest::qWaitFor([&] {
            if (ready()) return true;
            if (gpu) {
                // An occluded window may not receive a vsync update.
                QEvent request(QEvent::UpdateRequest);
                QCoreApplication::sendEvent(&v,&request);
            }
            return false;
        },5000);
    };
    auto check=[&](const QString& code) {
        if(!waitFor([&]{return js(code).toBool();}))
            throw std::runtime_error("Check failed: "+code.toStdString());
    };
    auto switchScope=[&](int mode) {
        const int previous=js("viewer.scopeId").toInt();
        js(QString("viewer.scopeMode=%1").arg(mode));
        check(QString("viewer.scopeId>%1").arg(previous));
    };
    auto point=[&](const QString& item,int x,int y) {
        return js(QString("%1.mapToItem(null,%2,%3)").arg(item).arg(x).arg(y)).toPointF().toPoint();
    };
    auto click=[&](const QString& item,int x,int y,Qt::MouseButton b=Qt::LeftButton){
        QTest::mouseClick(&v,b,Qt::NoModifier,point(item,x,y));
        QCoreApplication::processEvents();
    };
    auto press=[&](Qt::Key k,Qt::KeyboardModifiers mods=Qt::NoModifier){QTest::keyClick(&v,k,mods);};
    auto wheel=[&](QPoint pos,int delta,Qt::KeyboardModifiers mods=Qt::NoModifier){
        QWheelEvent event(pos,v.mapToGlobal(pos),{},QPoint(0,delta),Qt::NoButton,mods,Qt::NoScrollPhase,false);
        QCoreApplication::sendEvent(&v,&event);
    };
    auto close=[&]{press(Qt::Key_Escape);check("!context.visible");};
    auto renderFrame=[&]{
        std::atomic_bool swapped=false;
        QObject::connect(&v,&QQuickWindow::frameSwapped,&v,[&]{swapped=true;},
            Qt::ConnectionType(Qt::DirectConnection|Qt::SingleShotConnection));
        v.update();
        if(!waitFor([&]{return swapped.load();}))qFatal("Timed out waiting for a rendered frame");
    };
    auto capture=[&]() {
        if(!hdr)return v.grabWindow();
        // QQuickWindow::grabWindow assumes 8-bit pixels, even on a scRGB swap chain.
        renderFrame();
        QRhiReadbackResult result;
        std::atomic_bool done=false;
        result.completed=[&]{done=true;};
        QObject::connect(&v,&QQuickWindow::afterRendering,&v,[&]{
            auto batch=v.rhi()->nextResourceUpdateBatch();
            batch->readBackTexture(QRhiReadbackDescription(),&result);
            v.swapChain()->currentFrameCommandBuffer()->resourceUpdate(batch);
        },Qt::ConnectionType(Qt::DirectConnection|Qt::SingleShotConnection));
        v.update();
        if(!waitFor([&]{return done.load();}))qFatal("scRGB readback timed out");
        const auto sz=result.pixelSize;
        if(result.format!=QRhiTexture::RGBA16F || result.data.size()!=sz.width()*sz.height()*8)
            qFatal("Invalid scRGB readback %d %lld %d x %d", int(result.format),qint64(result.data.size()),sz.width(),sz.height());
        return QImage(reinterpret_cast<const uchar*>(result.data.constData()),sz.width(),sz.height(),QImage::Format_RGBA16FPx4).copy();
    };
    auto whiteCard=[&](QString item){
        if(!hdr)return;
        const auto frame=capture();
        const QPoint start=(js(item+".mapToItem(app,0,0)").toPointF()*v.devicePixelRatio()).toPoint();
        const int width=qRound(js(item+".width").toDouble()*v.devicePixelRatio());
        int white=0;
        for(int y=0;y<width/5;++y)for(int x=0;x<width;++x) {
            const auto c=frame.pixelColor(start+QPoint(x,y));
            const float lo=std::min({c.redF(),c.greenF(),c.blueF()})*80;
            const float hi=std::max({c.redF(),c.greenF(),c.blueF()})*80;
            // Photo highlights can exceed the white frame's 203 nits.
            if(lo>=201 && hi<=205)++white;
        }
        if(white<10)throw std::runtime_error("Wrong frame card white point");
    };
    auto drag=[&](QString item,int x1,int y1,QString dest,int x2,int y2,Qt::KeyboardModifiers mods=Qt::NoModifier){
        const auto start=point(item,x1,y1), end=point(dest,x2,y2);
        QTest::mousePress(&v,Qt::LeftButton,mods,start);
        QTest::mouseMove(&v,end);
        check(item==dest ? item+".boxing&&!app.dragging" : "app.dragging");
        QTest::mouseRelease(&v,Qt::LeftButton,mods,end);
        check("!app.dragging&&!disk.boxing&&!media.boxing");
    };
    auto handle=[&](const QString& bar) {
        return js(QString("%1.mapToItem(app,%1.width/2,%1.height/2)").arg(bar)).toPointF().toPoint();
    };
    auto resizePane=[&](const QString& bar,int dx,int dy) {
        check(bar+".visible");
        const QPoint start=handle(bar), end=start+QPoint(dx,dy);
        QTest::mousePress(&v,Qt::LeftButton,Qt::NoModifier,start);
        QTest::mouseMove(&v,end);
        QTest::mouseRelease(&v,Qt::LeftButton,Qt::NoModifier,end);
        if(!waitFor([&]{return (end-handle(bar)).manhattanLength()<=2;}))
            throw std::runtime_error("Divider did not follow pointer: "+bar.toStdString());
        check(QString("bridge.get('layout/'+%1.name,0)==%1.size").arg(bar));
    };

    check("files.length===2&&disk.width>420");
    check("updatePrompt.questionText(false,false,'2.0').includes('Unsaved edits will be lost.')");
    check("updatePrompt.questionText(true,false,'2.0').includes('Unsaved edits will be lost.')");
    check("!updatePrompt.questionText(false,true,'2.0').includes('windows will close')");
    for(const auto &dialog:QStringList{"busyClose","editClose","updatePrompt"}){
        js(dialog+".open()");
        check(dialog+".initialButton.activeFocus");
        press(Qt::Key_Return);
        check("!"+dialog+".visible");
    }
    check("directories.rows>0");
    auto dismissNativeDialog=[&] {
        if(!waitFor([]{
            HWND h=nullptr;
            while((h=FindWindowExW(nullptr,h,L"#32770",nullptr))) {
                DWORD pid=0;
                GetWindowThreadProcessId(h,&pid);
                if(pid==GetCurrentProcessId()&&IsWindowVisible(h))
                    return PostMessageW(h,WM_CLOSE,0,0)!=0;
            }
            return false;
        }))throw std::runtime_error("No native dialog in this process");
    };
    if(qEnvironmentVariableIsSet("HDRBRIDGE_TEST_DIALOGS")){
        for(const QString id:{"picker","destination"}){
            js(id+".open()");
            dismissNativeDialog();
            check("!"+id+".visible");
        }
    }
    const auto roots=js("directories.rows").toInt();
    // QFileSystemModel can finish sorting the drives after the click.
    const QPersistentModelIndex drive=w.folderTree()->index(0,0);
    click("directories",21,12);
    check(QString("directories.rows>%1").arg(roots));
    check(QString("directories.isExpanded(%1)").arg(drive.row()));
    js(QString("directories.collapse(%1)").arg(drive.row()));
    check(QString("directories.rows===%1").arg(roots));
    click("computerRow",60,12);
    check("app.atComputer&&files.length>0&&files.every(f=>f.drive)");
    QTest::mouseDClick(&v,Qt::LeftButton,Qt::NoModifier,point("disk",34,36));
    check("!app.atComputer&&bridge.parentOf(folder)==='computer:'");
    js("app.go(-2)");
    check("files.length===2&&files[0].name.startsWith('test')");
    check("app.brightness(500000)==='500000'&&app.brightness(1000000).includes('E')");
    check("bridge.translate('HDR gain map',5)==='HDR Gain Map'&&bridge.translate('Camera',5)==='型号'");
    check("bridge.translate('Tasks',3)==='Задачи'&&bridge.translate('Activity',2)==='Activité'");
    click("disk",34,40,Qt::RightButton);
    check("context.visible&&images.length===1&&context.height>180");
    click("choices",65,14);
    check("pool.length===1&&details.width>0");
    check("picker.nameFilters.length===14&&picker.nameFilters[8].includes('*.hdp')");
    js("reportColumn.selectAll()");
    check("reportColumn.selectedText.includes(current.name)&&reportColumn.selectedText.includes('CICP')&&!reportColumn.selectedText.includes('primaries ')");
    js("reportColumn.deselect()");
    QFile unsupported(dir.filePath("unsupported.txt"));
    if(!unsupported.open(QIODevice::WriteOnly))return 1;
    unsupported.close();
    w.add({unsupported.fileName(),dir.filePath("missing.jpg")});
    check("activity.text.includes('unsupported.txt')&&activity.text.includes('missing.jpg')");
    click("disk",34,40);
    check("app.collapsed&&activityPanel.height===32");
    press(Qt::Key_Delete,Qt::ControlModifier);
    press(Qt::Key_Return,Qt::AltModifier);
    check("!confirm.visible&&!edit&&!poolActive");
    press(Qt::Key_F10,Qt::ShiftModifier);
    check("context.visible");
    press(Qt::Key_Up);
    check("choices.currentIndex===context.entries.length-1");
    QTest::mouseMove(&v,point("choices",40,60));
    check("choices.currentIndex===2&&context.entries[2].label===app.tr('Preview')");
    press(Qt::Key_Return,Qt::AltModifier);
    check("context.visible&&!peek");
    press(Qt::Key_Return);
    check("!context.visible&&peek");
    press(Qt::Key_Escape);
    check("!peek&&disk.activeFocus");
    w.add({dir.filePath("images/test two.png")});
    press(Qt::Key_Delete);
    check("pool.length===2&&confirm.visible&&cancelFiles.activeFocus&&!poolActive&&chosen.length===1");
    press(Qt::Key_Delete);
    check("pool.length===2&&confirm.visible&&!confirm.clearing&&confirm.paths.length===1");
    press(Qt::Key_Right);
    check("acceptFiles.activeFocus");
    press(Qt::Key_Left);
    check("cancelFiles.activeFocus");
    press(Qt::Key_Enter,Qt::KeypadModifier);
    check("!confirm.visible&&disk.activeFocus&&chosen.length===1&&bridge.exists(current.path)");
    js("select([pool[1]],true);removeSelected();disk.choose(0,0);disk.forceActiveFocus()");
    check("pool.length===1&&current.name==='test one.png'");
    press(Qt::Key_A,Qt::ControlModifier);
    check("images.length===2");
    click("disk",420,200);
    check("images.length===0");
    drag("disk",410,173,"disk",38,28);
    check("images.length===2&&!poolActive");
    drag("disk",2,35,"disk",71,78,Qt::ControlModifier);
    check("images.length===1&&current.name==='test two.png'");
    drag("disk",2,38,"disk",70,93,Qt::ShiftModifier);
    check("images.length===2");
    click("disk",420,200,Qt::RightButton);
    check("context.visible");
    close();
    click("media",26,40,Qt::RightButton);
    check("context.visible&&poolActive&&context.entries[0].label===app.tr('Interpret Image…')");
    const auto clearEntry="context.run(context.entries.find(e=>e.label===app.tr('Clear')))";
    js(clearEntry);
    check("confirm.visible&&confirm.clearing&&pool.length===1");
    click("cancelFiles",40,14);
    check("!confirm.visible&&pool.length===1");
    js("media.forceActiveFocus()");
    press(Qt::Key_Delete,Qt::AltModifier);
    press(Qt::Key_Backspace,Qt::ControlModifier);
    check("pool.length===1&&chosen.length===1");
    js("baseName.text='orig';baseName.forceActiveFocus();baseName.selectAll()");
    press(Qt::Key_A);
    press(Qt::Key_Escape);
    check("!baseName.activeFocus&&baseName.text==='orig'");
    js("baseName.text='';suffix.forceActiveFocus();suffix.selectAll()");
    press(Qt::Key_B);
    press(Qt::Key_Return);
    check("!suffix.activeFocus&&suffix.text.toLowerCase()==='b'");
    js("suffix.text='_ultrahdr'");
    click("format",28,13);
    check("format.popup.visible&&app.openChoice===format");
    click("format.popup.contentItem",35,36);
    check("output.idx===1&&output.config().mode==='png-pq16'");
    click("format",28,13);
    click("format.popup.contentItem",35,14);
    check("output.idx===0");
    js("suffix.text='_export';useSuffix.checked=false;output.switchFormat(5)");
    check("suffix.text==='_export'&&!useSuffix.checked&&output.config().suffix===''");
    js("suffix.text=output.autoSuffix;useSuffix.checked=true;transfer.currentIndex=2;transfer.activated(2)");
    check("output.config().chroma==='420'&&output.config().gamut==='p3'&&suffix.text==='_gainmap'");
    check("gamut.x<transfer.x&&depth.currentText==='10-bit'&&depth.textAt(0)==='8-bit'");
    js("depth.currentIndex=0;depth.activated(0);transfer.currentIndex=0;transfer.activated(0)");
    check("output.config().depth===10&&output.config().chroma==='444'&&output.config().gamut==='rec2020'");
    js("transfer.currentIndex=2;transfer.activated(2)");
    check("output.config().depth===8&&output.config().chroma==='420'");
    js("output.switchFormat(8);extract.currentIndex=3;quality.value=78");
    check("quality.visible&&quality.enabled&&output.config().quality===78");
    js("extract.currentIndex=0");
    check("!quality.visible&&!exportFrame.enabled&&!exif.enabled&&!xmp.enabled");
    js("output.load({idx:3})");
    check("lossless.checked&&lossless.enabled&&!quality.enabled&&qualityTitle.visible");
    js("output.load({idx:2,uncompressed:true})");
    check("lossless.checked&&!lossless.enabled&&compressionChoice.visible&&!level.enabled&&output.config().uncompressed");
    js("output.load({idx:7,float32:true})");
    check("level.enabled&&precision.visible&&compressionChoice.visible&&output.config().float32");
    js("output.load({idx:0,scale:2,mono:true})");
    check("output.config().scale===2&&output.config().mono&&!lossless.checked&&!lossless.enabled");
    js("app.formats={};output.load({idx:0})");
    click("xmp",8,12);
    check("!xmp.checked&&exif.checked");
    js("toggleFrame()");
    check("!xmp.checked&&!exif.checked&&!exif.enabled&&output.config().exif&&!output.config().xmp");
    js("toggleFrame()");
    check("!xmp.checked&&exif.checked&&exif.enabled");
    click("xmp",8,12);
    js("output.load({idx:5,gm:true,depth:8,chroma:'420',quality:73});app.outFolder='saved';overwrite.currentIndex=1;baseName.text='keep'");
    js("settings.open();bridge.language=1;settings.scopeChoice=2;curve.currentIndex=1;keep.checked=true;settingsFrame.choose(3);settings.save()");
    js("setDraft({caption:'Camera',params:'Lens',mult:2})");
    check("!draft.frame&&draft.caption==='Camera'&&draft.params==='Lens'");
    click("resetOutputButton",40,14);
    check("resetOutputs.opened&&cancelOutputs.activeFocus");
    press(Qt::Key_Right);
    check("confirmOutputs.activeFocus");
    press(Qt::Key_Return);
    check("!draft.frame&&!draft.caption&&!draft.params&&draft.mult===2");
    js("resetAdjustments()");
    check("!resetOutputs.visible&&output.idx===0&&suffix.text==='_ultrahdr'&&quality.value===95&&useSuffix.checked");
    check("outFolder==='saved'&&overwrite.currentIndex===1&&baseName.text==='keep'&&bridge.language===1&&app.resolutionMode===2&&keep.checked&&curve.currentIndex===1&&defaultDraft.style===3");
    js("output.load({idx:5,gm:true,depth:8,chroma:'420',quality:73});saveFormats();settings.open()");
    click("resetSettingsButton",32,14);
    check("resetPrefs.opened&&cancelReset.activeFocus");
    click("confirmPreferences",35,14);
    check("!resetPrefs.visible&&settings.scopeChoice===0&&!keep.checked&&curve.currentIndex===0&&settings.frameDraft.style===1&&resolutionMode===2&&defaultDraft.style===3");
    check("output.idx===5&&format.currentIndex===3&&output.config().depth===8&&quality.value===73&&overwrite.currentIndex===1");
    js("settings.close()");
    check("bridge.language===1&&keep.checked&&curve.currentIndex===1&&defaultDraft.style===3");
    js("settings.open();settings.resetPreferences();settings.save();restoreFormats()");
    check("output.idx===5&&output.gm&&quality.value===73&&overwrite.currentIndex===1&&bridge.get('curve',-1)===0&&!bridge.get('keep',true)");
    check("bridge.language===bridge.systemLanguage()");
    js("bridge.put('language',0);app.refreshInterface();overwrite.currentIndex=0;baseName.text='';outFolder='';resetExportOptions()");
    check("Math.abs(queueButton.width-exportButton.width)<=1");
    auto buttonWidth=js("queueButton.width").toInt();
    js("enqueue(false)");
    check("jobs.length===1");
    click("activityTitle",12,14);
    check("!app.collapsed&&activityPanel.height===115");
    resizePane("navigationDivider",58,0);
    resizePane("poolDivider",0,-42);
    resizePane("tasksDivider",-52,0);
    resizePane("exportDivider",-48,0);
    resizePane("activityDivider",0,-72);
    check("activityPanel.height===187&&outputPanel.width===336&&tasksPanel.width===268");
    click("activityTitle",26,14);
    check("app.collapsed&&activityPanel.height===32");
    click("activityTitle",12,14);
    check("!app.collapsed&&activityPanel.height===187");
    QTest::mouseDClick(&v,Qt::LeftButton,Qt::NoModifier,handle("tasksDivider"));
    check("tasksDivider.preference===0&&tasksPanel.width===216");
    js("app.resetPanels()");
    check("app.collapsed&&activityPanel.height===32&&outputPanel.width===288");
    click("activityTitle",12,14);
    check("activityPanel.height===115");
    click("tasks",34,36,Qt::RightButton);
    check("context.visible");
    click("choices",60,36);
    check("editing===0&&edit");
    check("app.measuredPeak>0");
    if(qAbs(js("queueButton.width").toInt()-buttonWidth)>1)return 9;
    check("Math.abs(queueButton.width-exportButton.width)<=1");
    js("setDraft({frame:1,bg:1})");
    check("!!viewer.geometry?.ratio");
    click("frameArrow",14,14);
    const auto frameAligned="frame.opened&&Math.abs(frame.contentItem.mapToItem(app,frame.contentItem.width+frame.padding,-frame.padding).x-frameArrow.mapToItem(app,frameArrow.width,0).x)<2&&Math.abs(frame.contentItem.mapToItem(app,0,-frame.padding).y-frameArrow.mapToItem(app,0,frameArrow.height+4).y)<2";
    check(frameAligned);
    const auto beforeMaximize=v.geometry();
    v.showMaximized();
    check("app.Window.window.visibility===Window.Maximized");
    check(frameAligned);
    v.showNormal();
    if(!waitFor([&]{return v.geometry()==beforeMaximize;}))return 18;
    check(frameAligned);
    whiteCard("previewStyles");
    js("previewStyles.choose(3)");
    check("draft.frame===3&&defaultDraft.style===1&&JSON.parse(bridge.get('frame','{}')).style===1");
    click("captionToggle",14,14);
    check("frame.editingText&&cameraCheck.visible&&parametersCheck.visible");
    js("app.setDraft({caption:'Camera',params:'Parameters'})");
    click("resetCamera",12,12);
    check("draft.caption===''&&draft.params==='Parameters'");
    click("resetParameters",12,12);
    check("draft.params===''");
    click("cameraCheck",7,12);
    check("!cameraText.enabled&&parametersText.enabled");
    click("cameraCheck",7,12);
    check("cameraText.enabled");
    press(Qt::Key_Escape);
    check("!frame.visible");
    click("adjustToggle",10,10);
    check("!adjustments.visible");
    click("adjustToggle",10,10);
    check("adjustments.visible");
    resizePane("editDivider",52,0);
    resizePane("adjustDivider",0,-70);
    check("adjustments.height===250&&editPoolSlot.width===268");
    check("Math.abs(viewer.x-viewerSpace.mapToItem(app,0,0).x)<=1");
    v.resize(1000,650);
    check("app.width===1000&&viewer.width>=280&&tasksPanel.x+tasksPanel.width<=app.width");
    check("viewer.width===280&&tools.width===viewer.width&&outputPanel.width===256&&tasksPanel.width===192");
    check("heading.stacked&&!previewTitle.truncated&&!summary.truncated");
    v.resize(2560,900);
    check("outputPanel.width===334&&tasksPanel.width===304");
    v.resize(1440,900);
    check("app.width===1440&&editPoolSlot.width===268");
    js("tasksDivider.preference=900;exportDivider.preference=900;activityDivider.preference=600");
    check("body.width===app.width&&viewer.width>=280&&body.height>=360&&viewport.height>=130");
    js("app.resetPanels()");
    check("adjustments.height===180&&editPoolSlot.width===216");
    js("setDraft({frame:0,mult:1.25})");
    check("!viewer.geometry?.ratio");
    check("photo.ready&&app.details.width>0");
    check("magnification.displayText.includes('%')&&app.sourceSdr");
    auto readout=v.rootObject()->findChild<QQuickItem*>("adjustValue0");
    if(!readout)return 14;
    auto enterValue=[&](std::initializer_list<Qt::Key> keys){
        readout->forceActiveFocus();
        for(auto k:keys)press(k);
    };
    const std::initializer_list<Qt::Key> unchanged[]={
        {Qt::Key_Return}, {Qt::Key_7,Qt::Key_Escape}, {Qt::Key_X,Qt::Key_Return}
    };
    for(auto keys:unchanged) {
        enterValue(keys);
        check("!draft.absolute&&draft.mult===1.25");
    }
    enterValue({Qt::Key_5,Qt::Key_0,Qt::Key_0,Qt::Key_Return});
    check("draft.absolute&&draft.target===500");
    js("setDraft({absolute:false,target:0,mult:1.25})");
    check("Math.abs(bridge.curve(Qt.vector4d(203,203,.5,0),false)[64]-.5)<1e-5&&Math.abs(bridge.pq(203)-.5807)<.001");
    check("bridge.curve(Qt.vector4d(203,4000,.5,0),false)[128]>1.2");
    check("bridge.sample(-1,-1,app.mapping)[3]==='Y 0.000 nit'");
    js("viewer.probe=true");
    if(hdr) {
        const auto pixel=capture().pixelColor((QPointF(point("probeBar",6,6))*v.devicePixelRatio()).toPoint());
        if(std::abs(pixel.redF()*80/w.sdrWhite()-.00699541)>.0001)return 20;
    }
    click("hit",1,1,Qt::RightButton);
    check("!viewer.pin");
    click("hit",js("hit.width/2").toInt(),js("hit.height/2").toInt(),Qt::RightButton);
    check("viewer.pin&&viewer.reading[3].includes('nit')");
    js("format.forceActiveFocus()");
    press(Qt::Key_Space);
    check("format.popup.visible&&app.openChoice===format");
    press(Qt::Key_Escape);
    check("!app.openChoice&&format.activeFocus&&!app.textFocus&&!!viewer.pin");
    press(Qt::Key_Escape);
    check("!viewer.pin");
    js("viewer.probe=false");
    click("zoomEdit",11,10);
    check("zoomEdit.activeFocus");
    press(Qt::Key_A,Qt::ControlModifier);
    for (const auto key : {Qt::Key_3,Qt::Key_7,Qt::Key_Comma,Qt::Key_5,Qt::Key_Return})
        press(key);
    check("viewer.nativeScale===.375&&zoomEdit.text==='37.5%'");
    js("viewer.typedZoom('1601%')");
    check("viewer.nativeScale===.375");
    js("viewer.typedZoom('fit')");
    check("!viewer.nativeScale");
    wheel(handle("hit"),120);
    check("magnifier.destination<0&&Math.abs(viewer.zoom-1.2)<.0001");
    js("viewer.reset()");
    QTest::mouseDClick(&v,Qt::LeftButton,Qt::NoModifier,handle("hit"));
    check("viewer.nativeScale===1");
    QTest::mouseDClick(&v,Qt::LeftButton,Qt::NoModifier,handle("hit"));
    check("!viewer.nativeScale");
    js("magnification.activated(3)");
    const auto oneToOne=QString("Math.abs(photo.rendered.width*viewer.zoom*%1-app.details.width)<1").arg(v.devicePixelRatio());
    check(oneToOne);
    v.resize(1240,820);
    check("app.width===1240&&"+oneToOne);
    js("magnification.activated(0)");
    v.resize(1440,900);
    check("app.width===1440&&viewer.zoom===1");
    if(gpu){
        const auto margin=(QPointF(point("scopePanel",8,10))*v.devicePixelRatio()).toPoint();
        const auto under=hdr?capture().pixelColor(margin).redF():0.f;
        js("viewer.scopeMode=1");
        check("viewer.scopeId>0");
        if(hdr) {
            const double expected=under*40/255+std::pow(18./255,2.2)*203/80*215/255;
            if(std::abs(capture().pixelColor(margin).redF()-expected)>.002)return 20;
        }
        switchScope(2);
        click("scopeButton",12,12);
        check("viewer.scopeMode===0");
        click("scopeButton",12,12);
        check("viewer.scopeMode===2&&viewer.scopeId>0");
        js("viewer.scopeMode=0");
    }
    js("enqueue(false)");
    check("editing<0&&bridge.recipe(0).draft.mult===1.25&&draft.mult===1");
    js("select([disk.rows[0]],false);enter()");
    check("app.edit&&app.poolActive&&app.current&&photo.ready");
    // A background import must not commit a pending adjustment to the new selection.
    check("editing<0&&pool.length===1&&current.key===pool[0].key");
    w.add({dir.filePath("images/test two.png")});
    enterValue({Qt::Key_4,Qt::Key_0,Qt::Key_0});
    check("pool.length===2&&app.textFocus&&images.length===1&&current.key===pool[0].key");
    press(Qt::Key_Enter,Qt::KeypadModifier);
    check("draft.absolute&&draft.target===400&&!drafts[pool[1].key]");
    js("select([pool[1]],true);removeSelected();resetAdjustments()");
    js("previewStyles.choose(2);setDraft({caption:'local',mult:22})");
    check("defaultDraft.style===2&&!defaultDraft.frame&&!defaultDraft.caption&&defaultDraft.mult===1&&JSON.parse(bridge.get('frame','{}')).style===2");
    js("showMedia()");
    check("!app.poolActive&&draft.mult===1&&drafts[current.key].mult===22");
    js("enter()");
    check("app.edit&&app.poolActive&&draft.mult===22&&photo.ready");
    check("adjusted(drafts[current.key])");
    click("resetLightButton",12,12);
    check("!adjusted(drafts[current.key])&&draft.mult===1&&draft.frame===2&&draft.caption==='local'");
    js("previewStyles.choose(1);setDraft({mult:2,params:'local'});storeFrame({style:3,bg:4,camera:true,parameters:true});toggleFrame()");
    check("!draft.frame&&draft.mult===2&&!draft.caption&&!draft.params&&draft.style===3&&draft.bg===4");
    js("storeFrame({style:2,bg:1,camera:true,parameters:true});toggleFrame()");
    check("draft.frame===2&&draft.bg===1&&draft.mult===2");
    js("resetAdjustments();previewStyles.choose(1);previewStyles.choose(0)");
    check("!drafts[current.key]");
    js("showMedia();select([media.rows[0]],true)");
    js("enqueue(false)");
    js("bridge.reorder(0,1)");
    check("bridge.recipe(1).draft.mult===1.25&&jobs[1].label.startsWith('PNG')&&jobs[1].label.includes('1.25')");
    check("tasks.insertion(1)===0&&tasks.insertion(46)===1&&tasks.insertion(138)===1&&tasks.insertion(144)===2");
    js("tasks.drop(0,1)");
    check("bridge.recipe(1).draft.mult===1.25");
    js("bridge.start(1,true)");
    check("!bridge.busy&&jobs[1].state==='done'&&jobs[0].state==='pending'");
    check("activity.text.includes('SHA-256')");
    auto cancelBeforeWork=QObject::connect(&w,&Workspace::jobsChanged,&w,[&]{
        if(w.busy())w.cancel();
    });
    const auto focusedBeforeAdd=js("current.path").toString();
    const int oldCount=js("pool.length").toInt();
    const auto incoming=dir.filePath("background.png");
    if(!QFile::copy(TEST_IMAGE,incoming))return 21;
    js("bridge.start(0,false);bridge.resetStatus(1)");
    if(!js("bridge.busy&&!output.enabled&&!format.enabled&&!baseName.enabled&&!exportActions.enabled&&detailsScroll.enabled").toBool())return 22;
    w.add({incoming});
    QObject::disconnect(cancelBeforeWork);
    check("!bridge.busy&&jobs[0].state==='cancelled'&&jobs[1].state==='done'");
    js("bridge.start(0,false)");
    check("!bridge.busy&&jobs[0].state==='cancelled'&&jobs[1].state==='done'");
    check(QString("pool.length===%1&&chosen.length===1&&output.enabled").arg(oldCount+1));
    if(js("current.path").toString()!=focusedBeforeAdd)return 23;
    js("select([pool[pool.length-1]],true);removeSelected()");
    check(QString("pool.length===%1").arg(oldCount));
    js("editTask(1);tasks.removeFinished()");
    check("editing===1&&jobs.length===2&&!tasks.canRemoveFinished");
    js("finishEdit();bridge.resetStatus(0)");
    check("jobs[0].state==='pending'");
    click("tasks",22,294,Qt::RightButton);
    check("context.visible");
    click("choices",55,16);
    check("jobs.length===1");
    click("app",58,24);
    check("settings.visible&&saveSettings.activeFocus&&saveSettings.background.border.width===2&&settings.height===460");
    click("app",60,110);
    check("settings.visible&&!savePrefs.visible");
    if(hdr){
        js("settings.page=2");
        whiteCard("settingsFrame");
    }
    press(Qt::Key_Escape);
    check("!settings.visible");
    js("settings.open();settings.scopeChoice=2");
    press(Qt::Key_Escape);
    check("savePrefs.visible&&saveChanges.activeFocus&&settings.visible");
    press(Qt::Key_Escape);
    check("!savePrefs.visible&&settings.visible&&settings.scopeChoice===2");
    click("app",60,110);
    check("settings.visible&&!savePrefs.visible&&settings.scopeChoice===2");
    press(Qt::Key_Escape);
    check("savePrefs.visible");
    press(Qt::Key_Left);
    press(Qt::Key_Return);
    check("!settings.visible&&resolutionMode===0");
    js("interpret.open()");
    check("interpret.opened&&applyInput.activeFocus");
    check("preset.visible&&!inputGamut.visible");
    click("separate",8,12);
    check("!preset.visible&&inputGamut.visible&&inputTransfer.visible&&bridge.get('separateInputColor',false)");
    js("interpret.load(bridge.presetFor(1,8))");
    check("inputGamut.currentIndex===1&&inputTransfer.currentIndex===8");
    click("separate",8,12);
    check("preset.visible&&inputGamut.currentIndex===1&&inputTransfer.currentIndex===8");
    js("interpret.close()");
    js("output.load({idx:5,gm:true,depth:8,chroma:'420'})");
    check("output.config().gm&&output.config().depth===8&&output.config().chroma==='420'");
    js("output.load({idx:5,hlg:true,depth:12,chroma:'422'})");
    check("!output.config().gm&&output.config().hlg&&output.config().depth===12&&output.config().chroma==='422'");
    js("disk.home()");
    auto last=js("disk.rows.findIndex(f=>f.name==='test two.png')").toInt();
    auto columns=js("disk.columnCount").toInt();
    int col=last%columns, row=last/columns;
    drag("disk",col*js("disk.tileWidth").toInt()+30,row*js("disk.tileHeight").toInt()+25,"media",67,45);
    check("pool.length===2");
    click("media",460,84);
    check("chosen.length===0&&poolActive");
    drag("media",430,85,"media",35,28);
    check("chosen.length===2&&poolActive");
    click("media",32,34);
    check("chosen.length===1");
    press(Qt::Key_Right,Qt::ControlModifier);
    check("chosen.length===1&&media.caret===1&&current.key===media.rows[0].key");
    press(Qt::Key_Space,Qt::ControlModifier);
    check("chosen.length===2&&!peek");
    press(Qt::Key_Space,Qt::ControlModifier);
    check("chosen.length===1&&media.caret===1&&!peek");
    press(Qt::Key_Left,Qt::ShiftModifier);
    check("chosen.length===2");
    press(Qt::Key_A,Qt::ControlModifier);
    check("chosen.length===2&&poolActive");
    js("app.showEdit()");
    check("edit&&chosen.length===1");
    press(Qt::Key_A,Qt::ControlModifier);
    check("chosen.length===2&&poolActive");
    js("select([media.rows[0]],true);setDraft({caption:'Camera'});select([media.rows[1]],true);toggleFrame();media.selectAllPhotos()");
    check("exportFrame.mixed&&exif.mixed&&xmp.mixed&&!exif.enabled&&!xmp.enabled&&output.config().xmp");
    js("select(images,true,media.rows[0])");
    check("exportFrame.mixed&&exif.mixed&&xmp.mixed&&exif.enabled&&xmp.enabled");
    js("xmp.click()");
    check("exif.mixed&&!xmp.mixed&&!xmp.checked&&!output.config().xmp&&output.config().exif");
    js("xmp.click();select(images,true,media.rows[1]);previewStyles.choose(0)");
    check("!exportFrame.mixed&&!exif.mixed&&!xmp.mixed&&exif.checked&&xmp.checked");
    check("drafts[media.rows[0].key].caption==='Camera'&&!drafts[media.rows[1].key]?.frame");
    js("select([media.rows[1]],true);toggleFrame();resetExportOptions()");
    check("images.length===1&&!hasFrameEdits()&&!drafts[media.rows[0].key]?.caption&&!draft.frame");
    js("setDraft({params:'Lens',mult:2});select([],false)");
    check("!poolActive&&!current&&hasFrameEdits()");
    js("resetExportOptions();select([media.rows[1]],true)");
    check("!draft.params&&draft.mult===2&&draft.sourceVersion===bridge.sourceVersion(current.path)");
    js("resetAdjustments();media.selectAllPhotos();bridge.remove(-1);enqueue(false)");
    check("jobs.length===2");
    js("edit=false");
    v.resize(1000,650);
    const QString menuInside="context.visible&&context.x>=0&&context.y>=0&&"
        "context.x+context.width<=app.width&&context.y+context.height<=app.height";
    check("app.width===1000&&disk.visible");
    click("disk",35,37,Qt::RightButton);
    check(menuInside+"&&images.length===1&&context.height>350");
    close();
    click("disk",353,143,Qt::RightButton);
    check(menuInside);
    v.resize(1080,690);
    check(menuInside+"&&app.width===1080");
    close();
    js("media.menu(Qt.point(app.width-2,app.height-2))");
    v.resize(1000,650);
    check(menuInside+"&&app.width===1000");
    close();
    if(gpu){
        click("media",34,32);
        press(Qt::Key_F11);
        check("app.peek&&photo.ready&&viewport.height===app.height");
        QTest::mouseMove(&v,QPoint(v.width()/2,v.height()-9));
        check("peekBar.visible&&tools.visible&&viewport.height===app.height");
        QTest::mouseMove(&v,QPoint(v.width()/2,v.height()/2));
        check("!peekBar.visible&&!tools.visible&&viewport.height===app.height");
        press(Qt::Key_Escape);
        check("!app.peek");
        const auto normal=v.geometry();
        v.showMaximized();
        check("app.Window.window.visibility===Window.Maximized");
        // A final Maximized state alone misses the one-frame restore in between.
        struct SizeTrace : QAbstractNativeEventFilter {
            HWND window;
            bool restored=false;
            bool nativeEventFilter(const QByteArray&,void* message,qintptr*) override {
                const auto msg=static_cast<MSG*>(message);
                if(msg->hwnd==window&&msg->message==WM_SIZE&&msg->wParam==SIZE_RESTORED)restored=true;
                return false;
            }
        } trace;
        trace.window=reinterpret_cast<HWND>(v.winId());
        const auto maximized=v.geometry();
        for (int i=0;i<2;++i) {
            press(Qt::Key_F11);
            check("app.peek&&app.Window.window.visibility===Window.FullScreen");
            if (v.geometry()!=v.screen()->geometry())return 18;
            app.installNativeEventFilter(&trace);
            press(Qt::Key_Escape);
            check("!app.peek&&app.Window.window.visibility===Window.Maximized");
            app.removeNativeEventFilter(&trace);
            if(trace.restored||v.geometry()!=maximized)return 18;
        }
        v.showNormal();
        if(!waitFor([&]{return v.geometry()==normal;}))return 18;
    }
    js("app.edit=true;media.choose(0,0)");
    renderFrame();
    check("addFiles.visible&&addFiles.text==='Add Files'&&!addFiles.contentItem.truncated&&poolMore.x+poolMore.width<=poolHeader.width+1");
    click("media",34,32,Qt::RightButton);
    check("context.visible&&context.entries[0].label===app.tr('Interpret Image…')&&context.entries[1].label===app.tr('Edit')");
    click("choices",55,12);
    check("interpret.opened");
    js("interpret.load(1);app.edit=false");
    js("interpret.apply()");
    if(js("interpret.visible||!bridge.interpreting||exportActions.enabled").toBool())return 19;
    check("inputPreset(current)===1&&!bridge.interpreting&&exportActions.enabled");
    js("media.selectAllPhotos();interpret.open()");
    check("preset.currentIndex===-1&&inputGamut.currentIndex===-1&&inputTransfer.currentIndex===-1");
    js("interpret.apply()");
    check("inputPreset(media.rows[0])===1&&inputPreset(media.rows[1])===0");
    js("interpret.open();inputGamut.currentIndex=bridge.componentFor(1,true);interpret.match();interpret.apply()");
    check("inputPreset(media.rows[0])===1&&inputPreset(media.rows[1])===bridge.presetFor(bridge.componentFor(1,true),0)");
    check("bridge.recipe(0).preset===0&&bridge.recipe(1).preset===0");
    js("enqueue(false)");
    check("jobs.length===4&&bridge.recipe(2).preset===inputPreset(images.find(f=>f.path===jobs[2].path))&&bridge.recipe(2).preset!==0");
    js("app.setDraft({mult:1.75})");
    QFile replaced(js("current.path").toString());
    if(!replaced.open(QIODevice::ReadWrite)||!replaced.setFileTime(QDateTime::currentDateTime().addSecs(10),QFileDevice::FileModificationTime))return 11;
    replaced.close();
    js("bridge.remove(-1);output.load({idx:1});useSuffix.checked=true;suffix.text='_before';enqueue(false)");
    check("jobs.length===2&&bridge.recipe(0).preset===0&&bridge.recipe(0).draft.mult===1&&bridge.recipe(1).draft.mult===1.75");
    js("app.refreshFiles()");
    check("inputPreset(current)===0&&chosen.length===2&&draft.mult===1&&drafts[media.rows[1].key].mult===1.75");
    js("bridge.remove(-1);output.load({idx:1});app.outFolder='';overwrite.currentIndex=1;useSuffix.checked=true;suffix.text='?';enqueue(false)");
    check("jobs.length===0");
    js("useSuffix.checked=false;enqueue(false)");
    check("jobs.length===2&&jobs.every(j=>j.state==='failed'&&j.error.length>0)");
    js("editTask(0);useSuffix.checked=true;suffix.text='_test';enqueue(false)");
    check("editing===-1&&jobs[0].state==='pending'&&jobs[1].state==='failed'");
    js("app.editTask(0);app.setDraft({mult:2.25});tasks.move(0,1)");
    check("editing===1&&jobs[1].path===taskPath&&taskDraft.mult===2.25");
    js("tasks.move(0,1)");
    check("editing===0&&jobs[0].path===taskPath&&taskDraft.mult===2.25");
    js("tasks.move(0,1);tasks.removeJob(0)");
    check("editing===0&&jobs.length===1&&jobs[0].path===taskPath&&taskDraft.mult===2.25");
    js("tasks.removeJob(0);tasks.removeAll();tasks.currentIndex=0;tasks.forceActiveFocus()");
    press(Qt::Key_Delete);
    check("editing===0&&jobs.length===1&&taskDraft.mult===2.25&&!tasks.canRemoveAll&&!tasks.canRemove(0)");
    js("finishEdit();tasks.currentIndex=0;tasks.forceActiveFocus()");
    press(Qt::Key_Delete,Qt::ShiftModifier);
    press(Qt::Key_Delete,Qt::ControlModifier);
    check("jobs.length===1");
    press(Qt::Key_Delete);
    check("editing===-1&&!jobs.length&&chosen.length===2&&bridge.stage===''");
    js("app.showMedia();enqueue(false)");
    check("jobs.length===2&&pool.length===2");
    const auto alias=dir.filePath("alias.png");
    const auto original=js("jobs[0].path").toString();
    const auto resolved=QString::fromStdWString(std::filesystem::canonical(original.toStdWString()).generic_wstring());
    if(w.firstProtectedFile({resolved},{})!=resolved)
        throw std::runtime_error("Resolved task path not protected");
    if(!CreateHardLinkW(alias.toStdWString().c_str(),original.toStdWString().c_str(),nullptr))
        throw std::runtime_error("Cannot create file alias");
    if(w.firstProtectedFile({incoming,alias},{})!=alias || !w.firstProtectedFile({incoming},{}).isEmpty())
        throw std::runtime_error("Task file identity check failed");
    w.add({incoming});
    js("editTask(0);setDraft({mult:2.5})");
    check("pool.length===3&&pool[2].name==='background.png'&&editing===0&&current.path===taskPath&&chosen.length===1&&taskDraft.mult===2.5");
    js("finishEdit()");
    check("pool.length===3&&chosen.length===2&&chosen.every(f=>f.name!=='background.png')");
    click("poolMore",15,14);
    check("context.visible");
    js(clearEntry);
    check("confirm.visible&&confirm.clearing&&pool.length===3");
    click("acceptFiles",36,14);
    check("!confirm.visible&&!pool.length&&jobs.length===2&&jobs.every(j=>bridge.exists(j.path))");
    js("bridge.remove(-1)");
    if(w.firstProtectedFile({incoming,alias},{original})!=alias ||
       w.firstProtectedFile({original},{resolved})!=original || !w.firstProtectedFile({alias},{}).isEmpty())
        throw std::runtime_error("Pool file identity check failed");
    QFile broken(dir.filePath("invalid.png"));
    if(!broken.open(QIODevice::WriteOnly))return 24;
    broken.write("invalid image");
    broken.close();
    w.add({broken.fileName()});
    check("allFailed&&!!details.error&&!queueButton.enabled&&!exportButton.enabled");
    js("app.enqueue(false)");
    check("jobs.length===0");
    js("format.forceActiveFocus()");
    check("format.activeFocus&&!app.preserveSelection");
    w.add({incoming});
    check("pool.length===2&&current.name==='background.png'&&details.width>0");
    js("format.forceActiveFocus()");
    press(Qt::Key_A,Qt::ControlModifier);
    check("images.length===2&&poolActive");
    js("output.load({idx:1})");
    check("images.length===2&&queueButton.enabled&&exportButton.enabled");
    js("app.enqueue(true)");
    check("!bridge.busy&&jobs.length===2&&jobs.some(j=>j.state==='done')&&jobs.some(j=>j.name==='invalid.png'&&j.state==='failed'&&j.error.length>0)");
    check("activity.text.includes('invalid.png')");
    if(!broken.remove()||!QFile::copy(TEST_IMAGE,broken.fileName()))return 25;
    js("app.refreshFiles();select([pool[0]],true)");
    check("current.name==='invalid.png'&&details.width>0&&queueButton.enabled");
    js("bridge.remove(-1);clearPool()");
    if(gpu){
        const auto bands = [&](const QString& name, int width, int height) {
            QImage raster(width,height,QImage::Format_RGB32);
            QPainter painter(&raster);
            for(int i=0;i<3;++i)
                painter.fillRect(i*width/3,0,(width+2)/3,height,QColor::fromRgb(i==0?160:0,i==1?160:0,i==2?160:0));
            painter.end();
            const auto path=dir.filePath(name+".png");
            if(!raster.save(path))return false;
            js("app.edit=true;viewer.scopeMode=2;viewer.probe=false");
            w.add({path});
            check(QString("current?.name==='%1.png'&&photo.ready&&details.width===%2&&viewer.scopeId>0").arg(name).arg(width));
            // The first scope can arrive before the image. After upload, a
            // second dispatch should reuse every visible level-zero texture.
            quick::Scopes::sharedTiles=0;
            switchScope(1);
            if (quick::Scopes::sharedTiles!=(width>16384?3u:1u)) return false;
            js("viewer.scopeMode=0");
            const auto screen=capture();
            for(int i=0;i<3;++i) {
                const auto pt=js(QString("photo.rendered.mapToItem(app,photo.rendered.width*%1/6,photo.rendered.height/2)").arg(i*2+1)).toPointF();
                const auto color=screen.pixelColor((pt*v.devicePixelRatio()).toPoint());
                const int rgb[]={color.red(),color.green(),color.blue()};
                if(rgb[i]<=std::max(rgb[(i+1)%3],rgb[(i+2)%3])){qCritical()<<"Wrong band"<<name<<i<<color;return false;}
            }
            return true;
        };
        // Every other pixel has high, invisible red. A straight-alpha mip
        // would leak red into this otherwise pure green reduced preview.
        const auto alphaTest=[&](int width,bool fp) {
            QImage raster(width,360,QImage::Format_ARGB32);
            for(int y=0;y<raster.height();++y)
                for(int x=0;x<width;++x) raster.setPixel(x,y,x%2?qRgba(255,0,0,0):qRgb(0,180,0));
            const QString name=QString("alpha-%1-%2.png").arg(width).arg(fp);
            const auto path=dir.filePath(name);
            if(!raster.save(path))return false;
            js(QString("app.edit=true;bridge.setWorkingFormat(%1);viewer.probe=false;viewer.scopeMode=1").arg(fp?"true":"false"));
            w.add({path});
            check("current?.name==='"+name+"'&&photo.ready&&viewer.scopeId>0&&details.width==="+QString::number(width));
            js("viewer.scopeMode=0;viewer.reset()");
            auto checkGreen=[&]{
                auto screen=capture();
                const auto pt=js("photo.rendered.mapToItem(app,photo.rendered.width/2,photo.rendered.height/2)").toPointF();
                auto color=screen.pixelColor((pt*v.devicePixelRatio()).toPoint());
                if(color.green()<45||color.red()>20) { qCritical()<<"Alpha leak"<<name<<color;return false; }
                return true;
            };
            if (!checkGreen()) return false;
            if (width==448) {
                js("photo.key='thumb/'+app.imageId(current);photo.width=112;photo.height=90");
                check("photo.ready");
                if(!checkGreen())return false;
                js("photo.key=Qt.binding(()=>app.previewKey);photo.width=Qt.binding(()=>viewport.width);photo.height=Qt.binding(()=>viewport.height)");
            }
            return true;
        };
        if (!alphaTest(448,false)||!alphaTest(18000,true)||!alphaTest(18000,false)) return 18;
        if(!bands("odd",3073,2049)||!bands("same-size",3073,2049))return 14;
        check("photo.tiles.length===0&&photo.rendered.children[0].raster.x===3073");
        for(int style:{3,4}) {
            js(QString("app.setDraft({frame:%1,style:%1,bg:1,caption:'test'})").arg(style));
            check(style==3?"photo.framed&&photo.rendered.fbox.w<1":"photo.framed&&photo.rendered.fbox.w===1");
            renderFrame();
            // Put the left edge a quarter pixel before the first pixel center.
            // A second antialiasing ramp would mix white into the red band.
            const auto dpr=v.devicePixelRatio();
            const auto left=js("photo.rendered.mapToItem(app,0,photo.rendered.height/2)").toPointF()*dpr;
            js(QString("photo.x+=%1").arg((std::floor(left.x())+.25-left.x())/dpr));
            const auto edge=js("photo.rendered.mapToItem(app,photo.rendered.width*.99,photo.rendered.height/2)").toPointF();
            const auto screen=capture();
            const auto red=screen.pixelColor(int(std::floor(left.x())),qRound(left.y()));
            const auto blue=screen.pixelColor((edge*dpr).toPoint());
            if(red.red()<45||red.green()>20||red.blue()>20||blue.blue()<=blue.red()||blue.blue()<=blue.green())return 14;
        }
        if(!bands("wide",18000,360))return 15;
        check("photo.tiles.length===3");
        js("viewer.scopeMode=1;app.setDraft({frame:1})");
        check("viewer.scopeId>0&&photo.framed&&photo.tiles.length===3");
    }
    const auto gallery=dir.filePath("viewer");
    if(!QDir().mkpath(gallery))return 30;
    for(auto name:{"IMG 1.png","IMG 2.png","IMG 10.png"})
        if(!QFile::copy(TEST_IMAGE,gallery+"/"+name))return 31;
    const auto opened=gallery+"/IMG 2.png";
    if(Workspace::viewerFile({"app",opened})!=opened ||
       !Workspace::viewerFile({"app",opened,incoming}).isEmpty() ||
       !Workspace::viewerFile({"app","--post-install"}).isEmpty() ||
       !Workspace::viewerFile({"app",gallery}).isEmpty())return 32;
    w.remove(-1);
    // Replace the focused file before Delete and the other selection during confirmation.
    // Identical size and modification time must not hide a different file identity.
    const auto other=gallery+"/IMG 10.png";
    js("showMedia();disk.by=1;disk.reverse=false");
    w.browse(gallery);
    check("disk.rows.length===3&&disk.rows[1].name==='IMG 2.png'&&disk.rows[2].name==='IMG 10.png'");
    js("disk.choose(2,0);disk.choose(1,Qt.ControlModifier);disk.forceActiveFocus()");
    check("!poolActive&&images.length===2&&current.name==='IMG 2.png'&&details.width>0&&"
          "images.every(f=>!!f.version&&f.version===bridge.sourceVersion(f.path))");
    auto replacePhoto=[&](const QString& path){
        const auto stamp=QFileInfo(path).lastModified();
        if(!QFile::rename(path,path+".old")||!QFile::copy(TEST_IMAGE,path))return false;
        QFile replacement(path);
        if(!replacement.open(QIODevice::ReadWrite)||
           !replacement.setFileTime(stamp,QFileDevice::FileModificationTime))return false;
        replacement.close();
        return QFileInfo(path).lastModified()==stamp;
    };
    if(!replacePhoto(opened))return 51;
    check("current.version!==bridge.sourceVersion(current.path)&&current.size===bridge.file(current.path).size&&"
          "current.stamp===bridge.file(current.path).stamp");
    press(Qt::Key_Delete);
    check("confirm.visible&&confirm.paths.length===2&&images.every(f=>confirm.revisions[f.path]===f.version)");
    if(!replacePhoto(other))return 51;
    js("acceptFiles.click()");
    check("!bridge.transferring&&!confirm.visible&&confirm.paths.every(p=>bridge.exists(p)&&"
          "activity.text.includes(app.tr('Source changed. Reopen the photo.')+'  '+p))");
    press(Qt::Key_F5);
    check("current.version===bridge.sourceVersion(current.path)&&images.length===2&&"
          "images.every(f=>f.version===bridge.sourceVersion(f.path)&&f.version!==confirm.revisions[f.path])");
    w.put("layout/editPage",false);
    w.put("format",1);
    const auto oldFolder=w.initial();
    const auto mixedCase=dir.filePath("VIEWER/img 2.PNG");
    if(w.file(mixedCase)["key"]!=w.file(opened)["key"])return 43;
    auto openViewer=[&](const QString& path){
        v.setInitialProperties({{"firstPath",path}});
        v.setSource(QUrl("qrc:/ui/Viewer.qml"));
        if(v.status()!=QQuickView::Ready)throw std::runtime_error("Cannot load Viewer.qml");
    };
    openViewer(gallery+"/missing.png");
    check("!hasSource&&!canEdit&&!photo.key&&current.name==='missing.png'&&position===-1");
    press(Qt::Key_Delete);
    check("!confirmDelete.visible");
    openViewer(mixedCase);
    v.resize(1080,740);
    check("photo.ready&&details.width>0&&names.length===3&&position===1&&!workspace.item&&current.name==='IMG 2.png'");
    {
        const bool initial=w.fp32();
        Workspace peer;
        js("quickSettings.click()");
        check("quickSettings.showing&&!interactive");
        press(Qt::Key_Escape);
        check("interactive&&!quickSettings.showing");
        w.setWorkingFormat(!initial);
        check("photo.ready&&photo.fp32===fp32&&photo.key==='full/'+previewId(current,preset,revision)");
        Workspace fresh;
        if(peer.fp32()!=initial||fresh.fp32()==initial||w.fp32()!=fresh.fp32())return 60;
        w.setWorkingFormat(initial);
        check("photo.ready&&photo.fp32===fp32&&details.width>0");
    }
    const int previousLanguage=w.language();
    w.setLanguage(5);
    js("details=Object.assign({},details,{signalWarning:'PNG cICP chunk CRC mismatch; fell back to ICC profile'})");
    check("reportRows('signals')[0].value==='PNG 的 cICP 数据块 CRC 校验失败，已改用 ICC 配置文件'");
    w.setLanguage(previousLanguage);
    js("details=Object.assign({},details,{signalWarning:''})");
    const bool hdrBefore=w.hdr();
    const float whiteBefore=w.sdrWhite();
    w.setHdr(true);
    check("Math.abs(warningColor.g-0.21586)<0.0001&&photo.statusColor===imageStatusColor");
    w.setHdr(false);
    check("Math.abs(warningColor.g-128/255)<0.0001");
    w.setHdr(hdrBefore,whiteBefore);
    if(!QFile::copy(TEST_IMAGE,gallery+"/real-image.data"))return 52;
    for(const auto& name:QStringList{"real-image.data","missing.png"}){
        js("openPhoto(directory+'"+name+"')");
        check("fileError.visible&&fileError.message.includes('"+name+"')&&current.name==='IMG 2.png'&&photo.ready&&position===1");
        press(Qt::Key_Escape);
        check("!fileError.visible&&interactive&&names.length===3");
    }
    press(Qt::Key_Delete,Qt::ShiftModifier);
    check("!confirmDelete.visible");
    press(Qt::Key_Delete);
    check("confirmDelete.visible&&cancelDelete.activeFocus&&cancelDelete.background.border.width===2&&bridge.updates.blocked");
    press(Qt::Key_Right);
    check("position===1&&acceptDelete.activeFocus");
    press(Qt::Key_Left);
    check("cancelDelete.activeFocus");
    press(Qt::Key_Return);
    check("!confirmDelete.visible&&interactive&&!bridge.updates.blocked&&bridge.exists(path)");
    const auto center=point("hit",510,315);
    wheel(center,60);
    check("position===1&&!zoom.target");
    wheel(center,60);
    check("position===0&&current.name==='IMG 1.png'&&!zoom.target");
    wheel(center,120);
    check("position===0");
    wheel(center,-120);
    check("position===1&&current.name==='IMG 2.png'");
    press(Qt::Key_Right);
    check("current.name==='IMG 10.png'&&photo.ready&&details.width>0");
    js("openPhoto(directory+'img 10.PNG')");
    check("current.name==='IMG 10.png'&&position===2&&photo.ready&&details.width>0");
    press(Qt::Key_Return,Qt::ControlModifier);
    check("showInfo&&sidebar.reveal>0&&sidebar.reveal<1&&viewport.width===sidebar.x");
    check("sidebar.reveal===1&&sidebar.width===348");
    press(Qt::Key_Enter,Qt::ControlModifier);
    check("!showInfo&&!sidebar.visible&&viewport.width===page.width");
    press(Qt::Key_Return,Qt::AltModifier);
    check("showInfo");
    press(Qt::Key_Enter,Qt::AltModifier);
    check("!showInfo");
    press(Qt::Key_I);
    check("showInfo&&sidebar.reveal===1&&report.text.includes('IMG 10.png')&&report.height>50");
    check("inputGamut.visible&&inputTransfer.visible&&inputGamut.currentIndex===0&&inputTransfer.currentIndex===0");
    click("inputTransfer",12,12);
    check("inputTransfer.popup.opened&&choosingColor&&!interactive&&bridge.updates.blocked");
    press(Qt::Key_Escape);
    check("!choosingColor&&interactive&&showInfo");
    js("spaces.activated(1)");
    check("!bridge.interpreting&&preset===1&&photo.ready&&details.width>0");
    check("inputGamut.currentText==='Rec.2020'&&inputTransfer.currentText==='ST2084'");
    js("inputTransfer.activated(inputTransfer.find('Linear (80 nit)'))");
    check("!bridge.interpreting&&spaces.currentIndex===-1&&spaces.displayText==='Rec.2020 / Linear (80 nit)'&&details.width>0");
    js("inputGamut.activated(inputGamut.find('sRGB / Rec.709'))");
    check("!bridge.interpreting&&spaces.currentText==='scRGB'&&inputTransfer.currentText==='Linear (80 nit)'&&details.width>0");
    js("spaces.activated(0)");
    check("!bridge.interpreting&&preset===0&&inputGamut.currentIndex===0&&inputTransfer.currentIndex===0&&details.width>0");
    js("inputTransfer.activated(inputTransfer.find('Linear (203 nit)'))");
    check("!bridge.interpreting&&spaces.displayText==='Auto / Linear (203 nit)'&&details.width>0");
    js("inputGamut.activated(inputGamut.find('Rec.2020'))");
    check("!bridge.interpreting&&spaces.displayText==='Rec.2020 / Linear (203 nit)'&&photo.ready&&details.width>0");
    const auto customInput=js("preset").toInt();
    check("plotId>0&&Math.abs(plot.width-report.width)<1");
    v.resize(560,680);
    check("sidebar.width<300&&plotId>0&&plot.width<260&&Math.abs(plot.width-report.width)<1");
    v.resize(1080,740);
    check("sidebar.width===348&&plotId>0&&Math.abs(plot.width-report.width)<1");
    check("plot.visible&&report.text.includes(page.tr('Histogram'))&&!page.formattedReport().includes(page.tr('Histogram'))");
    press(Qt::Key_Escape);
    check("!showInfo&&!sidebar.visible&&!plotActive&&!plotId");
    press(Qt::Key_Home);
    check("position===0&&current.name==='IMG 1.png'");
    press(Qt::Key_End);
    check(QString("position===2&&preset===%1&&photo.ready&&details.width>0").arg(customInput));
    auto verifyViewerFullscreen=[&](bool button){
        const auto before=v.geometry();
        const auto state=v.visibility();
        auto clickFullscreen=[&]{
            const auto pos=js("fullscreenButton.mapToItem(page,fullscreenButton.width/2,fullscreenButton.height/2)").toPointF().toPoint();
            QTest::mouseClick(&v,Qt::LeftButton,Qt::NoModifier,pos);
        };
        if(button)clickFullscreen();else press(Qt::Key_F11);
        check("fullscreen&&viewport.height===page.height&&viewport.width===page.width");
        if(gpu) {
            auto hwnd=reinterpret_cast<HWND>(v.winId());
            MONITORINFO monitor{sizeof(monitor)};
            GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&monitor);
            auto coversMonitor=[&]{
                RECT r{};
                GetClientRect(hwnd,&r);
                MapWindowPoints(hwnd,nullptr,reinterpret_cast<POINT*>(&r),2);
                return EqualRect(&r,&monitor.rcMonitor) &&
                       !(GetWindowLongPtrW(hwnd,GWL_STYLE)&(WS_CAPTION|WS_THICKFRAME));
            };
            if(!waitFor(coversMonitor))throw std::runtime_error("Viewer client did not cover the monitor");
            QTest::mouseMove(&v,QPoint(v.width()/2,v.height()/2));
            check("!header.visible&&!footer.visible");
            check("page.width===page.Window.window.width&&page.height===page.Window.window.height");
            if(button) {
                QTest::mouseMove(&v,QPoint(v.width()/2,v.height()-5));
                check("footer.visible&&!header.visible&&fullscreenButton.iconName==='exitFull'&&!hideBars.running");
            }else{
                QTest::mouseMove(&v,QPoint(v.width()/2,15));
                check("header.visible&&holdBars&&!hideBars.running");
                js("editArrow.click()");
                check("editMenu.opened");
                QTest::mouseMove(&v,point("workspaceOption",12,12));
                check("workspaceOption.hovered&&header.visible&&!hideBars.running");
                press(Qt::Key_Escape);
                check("!editMenu.visible&&fullscreen");
                QTest::mouseMove(&v,QPoint(30,v.height()/2));
                check("previousArrow.hovered&&holdBars&&!hideBars.running");
                QTest::mouseMove(&v,QPoint(v.width()/2,v.height()/2));
                check("!holdBars&&hideBars.running");
            }
        }
        if(button&&gpu)clickFullscreen();else press(Qt::Key_Escape);
        check("!fullscreen");
        if(gpu&&!waitFor([&]{return v.visibility()==state&&v.geometry()==before;}))
            throw std::runtime_error("Viewer failed to restore prior bounds");
    };
    verifyViewerFullscreen(false);
    if(gpu){
        verifyViewerFullscreen(true);
        const auto normal=v.geometry();
        v.showMaximized();
        check("page.Window.window.visibility===Window.Maximized");
        verifyViewerFullscreen(true);
        v.showNormal();
        check("page.Window.window.visibility===Window.Windowed");
        if(!waitFor([&]{return v.geometry()==normal && v.rootObject()->size()==normal.size();})) {
            qWarning()<<"Viewer normal bounds changed"<<normal<<v.geometry()<<v.rootObject()->size();
            return 38;
        }
    }
    wheel(center,120,Qt::ControlModifier);
    wheel(center,120,Qt::ControlModifier);
    if(!js("Math.abs(zoom.target/zoom.fitScale-1.44)<.0001&&zoom.destination>0").toBool())return 37;
    check("zoom.destination<0&&Math.abs(zoom.nativeScale/zoom.fitScale-1.44)<.0001");
    check("Math.abs(photo.y-(315-photo.height/2)*(1-zoom.zoom))<.01");
    check("position===2&&fitToggle.iconName==='fit'&&!fitToggle.label");
    const auto toggle=js("fitToggle.mapToItem(page,fitToggle.width/2,fitToggle.height/2)").toPointF().toPoint();
    QTest::mouseClick(&v,Qt::LeftButton,Qt::NoModifier,toggle);
    check("!zoom.nativeScale&&photo.x===0&&photo.y===0&&fitToggle.iconName==='actual'&&!fitToggle.label");
    QTest::mouseClick(&v,Qt::LeftButton,Qt::NoModifier,toggle);
    check("zoom.nativeScale===1&&fitToggle.text===page.tr('Fit')");
    check("page.Window.window.title.includes('IMG 10.png')");
    if(w.initial()!=oldFolder||w.get("layout/editPage",true).toBool())return 34;
    const auto key=js("photo.key").toString();
    int measurements=0;
    auto measured=QObject::connect(&w,&Workspace::measured,&w,[&]{++measurements;});
    press(Qt::Key_E,Qt::ControlModifier);
    check("workspace.item?.single&&workspace.item.edit&&workspace.item.photo===photo&&photo.ready");
    if(w.initial()!=oldFolder||w.get("layout/editPage",true).toBool())return 39;
    auto saveDialog=v.rootObject()->findChild<QObject*>("singleSaveDialog");
    if(!saveDialog||!QMetaObject::invokeMethod(saveDialog,"prepare"))return 41;
    const auto suggested=saveDialog->property("selectedFile").toUrl().toLocalFile();
    if(!suggested.startsWith(gallery+"/IMG 10_")||!suggested.endsWith(".png")){
        qWarning()<<"Unexpected Save As target"<<suggested;
        return 42;
    }
    js("workspace.item.setDraft({mult:1.5,frame:1})");
    check("photo.framed&&photo.mapping.y>photo.mapping.x");
    if(gpu&&QGuiApplication::platformName()=="windows"){
        press(Qt::Key_S,Qt::ControlModifier|Qt::ShiftModifier);
        dismissNativeDialog();
        check("!workspace.item.dialogOpen&&workspace.item.draft.mult===1.5&&photo.framed&&!bridge.busy");
    }
    js("workspace.item.saveTo(path)");
    check("!!workspace.item.saveError&&!bridge.busy&&!bridge.jobs.length");
    js("workspace.item.saveTo(directory+'bad.jpg')");
    check("workspace.item.saveError.includes('.png')&&!bridge.busy");
    js("workspace.item.saveTo(directory+'bad.jpg.png')");
    check("workspace.item.saveError.includes('.png')&&!bridge.busy");
    js("workspace.item.saveTo(directory+'saved.png')");
    check("bridge.busy&&workspace.item.single");
    check("!bridge.busy&&!workspace.item.saveError&&workspace.item.didSave&&!bridge.jobs.length");
    if(!QFile::exists(gallery+"/saved.png"))return 40;
    js("workspace.item.saveTo(directory+'saved.png')");
    check("!bridge.busy&&!!workspace.item.savedPath&&!workspace.item.saveError&&!bridge.jobs.length");
    check("workspace.item.single&&workspace.item.draft.mult===1.5&&photo.framed");
    press(Qt::Key_Left,Qt::AltModifier);
    check("!promoting&&!workspace.item&&photo.ready&&!photo.framed&&photo.mapping.x===0&&names.length===4");
    check(QString("position===2&&current.name==='IMG 10.png'&&preset===%1&&zoom.nativeScale===1").arg(customInput));
    js("editArrow.click()");
    check("editMenu.visible&&photoOption.activeFocus");
    QTest::mouseMove(&v,point("workspaceOption",18,12));
    check("workspaceOption.activeFocus");
    press(Qt::Key_Up);
    check("photoOption.activeFocus");
    press(Qt::Key_Down);
    check("workspaceOption.activeFocus");
    press(Qt::Key_Up);
    press(Qt::Key_Enter,Qt::KeypadModifier);
    check("workspace.item?.single&&workspace.item.draft.mult===1&&!workspace.item.draft.frame");
    auto format=v.rootObject()->findChild<QQuickItem*>("outputFormat");
    if(!format)return 53;
    format->forceActiveFocus();
    press(Qt::Key_Space);
    check("!!workspace.item.openChoice");
    press(Qt::Key_Down);
    press(Qt::Key_Return);
    check("!workspace.item.openChoice&&!workspace.item.textFocus&&workspace.item.single");
    press(Qt::Key_Escape);
    check("!promoting&&!workspace.item");
    QTest::mouseClick(&v,Qt::LeftButton,Qt::ControlModifier,point("editButton",10,10));
    check("workspace.item&&!workspace.item.single");
    check("workspace.item?.edit&&workspace.item.pool.length===1&&workspace.item.current.name==='IMG 10.png'");
    check("workspace.item.photo===photo&&photo.ready&&workspace.item.details.width>0&&workspace.item.files.length===4");
    check(QString("workspace.item.inputPreset(workspace.item.current)===%1").arg(customInput));
    check("Math.abs(photo.rendered.width*photo.scale*Screen.devicePixelRatio-workspace.item.details.width)<1");
    if(measurements||js("photo.key").toString()!=key||!w.get("layout/editPage",false).toBool())return 35;
    QObject::disconnect(measured);
    js("workspace.item.showMedia()");
    check("!workspace.item.edit&&!workspace.item.poolActive&&workspace.item.current.name==='IMG 10.png'");
    if(w.get("layout/editPage",true).toBool())return 36;
    js("workspace.item.showEdit()");
    check("workspace.item.edit");
    QCoreApplication::processEvents();
    v.setInitialProperties({});
    v.setSource(QUrl("qrc:/ui/Main.qml"));
    check("edit&&poolActive&&!pool.length&&!current");
    js("showMedia()");
    v.setSource(QUrl("qrc:/ui/Main.qml"));
    check("!edit&&!poolActive&&!current");
    openViewer(mixedCase);
    check("photo.ready&&details.width>0");
    click("editButton",10,10);
    check("workspace.item?.single");
    js("workspace.item.setDraft({mult:2});workspace.item.openWorkspace()");
    check("!workspace.item.single&&workspace.item.draft.mult===2&&workspace.item.files.length===4");
    js("workspace.item.showMedia()");
    check("workspace.item.current?.name==='IMG 2.png'&&!workspace.item.poolActive");
    QCoreApplication::processEvents();
    const auto hidden=gallery+"/IMG 3.png";
    for(const auto& path:{hidden,gallery+"/saved.png"}){
        if(!QFile::exists(path)&&!QFile::copy(TEST_IMAGE,path))return 44;
        if(!SetFileAttributesW(path.toStdWString().c_str(),FILE_ATTRIBUTE_HIDDEN))return 45;
    }
    openViewer(hidden);
    check("names.length===4&&position===2&&current.name==='IMG 3.png'&&photo.ready");
    press(Qt::Key_Right);
    check("current.name==='IMG 10.png'");
    // A hidden predecessor drops out of the scan along with the removed photo.
    const auto next=gallery+"/IMG 11.png",lastPhoto=gallery+"/IMG 20.png";
    if(!QFile::copy(TEST_IMAGE,next)||!QFile::copy(TEST_IMAGE,lastPhoto)||
       !QFile::rename(other,other+".away"))return 54;
    press(Qt::Key_F5);
    check("names.length===4&&current.name==='IMG 11.png'&&position===2&&photo.ready");
    // Refresh before the previous scan can be delivered. The old index is unavailable.
    js("openPhoto(directory+'IMG 11.png')");
    if(!QFile::rename(next,next+".away"))return 55;
    press(Qt::Key_F5);
    check("names.length===3&&current.name==='IMG 20.png'&&position===2&&photo.ready");
    if(!QFile::rename(other+".away",other)||!QFile::rename(lastPhoto,lastPhoto+".away"))return 56;
    js("openPhoto(directory+'img 2.PNG')");
    check("names.length===3&&position===1&&photo.ready");
    press(Qt::Key_Delete);
    check("confirmDelete.visible");
    if(!QFile::rename(opened,dir.filePath("original.png"))||!QFile::copy(TEST_IMAGE,opened))return 46;
    press(Qt::Key_Tab);
    check("acceptDelete.activeFocus");
    press(Qt::Key_Return);
    check("fileError.visible&&acknowledgeError.activeFocus&&!bridge.transferring&&bridge.exists(path)");
    press(Qt::Key_Enter,Qt::KeypadModifier);
    check("interactive");
    if(!QFile::rename(opened,dir.filePath("replaced.png")))return 47;
    press(Qt::Key_F5);
    check("names.length===2&&position===1&&current.name==='IMG 10.png'&&photo.ready");
    press(Qt::Key_Left);
    check("position===0&&current.name==='IMG 1.png'");
    press(Qt::Key_End);
    check("position===1&&photo.ready");
    if(!QFile::rename(other,dir.filePath("last.png")))return 48;
    press(Qt::Key_F5);
    check("names.length===1&&position===0&&current.name==='IMG 1.png'&&photo.ready");
    if(QFile::exists(gallery+"/IMG 10.png")||!QFile::rename(gallery+"/IMG 1.png",dir.filePath("first.png")))return 49;
    press(Qt::Key_F5);
    check("emptyFolder&&!canEdit&&!photo.key&&position===-1&&names.length===0");
    press(Qt::Key_F11);
    check("fullscreen&&headerTitle.text===page.tr('No images')&&photoTitle===headerTitle.text");
    press(Qt::Key_Escape);
    check("!fullscreen");
    if(!QFile::copy(TEST_IMAGE,opened))return 50;
    press(Qt::Key_F5);
    check("!emptyFolder&&names.length===1&&position===0&&current.name==='IMG 2.png'&&photo.ready");
    if(!QFile::rename(opened,dir.filePath("gone.png"))||
       !QFile::copy(TEST_IMAGE,gallery+"/IMG 1.png")||!QFile::copy(TEST_IMAGE,other))return 57;
    js("replacing=true;bridge.siblings(['IMG 1.png','IMG 4.png','IMG 10.png'],-1,1)");
    check("interactive&&hasSource&&names.length===2&&position===1&&current.name==='IMG 10.png'&&photo.ready");
    if(!QFile::rename(other,dir.filePath("gone10.png")))return 58;
    js("replacing=true;bridge.siblings(['IMG 1.png','IMG 4.png','IMG 20.png'],-1,2)");
    check("interactive&&hasSource&&names.length===1&&position===0&&current.name==='IMG 1.png'&&photo.ready");
    if(!QFile::rename(gallery+"/IMG 1.png",dir.filePath("gone1.png")))return 59;
    js("replacing=true;bridge.siblings(['IMG 4.png','IMG 20.png'],-1,0)");
    check("interactive&&emptyFolder&&!canEdit&&!hasSource&&!photo.key&&position===-1&&!names.length");
    provider->shutdown();
    return 0;
} catch (const std::exception& e) {
    qCritical()<<e.what();
    return 1;
}
