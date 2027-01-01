#include "hdrbridge_version.h"
#include "workspace.h"
#include "fonts.h"
#include "window_placement.h"
#include "settings_migration.h"
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickView>
#include <QIcon>

class DesktopView final : public QQuickView {
public:
    std::atomic_bool screenDirty{true};
protected:
    bool nativeEvent(const QByteArray& type,void* message,qintptr* result) override {
        const auto msg=static_cast<MSG*>(message)->message;
        if(msg==WM_DISPLAYCHANGE || msg==WM_SETTINGCHANGE || msg==WM_ACTIVATE) {
            screenDirty=true;
            requestUpdate();
        }
        return QQuickView::nativeEvent(type,message,result);
    }
};

int main(int argc, char** argv) {
    qputenv("QSG_RHI_HDR", "scrgb");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickStyle::setStyle("Basic");
    QGuiApplication app(argc, argv);
    if(app.arguments()==QStringList{app.arguments().first(),"--post-install"}){
        const HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
        const bool launched=SUCCEEDED(hr)&&hdrbridge::app_update::relaunch_from_explorer_if_elevated();
        if(SUCCEEDED(hr))CoUninitialize();
        if(launched)return 0;
    }
    app.setApplicationVersion(HDRBRIDGE_VERSION_STRING);
    app.setOrganizationName("HDR Bridge");
    app.setApplicationName("HDR Bridge");
    QSettings settings;
    QSettings legacy(app.organizationName(),"Desktop"),beta(app.organizationName(),"Media Quick Beta");
    legacy.setFallbacksEnabled(false);
    beta.setFallbacksEnabled(false);
    quick::migrateSettings(settings,legacy,beta);
    quick::installFonts(app);
    Workspace workspace;
    DesktopView view;
    view.setTitle(app.applicationName());
    view.setIcon(QIcon(":/hdrbridge.ico"));
    view.setResizeMode(QQuickView::SizeRootObjectToView);
    auto images = new quick::Images;
    images->previewReady = [&](QString key, quick::Pixels pixels) {
        QMetaObject::invokeMethod(&workspace, [&,key,pixels]{
            workspace.acceptPreview(key, pixels);
        }, Qt::QueuedConnection);
    };
    workspace.attach(view.engine(),&view);
    view.engine()->addImageProvider("hdr", images);
    view.rootContext()->setContextProperty("bridge", &workspace);
    QObject::connect(&view, &QWindow::screenChanged, &view, [&] {
        view.screenDirty = true;
        view.update();
    });
    QObject::connect(&view, &QQuickWindow::beforeRendering, &view, [&, previousFormat = -1]() mutable {
        auto chain = view.swapChain();
        if (!chain || (!view.screenDirty.exchange(false) && previousFormat == chain->format())) return;
        previousFormat = chain->format();
        const bool linear = previousFormat == QRhiSwapChain::HDRExtendedSrgbLinear;
        const auto info = chain->hdrInfo();
        qInfo() << "Swap chain" << previousFormat << "scRGB" << linear << info;
        const auto white = linear ? info.sdrWhiteLevel : 80.f;
        QMetaObject::invokeMethod(&workspace, [&,linear,white]{ workspace.setHdr(linear,white); }, Qt::QueuedConnection);
    }, Qt::DirectConnection);
    const auto path=Workspace::viewerFile(app.arguments());
    const bool viewer=!path.isEmpty();
    if(viewer)view.setInitialProperties({{"firstPath",path}});
    view.setSource(QUrl(viewer?"qrc:/ui/Viewer.qml":"qrc:/ui/Main.qml"));
    if (view.status() != QQuickView::Ready) return 1;
    quick::WindowPlacement placement(view,viewer);
    placement.show(view.initialSize());
    const bool updates=!qEnvironmentVariableIsSet("HDRBRIDGE_SKIP_UPDATES");
    if(updates)workspace.updates()->begin(&view,viewer);
    QObject::connect(&workspace,&Workspace::singleEditing,&view,[&](const QString& name){
        placement.enterWorkspace(true);
        view.setTitle(name+" — HDR Bridge");
    });
    QObject::connect(&workspace,&Workspace::promoted,&view,[&]{
        placement.enterWorkspace();
        view.setTitle(app.applicationName());
        if(updates)workspace.updates()->startChecks();
    });
    QObject::connect(&workspace,&Workspace::returnedToViewer,&view,[&]{
        placement.returnToViewer();
    });
    const int result=app.exec();
    placement.save();
    images->shutdown();
    return result;
}
