#pragma once

// app_settings_keys.h — 主窗口与设置对话框共用的 QSettings 键。
//
// 这些开关既由主窗口读取（弹不弹确认框），又由「通用设置」页展示和修改；
// 两边各写一份字面量迟早会拼错，所以集中放在这里。
// 组织/应用名见 app/main.cpp 的 setOrganizationName / setApplicationName。

namespace cubeshell::app_settings {

// 关闭仍有活动连接的会话标签前是否确认（默认 true）。
inline constexpr char kConfirmCloseSession[] = "settings/confirm_close_session";
// 仍有活动会话时退出应用前是否确认（默认 true）。
inline constexpr char kConfirmQuit[] = "settings/confirm_quit";

// 主窗口布局记忆。
inline constexpr char kWindowGeometry[] = "window/geometry";       // saveGeometry()
inline constexpr char kWindowState[] = "window/state";             // QMainWindow::saveState()
inline constexpr char kMainSplitter[] = "window/main_splitter";    // 左栏 | 终端区

} // namespace cubeshell::app_settings
