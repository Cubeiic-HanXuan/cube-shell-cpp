// WindowChrome.cpp — 非 macOS 平台（Windows DWM / Linux / 鸿蒙）原生标题栏同步实现。

#ifndef __APPLE__

#include "WindowChrome.h"

#include <QApplication>
#include <QEvent>
#include <QGuiApplication>
#include <QObject>
#include <QWidget>
#include <QWindow>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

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

bool shouldStyleTopLevel(const QWidget *w)
{
    if (!w || !w->isWindow())
        return false;
    const Qt::WindowType type = w->windowType();
    return type == Qt::Window || type == Qt::Dialog || type == Qt::Tool;
}

#ifdef Q_OS_WIN
void applyWin32Window(QWindow *qwin, bool dark, const QColor &canvas)
{
    if (!qwin || QGuiApplication::platformName() != QLatin1String("windows"))
        return;
    const HWND hwnd = reinterpret_cast<HWND>(qwin->winId());
    if (!hwnd)
        return;

    using DwmSetWindowAttributeFn = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
    static const DwmSetWindowAttributeFn setAttr = []() -> DwmSetWindowAttributeFn {
        HMODULE dwm = GetModuleHandleW(L"dwmapi.dll");
        if (!dwm)
            dwm = LoadLibraryW(L"dwmapi.dll");
        return dwm ? reinterpret_cast<DwmSetWindowAttributeFn>(
                         GetProcAddress(dwm, "DwmSetWindowAttribute"))
                   : nullptr;
    }();
    if (!setAttr)
        return;

    const BOOL useDark = dark ? TRUE : FALSE;
    // Windows 10 2004+ / Windows 11 使用属性 20；更早的 Win10 1809/1903 使用 19。
    constexpr DWORD kDwmUseImmersiveDarkMode = 20;
    constexpr DWORD kDwmUseImmersiveDarkModeLegacy = 19;
    if (FAILED(setAttr(hwnd, kDwmUseImmersiveDarkMode, &useDark, sizeof(useDark))))
        setAttr(hwnd, kDwmUseImmersiveDarkModeLegacy, &useDark, sizeof(useDark));

    // Windows 11 Build 22000+ 支持 DWMWA_CAPTION_COLOR (35)，将标题栏染为画布同色；
    // 低版本系统不支持该枚举值时静默返回错误码，无任何副作用。
    if (canvas.isValid()) {
        constexpr DWORD kDwmCaptionColor = 35;
        const COLORREF colorRef = RGB(canvas.red(), canvas.green(), canvas.blue());
        setAttr(hwnd, kDwmCaptionColor, &colorRef, sizeof(colorRef));
    }
}
#endif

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
    if (!shouldStyleTopLevel(window))
        return;
    QWindow *qwin = window->windowHandle();
    if (!qwin)
        return;
#ifdef Q_OS_WIN
    const ChromeState &s = state();
    applyWin32Window(qwin, s.dark, s.canvas);
#else
    Q_UNUSED(qwin);
#endif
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

#ifdef Q_OS_WIN
    const auto widgets = QApplication::topLevelWidgets();
    for (QWidget *w : widgets) {
        if (shouldStyleTopLevel(w) && w->windowHandle())
            applyWin32Window(w->windowHandle(), s.dark, s.canvas);
    }
#endif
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

#endif // !__APPLE__
