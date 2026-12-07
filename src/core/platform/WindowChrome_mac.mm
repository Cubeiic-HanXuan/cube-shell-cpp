// WindowChrome_mac.mm — macOS Cocoa 原生标题栏深浅色与无缝画布底色实现。

#ifdef __APPLE__

#import <Cocoa/Cocoa.h>

#include "WindowChrome.h"

#include <QApplication>
#include <QEvent>

#include <QGuiApplication>
#include <QObject>
#include <QPointer>
#include <QWidget>
#include <QWindow>

namespace cubeshell::WindowChrome {

namespace {

struct ChromeState {
    bool dark = true;
    QColor canvas = QColor(0x20, 0x21, 0x24);
    bool filterInstalled = false;
};

ChromeState &state()
{
    static ChromeState s;
    return s;
}

bool isNativeCocoaActive()
{
    return QGuiApplication::platformName() == QLatin1String("cocoa");
}

bool shouldStyleTopLevel(const QWidget *w)
{
    if (!w || !w->isWindow())
        return false;
    const Qt::WindowType type = w->windowType();
    // Popup / ToolTip / SplashScreen 等无标题栏瞬态浮层不改 NSWindow 外观属性。
    return type == Qt::Window || type == Qt::Dialog || type == Qt::Tool;
}

void applyCocoaWindow(QWindow *qwin, bool dark, const QColor &canvas)
{
    if (!qwin)
        return;
    const WId wid = qwin->winId();
    if (!wid)
        return;
    NSView *nsView = reinterpret_cast<NSView *>(wid);
    if (!nsView)
        return;
    NSWindow *nsWindow = [nsView window];
    if (!nsWindow)
        return;

    NSAppearanceName name = dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua;
    NSAppearance *appearance = [NSAppearance appearanceNamed:name];
    if (appearance)
        [nsWindow setAppearance:appearance];

    // 仅对带标题栏的标准窗口/对话框开启透明标题栏分割线并同步画布底色，
    // 让标题栏与标签栏/侧边栏连成同一块表面，同时保持内容区正常起始高度。
    if (([nsWindow styleMask] & NSWindowStyleMaskTitled) != 0) {
        [nsWindow setTitlebarAppearsTransparent:YES];
        if (canvas.isValid()) {
            NSColor *bg = [NSColor colorWithSRGBRed:canvas.redF()
                                              green:canvas.greenF()
                                               blue:canvas.blueF()
                                              alpha:1.0];
            [nsWindow setBackgroundColor:bg];
        }
    }
}

class WindowChromeFilter final : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Show || event->type() == QEvent::WinIdChange) {
            if (auto *w = qobject_cast<QWidget *>(watched)) {
                if (shouldStyleTopLevel(w))
                    applyToWindow(w);
            }
        }
        return QObject::eventFilter(watched, event);
    }
};

} // namespace

void applyToWindow(QWidget *window)
{
    if (!isNativeCocoaActive() || !shouldStyleTopLevel(window))
        return;
    // 只读已存在的 windowHandle()，绝不主动调 window->winId() 触发子控件原生化。
    QWindow *qwin = window->windowHandle();
    if (!qwin)
        return;
    const ChromeState &s = state();
    @autoreleasepool {
        applyCocoaWindow(qwin, s.dark, s.canvas);
    }
}

void syncApplication(QApplication *app, bool dark, const QColor &canvasColor)
{
    ChromeState &s = state();
    s.dark = dark;
    if (canvasColor.isValid())
        s.canvas = canvasColor;

    if (!app)
        return;

    if (!s.filterInstalled) {
        s.filterInstalled = true;
        app->installEventFilter(new WindowChromeFilter(app));
    }

    if (!isNativeCocoaActive())
        return;

    @autoreleasepool {
        NSAppearanceName name = s.dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua;
        NSAppearance *appearance = [NSAppearance appearanceNamed:name];
        if (appearance && NSApp != nil)
            [NSApp setAppearance:appearance];

        const auto widgets = QApplication::topLevelWidgets();
        for (QWidget *w : widgets) {
            if (shouldStyleTopLevel(w) && w->windowHandle())
                applyCocoaWindow(w->windowHandle(), s.dark, s.canvas);
        }
    }
}

bool isDarkChromeActive()
{
    return state().dark;
}

QColor activeCanvasColor()
{
    return state().canvas;
}

} // namespace cubeshell::WindowChrome

#endif // __APPLE__
