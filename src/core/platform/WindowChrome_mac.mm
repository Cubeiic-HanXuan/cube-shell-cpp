// WindowChrome_mac.mm — macOS Cocoa 原生标题栏深浅色与无缝画布底色实现。

#ifdef __APPLE__

#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>

#include "WindowChrome.h"

#include <QApplication>
#include <QEvent>

#include <QGuiApplication>
#include <QObject>
#include <QPointer>
#include <QWidget>
#include <QWindow>

#include <memory>

// Qt 6 macOS (QCocoaWindow) 在 QTabWidget 插入/调整标签页时会经由
// QTabBarPrivate::updateMacBorderMetrics() -> QCocoaWindow::registerContentBorderArea()
// -> QCocoaWindow::applyContentBorderThickness() -> QCocoaWindow::setWindowFlags()
// 将 NSWindow.titlebarAppearsTransparent 静默复位为 NO；一旦复位，AppKit 会立即
// 挂回带壁纸着色（Wallpaper Tinting）的 NSScrollPocket BackdropView，导致标题栏
// 变色（如深色壁纸下泛紫）并与其余三边画布色割裂。
// 此守卫通过 KVO 监测并在主队列异步恢复透明标题栏与画布底色，避免重入 AppKit
// 内部布局，同时在窗口关闭或 QWindow 销毁前安全注销观察者。
@interface CubeTitlebarChromeGuard : NSObject {
@public
    NSWindow *_window;
    BOOL _reapplying;
    BOOL _detached;
}
- (instancetype)initWithWindow:(NSWindow *)window;
- (void)detach;
@end

static const void *kChromeGuardAssocKey = &kChromeGuardAssocKey;
static void *kTitlebarTransparentKvoCtx = &kTitlebarTransparentKvoCtx;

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

void applyCanvasColor(NSWindow *nsWindow, const QColor &canvas)
{
    if (!nsWindow || !canvas.isValid())
        return;
    NSColor *bg = [NSColor colorWithSRGBRed:canvas.redF()
                                      green:canvas.greenF()
                                       blue:canvas.blueF()
                                      alpha:1.0];
    [nsWindow setBackgroundColor:bg];
}

} // namespace
} // namespace cubeshell::WindowChrome

@implementation CubeTitlebarChromeGuard

- (instancetype)initWithWindow:(NSWindow *)window
{
    self = [super init];
    if (self) {
        _window = window;
        _reapplying = NO;
        _detached = NO;
        [_window addObserver:self
                  forKeyPath:@"titlebarAppearsTransparent"
                     options:NSKeyValueObservingOptionNew
                     context:kTitlebarTransparentKvoCtx];
        [[NSNotificationCenter defaultCenter] addObserver:self
                                                 selector:@selector(handleWindowWillClose:)
                                                     name:NSWindowWillCloseNotification
                                                   object:_window];
    }
    return self;
}

- (void)handleWindowWillClose:(NSNotification *)note
{
    (void)note;
    [self detach];
}

- (void)detach
{
    if (_detached || !_window)
        return;
    _detached = YES;
    NSWindow *win = _window;
    _window = nil;
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    [win removeObserver:self
             forKeyPath:@"titlebarAppearsTransparent"
                context:kTitlebarTransparentKvoCtx];
    if (objc_getAssociatedObject(win, kChromeGuardAssocKey) == self)
        objc_setAssociatedObject(win, kChromeGuardAssocKey, nil, OBJC_ASSOCIATION_ASSIGN);
}

- (void)dealloc
{
    [self detach];
#if !__has_feature(objc_arc)
    [super dealloc];
#endif
}

- (void)observeValueForKeyPath:(NSString *)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id> *)change
                       context:(void *)context
{
    if (context != kTitlebarTransparentKvoCtx) {
        [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
        return;
    }
    if (_detached || _reapplying || !_window)
        return;
    NSNumber *val = change[NSKeyValueChangeNewKey];
    if (val && ![val boolValue]) {
#if !__has_feature(objc_arc)
        [self retain];
#endif
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!self->_detached && self->_window
                && ([self->_window styleMask] & NSWindowStyleMaskTitled) != 0) {
                self->_reapplying = YES;
                [self->_window setTitlebarAppearsTransparent:YES];
                cubeshell::WindowChrome::applyCanvasColor(
                    self->_window, cubeshell::WindowChrome::activeCanvasColor());
                self->_reapplying = NO;
            }
#if !__has_feature(objc_arc)
            [self release];
#endif
        });
    }
}

@end

namespace cubeshell::WindowChrome {

namespace {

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

void ensureTitlebarGuard(QWindow *qwin, NSWindow *nsWindow)
{
    if (!qwin || !nsWindow)
        return;
    if (objc_getAssociatedObject(nsWindow, kChromeGuardAssocKey) != nil)
        return;
    CubeTitlebarChromeGuard *guard = [[CubeTitlebarChromeGuard alloc] initWithWindow:nsWindow];
    objc_setAssociatedObject(nsWindow, kChromeGuardAssocKey, guard, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    // 用带自定义 release 删除器的 shared_ptr 持有 guard，确保无论 NSWindowWillCloseNotification
    // 还是 QWindow::destroyed 哪一个先触发，另一侧都绝不会触碰悬空指针。
#if !__has_feature(objc_arc)
    std::shared_ptr<CubeTitlebarChromeGuard> guardRef(
        guard, [](CubeTitlebarChromeGuard *g) { [g release]; });
    QObject::connect(qwin, &QObject::destroyed, [guardRef]() {
        [guardRef.get() detach];
    });
#else
    QObject::connect(qwin, &QObject::destroyed, [guard]() {
        [guard detach];
    });
#endif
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
        applyCanvasColor(nsWindow, canvas);
        ensureTitlebarGuard(qwin, nsWindow);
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
