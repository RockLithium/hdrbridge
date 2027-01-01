#pragma once

#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QWindow>
#include <algorithm>
#include <windows.h>

namespace quick {

// Qt restores the normal rectangle before maximizing on the way out of
// FullScreen. Keep a maximized HWND zoomed and change only its decoration
// and bounds, leaving its saved normal placement alone.
class PreviewFullscreen {
    LONG_PTR decorations = 0;
    RECT maximized{}, previousWorkArea{};
    UINT previousDpi=0;
    bool wasMaximized = false;
    bool active = false;

    static bool resize(HWND hwnd, LONG_PTR style, const RECT& bounds) {
        const auto old = SetWindowLongPtrW(hwnd, GWL_STYLE, style);
        if (!old) return false;
        if (SetWindowPos(hwnd, nullptr, bounds.left, bounds.top,
                         bounds.right - bounds.left, bounds.bottom - bounds.top,
                         SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE)) return true;
        SetWindowLongPtrW(hwnd, GWL_STYLE, old);
        return false;
    }

public:
    // The shell can constrain a resize to the work area. Verify the actual client
    // rectangle in physical pixels once the window state change has settled.
    void ensureCoverage(QWindow& window) const {
        if (!active || !window.isVisible() || QGuiApplication::platformName()!="windows") return;
        const auto hwnd=reinterpret_cast<HWND>(window.winId());
        MONITORINFO screen{sizeof(screen)};
        RECT client{};
        if (IsIconic(hwnd) || !GetClientRect(hwnd,&client) ||
            !GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&screen)) return;
        MapWindowPoints(hwnd,nullptr,reinterpret_cast<POINT*>(&client),2);
        const auto style=GetWindowLongPtrW(hwnd,GWL_STYLE);
        const auto frameless=style & ~(WS_CAPTION|WS_THICKFRAME);
        if (style!=frameless || !EqualRect(&client,&screen.rcMonitor))
            resize(hwnd,frameless,screen.rcMonitor);
    }

    void set(QWindow& window, bool enter) {
        active=enter;
        const auto hwnd = reinterpret_cast<HWND>(window.winId());
        const auto style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        if (enter) {
            wasMaximized = IsZoomed(hwnd);
            if (wasMaximized) {
                MONITORINFO screen{sizeof(screen)};
                const auto border = style & (WS_CAPTION | WS_THICKFRAME);
                if (border && GetWindowRect(hwnd, &maximized) &&
                    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &screen) &&
                    resize(hwnd, style & ~border, screen.rcMonitor)) {
                    previousWorkArea=screen.rcWork;
                    previousDpi=GetDpiForWindow(hwnd);
                    decorations = border;
                    return;
                }
            }
            window.showFullScreen();
        } else if (wasMaximized) {
            MONITORINFO screen{sizeof(screen)};
            const auto dpi=GetDpiForWindow(hwnd);
            if (decorations && GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&screen) &&
                (!EqualRect(&screen.rcWork,&previousWorkArea) || dpi!=previousDpi)) {
                maximized=screen.rcWork;
                const auto padding=GetSystemMetricsForDpi(SM_CXPADDEDBORDER,dpi);
                InflateRect(&maximized,GetSystemMetricsForDpi(SM_CXFRAME,dpi)+padding,
                                       GetSystemMetricsForDpi(SM_CYFRAME,dpi)+padding);
            }
            const bool restored = decorations && resize(hwnd, style | decorations, maximized);
            if (!restored) {
                if (decorations) SetWindowLongPtrW(hwnd, GWL_STYLE, style | decorations);
                window.showMaximized();
            }
            decorations = 0;
        } else {
            window.showNormal();
        }
    }
};

class WindowPlacement : public QObject {
    QWindow& window;
    bool viewer;
    QString group() const { return viewer ? "viewerWindow" : "window"; }
    QString screenName;
    QRect normal, viewerNormal;
    bool viewerMaximized=false, temporary=false;
    bool maximized = true;

    void capture() {
        const auto visibility = window.visibility();
        if (temporary || (visibility != QWindow::Windowed && visibility != QWindow::Maximized)) return;
        auto screen = window.screen();
        if (!screen) return;
        screenName = screen->name();
        maximized = visibility == QWindow::Maximized;
        if (!maximized)
            normal = window.geometry().translated(-screen->availableGeometry().topLeft());
    }

public:
    explicit WindowPlacement(QWindow& view,bool standalone=false) : window(view),viewer(standalone) {}

