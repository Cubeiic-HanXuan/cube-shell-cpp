#pragma once

// WindowChrome.h — 原生窗口标题栏深浅色与画布底色同步。
//
// 解决桌面端“应用切到深色主题，系统标题栏却仍是刺眼的亮白色（或反之）”以及
// 标题栏与下方标签栏底色割裂的问题：
//   - macOS (Cocoa): 同步 NSApp / NSWindow 的 NSAppearance (DarkAqua / Aqua)，
//     开启 titlebarAppearsTransparent 并将 NSWindow.backgroundColor 设为当前
//     主题 canvas 底色，使红绿灯所在标题栏与下方标签栏/工具栏融为一体，且不侵入
//     内容区布局坐标（红绿灯不会压住左侧工具栏或标签页）。
//   - Windows (DWM): 通过 dwmapi 设置 DWMWA_USE_IMMERSIVE_DARK_MODE 与
//     DWMWA_CAPTION_COLOR（Windows 11+），让原生标题栏跟随主题变暗/变亮。
//   - 其他平台 / 离屏测试 (offscreen/minimal) / 鸿蒙: 安全空操作。

#include <QColor>

class QApplication;
class QWidget;

namespace cubeshell::WindowChrome {

// 同步全局外观并刷新所有已创建的顶层窗口；首次调用时在 app 上安装顶层窗口
// Show 事件监听，使之后新弹出的对话框/窗口也自动获得同款原生标题栏。
void syncApplication(QApplication *app, bool dark, const QColor &canvasColor);

// 对单个顶层窗口应用当前缓存的原生标题栏外观（仅在窗口已有原生句柄时生效）。
void applyToWindow(QWidget *window);

// 查询最近一次通过 syncApplication 设定的深浅色与标题栏画布底色（供测试/诊断）。
bool isDarkChromeActive();
QColor activeCanvasColor();

} // namespace cubeshell::WindowChrome
