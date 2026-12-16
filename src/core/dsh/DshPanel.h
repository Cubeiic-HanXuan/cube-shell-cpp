#pragma once

// DshPanel.h — DeepSeek Harness 管理面板（多 Tab 容器）。
//
// 作为一个标签页打开（与 ClaudeCodePanel 同款，见 MainWindow::showDshPanel）。
// 自包含：面板持有自己的 DshManager，各子页共用它。
//
// Tab 组成（与 Claude Code 面板的多页形态对齐，但按 dsh 的真实能力取舍）：
//   * 状态   —— 运行状态/版本/启停/Web 与 CLI 入口/运行日志
//   * 插件   —— profile 的插件安装与卸载（dsh 的核心概念是「一切皆插件」）
//   * 会话   —— 历史会话搜索、继续对话与删除
//   * 设置   —— Profile / Home 的 cordis.patch.yml
//
// Tab 切换时才刷新当前页（懒加载），与 ClaudeCodePanel::onTabChanged 一致。
//
// dsh web 以浏览器界面为交互主体，本面板只做生命周期与配置管理；「打开 Web 界面」
// 用 QDesktopServices::openUrl 调系统浏览器（不内嵌 WebEngine，见设计说明）。

#include <QWidget>

#include "dsh/DshManager.h"

class QAction;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QToolButton;

namespace cubeshell {

class DshPluginPanel;
class DshSessionPanel;
class DshSettingsPanel;

class DshPanel : public QWidget {
    Q_OBJECT
public:
    explicit DshPanel(QWidget *parent = nullptr);
    bool confirmClose();

signals:
    // 请求在本机终端运行 dsh CLI（命令由面板按 模式/任务 构造，或由会话页构造
    // 的 --resume 命令）。主窗口接到后新开一个本机 PTY 终端并发送该命令。
    // workingDir：终端的启动目录，空=用默认目录。恢复会话时给会话原本的工作
    // 目录，让 agent 的文件操作落在对的项目上（与能否找到会话无关）。
    void openCliRequested(const QString &command, const QString &workingDir);

private slots:
    void onStartClicked();
    void onStopClicked();
    void onRestartClicked();
    void onOpenWebClicked();
    void onInstallGlobalClicked();
    void onUpdateClicked();
    void onCheckUpdateClicked();
    void onRefreshEnvClicked();
    void onClearLogClicked();
    void onOpenCliClicked();
    void onCliModeChanged(int index);
    void onTabChanged(int index);

    // --- DshManager 信号 ---
    void onStatusChanged(cubeshell::DshManager::Status status);
    void onStarted(qint64 pid);
    void onStopped(int exitCode);
    void onWebReady(const QString &url);
    void onLogLine(const QString &line);
    void onError(const QString &message);
    void onInstallLog(const QString &line);
    void onInstallFinished(bool ok, const QString &message);
    void onLatestVersionChecked(bool ok, const QString &latestVersion);
    void onEnvironmentDetected(const cubeshell::DshManager::Environment &env);

private:
    void buildUi();
    QWidget *buildStatusTab();   // 「状态」页内容（原单页面板的全部内容）
    // 按钮 / Tab 栏 / 下拉框设为手指光标（与 ClaudeCodePanel::setupCursors 同源）。
    // 在各子页构建完成后调用一次，findChildren 会递归覆盖所有 Tab 内的控件。
    void setupCursors();
    void loadSettings();
    void saveSettings();
    void prepareWebLaunch();
    // 发起异步环境检测（不阻塞 UI）；结果到达走 onEnvironmentDetected。
    void refreshEnvironment();
    void updateStatusUi();       // 按当前 status 刷新状态灯/按钮可用性
    void refreshVersionUi();     // 按 已装/最新 版本刷新版本行与安装/更新按钮
    void showEnvironment();
    void chooseProject();
    void appendLog(const QString &text);

    DshManager *m_manager = nullptr; // owned（作为子对象）
    bool m_envDetecting = false;     // 环境检测在途（此时 m_envOk 尚不可信）
    DshManager::Environment m_env;
    QString m_latestVersion;         // 查询到的 latest 版本（空=未查询/查询失败）
    bool m_openWhenReady = false;

    // Tab 容器与各子页
    QTabWidget *m_tabWidget = nullptr;
    DshPluginPanel *m_pluginPanel = nullptr;
    DshSessionPanel *m_sessionPanel = nullptr;
    DshSettingsPanel *m_settingsPanel = nullptr;

    // 运行状态区
    QLabel *m_statusDot = nullptr;
    QLabel *m_statusText = nullptr;
    QLabel *m_pidLabel = nullptr;
    QLabel *m_urlLabel = nullptr;
    QLabel *m_envLabel = nullptr;
    QLabel *m_versionLabel = nullptr; // 已装/最新版本
    // 监听配置区
    QLineEdit *m_hostEdit = nullptr;
    QSpinBox *m_portSpin = nullptr;
    QLineEdit *m_project = nullptr;
    QCheckBox *m_autoOpen = nullptr;
    // CLI 区（与监听配置同一分组）
    QComboBox *m_cliModeCombo = nullptr;
    QLineEdit *m_cliTaskEdit = nullptr;
    QPushButton *m_openCliBtn = nullptr;
    // 操作按钮（主操作组 + Web/CLI + 溢出「更多 ▾」菜单）
    QPushButton *m_startBtn = nullptr;
    QPushButton *m_stopBtn = nullptr;
    QPushButton *m_restartBtn = nullptr;
    QToolButton *m_moreBtn = nullptr;
    QAction *m_installAction = nullptr;
    QAction *m_updateAction = nullptr;
    QAction *m_checkUpdateAction = nullptr;
    QAction *m_refreshEnvAction = nullptr;
    // 日志
    QPlainTextEdit *m_logView = nullptr;
    QPushButton *m_clearLogBtn = nullptr;
};

} // namespace cubeshell