    void enterWorkspace(bool single=false) {
        if(!viewer)return;
        if(temporary){
            temporary=false;
            viewer=false;
            capture();
            return;
        }
        capture();
        save();
        viewerNormal=normal;
        viewerMaximized=maximized;
        temporary=single;
        viewer=single;
        const auto screen=window.screen();
        if(!screen)return;
        const auto area=screen->availableGeometry().marginsRemoved(window.frameMargins());
        const auto minimum=QSize(1000,650).boundedTo(area.size());
        window.setMinimumSize(minimum);
        if(!maximized) {
            QRect bounds=window.geometry();
            bounds.setSize(bounds.size().expandedTo(minimum).boundedTo(area.size()));
            bounds.moveLeft(std::clamp(bounds.left(),area.left(),area.right()-bounds.width()+1));
            bounds.moveTop(std::clamp(bounds.top(),area.top(),area.bottom()-bounds.height()+1));
            window.setGeometry(bounds);
        }
        capture();
    }

    void returnToViewer() {
        if(!temporary)return;
        temporary=false;
        const auto screen=window.screen();
        if(!screen)return;
        const auto workArea=screen->availableGeometry();
        const auto area=workArea.marginsRemoved(window.frameMargins());
        window.setMinimumSize(QSize(440,300).boundedTo(area.size()));
        if(window.visibility()==QWindow::Maximized&&!viewerMaximized)window.showNormal();
        if(viewerNormal.isValid()&&window.visibility()==QWindow::Windowed){
            auto bounds=viewerNormal.translated(workArea.topLeft());
            bounds.setSize(bounds.size().expandedTo(window.minimumSize()).boundedTo(area.size()));
            bounds.moveLeft(std::clamp(bounds.left(),area.left(),area.right()-bounds.width()+1));
            bounds.moveTop(std::clamp(bounds.top(),area.top(),area.bottom()-bounds.height()+1));
            window.setGeometry(bounds);
        }
        normal=viewerNormal;
        if(viewerMaximized)window.showMaximized();
        capture();
    }

    void show(QSize initialSize) {
        QSettings settings;
        settings.beginGroup(group());
        const auto previousScreen = settings.value("screen").toString();
        for (auto screen : QGuiApplication::screens()) {
            if (screen->name() == previousScreen) {
                window.setScreen(screen);
                break;
            }
        }
        window.create();
        const auto screen = window.screen();
        if (!screen) { window.resize(initialSize); window.show(); return; }
        screenName = screen->name();
        const auto workArea = screen->availableGeometry();
        const auto clientArea = workArea.marginsRemoved(window.frameMargins());
        window.setMinimumSize((viewer?QSize(440,300):QSize(1000,650)).boundedTo(clientArea.size()));
        normal = settings.value("normal").toRect();
        const auto size = (normal.isValid() ? normal.size() : initialSize)
                              .expandedTo(window.minimumSize()).boundedTo(clientArea.size());
        QRect bounds(QPoint{}, size);
        if (normal.isValid() && screenName == previousScreen) {
            const auto pos = normal.topLeft() + workArea.topLeft();
            bounds.moveTo(std::clamp(pos.x(), clientArea.left(), clientArea.right() - size.width() + 1),
                          std::clamp(pos.y(), clientArea.top(), clientArea.bottom() - size.height() + 1));
        } else {
            bounds.moveCenter(clientArea.center());
        }
        normal = bounds.translated(-workArea.topLeft());
        window.setGeometry(bounds);
        maximized = settings.value("maximized", !viewer).toBool();
        if (maximized) window.showMaximized();
        else window.showNormal();

        // A resize can arrive before the new window state during maximize or F11.
        for (auto signal : {&QWindow::xChanged, &QWindow::yChanged, &QWindow::widthChanged, &QWindow::heightChanged})
            connect(&window, signal, this, &WindowPlacement::capture, Qt::QueuedConnection);
        connect(&window, &QWindow::visibilityChanged, this, &WindowPlacement::capture, Qt::QueuedConnection);
        connect(&window, &QWindow::screenChanged, this, &WindowPlacement::capture, Qt::QueuedConnection);
    }

    void save() const {
        QSettings settings;
        settings.beginGroup(group());
        settings.setValue("screen", screenName);
        settings.setValue("normal", normal);
        settings.setValue("maximized", maximized);
    }
};

} // namespace quick
