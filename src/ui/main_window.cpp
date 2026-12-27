#include "main_window.h"
#include "widgets/ManagerPage.h"
#include "widgets/LiveUiText.h"
#include "widgets/MessageLabel.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QCheckBox>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>
#include <utility>

#include "add_device_dialog.h"
#include "app_settings_keys.h"
#include "device_list_widget.h"
#include "local_file_browser_widget.h"
#include "sftp_browser_widget.h"
#include "ssh_session_tab.h"
#include "ssh_terminal_widget.h"
#include "status_box_item.h"
#include "terminal_command_suggest.h"
#include "terminal_tab_widget.h"
#include "dialogs/AboutDialog.h"
#include "dialogs/AddTunnelDialog.h"
#ifdef CUBESHELL_WITH_LOCALPROC
#include "dialogs/DockerManagerDialog.h"
#include "dialogs/DockerSoftDialog.h"
#include "dialogs/KubeManagerDialog.h"
#include "dialogs/NginxManagerDialog.h"
#endif
#include "dialogs/LinuxCommandsDialog.h"
#include "dialogs/ProcessManagerDialog.h"
#ifdef CUBESHELL_WITH_LOCALPROC
#include "dialogs/NatDialog.h"
#include "forwarder/FrpManager.h"
#endif
#include "dialogs/SettingsDialog.h"
#include "dialogs/TunnelConfigWidget.h"

#include "config/GlobalState.h"
#include "config/SecretMigration.h"
#include "ai/AiChatPanel.h"
#include "ai/CommandConfirmDialog.h"
#include "ai/ServerProfileBuilder.h"
#include "ai/AiChatWorker.h"
#include "ai/SshAiAgent.h"
#include "ai/TerminalExecutor.h"
#include "claude_code/ClaudeCodePanel.h"
#ifdef CUBESHELL_WITH_LOCALPROC
#include "docker/DockerManager.h"
#include "kube/KubeManager.h"
#include "nginx/NginxManager.h"
#include "dsh/DshPanel.h"
#include "codex/CodexPanel.h"
#endif
#include "hermes/HermesPanel.h"
#include "ssh/CommandExecutor.h"
#include "ssh/SshBridge.h"
#include "ssh/RemoteMonitor.h"
#include "ssh/TunnelPool.h"
#include "update/UpdateChecker.h"
#include "url_dispatch/BastionClient.h"
#include "url_dispatch/UrlHandler.h"
#ifdef CUBESHELL_WITH_RDP
#include "rdp/RdpPanel.h"
#endif
#ifdef CUBESHELL_WITH_SERIAL
#include "serial_terminal_widget.h"
#include "dialogs/SerialConnectDialog.h"
#endif
// TCP/Telnet：无条件编译（Qt6::Network 是顶层必需组件，鸿蒙上同样可用）。
#include "net_terminal_widget.h"
#include "dialogs/NetConnectDialog.h"
#ifdef Q_OS_MACOS
#include "platform/FinderIntegration.h"
#endif
#ifdef Q_OS_WIN
#include "platform/WindowsIntegration.h"
#endif

#include "qtermwidget.h"
#include "Session.h"
#include "Emulation.h"
#include "terminal_theme_util.h"
#include "util/DesignTokens.h"
#include "util/UiIcons.h"

#include "config/snippets_store.h"
#include "dialogs/SnippetsDialog.h"
#include "dialogs/SshKeyManagerDialog.h"

namespace cubeshell {

namespace {
// The page owns its caption across tab moves and splits. Hostnames and directory
// suffixes remain literal even when they happen to match a catalog entry.
struct TabCaption {
    i18n::Message base;
    QString suffix;
    bool disconnected = false;
    QString text() const {
        return (disconnected ? MainWindow::tr("[断开] ") : QString())
            + base.render(MainWindow::staticMetaObject) + suffix;
    }
};
constexpr char kTabCaption[] = "cubeTabCaption";

int addCaptionedTab(QTabWidget *tabs, QWidget *page, const TabCaption &caption)
{
    page->setProperty(kTabCaption, QVariant::fromValue(caption));
    return tabs->addTab(page, caption.text());
}

// Windows Terminal 风格标签页 QSS（主题自适应）。
// 参考样式：深色条形栏 + 圆角“悬浮”标签，激活标签比栏更亮、底部与终端内容
// 无缝衔接，非激活标签融入栏内、hover 时微微抬升。与 qdarktheme 默认的
// “透明选中 + 蓝色下划线”不同，这里改为实心浅色块 + 圆角。
// 颜色取自设计变量（当前应用调色板），切主题时由 updatePaneHighlight 重建。
QString windowsTerminalTabStyle()
{
    const theme::Tokens t = theme::tokens();
    const QString bar = theme::css(t.canvas);            // 标签栏底色（与窗口一致，标签“浮”在上面）
    const QString active = theme::css(t.surface);        // 激活标签实心色（比栏亮）
    const QString hover = theme::css(t.raised);          // 非激活标签 hover 抬升色
    const QString textActive = theme::css(t.text);       // 激活标签文字
    const QString textIdle = theme::css(t.muted);        // 非激活标签文字
    const QString textDisabled = theme::css(t.disabled); // 滚动按钮到尽头（不可再切换）时的箭头色

    // 说明：
    //  - pane 去边框：激活标签底部与终端内容连为一体（Windows Terminal 的“连通”感）
    //  - tab 顶部圆角 6px、底部直角，上下 margin 让标签“浮”离栏底
    //  - 选中：实心浅色块、无边框/无下划线（覆盖 qdarktheme 的蓝色下划线）
    return QStringLiteral(
               "QTabWidget::pane {"
               "    border: none;"
               "    top: 0px;"
               "    background-color: %2;"
               "}"
               "QTabWidget::tab-bar { left: 0px; }"
               "QTabBar {"
               "    qproperty-drawBase: 0;"
               "    background-color: %1;"
               "    border: none;"
               "}"
               "QTabBar::tab:top {"
               "    background-color: transparent;"
               "    color: %5;"
               "    border: none;"
               "    border-top-left-radius: 6px;"
               "    border-top-right-radius: 6px;"
               "    border-bottom-left-radius: 0px;"
               "    border-bottom-right-radius: 0px;"
               "    padding: 4px 10px;"
               "    margin-top: 2px;"
               "    margin-bottom: 0px;"
               "    margin-left: 1px;"
               "    margin-right: 0px;"
               "}"
               "QTabBar::tab:top:selected {"
               "    background-color: %2;"
               "    color: %4;"
               "}"
               "QTabBar::tab:top:!selected:hover {"
               "    background-color: %3;"
               "    color: %4;"
               "}"
               // 溢出时的左右滚动按钮：必须不透明，盖住滑到其下的标签（否则深色
               // 主题下按钮背景透明，被遮住标签的状态点会透过按钮显示，看着像重合）。
               // 用标签栏底色填充，让滚动按钮区与标签栏融为一体、仿佛接在最后标签后。
               // 可切换方向箭头用亮色，到尽头（disabled，不可再切换）箭头变暗以区分。
               "QTabBar QToolButton {"
               "    background-color: %1;"
               "    color: %4;"
               "    border: none;"
               "}"
               "QTabBar QToolButton:hover {"
               "    background-color: %3;"
               "}"
               "QTabBar QToolButton:disabled {"
               "    color: %6;"
               "}")
        .arg(bar, active, hover, textActive, textIdle, textDisabled);
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    loadRecentDevices();
    setupUi();
    setupMenus();
    setupToolbar();
    setupStatusBar();
    setupShortcuts();
    setupAiDock();
    setupTunnels();
    setupBastion();
    loadDevices();
    refreshDashboard();
    // 放在 loadDevices 之后：要等密码迁移跑完（它会重写整张密码表），也要覆盖
    // 「没找到配置文件」那条提前返回的路径——全局代理口令不属于任何设备，
    // 没有 devices.json 时它照样可能存在。隧道是懒建连（setupTunnels 只装
    // resolver），所以排在它后面也不迟。
    publishGlobalProxyPassword();
    // 全部控件（含 dock / 工具栏）建好之后再恢复上次的窗口布局。
    restoreWindowState();
    i18n::bind(this, [this] {
        updateDeviceListStatus();
        updateBroadcastMarkers();
        updateWindowTitle();
        refreshPaneIndicators();
        refreshDashboard();
    });
    // 标签栏与首页卡片 QSS 按当前主题取色，切主题后重建。
    theme::onThemeChanged(this, [this]() {
        updatePaneHighlight();
        refreshDashboard();
    });
}

MainWindow::~MainWindow()
{
    // 置位析构标志：~QWidget 删子对象时各 tab 的 destroyed lambda 会检查它，
    // 避免在 hash 销毁中状态下访问 m_aiAgents（退出时 hash 随本对象整体销毁）。
    m_destroying = true;
    bindMonitorToTab(nullptr); // 子标签析构前撤销回调，避免访问已析构的监控订阅成员。
    const auto agents = m_aiAgents.values();
    m_aiAgents.clear();
    qDeleteAll(agents); // stop workers before their tabs/executors are destroyed
    if (m_plainChatWorker) m_plainChatWorker->stop();
    if (m_processManagerDialog)
        m_processManagerDialog->setClient(nullptr);
#ifdef CUBESHELL_WITH_LOCALPROC
    // Join manager jobs while the source sessions/executors still exist.
    for (auto *executor : findChildren<CommandExecutor *>())
        if (executor->property("managerExecutor").toBool())
            executor->cancel();
    delete m_dockerManager;
    m_dockerManager = nullptr;
    delete m_dockerCatalogManager;
    m_dockerCatalogManager = nullptr;
    delete m_kubeManager;
    m_kubeManager = nullptr;
    delete m_nginxManager;
    m_nginxManager = nullptr;
#endif
}

// ---------------------------------------------------------------------------
// UI 搭建
// ---------------------------------------------------------------------------

// 对应Python: cube-shell.py::MainWindow.__init__（主窗组装部分）
void MainWindow::setupUi()
{
    // 默认 1370x777（对应Python: ui/main.py）；上次的几何由 restoreWindowState 覆盖。
    // 标题由 updateWindowTitle 维护（当前会话名 + 应用名），不再留空——空标题在
    // 任务栏和窗口切换器里认不出连的是哪台主机。
    resize(1370, 777);

    m_deviceList = new DeviceListWidget(this);

    // 首个 pane 常驻（承载首页），后续 pane 由 splitTab 按需创建。
    TerminalTabWidget *firstPane = createPane();

    // 首页：固定在首个 pane 的 index 0，单色线性首页图标 + “首页”标题。
    m_homePage = createHomePage();
    firstPane->addTab(m_homePage, QString());
    i18n::bind(m_homePage, [this, firstPane] {
        firstPane->setTabText(firstPane->indexOf(m_homePage), tr("首页"));
    });
    firstPane->setTabIcon(0, uiicon::icon(uiicon::Icon::Home, uiicon::Role::Muted));
    firstPane->setCurrentIndex(0);

    // 分屏容器：顶层 splitter，子控件可以是 pane 或嵌套的子 splitter。
    // 嵌套让水平/垂直可以自由混排（如左侧一个终端，右侧上下再分两个）。
    m_termSplitter = new QSplitter(Qt::Horizontal, this);
    m_termSplitter->setChildrenCollapsible(false);
    m_termSplitter->addWidget(firstPane);

    // 左栏：未连接时显示设备列表；连接后文件浏览器替换设备列表，
    // 设备控件仅保留底部两个复选框（跟随终端目录/远程监控）。
    // 对应Python: 连接成功后左侧 treeWidget 改展示 SFTP/本地文件目录
    m_browserStack = new QStackedWidget(this);
    m_browserStack->setVisible(false);

    m_leftSplitter = new QSplitter(Qt::Vertical, this);
    m_leftSplitter->addWidget(m_browserStack);
    m_leftSplitter->addWidget(m_deviceList);
    m_leftSplitter->setStretchFactor(0, 1);
    m_leftSplitter->setStretchFactor(1, 0);
    m_leftSplitter->setChildrenCollapsible(false);

    // 左栏顶部的「文件 | 设备」切换条。连接后左栏默认让给文件树，以前想再连
    // 一台必须先切回首页标签；现在点「设备」就地换回设备列表，连上后自动回到文件。
    m_leftSwitcher = new QWidget(this);
    m_leftSwitcher->setObjectName(QStringLiteral("leftSwitcher"));
    auto *switchLayout = new QHBoxLayout(m_leftSwitcher);
    switchLayout->setContentsMargins(4, 4, 4, 4);
    switchLayout->setSpacing(4);
    const auto makeSwitchButton = [this](const char *key, const char *objName) {
        auto *btn = new QToolButton(m_leftSwitcher);
        btn->setObjectName(QLatin1String(objName));
        i18n::bind(btn, [btn, key] { btn->setText(tr(key)); });
        btn->setCheckable(true);
        btn->setAutoExclusive(true);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        return btn;
    };
    m_leftFilesButton = makeSwitchButton(QT_TR_NOOP("文件"), "leftSwitchFiles");
    m_leftDevicesButton = makeSwitchButton(QT_TR_NOOP("设备"), "leftSwitchDevices");
    m_leftFilesButton->setChecked(true);
    switchLayout->addWidget(m_leftFilesButton);
    switchLayout->addWidget(m_leftDevicesButton);
    theme::bindStyle(m_leftSwitcher, [](const theme::Tokens &t) {
        return QStringLiteral(
                   "QToolButton { border: 1px solid %1; border-radius: %2px; padding: 3px 8px;"
                   " background: transparent; color: %3; }"
                   "QToolButton:hover { background: %4; }"
                   "QToolButton:checked { background: %5; border-color: %6; color: %7; }")
            .arg(theme::css(t.border))
            .arg(theme::radius::sm)
            .arg(theme::css(t.muted), theme::css(t.raised), theme::css(t.accentSoft),
                 theme::css(t.accent), theme::css(t.text));
    });
    m_leftSwitcher->setVisible(false);
    connect(m_leftFilesButton, &QToolButton::clicked, this,
            [this]() { setLeftShowDevices(false); });
    connect(m_leftDevicesButton, &QToolButton::clicked, this,
            [this]() { setLeftShowDevices(true); });

    auto *leftColumn = new QWidget(this);
    auto *leftLayout = new QVBoxLayout(leftColumn);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(0);
    leftLayout->addWidget(m_leftSwitcher);
    leftLayout->addWidget(m_leftSplitter, 1);

    m_splitter = new QSplitter(this);
    m_splitter->addWidget(leftColumn);
    m_splitter->addWidget(m_termSplitter);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setSizes({280, 1090});   // 对应Python: splitter_3.setSizes([280, 1090])
    setCentralWidget(m_splitter);

    connect(m_deviceList, &DeviceListWidget::activated, this,
            [this](const DeviceEntry &device) {
        // 从「设备」页连出去之后这趟绕路就结束了：左栏回到文件，
        // 新会话的文件树一挂上就能看到。
        m_leftShowDevices = false;
        openSshSession(device);
    });
#ifdef CUBESHELL_WITH_LOCALPTY
    connect(m_deviceList, &DeviceListWidget::localTerminalRequested,
            this, &MainWindow::openLocalTerminal);
#endif
    connect(m_deviceList, &DeviceListWidget::addRequested,
            this, &MainWindow::addDevice);
    connect(m_deviceList, &DeviceListWidget::editRequested,
            this, &MainWindow::editDevice);
    connect(m_deviceList, &DeviceListWidget::removeRequested,
            this, &MainWindow::removeDevice);
    connect(m_deviceList, &DeviceListWidget::saveRequested,
            this, [this]() { saveDevices(); });
    // 对应Python: _on_follow_folder_changed（勾选时立即同步到终端 cwd）
    connect(m_deviceList, &DeviceListWidget::followFolderToggled,
            this, [this](bool on) {
        m_followFolder = on;
        if (on)
            syncBrowserToTerminalCwd();
    });
    // 对应Python: _on_remote_monitoring_changed（启/停当前会话的 RemoteMonitor）
    connect(m_deviceList, &DeviceListWidget::remoteMonitoringToggled,
            this, [this](bool) {
        // 每次切换都更新订阅代次，避免关闭前已排队的数据把底部面板重新显示。
        subscribeCurrentMonitor();
    });

    // 焦点落到任一 pane 内部时把它记为活动 pane —— 多分屏下不能再靠
    // currentWidget()->hasFocus() 判断（终端内部的子控件持有焦点，
    // 且 AI/文件面板抢焦点后原判断会整体退回首个 pane）。
    connect(qApp, &QApplication::focusChanged, this,
            [this](QWidget *, QWidget *now) {
        if (!now)
            return;
        for (TerminalTabWidget *pane : std::as_const(m_panes)) {
            if (pane == now || pane->isAncestorOf(now)) {
                setActivePane(pane);
                return;
            }
        }
    });
}

// 新建一个分屏面板并接好全部信号。setupUi 的首个 pane 与 splitTab
// 新增的 pane 共用此入口，保证两者行为完全一致。
TerminalTabWidget *MainWindow::createPane()
{
    auto *tabs = new TerminalTabWidget(this);
    // 关闭按钮由 TabCloseButton 自己画，不用 Qt 原生的。
    tabs->setTabsClosable(false);
    tabs->setMovable(true);          // 拖拽排序
    // 标签放不下时显示左右滚动按钮。macOS 的 QMacStyle 默认不显示（usesScrollButtons
    // 为 false），溢出后前面的标签再也点不到，必须显式打开；Windows 默认已显示。
    tabs->setUsesScrollButtons(true);
    // 不开 documentMode：Python 版 ShellTab 未设置（ui/main.py:107-112）。
    // macOS 上 documentMode 会让 QMacStyle 按系统外观强制标签文字颜色，
    // 深色主题下未选中标签被画成黑字（qdarktheme 的 QTabBar::tab 不设 color，
    // 依赖 QWidget 继承色），导致不可读。
    // Windows Terminal 风格标签：圆角悬浮标签，主题自适应（见上方 helper）。
    tabs->setStyleSheet(windowsTerminalTabStyle());
    tabs->tabBar()->setCursor(Qt::PointingHandCursor);
#ifdef CUBESHELL_WITH_LOCALPTY
    connect(tabs, &TerminalTabWidget::newLocalTerminalRequested,
            this, &MainWindow::openLocalTerminal);
#endif

    connect(tabs, &QTabWidget::tabCloseRequested, this,
            [this, tabs](int index) { requestCloseTab(tabs, index); });
    connect(tabs, &QTabWidget::currentChanged, this, [this, tabs](int) {
        // 切换标签即是对该 pane 的操作 —— 先把它记为活动 pane。
        // 不能只依赖 focusChanged：点击标签栏时 currentChanged 可能早于
        // focusChanged 发出，此时 m_activePane 还指着另一个分屏，
        // 下面几个 update* 就会去读错分屏的当前页（表现为在新分屏建终端后
        // 点首页，左栏设备列表不显示）。
        setActivePane(tabs);
        bindMonitorToTab(tabs->currentWidget());
        updateTerminalInfo();
        updateWindowTitle();
        // 同 pane 内切标签也换了当前终端，广播源要跟着换。
        rewireBroadcast();
        // 左侧文件浏览器跟随当前标签。对应Python: shell_tab_current_changed → refreshDirs
        updateLeftPanel(tabs);
        // AI 面板跟随当前 SSH 标签切换 Agent。对应Python: _connect_ai_to_current_tab
        if (m_aiDock && m_aiDock->isVisible())
            connectAiToCurrentTab();
    });
    connect(tabs, &TerminalTabWidget::fileDragHovered, this, [this, tabs](QWidget *page) {
        if (!m_tabBrowsers.value(page)) return;
        m_leftShowDevices = false;
        if (tabs->currentWidget() != page) tabs->setCurrentWidget(page);
        else {
            // Even the already-selected tab can belong to an inactive split.
            setActivePane(tabs);
            bindMonitorToTab(page);
            updateTerminalInfo();
            updateLeftPanel(tabs);
        }
    });
    // 标签右键菜单（关闭/分屏等）。
    tabs->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tabs->tabBar(), &QTabBar::customContextMenuRequested, this,
            [this, tabs](const QPoint &pos) { showTabContextMenu(tabs, pos); });

    m_panes.append(tabs);
    if (!m_activePane)
        m_activePane = tabs;
    return tabs;
}

namespace {

constexpr int kMaxRecentDevices = 8;
constexpr char kRecentDevicesKey[] = "dashboard/recent_device_ids";

QString deviceTargetSummary(const DeviceEntry &d)
{
    if (d.isSerial()) {
        return QStringLiteral("%1 @%2")
            .arg(d.portName.isEmpty() ? QStringLiteral("serial") : d.portName)
            .arg(d.baudRate);
    }
    const HostPort hp = d.hostPort();
    const QString hostPort = formatHostPort(hp.host, hp.port);
    if (d.isTcp() || d.username.isEmpty())
        return hostPort;
    return d.username + QLatin1Char('@') + hostPort;
}

QString protocolBadgeText(const DeviceEntry &d)
{
    if (d.isRdp())
        return QStringLiteral("RDP");
    if (d.isSerial())
        return QStringLiteral("SERIAL");
    if (d.isTelnet())
        return QStringLiteral("TELNET");
    if (d.isTcp())
        return QStringLiteral("TCP");
    return QStringLiteral("SSH");
}

// 解析形如 "ssh [-p 2222] [-l user] [user@]host[:port]" 或裸 "[user@]host[:port]" 的快速连接串。
bool parseAdhocSshInput(const QString &raw, DeviceEntry &out)
{
    QString text = raw.trimmed();
    if (text.isEmpty())
        return false;

    bool explicitSshCmd = false;
    if (text.startsWith(QLatin1String("ssh "), Qt::CaseInsensitive)) {
        explicitSshCmd = true;
        text = text.mid(4).trimmed();
    }

    QString user;
    int portOverride = -1;
    QString targetToken;

    const QStringList tokens = text.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (!explicitSshCmd && tokens.size() > 1)
        return false;

    for (int i = 0; i < tokens.size(); ++i) {
        const QString &tok = tokens.at(i);
        if (tok == QLatin1String("-p") && i + 1 < tokens.size()) {
            bool ok = false;
            const int p = tokens.at(++i).toInt(&ok);
            if (!ok || p <= 0 || p > 65535)
                return false;
            portOverride = p;
        } else if (tok.startsWith(QLatin1String("-p")) && tok.size() > 2) {
            bool ok = false;
            const int p = tok.mid(2).toInt(&ok);
            if (!ok || p <= 0 || p > 65535)
                return false;
            portOverride = p;
        } else if (tok == QLatin1String("-l") && i + 1 < tokens.size()) {
            user = tokens.at(++i);
        } else if (tok.startsWith(QLatin1Char('-'))) {
            continue;
        } else if (targetToken.isEmpty()) {
            targetToken = tok;
        }
    }

    if (targetToken.isEmpty())
        return false;

    const int atPos = targetToken.lastIndexOf(QLatin1Char('@'));
    QString hostPart = targetToken;
    if (atPos > 0) {
        if (user.isEmpty())
            user = targetToken.left(atPos);
        hostPart = targetToken.mid(atPos + 1);
    } else if (atPos == 0) {
        return false;
    }

    // 非显式 "ssh " 前缀且不带 '@' 时，至少要像主机地址（含 '.' 或 ':' 或 localhost），
    // 避免普通搜索词被误判成主机名。
    if (!explicitSshCmd && atPos < 0
        && !hostPart.contains(QLatin1Char('.'))
        && !hostPart.contains(QLatin1Char(':'))
        && hostPart.compare(QLatin1String("localhost"), Qt::CaseInsensitive) != 0) {
        return false;
    }

    const HostPort hp = parseHostPort(hostPart, 22);
    if (hp.host.isEmpty())
        return false;
    const quint16 finalPort = portOverride > 0 ? quint16(portOverride) : hp.port;

    out = DeviceEntry{};
    out.protocol = QStringLiteral("ssh");
    out.username = user.isEmpty() ? QStringLiteral("root") : user;
    out.host = formatHostPort(hp.host, finalPort);
    out.port = finalPort;
    out.name = hp.host;
    return true;
}

class SearchFrameFocusWatcher final : public QObject {
public:
    explicit SearchFrameFocusWatcher(QFrame *frame)
        : QObject(frame)
        , m_frame(frame)
    {
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (m_frame && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
            m_frame->setProperty("focused", event->type() == QEvent::FocusIn);
            if (QStyle *s = m_frame->style()) {
                s->unpolish(m_frame);
                s->polish(m_frame);
            }
            m_frame->update();
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QPointer<QFrame> m_frame;
};

} // namespace

// Launchpad 起始首页：快速连接胶囊框 + 快捷操作卡片 + 最近连接网格 + 键帽快捷键栏。
QWidget *MainWindow::createHomePage()
{
    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("launchpadScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto *viewportHost = new QWidget(scroll);
    auto *outer = new QVBoxLayout(viewportHost);
    outer->setContentsMargins(28, 32, 28, 28);
    outer->setSpacing(0);

    auto *center = new QWidget(viewportHost);
    center->setObjectName(QStringLiteral("launchpadContent"));
    center->setMaximumWidth(760);
    center->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *mainCol = new QVBoxLayout(center);
    mainCol->setContentsMargins(0, 0, 0, 0);
    mainCol->setSpacing(20);

    // --- 1. 品牌页头 ---
    auto *heroLayout = new QVBoxLayout;
    heroLayout->setSpacing(4);
    auto *brandRow = new QHBoxLayout;
    brandRow->setSpacing(8);
    auto *brandIcon = new QLabel(center);
    brandIcon->setFixedSize(24, 24);
    const auto refreshBrandIcon = [brandIcon]() {
        const qreal dpr = qMax(1.0, brandIcon->devicePixelRatioF());
        brandIcon->setPixmap(
            uiicon::brandIcon(uiicon::Brand::CubeShell).pixmap(QSize(24, 24), dpr));
    };
    refreshBrandIcon();
    theme::onThemeChanged(brandIcon, refreshBrandIcon);

    auto *titleLabel = new QLabel(QStringLiteral("CubeShell"), center);
    titleLabel->setStyleSheet(QStringLiteral("font-size: 20px; font-weight: 600;"));
    brandRow->addWidget(brandIcon);
    brandRow->addWidget(titleLabel);
    brandRow->addStretch(1);
    heroLayout->addLayout(brandRow);

    auto *subtitleLabel = new QLabel(center);
    theme::setTone(subtitleLabel, theme::Tone::Muted);
    i18n::bind(subtitleLabel, [this, subtitleLabel] {
        subtitleLabel->setText(tr("输入 ssh user@host 直连，或检索已保存设备"));
    });
    heroLayout->addWidget(subtitleLabel);
    mainCol->addLayout(heroLayout);

    // --- 2. 快速连接 / 搜索胶囊框 ---
    auto *searchFrame = new QFrame(center);
    searchFrame->setObjectName(QStringLiteral("launchpadSearchBar"));
    searchFrame->setProperty("focused", false);
    auto *searchRow = new QHBoxLayout(searchFrame);
    searchRow->setContentsMargins(12, 6, 8, 6);
    searchRow->setSpacing(8);

    auto *searchIcon = new QLabel(searchFrame);
    searchIcon->setFixedSize(16, 16);
    const auto refreshSearchIcon = [searchIcon]() {
        const qreal dpr = qMax(1.0, searchIcon->devicePixelRatioF());
        searchIcon->setPixmap(
            uiicon::fixedIcon(uiicon::Icon::Search, theme::tokens().muted).pixmap(QSize(16, 16), dpr));
    };
    refreshSearchIcon();
    theme::onThemeChanged(searchIcon, refreshSearchIcon);

    m_dashboardSearch = new QLineEdit(searchFrame);
    m_dashboardSearch->setObjectName(QStringLiteral("dashboardSearch"));
    m_dashboardSearch->setClearButtonEnabled(true);
    m_dashboardSearch->setFrame(false);
    m_dashboardSearch->installEventFilter(new SearchFrameFocusWatcher(searchFrame));
    i18n::bind(m_dashboardSearch, [this] {
        m_dashboardSearch->setPlaceholderText(
            tr("ssh root@192.168.1.10 -p 22 或搜索设备名称 / 地址…"));
    });

    auto *connectBtn = new QPushButton(searchFrame);
    connectBtn->setObjectName(QStringLiteral("launchpadConnectBtn"));
    connectBtn->setCursor(Qt::PointingHandCursor);
    theme::setVariant(connectBtn, theme::Variant::Primary);
    i18n::bind(connectBtn, [this, connectBtn] { connectBtn->setText(tr("连接")); });

    searchRow->addWidget(searchIcon);
    searchRow->addWidget(m_dashboardSearch, 1);
    searchRow->addWidget(connectBtn);

    theme::bindStyle(searchFrame, [](const theme::Tokens &t) {
        return QStringLiteral(
            "QFrame#launchpadSearchBar {"
            "    background-color: %1;"
            "    border: 1px solid %2;"
            "    border-radius: %3px;"
            "}"
            "QFrame#launchpadSearchBar[focused=\"true\"] {"
            "    border-color: %4;"
            "}"
            "QLineEdit#dashboardSearch {"
            "    background: transparent;"
            "    border: none;"
            "    padding: 4px 2px;"
            "    color: %5;"
            "    font-size: %6px;"
            "}"
            "QPushButton#launchpadConnectBtn {"
            "    border-radius: %7px;"
            "    padding: 4px 14px;"
            "    font-weight: 500;"
            "}")
            .arg(theme::css(t.surface), theme::css(t.border))
            .arg(theme::radius::lg)
            .arg(theme::css(t.accent), theme::css(t.text))
            .arg(theme::fontPx::body)
            .arg(theme::radius::md);
    });

    connect(m_dashboardSearch, &QLineEdit::textChanged, this, [this](const QString &) {
        refreshDashboard();
    });
    connect(m_dashboardSearch, &QLineEdit::returnPressed, this, &MainWindow::triggerQuickConnect);
    connect(connectBtn, &QPushButton::clicked, this, &MainWindow::triggerQuickConnect);
    mainCol->addWidget(searchFrame);

    // --- 3. 快捷操作卡片组 ---
    auto *actionsWrap = new QWidget(center);
    actionsWrap->setObjectName(QStringLiteral("launchpadActions"));
    auto *actionsRow = new QHBoxLayout(actionsWrap);
    actionsRow->setContentsMargins(0, 0, 0, 0);
    actionsRow->setSpacing(10);

    const auto makeActionCard = [this, actionsWrap](uiicon::Icon iconId,
                                                    const char *titleKey,
                                                    void (MainWindow::*slot)()) {
        auto *btn = new QToolButton(actionsWrap);
        btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        btn->setIcon(uiicon::icon(iconId, uiicon::Role::Accent));
        btn->setIconSize(QSize(18, 18));
        btn->setCursor(Qt::PointingHandCursor);
        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        btn->setMinimumHeight(44);
        i18n::bind(btn, [this, btn, titleKey] { btn->setText(tr(titleKey)); });
        connect(btn, &QToolButton::clicked, this, slot);
        return btn;
    };

    actionsRow->addWidget(makeActionCard(uiicon::Icon::Plus, QT_TR_NOOP("添加配置"), &MainWindow::addDevice));
#ifdef CUBESHELL_WITH_LOCALPTY
    actionsRow->addWidget(makeActionCard(uiicon::Icon::ProtocolSsh, QT_TR_NOOP("新建本机终端"), &MainWindow::openLocalTerminal));
#endif
    actionsRow->addWidget(makeActionCard(uiicon::Icon::AiSparkles, QT_TR_NOOP("AI 助手"), &MainWindow::toggleAiPanel));
    actionsRow->addWidget(makeActionCard(uiicon::Icon::Import, QT_TR_NOOP("导入配置"), &MainWindow::importDevices));

    theme::bindStyle(actionsWrap, [](const theme::Tokens &t) {
        return QStringLiteral(
            "QToolButton {"
            "    background-color: %1;"
            "    color: %2;"
            "    border: 1px solid %3;"
            "    border-radius: %4px;"
            "    padding: 8px 12px;"
            "    font-size: %5px;"
            "    font-weight: 500;"
            "}"
            "QToolButton:hover {"
            "    background-color: %6;"
            "    border-color: %7;"
            "}"
            "QToolButton:pressed {"
            "    background-color: %8;"
            "}")
            .arg(theme::css(t.surface), theme::css(t.text), theme::css(t.border))
            .arg(theme::radius::md)
            .arg(theme::fontPx::body)
            .arg(theme::css(t.raised), theme::css(theme::mix(t.border, t.accent, 0.45)),
                 theme::css(t.accentSoft));
    });
    mainCol->addWidget(actionsWrap);

    // --- 4. 最近连接 ---
    auto *recentSection = new QVBoxLayout;
    recentSection->setSpacing(8);
    auto *recentHeading = new QLabel(center);
    recentHeading->setStyleSheet(QStringLiteral("font-size: 12px; font-weight: 600;"));
    theme::setTone(recentHeading, theme::Tone::Muted);
    i18n::bind(recentHeading, [this, recentHeading] {
        recentHeading->setText(tr("最近连接"));
    });
    recentSection->addWidget(recentHeading);

    m_recentContainer = new QWidget(center);
    m_recentGrid = new QGridLayout(m_recentContainer);
    m_recentGrid->setContentsMargins(0, 0, 0, 0);
    m_recentGrid->setSpacing(10);
    m_recentGrid->setColumnStretch(0, 1);
    m_recentGrid->setColumnStretch(1, 1);
    recentSection->addWidget(m_recentContainer);

    m_dashboardEmpty = new QFrame(center);
    m_dashboardEmpty->setObjectName(QStringLiteral("dashboardEmpty"));
    auto *emptyLayout = new QVBoxLayout(m_dashboardEmpty);
    emptyLayout->setContentsMargins(16, 18, 16, 18);
    m_dashboardEmptyLabel = new QLabel(m_dashboardEmpty);
    m_dashboardEmptyLabel->setAlignment(Qt::AlignCenter);
    m_dashboardEmptyLabel->setWordWrap(true);
    theme::setTone(m_dashboardEmptyLabel, theme::Tone::Muted);
    emptyLayout->addWidget(m_dashboardEmptyLabel);
    theme::bindStyle(m_dashboardEmpty, [](const theme::Tokens &t) {
        return QStringLiteral(
            "QFrame#dashboardEmpty {"
            "    background-color: %1;"
            "    border: 1px dashed %2;"
            "    border-radius: %3px;"
            "}")
            .arg(theme::css(theme::mix(t.canvas, t.surface, 0.5)), theme::css(t.border))
            .arg(theme::radius::md);
    });
    recentSection->addWidget(m_dashboardEmpty);
    mainCol->addLayout(recentSection);

    // --- 5. 键帽式快捷键参考 ---
    auto *hintsSection = new QVBoxLayout;
    hintsSection->setSpacing(8);
    auto *hintsHeading = new QLabel(center);
    hintsHeading->setStyleSheet(QStringLiteral("font-size: 12px; font-weight: 600;"));
    theme::setTone(hintsHeading, theme::Tone::Muted);
    i18n::bind(hintsHeading, [this, hintsHeading] {
        hintsHeading->setText(tr("常用快捷键"));
    });
    hintsSection->addWidget(hintsHeading);

    auto *hintsBox = new QWidget(center);
    m_homeHintLayout = new QGridLayout(hintsBox);
    m_homeHintLayout->setContentsMargins(0, 0, 0, 0);
    m_homeHintLayout->setHorizontalSpacing(24);
    m_homeHintLayout->setVerticalSpacing(6);
    m_homeHintLayout->setColumnStretch(0, 1);
    m_homeHintLayout->setColumnStretch(1, 1);
    hintsSection->addWidget(hintsBox);
    mainCol->addLayout(hintsSection);

    mainCol->addStretch(1);
    auto *hCenterRow = new QHBoxLayout;
    hCenterRow->setContentsMargins(0, 0, 0, 0);
    hCenterRow->addStretch(1);
    hCenterRow->addWidget(center, 6);
    hCenterRow->addStretch(1);

    outer->addStretch(1);
    outer->addLayout(hCenterRow);
    outer->addStretch(2);

    scroll->setWidget(viewportHost);
    return scroll;
}

void MainWindow::loadRecentDevices()
{
    const QStringList saved = QSettings().value(QLatin1String(kRecentDevicesKey)).toStringList();
    m_recentDeviceIds.clear();
    for (const QString &id : saved) {
        const QString trimmed = id.trimmed();
        if (!trimmed.isEmpty() && !m_recentDeviceIds.contains(trimmed)) {
            m_recentDeviceIds.append(trimmed);
            if (m_recentDeviceIds.size() >= kMaxRecentDevices)
                break;
        }
    }
}

void MainWindow::recordRecentDevice(const QString &deviceId)
{
    const QString id = deviceId.trimmed();
    if (id.isEmpty())
        return;
    m_recentDeviceIds.removeAll(id);
    m_recentDeviceIds.prepend(id);
    while (m_recentDeviceIds.size() > kMaxRecentDevices)
        m_recentDeviceIds.removeLast();
    // 仅保存无敏感信息的设备唯一 ID，绝不将主机地址或凭据写入 QSettings。
    QSettings().setValue(QLatin1String(kRecentDevicesKey), m_recentDeviceIds);
    refreshDashboard();
}

void MainWindow::refreshDashboard()
{
    if (!m_recentGrid || !m_recentContainer || !m_dashboardEmpty || !m_dashboardEmptyLabel)
        return;

    // 同步摘除旧卡片父子关系，使离屏单测无需等待下一轮事件循环也能读到最新节点树。
    while (QLayoutItem *item = m_recentGrid->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->setParent(nullptr);
            w->deleteLater();
        }
        delete item;
    }

    QHash<QString, DeviceEntry> byId;
    const QList<DeviceEntry> allDevices = m_store.devices();
    for (const DeviceEntry &d : allDevices) {
        if (!d.id.isEmpty())
            byId.insert(d.id, d);
    }

    const QString needle = m_dashboardSearch ? m_dashboardSearch->text().trimmed().toLower() : QString();
    const auto matches = [&needle](const DeviceEntry &d) {
        if (needle.isEmpty())
            return true;
        const QString haystack =
            (d.name + QLatin1Char(' ') + deviceTargetSummary(d) + QLatin1Char(' ') + protocolBadgeText(d)).toLower();
        return haystack.contains(needle);
    };

    QList<DeviceEntry> shown;
    QSet<QString> seenIds;
    for (const QString &id : std::as_const(m_recentDeviceIds)) {
        const auto it = byId.constFind(id);
        if (it == byId.cend())
            continue;
        if (matches(it.value())) {
            shown.append(it.value());
            seenIds.insert(id);
        }
    }
    // 用户主动输入检索词时，同时补齐设备库里尚未进“最近连接”但命中的设备。
    if (!needle.isEmpty() && shown.size() < kMaxRecentDevices) {
        for (const DeviceEntry &d : allDevices) {
            if (shown.size() >= kMaxRecentDevices)
                break;
            if (!d.id.isEmpty() && seenIds.contains(d.id))
                continue;
            if (matches(d))
                shown.append(d);
        }
    }

    const theme::Tokens t = theme::tokens();
    const QString cardQss = QStringLiteral(
        "QPushButton#recentConnectionButton {"
        "    background-color: %1;"
        "    border: 1px solid %2;"
        "    border-radius: %3px;"
        "    text-align: left;"
        "    padding: 0px;"
        "}"
        "QPushButton#recentConnectionButton:hover {"
        "    background-color: %4;"
        "    border-color: %5;"
        "}"
        "QPushButton#recentConnectionButton:pressed {"
        "    background-color: %6;"
        "}")
        .arg(theme::css(t.surface), theme::css(t.border))
        .arg(theme::radius::md)
        .arg(theme::css(t.raised), theme::css(theme::mix(t.border, t.accent, 0.45)),
             theme::css(t.accentSoft));

    const QFont monoFont = [] {
        QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        f.setPixelSize(theme::fontPx::caption);
        return f;
    }();

    for (int i = 0; i < shown.size(); ++i) {
        const DeviceEntry &dev = shown.at(i);
        const QString summary = deviceTargetSummary(dev);
        const QString badge = protocolBadgeText(dev);

        auto *card = new QPushButton(m_recentContainer);
        card->setObjectName(QStringLiteral("recentConnectionButton"));
        // macOS 原生按钮的布局矩形比可见边框小，按完整卡片排布才能留足行距。
        card->setAttribute(Qt::WA_LayoutUsesWidgetRect);
        card->setCursor(Qt::PointingHandCursor);
        card->setMinimumHeight(54);
        card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        card->setStyleSheet(cardQss);
        card->setToolTip(dev.name + QStringLiteral(" · ") + summary);

        auto *cardRow = new QHBoxLayout(card);
        cardRow->setContentsMargins(12, 8, 12, 8);
        cardRow->setSpacing(10);

        auto *iconLbl = new QLabel(card);
        iconLbl->setFixedSize(20, 20);
        iconLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        const qreal dpr = qMax(1.0, card->devicePixelRatioF());
        iconLbl->setPixmap(
            uiicon::fixedIcon(uiicon::protocolIconId(dev.protocol), t.accent).pixmap(QSize(20, 20), dpr));
        cardRow->addWidget(iconLbl);

        auto *textCol = new QVBoxLayout;
        textCol->setContentsMargins(0, 0, 0, 0);
        textCol->setSpacing(2);
        auto *nameLbl = new QLabel(dev.name, card);
        nameLbl->setObjectName(QStringLiteral("recentName"));
        nameLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        nameLbl->setStyleSheet(QStringLiteral("color: %1; font-size: %2px; font-weight: 600; background: transparent;")
                                   .arg(theme::css(t.text))
                                   .arg(theme::fontPx::body));
        auto *targetLbl = new QLabel(summary, card);
        targetLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        targetLbl->setFont(monoFont);
        targetLbl->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
                                     .arg(theme::css(t.muted)));
        textCol->addWidget(nameLbl);
        textCol->addWidget(targetLbl);
        cardRow->addLayout(textCol, 1);

        auto *badgeLbl = new QLabel(badge, card);
        badgeLbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        badgeLbl->setAlignment(Qt::AlignCenter);
        badgeLbl->setFont(monoFont);
        badgeLbl->setStyleSheet(QStringLiteral(
            "color: %1; background-color: %2; border: 1px solid %3;"
            " border-radius: %4px; padding: 2px 7px;")
            .arg(theme::css(t.muted), theme::css(t.raised), theme::css(t.border))
            .arg(theme::radius::sm));
        cardRow->addWidget(badgeLbl, 0, Qt::AlignVCenter);

        connect(card, &QPushButton::clicked, this, [this, name = dev.name]() {
            DeviceEntry stub;
            stub.name = name;
            openSshSession(stub);
        });

        m_recentGrid->addWidget(card, i / 2, i % 2);
    }

    const bool empty = shown.isEmpty();
    m_recentContainer->setVisible(!empty);
    m_dashboardEmpty->setVisible(empty);
    if (empty) {
        m_dashboardEmptyLabel->setText(
            needle.isEmpty()
                ? tr("暂无最近连接记录 — 点击上方“添加配置”或在输入框键入 ssh user@host 即可开始")
                : tr("未找到匹配的连接记录，按回车可直接发起临时 SSH 连接"));
    }
}

void MainWindow::triggerQuickConnect()
{
    if (!m_dashboardSearch)
        return;
    const QString raw = m_dashboardSearch->text().trimmed();
    if (raw.isEmpty())
        return;

    // 1) 标准 ssh:// URL：直接建普通 SSH 会话（保留 SFTP 文件浏览，不标记 viaBastion）。
    if (raw.startsWith(QLatin1String("ssh://"), Qt::CaseInsensitive)) {
        const UrlConnectionInfo info = parseSshUrl(raw);
        if (!info.valid) {
            setStatus({QT_TR_NOOP("连接失败")});
            return;
        }
        DeviceEntry adhoc;
        adhoc.protocol = QStringLiteral("ssh");
        adhoc.username = info.user.isEmpty() ? QStringLiteral("root") : info.user;
        adhoc.password = info.password;
        adhoc.host = formatHostPort(info.host, quint16(info.port));
        adhoc.port = quint16(info.port);
        adhoc.name = info.host;
        m_dashboardSearch->clear();
        openSshSession(adhoc);
        return;
    }

    // 2) 其余已支持协议 URL（telnet:// / rdp:// / jms:// / cubeshell://）。
    if (isSupportedUrlScheme(raw)) {
        m_dashboardSearch->clear();
        handleUrl(raw);
        return;
    }

    // 3) 显式 "ssh ..." 命令行（如 ssh root@10.0.0.8 -p 2222）。
    if (raw.startsWith(QLatin1String("ssh "), Qt::CaseInsensitive)) {
        DeviceEntry adhoc;
        if (parseAdhocSshInput(raw, adhoc)) {
            m_dashboardSearch->clear();
            openSshSession(adhoc);
        }
        return;
    }

    // 4) 命中已有设备卡片 → 直接连接第一张匹配卡片。
    if (m_recentContainer) {
        const auto buttons = m_recentContainer->findChildren<QPushButton *>(
            QStringLiteral("recentConnectionButton"));
        if (!buttons.isEmpty()) {
            m_dashboardSearch->clear();
            buttons.first()->click();
            return;
        }
    }

    // 5) 兜底：裸 user@host[:port] 或 IP[:port] 临时 SSH 直连。
    DeviceEntry adhoc;
    if (parseAdhocSshInput(raw, adhoc)) {
        m_dashboardSearch->clear();
        openSshSession(adhoc);
    }
}

// 按菜单项的当前快捷键生成首页键帽提示。NativeText 让文案跟随平台
//（macOS 显示 ⇧⌘A，其他平台显示 Ctrl+Shift+A）。
void MainWindow::populateHomeHints(const QList<QPair<const char *, QAction *>> &hints)
{
    if (!m_homeHintLayout)
        return;
    QWidget *box = m_homeHintLayout->parentWidget();
    int index = 0;
    for (const auto &hint : hints) {
        if (!hint.second || hint.second->shortcut().isEmpty())
            continue;
        auto *rowWidget = new QWidget(box);
        auto *row = new QHBoxLayout(rowWidget);
        row->setContentsMargins(2, 1, 2, 1);
        row->setSpacing(8);

        auto *title = new QLabel(rowWidget);
        theme::setTone(title, theme::Tone::Muted);
        auto *kbd = new QLabel(rowWidget);
        QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        mono.setPixelSize(theme::fontPx::caption);
        kbd->setFont(mono);
        theme::bindStyle(kbd, [](const theme::Tokens &t) {
            return QStringLiteral(
                "QLabel {"
                "    color: %1;"
                "    background-color: %2;"
                "    border: 1px solid %3;"
                "    border-radius: %4px;"
                "    padding: 1px 6px;"
                "}")
                .arg(theme::css(t.muted), theme::css(t.raised), theme::css(t.border))
                .arg(theme::radius::sm);
        });

        i18n::bind(rowWidget, [this, title, kbd, hint] {
            title->setText(tr(hint.first));
            kbd->setText(hint.second->shortcut().toString(QKeySequence::NativeText));
        });

        row->addWidget(title);
        row->addStretch(1);
        row->addWidget(kbd);
        m_homeHintLayout->addWidget(rowWidget, index / 2, index % 2);
        ++index;
    }
}

// 对应Python: cube-shell.py 里给新建标签 setTabButton 的那两句
void MainWindow::decorateSessionTab(QTabWidget *tabs, int index)
{
    QTabBar *bar = tabs->tabBar();
    if (!qobject_cast<ManagerPage *>(tabs->widget(index)))
        bar->setTabButton(index, QTabBar::LeftSide, new TabStatusDot(bar));

    auto *closeBtn = new TabCloseButton(bar);
    QWidget *page = tabs->widget(index);
    // 标签可拖拽排序，index 会变：关闭时按 page 反查当前位置。
    connect(closeBtn, &TabCloseButton::clicked, this, [this, tabs, page]() {
        const int i = tabs->indexOf(page);
        if (i >= 0)
            requestCloseTab(tabs, i);
    });
    bar->setTabButton(index, QTabBar::RightSide, closeBtn);
}

void MainWindow::setTabConnected(QWidget *page, bool connected)
{
    for (QTabWidget *tabs : allPanes()) {
        const int i = tabs->indexOf(page);
        if (i < 0)
            continue;
        auto *dot = qobject_cast<TabStatusDot *>(
            tabs->tabBar()->tabButton(i, QTabBar::LeftSide));
        if (dot)
            dot->setConnected(connected);
        return;
    }
}

// 菜单栏。对应Python: cube-shell.py::menuBarController
void MainWindow::setupMenus()
{
    // 视图菜单的"片段按钮栏"勾选态要用到持久化值，须在建菜单前加载
    //（setupShortcuts 里的正式加载比这晚，先在这里读一遍）。
    m_snippetBarVisible =
        QSettings().value(QStringLiteral("settings/snippet_bar_visible"), false).toBool();

    const auto addMenu = [this](const char *key) {
        auto *menu = menuBar()->addMenu(QString());
        i18n::bind(menu, [menu, key] { menu->setTitle(tr(key)); });
        return menu;
    };
    const auto addAction = [](QMenu *menu, const char *key, auto &&...args) {
        auto *action = menu->addAction(QString(), std::forward<decltype(args)>(args)...);
        i18n::bind(menu, [action, key] { action->setText(tr(key)); });
        return action;
    };
    const auto statusTip = [this](QAction *action, const char *key) {
        i18n::bind(this, [action, key] { action->setStatusTip(tr(key)); });
    };

    // --- 文件 ---
    QMenu *fileMenu = addMenu(QT_TR_NOOP("文件"));
    QAction *addDev = addAction(fileMenu, QT_TR_NOOP("&新增配置"), this, &MainWindow::addDevice);
    addDev->setShortcut(QKeySequence(QStringLiteral("Shift+Ctrl+A")));   // 新增配置
    statusTip(addDev, QT_TR_NOOP("添加配置"));
    QAction *addTun = addAction(fileMenu, QT_TR_NOOP("&新增SSH隧道"), this, &MainWindow::addTunnel);
    addTun->setShortcut(QKeySequence(QStringLiteral("Shift+Ctrl+S")));   // 新增SSH隧道
    statusTip(addTun, QT_TR_NOOP("新增SSH隧道"));
    fileMenu->addSeparator();
    QAction *expDev = addAction(fileMenu, QT_TR_NOOP("&导出设备配置"), this, &MainWindow::exportDevices);
    // 导出用 O（与导入的 I 成对）。原先的 Shift+Ctrl+E 与"垂直分屏"撞键，
    // Qt 遇到歧义快捷键时两个动作都不触发；分屏更常用，保留 E 给它。
    expDev->setShortcut(QKeySequence(QStringLiteral("Shift+Ctrl+O")));   // 导出设备配置
    statusTip(expDev, QT_TR_NOOP("导出设备配置"));
    QAction *impDev = addAction(fileMenu, QT_TR_NOOP("&导入设备配置"), this, &MainWindow::importDevices);
    impDev->setShortcut(QKeySequence(QStringLiteral("Shift+Ctrl+I")));   // 导入设备配置
    statusTip(impDev, QT_TR_NOOP("导入设备配置"));
    fileMenu->addSeparator();
    QAction *openCfg = addAction(fileMenu, QT_TR_NOOP("打开 config.dat…"));
    connect(openCfg, &QAction::triggered, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(
            this, tr("打开 config.dat"), QDir::homePath(), QStringLiteral("*.dat;;*"));
        if (!path.isEmpty()) {
            QString err;
            if (m_store.load(path, &err)) {
                m_configPath = path;
                m_jsonPath = QFileInfo(path).absolutePath() + QStringLiteral("/devices.json");
                // 手动打开的 config.dat 里必然是明文密码，同样要迁移。
                migrateSecrets();
                refreshDeviceList();
            } else {
                QMessageBox::warning(this, tr("加载失败"), err);
            }
        }
    });
    fileMenu->addSeparator();
    QAction *quit = addAction(fileMenu, QT_TR_NOOP("退出"));
    quit->setShortcut(QKeySequence::Quit);
    connect(quit, &QAction::triggered, this, &QWidget::close);

    // --- 编辑（作用于当前终端） ---
    QMenu *editMenu = addMenu(QT_TR_NOOP("编辑"));
    QAction *copy = addAction(editMenu, QT_TR_NOOP("复制"));
#ifdef Q_OS_MACOS
    copy->setShortcut(QKeySequence::Copy);
#else
    copy->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+C")));
#endif
    connect(copy, &QAction::triggered, this, [this]() {
        QWidget *w = activeTabWidget() ? activeTabWidget()->currentWidget() : nullptr;
        QTermWidget *term = qobject_cast<QTermWidget *>(w);
        if (!term && w)
            term = w->findChild<QTermWidget *>();
        if (term && !term->selectedText().isEmpty())
            term->copyClipboard();
    });
    QAction *paste = addAction(editMenu, QT_TR_NOOP("粘贴"));
#ifdef Q_OS_MACOS
    paste->setShortcut(QKeySequence::Paste);
#else
    paste->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+V")));
#endif
    connect(paste, &QAction::triggered, this, [this]() {
        QWidget *w = activeTabWidget() ? activeTabWidget()->currentWidget() : nullptr;
        QTermWidget *term = qobject_cast<QTermWidget *>(w);
        if (!term && w)
            term = w->findChild<QTermWidget *>();
        if (term)
            term->pasteClipboard();
    });

    editMenu->addSeparator();

    // --- 查找（终端内容检索：排查线上问题时按关键字定位日志）---
    QAction *find = addAction(editMenu, QT_TR_NOOP("查找"));
#ifdef Q_OS_MACOS
    find->setShortcut(QKeySequence::Find);                              // Cmd+F
#else
    // 非 macOS 不能用 Ctrl+F：readline(emacs 模式) 的 forward-char、vim 的翻页
    // 都占着它，抢过来会把终端里的常用操作弄坏。跟复制/粘贴一样加 Shift。
    find->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")));
#endif
    connect(find, &QAction::triggered, this, [this]() {
        if (QTermWidget *term = currentTerminal()) {
            // 有选中内容就直接拿来当关键字。
            if (term->selectedText(false).trimmed().isEmpty())
                term->showSearchBar();
            else
                term->searchSelectedText();
        }
    });

    QAction *findNext = addAction(editMenu, QT_TR_NOOP("查找下一个"));
    QAction *findPrev = addAction(editMenu, QT_TR_NOOP("查找上一个"));
#ifdef Q_OS_MACOS
    // macOS 上 Cmd 组合键不会下发给终端，可以安全占用。
    findNext->setShortcut(QKeySequence::FindNext);                      // Cmd+G
    findPrev->setShortcut(QKeySequence::FindPrevious);                  // Cmd+Shift+G
#else
    // 其他平台 Qt 的 FindNext/FindPrevious 默认是 F3/Shift+F3，而 F3 被 mc 之类
    // 的终端程序占用，全局抢走会影响正常使用。这里只留菜单项；搜索栏内部仍支持
    // Enter / Shift+Enter / F3 导航（不影响终端，因为焦点在输入框上）。
#endif
    connect(findNext, &QAction::triggered, this, [this]() {
        if (QTermWidget *term = currentTerminal())
            term->findNextMatch();
    });
    connect(findPrev, &QAction::triggered, this, [this]() {
        if (QTermWidget *term = currentTerminal())
            term->findPreviousMatch();
    });

    // --- 视图 ---
    QMenu *viewMenu = addMenu(QT_TR_NOOP("视图"));
    QAction *toggleDevices = addAction(viewMenu, QT_TR_NOOP("设备列表"));
    toggleDevices->setCheckable(true);
    toggleDevices->setChecked(true);
    connect(toggleDevices, &QAction::toggled, m_deviceList, &QWidget::setVisible);
    // 快速连接：任何标签下都能直接搜设备并回车连接，不用先回首页。
    // L 是少数还空着的 Ctrl+Shift 组合（K 已给 AI 面板）。
    QAction *quickConnect = addAction(viewMenu, QT_TR_NOOP("快速连接设备…"), this,
                                                &MainWindow::focusDeviceSearch);
    quickConnect->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+L")));
    statusTip(quickConnect, QT_TR_NOOP("在设备列表中搜索，回车连接第一台匹配的设备"));
    connect(quickConnect, &QAction::triggered, toggleDevices,
            [toggleDevices]() { toggleDevices->setChecked(true); });
    // 片段快捷按钮栏（顶部，一键下发常用片段到当前会话）。
    QAction *toggleSnippetBar = addAction(viewMenu, QT_TR_NOOP("片段按钮栏"));
    toggleSnippetBar->setCheckable(true);
    toggleSnippetBar->setChecked(m_snippetBarVisible);
    connect(toggleSnippetBar, &QAction::toggled, this, &MainWindow::toggleSnippetBar);
    viewMenu->addSeparator();
    // 分屏：每次调用都新建一个 pane，可无限次分下去（水平/垂直可混排）。
    QAction *splitH = addAction(viewMenu, QT_TR_NOOP("水平分屏"), this, [this]() {
        QTabWidget *tabs = activeTabWidget();
        if (tabs)
            splitTab(tabs, tabs->currentIndex(), Qt::Horizontal);
    });
    splitH->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+D")));
    QAction *splitV = addAction(viewMenu, QT_TR_NOOP("垂直分屏"), this, [this]() {
        QTabWidget *tabs = activeTabWidget();
        if (tabs)
            splitTab(tabs, tabs->currentIndex(), Qt::Vertical);
    });
    splitV->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+E")));
    viewMenu->addSeparator();
    // 分屏之间切换焦点 + 尺寸/合并管理。
    QAction *nextPane = addAction(viewMenu, QT_TR_NOOP("下一个分屏"), this,
                                            [this]() { focusNextPane(1); });
    nextPane->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+Right")));
    QAction *prevPane = addAction(viewMenu, QT_TR_NOOP("上一个分屏"), this,
                                            [this]() { focusNextPane(-1); });
    prevPane->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+Left")));
    QAction *closePane = addAction(viewMenu, QT_TR_NOOP("关闭当前分屏"), this, [this]() {
        QTabWidget *tabs = activeTabWidget();
        if (!tabs || m_panes.count() <= 1)
            return;   // 只剩一个分屏时不可关闭
        // 把该 pane 的标签全部搬回首个 pane，再由 pruneEmptyPanes 摘除空壳。
        TerminalTabWidget *first = m_panes.first();
        if (tabs == first)
            return;
        while (tabs->count() > 0) {
            const QString title = tabs->tabText(0);
            const QIcon tabIcon = tabs->tabIcon(0);
            QWidget *w = tabs->widget(0);
            tabs->removeTab(0);
            const int idx = first->addTab(w, tabIcon, title);
            decorateSessionTab(first, idx);
        }
        pruneEmptyPanes();
        first->setFocus();
    });
#ifdef Q_OS_MACOS
    closePane->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+W")));   // Cmd+Shift+W
#else
    // 非 macOS 上 Ctrl+Shift+W 让给"关闭标签页"（见下方终端菜单的说明），
    // 分屏操作统一在 Ctrl+Alt 这一族（与 Ctrl+Alt+←/→ 切换分屏一致）。
    closePane->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+W")));
#endif
    addAction(viewMenu, QT_TR_NOOP("均分所有分屏"), this, [this]() {
        // 递归均分整棵 splitter 树。
        std::function<void(QSplitter *)> equalizeTree = [&](QSplitter *sp) {
            equalizeSplitter(sp);
            for (int i = 0; i < sp->count(); ++i) {
                if (auto *child = qobject_cast<QSplitter *>(sp->widget(i)))
                    equalizeTree(child);
            }
        };
        equalizeTree(m_termSplitter);
    });
    addAction(viewMenu, QT_TR_NOOP("合并所有分屏"), this, &MainWindow::mergeAllPanes);

    // --- 终端 ---
    QMenu *termMenu = addMenu(QT_TR_NOOP("终端"));
#ifdef CUBESHELL_WITH_LOCALPTY
    QAction *newTerm = addAction(termMenu, QT_TR_NOOP("新建本机终端"), this, &MainWindow::openLocalTerminal);
#ifdef Q_OS_MACOS
    newTerm->setShortcut(QKeySequence(QStringLiteral("Ctrl+T")));           // Cmd+T
#else
    // 非 macOS 不能占用裸 Ctrl+字母：Ctrl+T 是 readline 的 transpose-chars，
    // 终端不会替应用拦下它（TerminalDisplay 的 overrideShortcutCheck 无人连接），
    // 菜单快捷键会先于 shell 吃掉按键。与复制/粘贴/查找一样加 Shift。
    newTerm->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+N")));
#endif
#endif
#ifdef CUBESHELL_WITH_RDP
    // 新建空白 RDP 面板，连接参数由用户在表单中填写后点“连接”。
    // 对应Python: 设备协议为 rdp 时走 open_rdp_tab；C++ 侧另提供手动入口
    addAction(termMenu, QT_TR_NOOP("新建 RDP 连接"), this,
                        [this]() { openRdpTab(RdpSettings()); });
#endif
#ifdef CUBESHELL_WITH_SERIAL
    // 新建串口连接：先弹对话框选端口和帧格式，确定后开标签页立即建连。
    // 与 RDP 不同——串口参数少且必填端口，先问一次比开个空面板更顺手。
    addAction(termMenu, QT_TR_NOOP("新建串口连接"), this, [this]() {
        SerialConnectDialog dlg(this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        openSerialTab(dlg.settings());
    });
#endif
    // 新建 Telnet / TCP 连接：与串口同理，参数少且主机必填，先问一次
    // 比开个空面板更顺手。不带 #ifdef——TCP/Telnet 在所有构建里都可用。
    addAction(termMenu, QT_TR_NOOP("新建 Telnet 连接"), this, [this]() {
        NetConnectDialog dlg(QStringLiteral("telnet"), this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        openNetTab(dlg.settings());
    });
    addAction(termMenu, QT_TR_NOOP("新建 TCP 连接"), this, [this]() {
        NetConnectDialog dlg(QStringLiteral("tcp"), this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        openNetTab(dlg.settings());
    });
    QAction *closeTab = addAction(termMenu, QT_TR_NOOP("关闭标签页"), this, &MainWindow::closeCurrentTab);
#ifdef Q_OS_MACOS
    closeTab->setShortcut(QKeySequence(QStringLiteral("Ctrl+W")));          // Cmd+W
#else
    // 同上：Ctrl+W 是 shell 的 unix-word-rubout（删词），绑在这里会让用户在终端里
    // 删一个词就把会话关掉。改用终端软件通行的 Ctrl+Shift+W。
    closeTab->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+W")));
#endif
    termMenu->addSeparator();
    QAction *next = addAction(termMenu, QT_TR_NOOP("下一个标签页"), this, &MainWindow::nextTab);
    next->setShortcut(QKeySequence(QStringLiteral("Ctrl+Tab")));
    QAction *prev = addAction(termMenu, QT_TR_NOOP("上一个标签页"), this, &MainWindow::prevTab);
    prev->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+Tab")));

    // --- 工具 ---
    QMenu *toolsMenu = addMenu(QT_TR_NOOP("工具"));
    QAction *tunnels = addAction(toolsMenu, QT_TR_NOOP("SSH 隧道管理"), this, &MainWindow::showTunnelManager);
    Q_UNUSED(tunnels);
    // 参数化片段管理器（用户自建命令片段，可带占位参数/快捷键，一键下发当前会话）。
    QAction *snippets = addAction(toolsMenu, QT_TR_NOOP("片段（Snippets）"), this, &MainWindow::showSnippets);
    snippets->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+J")));
    // SSH 密钥管理：生成密钥对 / 看指纹 / 复制公钥 / 一键 ssh-copy-id 到设备。
    addAction(toolsMenu, QT_TR_NOOP("SSH 密钥管理"), this, &MainWindow::showSshKeyManager);
    // --- 多会话广播输入（作用于全部/选中会话） ---
    // 默认关且不持久化：开启后当前终端的键入逐键镜像到其他会话，是集群运维的
    // 高危操作，必须显式打开。对标 Xshell「发送键输入到所有会话」。
    m_broadcastAction = addAction(toolsMenu, QT_TR_NOOP("广播输入到多个会话"));
    m_broadcastAction->setCheckable(true);
    m_broadcastAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+M")));
    statusTip(m_broadcastAction, QT_TR_NOOP("开启后，当前终端的键入同步发送到其他会话（默认全部；在标签右键可勾选子集）"));
    connect(m_broadcastAction, &QAction::toggled, this, &MainWindow::toggleBroadcast);
    toolsMenu->addSeparator();
    // 对应Python: setupLeftToolbar 里的 hermes / Claude Code 入口（菜单侧）
    toolsMenu->addAction(uiicon::brandIcon(uiicon::Brand::Hermes), QStringLiteral("Hermes Agent"), this, &MainWindow::showHermesPanel);
    toolsMenu->addAction(uiicon::brandIcon(uiicon::Brand::ClaudeCode), QStringLiteral("Claude Code"), this, &MainWindow::showClaudeCodePanel);
#ifdef CUBESHELL_WITH_LOCALPROC
    toolsMenu->addAction(uiicon::brandIcon(uiicon::Brand::OpenAI), QStringLiteral("Codex"),
                         this, &MainWindow::showCodexPanel);
    // DeepSeek Harness 需本机 exec + Node.js，鸿蒙摘除。
    toolsMenu->addAction(uiicon::brandIcon(uiicon::Brand::DeepSeek), QStringLiteral("DeepSeek Harness"), this, &MainWindow::showDshPanel);
#endif

    // --- 设置 --- 对应Python: menuBarController 的 setting_menu（L2227 + L2260-2292）
    QMenu *settingsMenu = addMenu(QT_TR_NOOP("设置"));
    // 主题 / 通用 / AI 以前是三个菜单项、两个对话框；现在是同一个设置窗口
    //（左侧分类导航，见 SettingsDialog）。主入口是「设置…」，下面两项只是
    // 打开后直接定位到对应页的捷径，原有快捷键保留。
    QAction *general = addAction(settingsMenu, QT_TR_NOOP("&设置…"), this, [this] { showSettings(SettingsDialog::Page::Terminal); });
#ifdef Q_OS_MACOS
    // macOS 上 Shift+Ctrl+G 就是 Cmd+Shift+G，与"查找上一个"（FindPrevious）撞键，
    // 两个动作都不会触发。这里改用系统通行的偏好设置键 Cmd+,。
    general->setShortcut(QKeySequence(QKeySequence::Preferences));
#else
    general->setShortcut(QKeySequence(QStringLiteral("Shift+Ctrl+G")));    // 设置
#endif
    statusTip(general, QT_TR_NOOP("字体、编码、超时等通用设置"));
    // macOS：归到应用菜单的"设置…"（系统约定的位置）。
    general->setMenuRole(QAction::PreferencesRole);
    settingsMenu->addSeparator();
#ifndef CUBESHELL_PLATFORM_OHOS
    // 主题设置 Shift+Ctrl+T：直达外观页。桌面平台保留此快捷入口；鸿蒙下不单列
    //（菜单重复，经「设置…」打开后点左侧"外观"即可）。
    QAction *settings = addAction(settingsMenu, QT_TR_NOOP("&主题设置"), this, [this] { showSettings(SettingsDialog::Page::Appearance); });
    settings->setShortcut(QKeySequence(QStringLiteral("Shift+Ctrl+T")));   // 主题设置
    statusTip(settings, QT_TR_NOOP("设置主题"));
    settings->setMenuRole(QAction::NoRole);
#endif
    // AI 设置（无快捷键）：直达 AI 页。对应Python: cube-shell.py L2267-2270
    QAction *aiSettings = addAction(settingsMenu, QT_TR_NOOP("&AI 设置"), this,
                                                 &MainWindow::showAiSettings);
    statusTip(aiSettings, QT_TR_NOOP("配置 AI 助手的模型、接口与语音识别"));
    aiSettings->setMenuRole(QAction::NoRole);
    // 平台右键菜单集成（按当前平台只编译/显示对应项）。
    // 对应Python: cube-shell.py L2279-2292（platform.system() 分支）
#ifdef Q_OS_MACOS
    settingsMenu->addSeparator();
    QAction *finderInteg = addAction(settingsMenu, QT_TR_NOOP("Finder 右键菜单集成"), this, &MainWindow::showFinderIntegration);
    statusTip(finderInteg, QT_TR_NOOP("安装或卸载 Finder 右键菜单快速操作"));
#endif
#ifdef Q_OS_WIN
    settingsMenu->addSeparator();
    QAction *winInteg = addAction(settingsMenu, QT_TR_NOOP("Windows 右键菜单集成"), this, &MainWindow::showWindowsIntegration);
    statusTip(winInteg, QT_TR_NOOP("安装或卸载 Windows 右键菜单"));
#endif

    // --- 帮助 ---
    QMenu *helpMenu = addMenu(QT_TR_NOOP("帮助"));
    QAction *about = addAction(helpMenu, QT_TR_NOOP("&关于"), this, &MainWindow::showAbout);
    about->setShortcut(QKeySequence(QStringLiteral("Shift+Ctrl+B")));
    statusTip(about, QT_TR_NOOP("cubeShell 有关信息"));
    about->setMenuRole(QAction::NoRole);    // 对应Python: about_action.setMenuRole(NoRole)
    QAction *update = addAction(helpMenu, QT_TR_NOOP("&检查更新"), this, &MainWindow::checkForUpdates);
    update->setShortcut(QKeySequence(QStringLiteral("Shift+Ctrl+U")));
    statusTip(update, QT_TR_NOOP("检查并安装 cube-shell 最新版本"));
    update->setMenuRole(QAction::NoRole);
    // 对应Python: linux_action（Linux常用命令 Shift+Ctrl+P，L2319-2324）
    QAction *linuxCmds = addAction(helpMenu, QT_TR_NOOP("&Linux常用命令"), this, &MainWindow::showLinuxCommands);
    linuxCmds->setShortcut(QKeySequence(QStringLiteral("Shift+Ctrl+P")));
    statusTip(linuxCmds, QT_TR_NOOP("最常用的Linux命令查找"));
    QAction *help = addAction(helpMenu, QT_TR_NOOP("&帮助"));
    help->setShortcut(QKeySequence(QStringLiteral("Shift+Ctrl+H")));
    statusTip(help, QT_TR_NOOP("cubeShell使用说明"));
    connect(help, &QAction::triggered, this, []() {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/BestZYQ/cube-shell")));
    });

    // 首页快捷键提示：直接读上面各菜单项的真实快捷键，改键后提示自动跟着变。
    populateHomeHints({
        {QT_TR_NOOP("添加配置"), addDev},
        {QT_TR_NOOP("添加隧道"), addTun},
        {QT_TR_NOOP("导入配置"), impDev},
        {QT_TR_NOOP("导出配置"), expDev},
        {QT_TR_NOOP("Linux常用命令"), linuxCmds},
        {QT_TR_NOOP("帮助"), help},
        {QT_TR_NOOP("关于"), about},
    });
}

// 左侧竖向 Activity Bar：统一单色线性矢量图标 + 显性 AI 助手开关。
void MainWindow::setupToolbar()
{
    auto *bar = new QToolBar(this);
    i18n::bind(bar, [bar] { bar->setWindowTitle(tr("工具栏")); });
    bar->setObjectName(QStringLiteral("leftIconToolbar"));
    bar->setOrientation(Qt::Vertical);
    bar->setMovable(false);
    bar->setIconSize(QSize(20, 20));
    bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    addToolBar(Qt::LeftToolBarArea, bar);

    theme::bindStyle(bar, [](const theme::Tokens &t) {
        return QStringLiteral(
            "QToolBar#leftIconToolbar {"
            "    background-color: %1;"
            "    border: none;"
            "    border-right: 1px solid %2;"
            "    margin: 0px;"
            "    padding: 6px 4px;"
            "    spacing: 4px;"
            "}"
            "QToolBar#leftIconToolbar::separator {"
            "    background-color: %2;"
            "    height: 1px;"
            "    margin: 4px 6px;"
            "}"
            "QToolBar#leftIconToolbar > QToolButton {"
            "    background-color: transparent;"
            "    border: 1px solid transparent;"
            "    border-radius: 8px;"
            "    min-width: 32px;"
            "    min-height: 32px;"
            "    padding: 5px;"
            "}"
            "QToolBar#leftIconToolbar > QToolButton:hover {"
            "    background-color: %3;"
            "}"
            "QToolBar#leftIconToolbar > QToolButton:pressed {"
            "    background-color: %4;"
            "}"
            "QToolBar#leftIconToolbar > QToolButton:checked {"
            "    background-color: %4;"
            "    border-color: %5;"
            "}")
            .arg(theme::css(t.canvas), theme::css(t.border), theme::css(t.raised),
                 theme::css(t.accentSoft), theme::css(t.accent));
    });

    auto addTool = [this, bar](const QIcon &icon, const char *label,
                               const char *tooltip, void (MainWindow::*slot)()) {
        QAction *act = bar->addAction(icon, QString());
        i18n::bind(bar, [this, act, label, tooltip] {
            act->setText(tr(label));
            act->setToolTip(tr(tooltip));
        });
        if (QWidget *btn = bar->widgetForAction(act))
            btn->setCursor(Qt::PointingHandCursor);
        connect(act, &QAction::triggered, this, slot);
        return act;
    };

    // 置顶显性化 AI 助手开关（与右侧 AI 停靠栏及 Ctrl+Shift+K 双向同步）。
    m_aiToolbarAction = bar->addAction(uiicon::icon(uiicon::Icon::AiSparkles, uiicon::Role::Accent), QString());
    m_aiToolbarAction->setObjectName(QStringLiteral("aiToolbarToggle"));
    m_aiToolbarAction->setCheckable(true);
    i18n::bind(bar, [this] {
        const QString sc = QKeySequence(QStringLiteral("Ctrl+Shift+K")).toString(QKeySequence::NativeText);
        m_aiToolbarAction->setText(tr("AI 助手"));
        m_aiToolbarAction->setToolTip(QStringLiteral("%1 (%2)").arg(tr("AI 助手"), sc));
    });
    if (QWidget *aiBtn = bar->widgetForAction(m_aiToolbarAction))
        aiBtn->setCursor(Qt::PointingHandCursor);
    connect(m_aiToolbarAction, &QAction::triggered, this, &MainWindow::toggleAiPanel);
    bar->addSeparator();

#ifdef CUBESHELL_WITH_LOCALPROC
    addTool(uiicon::brandIcon(uiicon::Brand::Docker), QT_TR_NOOP("Docker 管理"),
            QT_TR_NOOP("Docker 容器管理"), &MainWindow::showDockerManager);
    addTool(uiicon::icon(uiicon::Icon::AppGrid), QT_TR_NOOP("常用容器"),
            QT_TR_NOOP("常用容器安装"), &MainWindow::showDockerSoft);
    addTool(uiicon::brandIcon(uiicon::Brand::Kubernetes), QT_TR_NOOP("Kubernetes"),
            QT_TR_NOOP("Kubernetes 集群管理"), &MainWindow::showKubeManager);
    addTool(uiicon::brandIcon(uiicon::Brand::Nginx), QT_TR_NOOP("Nginx 管理"),
            QT_TR_NOOP("Nginx 站点管理"), &MainWindow::showNginxManager);
#endif
    addTool(uiicon::icon(uiicon::Icon::SshTunnel), QT_TR_NOOP("SSH 隧道"),
            QT_TR_NOOP("SSH 隧道管理"), &MainWindow::showTunnelManager);
#ifdef CUBESHELL_WITH_LOCALPROC
    addTool(uiicon::icon(uiicon::Icon::NatNetwork), QT_TR_NOOP("内网穿透"),
            QT_TR_NOOP("内网穿透设置"), &MainWindow::showNatDialog);
#endif
    addTool(uiicon::icon(uiicon::Icon::ActivityPulse), QT_TR_NOOP("进程管理"),
            QT_TR_NOOP("远程进程管理"), &MainWindow::showProcessManager);

    bar->addSeparator();
    addTool(uiicon::brandIcon(uiicon::Brand::Hermes), "Hermes Agent",
            "Hermes Agent", &MainWindow::showHermesPanel);
    addTool(uiicon::brandIcon(uiicon::Brand::ClaudeCode), "Claude Code",
            "Claude Code", &MainWindow::showClaudeCodePanel);
#ifdef CUBESHELL_WITH_LOCALPROC
    addTool(uiicon::brandIcon(uiicon::Brand::OpenAI), "Codex", "Codex", &MainWindow::showCodexPanel);
    addTool(uiicon::brandIcon(uiicon::Brand::DeepSeek), "DeepSeek Harness",
            "DeepSeek Harness", &MainWindow::showDshPanel);
#endif

    // 片段快捷按钮栏：顶部横向、默认隐藏（视图菜单可开）。一键下发片段到当前会话。
    m_snippetBar = new QToolBar(this);
    i18n::bind(m_snippetBar, [this] { m_snippetBar->setWindowTitle(tr("片段按钮栏")); });
    m_snippetBar->setObjectName(QStringLiteral("snippetBar"));
    m_snippetBar->setMovable(false);
    addToolBar(Qt::TopToolBarArea, m_snippetBar);
    m_snippetBar->setVisible(false);
    rebuildSnippetBar();
}
// 状态栏：单色线性图标 + 等宽防抖数值 + 负载越界语义预警。
void MainWindow::setupStatusBar()
{
    m_statusBar = new i18n::MessageLabel(staticMetaObject, this);
    m_termSizeLabel = new QLabel(this);
    m_encodingLabel = new QLabel(QStringLiteral("UTF-8"), this);
    theme::setTone(m_termSizeLabel, theme::Tone::Muted);
    theme::setTone(m_encodingLabel, theme::Tone::Muted);
    statusBar()->addPermanentWidget(m_statusBar, 1);
    statusBar()->addPermanentWidget(m_termSizeLabel);
    statusBar()->addPermanentWidget(m_encodingLabel);

    auto makeItem = [this](uiicon::Icon iconId, const QString &initText, const char *objName) {
        auto *item = new StatusBoxItem(iconId, initText, this);
        item->setObjectName(QLatin1String(objName));
        item->setVisible(false);
        statusBar()->addPermanentWidget(item);
        return item;
    };

    m_statusHostname = makeItem(uiicon::Icon::StatusHost, QStringLiteral("—"), "status_hostname");
    m_statusCpu      = makeItem(uiicon::Icon::StatusCpu, QStringLiteral("CPU: —"), "status_cpu");
    m_statusMem      = makeItem(uiicon::Icon::StatusMem, QStringLiteral("MEM: —"), "status_mem");
    m_statusUpload   = makeItem(uiicon::Icon::StatusUpload, QStringLiteral("— MB/s"), "status_upload");
    m_statusDownload = makeItem(uiicon::Icon::StatusDownload, QStringLiteral("— MB/s"), "status_download");
    m_statusUptime   = makeItem(uiicon::Icon::StatusUptime, QStringLiteral("—"), "status_uptime");
    m_statusUser     = makeItem(uiicon::Icon::StatusUser, QStringLiteral("—"), "status_user");
    m_statusDisk     = makeItem(uiicon::Icon::StatusDisk, QStringLiteral("/: —%"), "status_disk");

    // 点击 CPU / 内存指标可直接唤起远程进程管理器排查高负载进程。
    for (StatusBoxItem *clickable : {m_statusCpu, m_statusMem}) {
        clickable->setClickable(true);
        i18n::bind(clickable, [this, clickable] { clickable->setToolTip(tr("远程进程管理")); });
        connect(clickable, &StatusBoxItem::clicked, this, &MainWindow::showProcessManager);
    }

    statusBar()->setObjectName(QStringLiteral("bottomStatusBar"));
    statusBar()->setSizeGripEnabled(false);
    theme::bindStyle(statusBar(), [](const theme::Tokens &t) {
        return QStringLiteral(
            "QStatusBar#bottomStatusBar {"
            "    background-color: %1;"
            "    border-top: 1px solid %2;"
            "}"
            "QStatusBar#bottomStatusBar::item { border: none; }"
            "QStatusBar#bottomStatusBar > QLabel { background: transparent; padding: 0 4px; }")
            .arg(theme::css(t.canvas), theme::css(t.border));
    });
}

// 速度格式化：字节/秒 → 动态单位（MB/s / KB/s / B/s，阈值 1024）。
// 对应Python: function/util.py::format_speed（L487-493）
static QString formatSpeed(double speed)
{
    if (speed >= 1024.0 * 1024.0)
        return QStringLiteral("%1 MB/s").arg(speed / (1024.0 * 1024.0), 0, 'f', 2);
    if (speed >= 1024.0)
        return QStringLiteral("%1 KB/s").arg(speed / 1024.0, 0, 'f', 2);
    return QStringLiteral("%1 B/s").arg(speed, 0, 'f', 0);
}

// 快捷键绑定汇总（菜单未覆盖的部分）。
void MainWindow::setupShortcuts()
{
    // 新建终端 / 关闭标签 / 切换标签等已绑定在菜单 QAction 上（见 setupMenus），此处无需重复。

    // 片段按钮栏显隐持久化（QSettings）；setupToolbar 已建栏，这里补可见性与快捷键。
    m_snippetBarVisible =
        QSettings().value(QStringLiteral("settings/snippet_bar_visible"), false).toBool();
    rebuildSnippetBar();
    rebuildSnippetShortcuts();
}

// AI 助手停靠面板：右侧停靠、默认隐藏，Ctrl+Shift+K 切换显示/隐藏。
// 对应Python: cube-shell.py L761-771（ai_dock + ai_shortcut）
void MainWindow::setupAiDock()
{
    m_aiDock = new QDockWidget(this);
    i18n::bind(m_aiDock, [this] { m_aiDock->setWindowTitle(tr("AI 助手")); });
    m_aiDock->setObjectName(QStringLiteral("ai_dock"));
    m_aiPanel = new AiChatPanel(m_aiDock);
    m_aiDock->setWidget(m_aiPanel);
    addDockWidget(Qt::RightDockWidgetArea, m_aiDock);
    m_aiDock->setVisible(false);   // 默认隐藏
    connect(m_aiDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (m_aiToolbarAction) {
            const QSignalBlocker blocker(m_aiToolbarAction);
            m_aiToolbarAction->setChecked(visible);
        }
        if (visible && m_aiPanel)
            connectAiToCurrentTab();
    });

    // Ctrl+Shift+K 切换 AI 面板显示/隐藏 (K=Knowledge AI, 避免与已有快捷键冲突)
    auto *aiShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+K")), this);
    connect(aiShortcut, &QShortcut::activated, this, &MainWindow::toggleAiPanel);

    // Panel → MainWindow 路由槽。对应Python: cube-shell.py L5605-5640
    connect(m_aiPanel, &AiChatPanel::userMessageSent,
            this, &MainWindow::onAiUserMessage);
    connect(m_aiPanel, &AiChatPanel::stopRequested,
            this, &MainWindow::onAiStopRequested);
    connect(m_aiPanel, &AiChatPanel::clearRequested,
            this, &MainWindow::onAiClearRequested);
    connect(m_aiPanel, &AiChatPanel::chatModeChanged,
            this, &MainWindow::onAiChatModeChanged);
    m_plainChatModel = new AiConversationModel(this);
}

// 对应Python: cube-shell.py::_toggle_ai_panel
void MainWindow::toggleAiPanel()
{
    const bool show = !m_aiDock->isVisible();
    m_aiDock->setVisible(show);
    // 显示时立即绑定当前会话，面板顶部状态栏才能显示已连接主机。
    if (show)
        connectAiToCurrentTab();
}

// AI 面板绑定到当前活动的 SSH 会话（Agent 路由核心）。
// 对应Python: cube-shell.py::_connect_ai_to_current_tab（行 5639-5695）
void MainWindow::connectAiToCurrentTab()
{
    if (m_aiPanel->chatMode() == AiChatPanel::ChatMode::PlainChat) {
        m_activeAiAgent = nullptr;
        m_aiPanel->setConversationModel(m_plainChatModel);
        m_aiPanel->setStatus(false);
        return;
    }
    auto *session = qobject_cast<SshSessionTab *>(activeTabWidget()->currentWidget());
    if (!session || !session->terminal()) {
        m_activeAiAgent = nullptr;
        m_aiPanel->setConversationModel(nullptr);
        m_aiPanel->setStatus(false);
        return;
    }
    auto client = session->terminal()->sshClient();
    auto *agent = m_aiAgents.value(session);
    if (!agent && client && client->isConnected()) {
        agent = new SshAiAgent(nullptr, AiPreferences::load(), session);
        m_aiAgents.insert(session, agent);
        QPointer<SshAiAgent> guard(agent);
        connect(agent, &SshAiAgent::commandReady, this, [this, guard](const QList<AiCommand> &commands) {
            // Background tasks retain pending approval in their session model.
            if (guard && m_activeAiAgent == guard && m_aiPanel->chatMode() == AiChatPanel::ChatMode::SshAgent)
                onAiCommandReady(commands, guard);
        });
        const auto updateAgentState = [this, guard, session] {
            if (!guard || m_destroying) return;
            refreshAiConnection(session, guard);
            if (m_activeAiAgent == guard) m_aiPanel->setBusy(guard->isBusy());
        };
        connect(agent, &SshAiAgent::turnFinished, this, updateAgentState);
        connect(agent, &SshAiAgent::executionIdle, this, updateAgentState);
        connect(session, &QObject::destroyed, this, [this, session] {
            if (!m_destroying) m_aiAgents.remove(session);
        });
    }
    m_activeAiAgent = agent;
    if (agent) refreshAiConnection(session, agent);
    m_aiPanel->setConversationModel(agent ? agent->displayModel() : nullptr);
    m_aiPanel->setStatus(client && client->isConnected(), session->device().hostPort().host);
    m_aiPanel->setBusy(agent && agent->isBusy());
    m_aiPanel->refreshModelLabel();
    if (agent && !agent->pendingCommands().isEmpty()) {
        QTimer::singleShot(0, this, [this, guard = QPointer<SshAiAgent>(agent)] {
            if (guard && m_activeAiAgent == guard && !guard->pendingCommands().isEmpty())
                onAiCommandReady(guard->pendingCommands(), guard);
        });
    }
}

void MainWindow::refreshAiConnection(SshSessionTab *session, SshAiAgent *agent)
{
    if (!session || !session->terminal() || !agent || agent->isBusy()) return;
    auto client = session->terminal()->sshClient();
    auto *bridge = session->terminal()->bridge();
    if (!client || !client->isConnected() || !bridge) return;
    const qulonglong connection = reinterpret_cast<quintptr>(bridge);
    if (agent->property("aiBridge").toULongLong() == connection) return;
    agent->setProperty("aiBridge", connection);
    agent->terminalExecutor()->resetConnection();
    agent->setTerminal(session->terminal()->terminal());
    disconnect(bridge, nullptr, agent, nullptr);
    connect(bridge, &SshBridge::rawDataForAi, agent, [agent, connection](const QString &text) {
        if (agent->property("aiBridge").toULongLong() == connection)
            agent->terminalExecutor()->onRawData(text);
    });
    auto *executor = new CommandExecutor(client.get(), agent);
    executor->setObjectName(QStringLiteral("aiExecutor"));
    // Retain this exact connection while its executor/profiler can still use it.
    connect(executor, &QObject::destroyed, executor, [client] { Q_UNUSED(client); });
    agent->setExecutor(executor);
    agent->setServerProfile({});
    auto *profiler = new ServerProfileBuilder(executor, agent);
    connect(profiler, &ServerProfileBuilder::profileReady, agent, [agent, connection](const QString &profile) {
        if (agent->property("aiBridge").toULongLong() == connection) agent->setServerProfile(profile);
    });
    profiler->buildAsync();
}

void MainWindow::disconnectAiFromAgent(SshAiAgent *agent)
{
    if (agent && m_aiPanel->conversationModel() == agent->displayModel())
        m_aiPanel->setConversationModel(nullptr);
    // Control callbacks stay connected; transcript/approval state belongs to the agent.
}

void MainWindow::onAiUserMessage(const QString &text)
{
    if (text.trimmed().isEmpty()) return;
    if (m_aiPanel->chatMode() == AiChatPanel::ChatMode::SshAgent) {
        connectAiToCurrentTab();
        auto *session = qobject_cast<SshSessionTab *>(activeTabWidget()->currentWidget());
        auto client = session && session->terminal() ? session->terminal()->sshClient() : nullptr;
        if (!m_activeAiAgent || !client || !client->isConnected()) {
            m_aiPanel->showNotice([] { return tr("请先连接一个 SSH 会话。"); });
            return;
        }
        if (m_activeAiAgent->isBusy()) {
            m_aiPanel->showNotice([] { return tr("上一任务仍在执行或等待清理，请稍后发送。"); });
            return;
        }
        m_activeAiAgent->processUserInput(text);
        return;
    }
    if (!m_plainChatWorker) {
        m_plainChatWorker = new AiChatWorker(this);
        connect(m_plainChatWorker, &AiChatWorker::deltaReceived, this,
                [this](const QString &content, const QString &reasoning) {
            if (m_plainRequestId == m_plainChatWorker->requestId())
                m_plainChatModel->appendDelta(m_plainMessageId, content, reasoning);
        });
        connect(m_plainChatWorker, &AiChatWorker::requestFinished, this, [this](const AiRequestResult &result) {
            if (result.requestId != m_plainRequestId || !m_plainChatModel->isBusy()) return;
            m_plainChatModel->finalizeMessage(m_plainMessageId, result.text, true);
            const bool complete = result.outcome == AiRequestOutcome::Complete && result.toolCalls.isEmpty();
            const QString text = complete ? result.text
                : result.text + tr("\n\n回复未完成：%1").arg(result.error.isEmpty() ? tr("普通聊天不执行工具调用") : result.error);
            m_plainChatModel->finishTurn(complete ? AiTurnOutcome::Complete
                : result.outcome == AiRequestOutcome::Cancelled ? AiTurnOutcome::Cancelled : AiTurnOutcome::Failed,
                text, !complete);
        });
    }
    if (m_plainChatWorker->isRunning()) return;
    const auto prefs = AiPreferences::load();
    m_plainChatWorker->setPreferences(prefs);
    m_plainChatModel->beginTurn(text, prefs.model);
    m_plainMessageId = m_plainChatModel->beginMessage();
    m_plainRequestId = m_plainChatWorker->requestId() + 1;
    m_plainChatWorker->start(QJsonArray{
        QJsonObject{{QStringLiteral("role"), QStringLiteral("system")}, {QStringLiteral("content"), prefs.systemPrompt}},
        QJsonObject{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), text}}
    });
}

void MainWindow::onAiChatModeChanged(AiChatPanel::ChatMode)
{
    connectAiToCurrentTab();
}

void MainWindow::onAiStopRequested()
{
    if (m_aiPanel->chatMode() == AiChatPanel::ChatMode::SshAgent) {
        if (m_activeAiAgent) { m_activeAiAgent->stop(); m_aiPanel->setBusy(m_activeAiAgent->isBusy()); }
    } else if (m_plainChatWorker) m_plainChatWorker->stop();
}

void MainWindow::onAiClearRequested()
{
    if (m_aiPanel->chatMode() == AiChatPanel::ChatMode::SshAgent) {
        if (m_activeAiAgent) m_activeAiAgent->clearConversation();
    } else if (!m_plainChatWorker || !m_plainChatWorker->isRunning()) m_plainChatModel->clear();
}

// AI 命令就绪 → 按安全检查结果分流：全部 SAFE/LOW 自动整批执行，
// 含 MEDIUM 及以上则弹窗确认（仅展示需确认命令，批准仍保留完整计划）。
// agent 为发出 commandReady 的会话 agent：弹窗期间用户切标签会改变
// m_activeAiAgent，命令必须回到产生它的 agent，避免跨主机误执行。
// 对应Python: cube-shell.py::_show_confirm_dialog（行 5719-5746）
void MainWindow::onAiCommandReady(const QList<AiCommand> &commands,
                                  SshAiAgent *agent)
{
    if (commands.isEmpty() || !agent || agent->pendingCommands().isEmpty()
        || agent->pendingCommands().first().stepId != commands.first().stepId
        || agent->property("aiApprovalOpen").toBool())
        return;
    for (const auto &command : commands) {
        if (!command.safety.isAllowed) {
            agent->rejectPendingCommands(tr("安全规则禁止执行本批计划中的命令：%1").arg(command.safety.reason));
            return;
        }
    }

    bool hasRisky = false;
    for (const AiCommand &cmd : commands) {
        if (cmd.safety.requiresConfirmation()) {
            hasRisky = true;
            break;
        }
    }

    // 如果所有命令都是安全的，直接执行
    if (!hasRisky) {
        onCommandsApproved(commands, agent);
        return;
    }

    // QPointer 守卫：对话框 exec 期间会话标签可能被关闭，agent 随之析构。
    QPointer<SshAiAgent> agentGuard(agent);
    agent->setProperty("aiApprovalOpen", true);
    CommandConfirmDialog dialog(commands, this);
    connect(&dialog, &CommandConfirmDialog::commandsApproved, this,
            [this, agentGuard](const QList<AiCommand> &approved) {
        onCommandsApproved(approved, agentGuard.data());
    });
    connect(&dialog, &CommandConfirmDialog::commandStep, this,
            [this, agentGuard](const QList<AiCommand> &stepCommands) {
        onCommandsStepMode(stepCommands, agentGuard.data());
    });
    dialog.exec();
    if (agentGuard) {
        agentGuard->setProperty("aiApprovalOpen", false);
        if (!agentGuard->pendingCommands().isEmpty()
            && agentGuard->pendingCommands().first().stepId == commands.first().stepId)
            agentGuard->rejectPendingCommands();
    }
}

// 用户确认后整批下发 executeCommands（agent 工作线程逐条执行）。
// 命令固定在产生它的 agent 上执行，不受确认期间切标签影响。
// 对应Python: cube-shell.py::_on_commands_approved（行 5748-5755）
void MainWindow::onCommandsApproved(const QList<AiCommand> &commands,
                                    SshAiAgent *agent)
{
    if (!agent) {
        m_aiPanel->showNotice([] { return tr("⚠️ 命令所属的 SSH 会话已关闭，无法执行命令。"); });
        return;
    }
    agent->executeCommands(commands);
}

// 逐条确认模式 — 逐条弹窗审批收集批准列表（与执行解耦），
// 收集完在同一 agent 上按原顺序整批执行。
// 对应Python: cube-shell.py::_on_commands_step_mode（行 5757-5786）
void MainWindow::onCommandsStepMode(const QList<AiCommand> &commands,
                                    SshAiAgent *agent)
{
    // QPointer 守卫：逐条弹窗期间会话可能被关闭，执行前再判空。
    QPointer<SshAiAgent> agentGuard(agent);
    QList<AiCommand> approved;
    int reviewTotal = 0, reviewIndex = 0;
    for (const auto &command : commands)
        if (command.safety.requiresConfirmation()) ++reviewTotal;
    for (int i = 0; i < commands.size(); ++i) {
        // Hidden queries need no dialog, but remain in their original position.
        // Collect approvals only: nothing is executed until the review is over.
        if (!commands.at(i).safety.requiresConfirmation()) {
            approved.append(commands.at(i));
            continue;
        }
        if (!agentGuard) return;
        SingleCommandConfirmDialog dialog(commands.at(i), ++reviewIndex,
                                          reviewTotal, this);
        if (dialog.exec() == QDialog::Accepted) {
            approved.append(commands.at(i));
        } else if (dialog.abortAll()) {
            if (agentGuard) agentGuard->rejectPendingCommands(tr("用户终止了全部命令，尚未下发的批准项也未执行"));
            return;
        }
        // 否则只是跳过当前命令，继续下一条
    }
    if (agentGuard)
        onCommandsApproved(approved, agentGuard.data());
}

// 在标签页中打开 Hermes Agent 管理面板。
// 对应Python: cube-shell.py::showHermesPanel
void MainWindow::showHermesPanel()
{
    const QString tabName = QStringLiteral("Hermes Agent");
    // 已有 Hermes 标签页 → 直接切过去（主/副分屏都查）。
    for (QTabWidget *tabs : allPanes()) {
        for (int i = 0; i < tabs->count(); ++i) {
            if (qobject_cast<HermesPanel *>(tabs->widget(i))) {
                tabs->setCurrentIndex(i);
                return;
            }
        }
    }

    auto *panel = new HermesPanel(this);

    // Rebuild the picker on demand so connections opened after the panel are available.
    // Keep the selected client alive for in-flight reads even if its SSH tab closes.
    connect(panel, &HermesPanel::connectionsRequested, this, [this, panel] {
        QStringList hosts;
        QList<CommandExecutor *> executors;
        QMap<SshClient *, CommandExecutor *> existing;
        for (auto *executor : panel->findChildren<CommandExecutor *>(QString(), Qt::FindDirectChildrenOnly))
            existing.insert(executor->client(), executor);
        for (QTabWidget *tabs : allPanes()) {
            for (int i = 0; i < tabs->count(); ++i) {
                auto *session = qobject_cast<SshSessionTab *>(tabs->widget(i));
                if (!session || !session->terminal())
                    continue;
                const auto client = session->terminal()->sshClient();
                if (!client || !client->isConnected())
                    continue;
                auto *executor = existing.value(client.get());
                if (!executor)
                    executor = new CommandExecutor(client, panel);
                const auto &device = session->device();
                hosts.append(device.host.isEmpty() ? device.name :
                    (device.username.isEmpty() ? device.host : device.username + '@' + device.host));
                executors.append(executor);
            }
        }
        panel->setAvailableConnections(hosts, executors);
    });
    connect(panel, &HermesPanel::remoteTerminalRequested, this,
            [this](const QString &profileName, CommandExecutor *executor) {
        for (QTabWidget *tabs : allPanes()) {
            for (int i = 0; i < tabs->count(); ++i) {
                auto *session = qobject_cast<SshSessionTab *>(tabs->widget(i));
                const auto client = session && session->terminal() ? session->terminal()->sshClient() : nullptr;
                if (client && executor && client.get() == executor->client() && client->isConnected()) {
                    openSshSessionWithCommand(session->device(), QStringLiteral("hermes -p %1 chat").arg(profileName));
                    return;
                }
            }
        }
        QMessageBox::warning(this, tr("无法恢复会话"), tr("会话所属的 SSH 连接已断开，请重新连接后刷新会话列表。"));
    });

#ifdef CUBESHELL_WITH_LOCALPTY
    // Agent 页请求"在终端中打开"→ 新开本机终端跑 hermes chat。
    // 对应Python: agent_widget.open_terminal_requested → 主窗开终端
    // 鸿蒙：无本地 shell，hermes CLI 本地运行载体不存在；面板内已按
    // CUBESHELL_WITH_LOCALPROC 隐藏该入口，这里同步不接线。
    connect(panel, &HermesPanel::openTerminalRequested,
            this, [this](const QString &profileName) {
        QTermWidget *term = openLocalTerminalAt(QString());
        if (!term)
            return;
        QTabWidget *pane = paneOf(term);
        if (pane) {
            const int idx = pane->indexOf(term);
            if (idx >= 0)
                renameTab(pane, idx, QStringLiteral("hermes:%1").arg(profileName));
        }
        const QString command = QStringLiteral("hermes -p %1 chat").arg(profileName);
        // 延迟 500ms 发送,等 shell 就绪(与 openClaudeTerminal 一致)
        QTimer::singleShot(500, term, [term, command]() {
#ifdef Q_OS_WIN
            term->sendText(command + QStringLiteral("\r"));
#else
            term->sendText(command + QStringLiteral("\n"));
#endif
        });
    });
#endif // CUBESHELL_WITH_LOCALPTY

    TerminalTabWidget *pane = targetPane();
    const int idx = pane->addTab(panel, uiicon::brandIcon(uiicon::Brand::Hermes), tabName);
    pane->setCurrentIndex(idx);
    panel->refresh();   // 对应Python: Tab 激活时刷新
}

// 在标签页中打开 Claude Code 管理面板。
// 对应Python: cube-shell.py::showClaudeCodePanel
void MainWindow::showClaudeCodePanel()
{
    const QString tabName = QStringLiteral("Claude Code");
    // 已有 Claude Code 标签页 → 直接切过去。
    for (QTabWidget *tabs : allPanes()) {
        for (int i = 0; i < tabs->count(); ++i) {
            if (tabs->tabText(i) == tabName) {
                tabs->setCurrentIndex(i);
                return;
            }
        }
    }

    auto *panel = new ClaudeCodePanel(this);

    // 把已建立的 SSH 会话喂给面板的连接模式下拉框。
    // 对应Python: claude_code_panel.py::_refresh_connections（ssh_clients）
    for (QTabWidget *tabs : allPanes()) {
        for (int i = 0; i < tabs->count(); ++i) {
            auto *session = qobject_cast<SshSessionTab *>(tabs->widget(i));
            if (!session || !session->terminal())
                continue;
            const auto client = session->terminal()->sshClient();
            if (!client)
                continue;
            // 每个会话复用同一个 executor（随 session tab 销毁，
            // 面板内 QPointer 自动失效回退本地）。
            auto *executor = session->findChild<CommandExecutor *>(
                QStringLiteral("claudeCodeExecutor"));
            if (!executor) {
                executor = new CommandExecutor(client.get(), session);
                executor->setObjectName(QStringLiteral("claudeCodeExecutor"));
            }
            const DeviceEntry &device = session->device();
            panel->addRemoteConnection(
                device.host.isEmpty() ? device.name : device.host, executor, client);
        }
    }

    // 远程恢复必须仍能找到来源标签页及有效连接；失联时提示重连，不静默改为本地执行。
    connect(panel, &ClaudeCodePanel::remoteSessionResumeRequested, this,
            [this](const QString &command, CommandExecutor *source) {
        auto *session = source ? qobject_cast<SshSessionTab *>(source->parent()) : nullptr;
        const auto client = session && session->terminal() ? session->terminal()->sshClient() : nullptr;
        if (!session || !client || !client->isConnected()) {
            QMessageBox::warning(this, tr("无法恢复会话"), tr("会话所属的 SSH 连接已断开，请重新连接后刷新会话列表。"));
            return;
        }
        // 新开同一设备的 SSH 终端，不能把恢复命令注入来源终端里正在运行的程序。
        openSshSessionWithCommand(session->device(), command);
    });
#ifdef CUBESHELL_WITH_LOCALPTY
    // 本地命令仍走新建本机终端入口；未编入本地终端的构建明确提示，不静默忽略请求。
    connect(panel, &ClaudeCodePanel::openTerminalRequested,
            this, &MainWindow::openClaudeTerminal);
#else
    connect(panel, &ClaudeCodePanel::openTerminalRequested, this, [this] {
        QMessageBox::information(this, tr("无法恢复会话"), tr("当前构建不支持本地终端，请复制恢复命令到外部终端执行。"));
    });
#endif

    TerminalTabWidget *pane = targetPane();
    const int idx = pane->addTab(panel, uiicon::brandIcon(uiicon::Brand::ClaudeCode), tabName);
    pane->setCurrentIndex(idx);
    // 首次显示由 panel 的 showEvent 触发初始化与首刷（对应Python 行 117-122）
}

#ifdef CUBESHELL_WITH_LOCALPROC
void MainWindow::showCodexPanel()
{
    // 终端和管理页都允许改名，按类型查找，避免命中同名的普通终端。
    for (auto *tabs : allPanes()) {
        for (int i = 0; i < tabs->count(); ++i) {
            if (qobject_cast<CodexPanel *>(tabs->widget(i))) {
                tabs->setCurrentIndex(i);
                return;
            }
        }
    }
    auto *panel = new CodexPanel(this);
    connect(panel, &CodexPanel::openTerminalRequested, this, [this](const CodexLaunch &launch) {
#ifdef CUBESHELL_WITH_LOCALPTY
        if (launch.program.isEmpty()) {
            // 未安装时只有固定的 npm 安装命令需要通过默认 shell 定位 npm。
            openLocalTerminalAtPath(launch.directory, launch.displayCommand);
            return;
        }
        auto *term = openLocalProgram(launch.directory, launch.program, launch.arguments, launch.environment);
        if (!term) return;
        if (auto *pane = paneOf(term))
            renameTab(pane, pane->indexOf(term), launch.displayCommand.section(' ', 0, 1));
#else
        QMessageBox box(QMessageBox::Information, QStringLiteral("Codex"),
                        tr("当前构建不支持本地终端，请复制恢复命令到外部终端执行。"), QMessageBox::Ok, this);
        box.setTextFormat(Qt::PlainText);
        box.setInformativeText(launch.directory + "\n" + launch.displayCommand);
        box.setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        box.exec();
#endif
    });
    auto *pane = targetPane();
    pane->setCurrentIndex(pane->addTab(panel, uiicon::brandIcon(uiicon::Brand::OpenAI), QStringLiteral("Codex")));
}

// 在标签页中打开 DeepSeek Harness 管理面板。
// 与 showHermesPanel 同款的去重逻辑；面板自包含（持有 DshManager），
// 仅管理本机 dsh web 进程，不接远程 executor（本期只做本机）。
void MainWindow::showDshPanel()
{
    const QString tabName = QStringLiteral("DeepSeek Harness");
    // 已有 DeepSeek Harness 标签页 → 直接切过去（主/副分屏都查）。
    for (QTabWidget *tabs : allPanes()) {
        for (int i = 0; i < tabs->count(); ++i) {
            if (tabs->tabText(i) == tabName) {
                tabs->setCurrentIndex(i);
                return;
            }
        }
    }

    auto *panel = new cubeshell::DshPanel(this);
#ifdef CUBESHELL_WITH_LOCALPTY
    // CLI 页请求"在终端运行"→ 新开本机终端跑 dsh CLI（headless/tui）。
    connect(panel, &cubeshell::DshPanel::openCliRequested,
            this, &MainWindow::openDshTerminal);
#else
    connect(panel, &cubeshell::DshPanel::openCliRequested, this, [this](const QString &command) {
        QMessageBox box(QMessageBox::Information, QStringLiteral("DeepSeek Harness"),
                        tr("当前构建不支持本地终端，请复制恢复命令到外部终端执行。"), QMessageBox::Ok, this);
        box.setTextFormat(Qt::PlainText);
        box.setInformativeText(command);
        box.setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        box.exec();
    });
#endif
    TerminalTabWidget *pane = targetPane();
    const int idx = pane->addTab(panel, uiicon::brandIcon(uiicon::Brand::DeepSeek), tabName);
    pane->setCurrentIndex(idx);
}
#endif // CUBESHELL_WITH_LOCALPROC

#ifdef CUBESHELL_WITH_LOCALPTY
// 在新本机终端中执行 claude 命令（延迟 500ms 发送，等 shell 就绪）。
// 对应Python: cube-shell.py::open_claude_terminal（行 1314-1337）
// 鸿蒙：无本地 shell，本函数整体不编译（其唯一发信方也在 LOCALPTY 内摘除）。
void MainWindow::openClaudeTerminal(const QString &command)
{
    QTermWidget *term = openLocalTerminalAt(QString());
    if (!term)
        return;
    // Tab 名改为 claude 语义名。对应Python: add_new_tab(name=tab_name)
    if (QTabWidget *pane = paneOf(term)) {
        const int idx = pane->indexOf(term);
        if (idx >= 0)
            renameTab(pane, idx, claudeTabName(command));
    }
    // 对应Python: QTimer.singleShot(500, _send_terminal_line)；
    // Windows ConPTY 需要 \r 才能执行，macOS/Linux 用 \n。
    QTimer::singleShot(500, term, [term, command]() {
#ifdef Q_OS_WIN
        term->sendText(command + QStringLiteral("\r"));
#else
        term->sendText(command + QStringLiteral("\n"));
#endif
    });
}
#endif // CUBESHELL_WITH_LOCALPTY

#if defined(CUBESHELL_WITH_LOCALPTY) && defined(CUBESHELL_WITH_LOCALPROC)
// 在新本机终端中执行 dsh CLI 命令（延迟 500ms 发送，等 shell 就绪）。
// 与 openClaudeTerminal 同款；DeepSeek Harness 面板的 openCliRequested 触发。
// workingDir 非空时终端起在该目录（恢复会话时传会话原本的工作目录，让 agent
// 的文件操作落在对的项目上）；空则用默认目录。
void MainWindow::openDshTerminal(const QString &command, const QString &workingDir)
{
    QTermWidget *term = openLocalTerminalAt(workingDir);
    if (!term)
        return;
    if (QTabWidget *pane = paneOf(term)) {
        const int idx = pane->indexOf(term);
        if (idx >= 0)
            renameTab(pane, idx, QStringLiteral("dsh"));
    }
    QTimer::singleShot(500, term, [term, command]() {
#ifdef Q_OS_WIN
        term->sendText(command + QStringLiteral("\r"));
#else
        term->sendText(command + QStringLiteral("\n"));
#endif
    });
}
#endif // CUBESHELL_WITH_LOCALPTY && CUBESHELL_WITH_LOCALPROC

// 对应Python: cube-shell.py::_claude_tab_name（行 1282-1300）：
// 命令可能包裹了切目录前缀，按语义提取而非取最后一个 token。
QString MainWindow::claudeTabName(const QString &command)
{
    const QStringList tokens =
        command.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const int i = tokens.indexOf(QStringLiteral("--resume"));
    if (i >= 0 && i + 1 < tokens.size())
        return QStringLiteral("claude:%1").arg(tokens.at(i + 1).left(12));
    if (tokens.contains(QStringLiteral("agents")))
        return QStringLiteral("claude:agents");
    return QStringLiteral("claude");
}

// 隧道池：tunnel.json + 设备凭据解析回调。
// 对应Python: cube-shell.py::tunnel_refresh + open_data(ssh)
void MainWindow::setupTunnels()
{
    m_tunnelPool = new TunnelPool(this);
    m_tunnelPool->setConfigPath(GlobalState::tunnelConfigPath());
    m_tunnelPool->loadConfig();
    m_tunnelPool->setCredentialResolver(
        [this](const QString &deviceName, TunnelSpec &spec, QString &error) {
            // resolved()：隧道要真的建 SSH 连接，需要密码。
            const DeviceEntry e = m_store.resolved(deviceName);
            if (e.name.isEmpty()) {
                error = tr("未找到设备“%1”").arg(deviceName);
                return false;
            }
            // 密码非必填（见 AddDeviceDialog::validate），但隧道没有终端可以
            // 像 SSH 标签页那样就地问（见 TerminalPrompt），空密码连上去只会
            // 得到一句「认证失败」。这里把真因说清楚。
            if (e.usesAgent()) {
                error = tr("设备“%1”使用 ssh-agent 认证；端口转发暂不支持 ssh-agent。")
                            .arg(deviceName);
                return false;
            }
            if (!e.usesKey() && e.password.isEmpty()) {
                error = tr("设备“%1”未保存密码；隧道需要预存密码，"
                           "或改用私钥登录。").arg(deviceName);
                return false;
            }
            const HostPort hp = e.hostPort();
            spec.sshHost = hp.host;
            spec.sshPort = hp.port;
            spec.sshUser = e.username;
            spec.sshPassword = e.password;
            spec.keyType = e.keyType;
            spec.keyFile = e.keyFile;
            // 代理也得带上：设备本身走代理，它的隧道当然也要走同一条路，
            // 否则"终端能连、隧道连不上"。
            spec.proxy = e.proxy;
            return true;
        });
}

// JumpServer / jms:// URL 对接。
// 对应Python: cube-shell.py 中 BastionClient(main_window) 的组装
void MainWindow::setupBastion()
{
    m_bastion = new BastionClient(this);
    connect(m_bastion, &BastionClient::connectRequested,
            this, &MainWindow::onBastionConnect);
}

void MainWindow::handleUrl(const QString &url)
{
#ifdef CUBESHELL_WITH_RDP
    // rdp:// / rdp+ntlm-password:// → 直接开 RDP 标签（不走 BastionClient）。
    // 对应Python: core/rdp/rdp_client.py::build_rdp_url 的 URL 形式
    if (url.startsWith(QLatin1String("rdp://")) || url.startsWith(QLatin1String("rdp+"))) {
        const UrlConnectionInfo info = parseRdpUrl(url);
        if (!info.valid) {
            setStatus({QT_TR_NOOP("无效的 RDP URL：%1"), info.error});
            return;
        }
        RdpSettings settings;
        settings.host = info.host;
        settings.port = info.port;
        settings.username = info.user;
        settings.password = info.password;
        settings.domain = info.domain;
        openRdpTab(settings);
        return;
    }
#endif
    // telnet:// → 直接开 Telnet 标签（不走 BastionClient）。
    // telnet 是 IANA 在案的标准 scheme，网页/文档里的链接本就期望被终端接管。
    // 无 #ifdef：TCP/Telnet 不依赖任何可选组件。
    if (url.startsWith(QLatin1String("telnet://"))) {
        const UrlConnectionInfo info = parseTelnetUrl(url);
        if (!info.valid) {
            setStatus({QT_TR_NOOP("无效的 Telnet URL：%1"), info.error});
            return;
        }
        TcpSettings settings;
        settings.mode = QStringLiteral("telnet");
        settings.host = info.host;
        settings.port = quint16(info.port);
        settings.username = info.user;
        settings.password = info.password;
        // URL 里显式写了用户名 = 意图明确，直接开自动登录（默认值是关的）。
        // 只有用户名没密码也照开：状态机会自动送用户名，密码留给用户手输。
        settings.autoLogin = !info.user.isEmpty();
        openNetTab(settings);
        return;
    }
#ifdef CUBESHELL_WITH_LOCALPTY
    // cubeshell://open-local?path=<dir>[&command=<cmd>] → 直接开本机终端标签。
    // Finder 快速操作 / Windows 右键菜单“在 CubeShell 中打开终端”走的就是这条路径。
    // 必须在此接管：BastionClient::handleUrl 只解析 jms:// 与 ssh://，落到它那里
    // 会得到 valid == false 并被静默丢弃（即菜单点了没反应）。
    // 对应Python: cube-shell.py::handle_open_url 的 cubeshell:// 分支
    // 鸿蒙：无本地 shell，不接管（openLocalTerminalAt 在 LOCALPTY 外不存在）。
    if (url.startsWith(QLatin1String("cubeshell://"))) {
        const UrlConnectionInfo info = parseCubeshellUrl(url);
        if (!info.valid) {
            setStatus({QT_TR_NOOP("无效的 CubeShell URL：%1"), info.error});
            return;
        }
        if (info.action != QLatin1String("open-local")) {
            setStatus({QT_TR_NOOP("不支持的 CubeShell 操作：%1"), info.action});
            return;
        }
        openLocalTerminalAtPath(info.path, info.command);
        return;
    }
#endif
    if (m_bastion)
        m_bastion->handleUrl(url);
}

// 对应Python: core/url_dispatch/bastion_client.py::auto_connect 的 UI 部分
void MainWindow::onBastionConnect(const BastionConnectParams &params)
{
    DeviceEntry device;
    device.name = params.tabName;
    device.username = params.user;
    device.password = params.password;
    device.host = QStringLiteral("%1:%2").arg(params.host).arg(params.port);
    device.port = quint16(params.port);
    device.keyType = params.keyType;
    device.keyFile = params.keyFile;
    // 这条连接落在 JumpServer 的 koko 上，不是资产本身。SFTP 面板要靠这个标记
    // 才能把"代理端不提供文件浏览"说清楚（见 SftpBrowserWidget::setBastionProxied）。
    // 运行时标记，不会写进 devices.json。
    device.viaBastion = true;
    openSshSession(device);
}

void MainWindow::setStatus(i18n::Message message)
{
    m_statusBar->setMessage(std::move(message));
}

// ---------------------------------------------------------------------------
// 设备配置
// ---------------------------------------------------------------------------

void MainWindow::loadDevices()
{
    // Primary search: GlobalState::configFilePath matches Python's
    // appdirs.user_config_dir("cube-shell") → ~/Library/Application Support/cube-shell/
    // on macOS. Additional fallbacks for development / non-standard layouts.
    QStringList candidates;
    candidates << GlobalState::configFilePath(QStringLiteral("config.dat"))
               << QDir::homePath() + QStringLiteral("/.cube-shell/config.dat")
               << QDir::currentPath() + QStringLiteral("/conf/config.dat")
               << QDir::currentPath() + QStringLiteral("/config.dat")
               << QDir::currentPath() + QStringLiteral("/../conf/config.dat");

    m_jsonPath = GlobalState::configFilePath(QStringLiteral("devices.json"));
    bool loaded = false;

    for (const QString &path : candidates) {
        if (!QFileInfo::exists(path))
            continue;
        QString err;
        if (m_store.load(path, &err)) {
            m_configPath = path;
            m_jsonPath = QFileInfo(path).absolutePath() + QStringLiteral("/devices.json");
            loaded = true;
            break;
        }
    }

    // JSON 存在就优先用它（更新）。
    //
    // 这个分支以前嵌在上面的 config.dat 循环里，于是「有 devices.json 但没有
    // config.dat」的用户什么都读不到。迁移之后这条路径变得要命：devices.json
    // 里存的 id 是钥匙串密码的唯一索引，读不到它就等于所有密码都成了孤儿。
    if (QFileInfo::exists(m_jsonPath)) {
        DeviceConfigStore json;
        if (json.loadJson(m_jsonPath)) {
            m_store = json;
            loaded = true;
        }
    }

    if (!loaded) {
        return;
    }

    migrateSecrets();
    refreshDeviceList();
}

// 把「设置 → 代理」那份全局代理的口令推给建连路径。
//
// 为什么要推：口令只在钥匙串里（theme.json 不存明文），而 SSH 建连跑在工作
// 线程上，DeviceConfigStore 又没有锁——让工作线程去查它会与 UI 线程的设备
// 编辑撞车。所以由这里取出来放进 GlobalState 那把锁后面，见
// GlobalState::setSshProxyPassword。
//
// 调用点只有两个：启动装载完设备之后，以及设置页改完之后。放在这两处而不是
// 每个建连入口各调一次，是因为建连入口有 5 个（终端 / 测试连接 / 隧道 /
// SFTP 克隆 / FRP），漏一个的表现是那条路径上"要认证的全局代理"静默失败。
void MainWindow::publishGlobalProxyPassword()
{
    GlobalState &state = GlobalState::instance();
    // 没配全局代理就别去碰钥匙串——解锁可能弹授权框，而绝大多数用户压根没用
    // 这个功能。sshProxyConfig() 只读已在内存里的 theme.json，不碰钥匙串。
    if (state.sshProxyConfig().type == ProxyType::None) {
        state.setSshProxyPassword(QString());
        return;
    }
    state.setSshProxyPassword(m_store.resolvedGlobalProxyPassword());
}

// 把「被引用为跳板机的设备 + 它们的凭据」推给建连路径。
//
// 为什么必须推：makeSshJumpDialer 拿到的是一份按值捕获的设备快照
//（见 SshJumpChain.h）。建链跑在工作线程上，而 DeviceConfigStore 没有锁，让
// 工作线程回头去查它会与 UI 线程的设备编辑撞车；何况跳板机的密码只在钥匙串里，
// 条目自身的 password 字段是空的。不推的结果不是"退化成直连"而是**每次跳板
// 连接都失败**，报"跳板机 xxx 已不存在"——名字还在侧栏里摆着，极难对上。
//
// 只放**真的被谁引用了**的设备，不是全部：解析凭据要读钥匙串，而绝大多数用户
// 一台跳板机都没配。空集合的情况下这个函数一次钥匙串都不碰。
//
// 引用关系要取传递闭包：A 的跳板是 B、B 自己的跳板是 C，展平时会下钻到 C
//（见 flattenJumpChain），C 不在快照里那条链照样断。
void MainWindow::publishJumpHostCatalog(const QStringList &extraHopIds)
{
    // --- 收集被引用的 id（含传递闭包）---
    QSet<QString> wanted;
    QStringList pending;
    const auto enqueue = [&](const QStringList &ids) {
        for (const QString &id : ids) {
            if (!id.isEmpty() && !wanted.contains(id)) {
                wanted.insert(id);
                pending.append(id);
            }
        }
    };

    // 先塞未落盘的那份（对话框里刚选好、还没保存的引用），再扫存储。
    // 顺序无所谓——wanted 去重，下面的下钻队列会把两边的嵌套一起展开。
    enqueue(extraHopIds);

    const QList<DeviceEntry> devices = m_store.devices();
    for (const DeviceEntry &e : devices) {
        if (e.proxy.type == ProxyType::JumpHost)
            enqueue(e.proxy.hopIds);
    }
    // 全局代理也可以是「跳转服务器」，那一份的 hopIds 同样要能查到。
    const ProxyConfig globalProxy = GlobalState::instance().sshProxyConfig();
    if (globalProxy.type == ProxyType::JumpHost)
        enqueue(globalProxy.hopIds);

    // 下钻。pending 是工作队列，wanted 兼作已访问集合，所以配置成环也会自然收敛
    //（真正的环检测在 flattenJumpChain 里，这里只需保证不死循环）。
    while (!pending.isEmpty()) {
        const QString id = pending.takeLast();
        for (const DeviceEntry &e : devices) {
            if (e.id != id)
                continue;
            if (e.proxy.type == ProxyType::JumpHost)
                enqueue(e.proxy.hopIds);
            break;
        }
    }

    if (wanted.isEmpty()) {
        GlobalState::instance().setJumpHostCatalog({});
        return;
    }

    // --- 解析凭据 ---
    // 这里才第一次碰钥匙串。DeviceConfigStore 是聚合条目 + 读一次就缓存
    //（见 ensureSecretsLoaded），所以哪怕引用了十台跳板机也只有一次解锁。
    QList<DeviceEntry> catalog;
    catalog.reserve(wanted.size());
    for (const DeviceEntry &e : devices) {
        if (!wanted.contains(e.id))
            continue;
        DeviceEntry snapshot = e;
        // 用密钥 / ssh-agent 登录的跳板机不需要密码；不判这一下会让「有密钥
        // 的设备」也去读一次钥匙串，白白多一次解锁。
        if (!snapshot.usesKey() && !snapshot.usesAgent())
            snapshot.password = m_store.resolvedPassword(e.id);
        // 跳板机自己可能还在 HTTP/SOCKS5 代理后面（第一跳会尊重这份配置，
        // 见 SshJumpChain 的 effectiveHopProxy），那个代理的口令也得带上。
        if (snapshot.proxy.needsHostPort())
            snapshot.proxy.password = m_store.resolvedProxyPassword(e.id);
        catalog.append(std::move(snapshot));
    }
    GlobalState::instance().setJumpHostCatalog(catalog);
}

// 明文密码 → 钥匙串的一次性迁移。详见 core/config/SecretMigration.h。
void MainWindow::migrateSecrets()
{
    if (!m_store.needsMigration())
        return;

    const SecretMigration::Result r = SecretMigration::run(m_store, m_jsonPath);
    switch (r.status) {
    case SecretMigration::Result::NotNeeded:
        break;
    case SecretMigration::Result::Unsupported:
        // Windows/Linux 后端补齐前会走到这里。密码仍是明文，但文件权限已经
        // 收到 0600。只在状态栏说一句——每次启动弹一个用户改不了的模态框
        // 没有意义。
        setStatus({QT_TR_NOOP("当前平台暂不支持系统密钥库，设备密码仍以明文保存"
                     "（文件权限已限制为仅本人可读）")});
        break;
    case SecretMigration::Result::Migrated:
        if (r.migrated > 0) {
            QMessageBox::information(
                this, tr("密码已迁移"),
                tr("已将 %1 个设备密码从配置文件迁入系统钥匙串，"
                   "配置文件中不再保存明文密码。\n\n"
                   "迁移前的配置已备份到：\n%2\n\n"
                   "确认各设备均可正常连接后，建议手动删除该备份文件"
                   "（它仍含明文密码）。")
                    .arg(r.migrated).arg(r.backupPath));
        }
        break;
    case SecretMigration::Result::Failed:
        // 失败时明文原样保留，功能不受影响，下次启动会再试一次。
        QMessageBox::warning(
            this, tr("密码迁移未完成"),
            tr("未能将设备密码迁入系统钥匙串：%1\n\n"
               "配置文件中的密码保持不变，设备仍可正常连接，"
               "下次启动会自动重试。").arg(r.error));
        break;
    }
}

void MainWindow::updateDeviceListStatus()
{
    m_deviceList->setStatus(m_hasDeviceList ? tr("共 %1 个设备").arg(m_store.count())
        : tr("未找到 config.dat — 请使用“文件 ▸ 打开 config.dat…”"));
}

void MainWindow::refreshDeviceList()
{
    m_deviceList->setDevices(m_store.devices());
    m_hasDeviceList = true;
    updateDeviceListStatus();
    // 设备集合变了 → 跳板机快照跟着重发一次。
    //
    // 挂在这里而不是在每个改设备的地方各调一次：改设备的入口有 6 个（装载 /
    // 新增 / 编辑 / 删除 / 导入 / 分组变更），而 refreshDeviceList 是它们共同的
    // 收尾。漏一个的表现是编辑完跳板机之后仍在用旧凭据连——那种 bug 从现象上
    // 完全看不出根因。没有跳板机时这一步不碰钥匙串（见 publishJumpHostCatalog）。
    publishJumpHostCatalog();
    refreshDashboard();
}

bool MainWindow::saveDevices()
{
    if (m_jsonPath.isEmpty())
        m_jsonPath = GlobalState::configFilePath(QStringLiteral("devices.json"));
    QDir().mkpath(QFileInfo(m_jsonPath).absolutePath());
    QString err;
    if (!m_store.saveJson(m_jsonPath, &err)) {
        QMessageBox::warning(this, tr("保存失败"), err);
        return false;
    }
    // 密码与设备条目必须一起落盘：只写 JSON 会让新增设备连不上（钥匙串里没有
    // 它的密码），只写钥匙串会在下次启动时留下对不上号的孤儿。
    if (!m_store.flushSecrets(&err)) {
        QMessageBox::warning(this, tr("保存密码失败"),
                             tr("设备已保存，但密码未能写入系统钥匙串：%1").arg(err));
        return false;
    }
    setStatus({QT_TR_NOOP("已保存 %1 个设备 → %2"), QString::number(m_store.count()), m_jsonPath});
    return true;
}

namespace {

// 跳板机下拉的候选设备。
//
// 只列 SSH 设备：跳板机得能开 direct-tcpip 通道，串口/RDP/裸 TCP 主机做不到。
// 按名字排序是必要的而不是好看——devices() 出自 QHash，顺序每次运行都可能不同，
// 不排的话下拉里的条目会随机跳位置。
QList<ProxyDeviceItem> proxyDeviceCatalog(const DeviceConfigStore &store)
{
    QList<ProxyDeviceItem> out;
    for (const DeviceEntry &e : store.devices()) {
        if (!e.isSsh() || e.id.isEmpty())
            continue;   // id 为空的条目引用不了（hopIds 存的就是 id）
        out.append({e.id, e.name});
    }
    std::sort(out.begin(), out.end(), [](const ProxyDeviceItem &a, const ProxyDeviceItem &b) {
        return a.name.localeAwareCompare(b.name) < 0;
    });
    return out;
}

} // namespace

void MainWindow::addDevice()
{
    AddDeviceDialog dlg(this);
    // 测试连接用：新建设备密码就在表单里，这个回调通常返回空，仅为统一接口。
    dlg.setPasswordResolver([this](const QString &id) { return m_store.resolvedPassword(id); });
    // 跳板机候选。新建设备还没有 id，不必排除自己。
    dlg.setProxyDeviceCatalog(proxyDeviceCatalog(m_store));
    dlg.setProxyPasswordResolver(
        [this](const QString &id) { return m_store.resolvedProxyPassword(id); });
    // 「测试连接」用：把对话框里刚选好、还没保存的跳板机推进快照，否则一测就报
    // "跳板机已不存在"（见 AddDeviceDialog::setJumpHostPublisher）。
    dlg.setJumpHostPublisher(
        [this](const QStringList &hopIds) { publishJumpHostCatalog(hopIds); });
    if (dlg.exec() != QDialog::Accepted) {
        // 测试连接可能往快照里塞过一台没落盘的跳板机，撤销时收回来：
        // 那份快照带着解析好的明文凭据，没必要为一个被放弃的编辑一直留在内存里。
        publishJumpHostCatalog();
        return;
    }
    // 新建设备：dlg.device() 已在构造时分配好 id，密码随条目带进来，
    // addDevice 负责把它搬进密码表（代理口令同办，见其实现）。
    m_store.addDevice(dlg.device());
    refreshDeviceList();
    saveDevices();
}

void MainWindow::editDevice(const QString &name)
{
    const DeviceEntry *found = m_store.find(name);
    if (!found)
        return;
    // 值副本，不是指针。find() 返回的是哈希内部地址，下面的 removeDevice()
    // 一执行就失效，继续用就是 use-after-free。
    const DeviceEntry old = *found;

    AddDeviceDialog dlg(this);
    // 先喂目录再 setDevice：两种顺序都对（控件内部会拿存着的目录重建下拉），
    // 但先喂目录能让 setDevice 一次就把跳板机选中，少一轮重建。
    dlg.setProxyDeviceCatalog(proxyDeviceCatalog(m_store), old.id);
    dlg.setDevice(old);
    // 钥匙串里已有密码时，密码框允许留空（校验放行、占位符提示）。
    // 不告诉对话框这件事，迁移一完成所有 RDP 设备就都保存不了了。
    dlg.setHasStoredPassword(m_store.hasPassword(old.id));
    dlg.setHasStoredProxyPassword(m_store.hasProxyPassword(old.id));
    // 测试连接用：编辑态密码框可能留空（"留空则不修改"），按 id 取钥匙串里的真实密码。
    dlg.setPasswordResolver([this](const QString &id) { return m_store.resolvedPassword(id); });
    dlg.setProxyPasswordResolver(
        [this](const QString &id) { return m_store.resolvedProxyPassword(id); });
    // 同 addDevice：测试连接要能看到还没保存的那一跳。
    dlg.setJumpHostPublisher(
        [this](const QStringList &hopIds) { publishJumpHostCatalog(hopIds); });
    if (dlg.exec() != QDialog::Accepted) {
        publishJumpHostCatalog();   // 撤销：收回测试连接临时推进去的凭据
        return;
    }

    DeviceEntry edited = dlg.device();
    edited.id = old.id;    // 改名也好改协议也好，id 终生不变——它是密码的索引

    // Name may have changed: remove the old key, insert the new.
    m_store.removeDevice(name);
    m_store.addDevice(edited);
    // 只有用户真的动过密码框才覆盖。空密码框是「没改」而不是「清空」，
    // 照单全收会让人一改端口就把密码丢了。
    if (dlg.passwordEdited())
        m_store.setPassword(old.id, edited.password);
    // 代理口令同理。addDevice 已经收下了非空的那份，这里补的是"用户主动清空"
    // 这一种情况——setProxyPassword(id, "") 才会真的删掉已存的口令。
    if (dlg.proxyPasswordEdited())
        m_store.setProxyPassword(old.id, edited.proxy.password);

    refreshDeviceList();
    saveDevices();
}

void MainWindow::removeDevice(const QStringList &names)
{
    if (names.isEmpty())
        return;

    // 批量删除的确认框要把名字都列出来，而不是只报个数字：这一步不可撤销，
    // 「确定删除 7 个配置吗」等于让人盲签。列表过长就截断，免得对话框超出屏幕。
    QString detail;
    if (names.size() == 1) {
        detail = tr("确定要删除“%1”吗？此操作无法恢复。").arg(names.constFirst());
    } else {
        constexpr int kMaxListed = 10;
        QStringList listed = names.mid(0, kMaxListed);
        if (names.size() > kMaxListed)
            listed << tr("…（其余 %1 项）").arg(names.size() - kMaxListed);
        detail = tr("确定要删除以下 %1 个配置吗？此操作无法恢复。").arg(names.size())
            + QStringLiteral("\n\n") + listed.join(QLatin1Char('\n'));
    }
    if (QMessageBox::question(this, tr("删除配置"), detail) != QMessageBox::Yes)
        return;

    for (const QString &name : names) {
        // 先清密码再删条目：flushSecrets 只保留仍被引用的 id，
        // 顺序反了这条密码就会在钥匙串里变成永远清理不掉的孤儿。
        // forgetSecrets 而非 setPassword(id, "")：代理口令也要一起清（见其注释）。
        if (const DeviceEntry *e = m_store.find(name))
            m_store.forgetSecrets(e->id);
        m_store.removeDevice(name);
    }
    // 刷新与落盘在循环外只做一次：refreshDeviceList 会重发跳板机快照、
    // saveDevices 会写 JSON + 钥匙串，塞进循环就是 N 倍开销和 N 次失败弹窗。
    refreshDeviceList();
    saveDevices();
}

// 对应Python: cube-shell.py::export_config（导出设备配置；C++ 侧快捷键为 Shift+Ctrl+O）
void MainWindow::exportDevices()
{
    const QString path = QFileDialog::getSaveFileName(
        this, tr("导出设备配置"), QDir::homePath() + QStringLiteral("/devices.json"),
        QStringLiteral("JSON (*.json)"));
    if (path.isEmpty())
        return;
    QString err;
    // exportJson 而非 saveJson：导出物要给人拷来拷去，不带密码也不带 id。
    if (m_store.exportJson(path, &err)) {
        setStatus({QT_TR_NOOP("已导出 %1 个设备 → %2（不含密码）"), QString::number(m_store.count()), path});
        QMessageBox::information(
            this, tr("导出完成"),
            tr("已导出 %1 个设备到：\n%2\n\n"
               "出于安全考虑，导出文件不包含密码。\n"
               "在其他机器导入后需要重新输入密码。").arg(m_store.count()).arg(path));
    } else {
        QMessageBox::warning(this, tr("导出失败"), err);
    }
}

// 对应Python: cube-shell.py::import_config（导入设备配置 Shift+Ctrl+I）
void MainWindow::importDevices()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("导入设备配置"), QDir::homePath(),
        tr("设备配置 (*.json *.dat);;所有文件 (*)"));
    if (path.isEmpty())
        return;
    DeviceConfigStore imported;
    QString err;
    bool ok = false;
    if (path.endsWith(QLatin1String(".json")))
        ok = imported.loadJson(path, &err);
    else
        ok = imported.load(path, &err);
    if (!ok) {
        QMessageBox::warning(this, tr("导入失败"), err);
        return;
    }

    int renamed = 0;
    for (const DeviceEntry &src : imported.devices()) {
        DeviceEntry e = src;
        // 外部文件的 id 一律不可信：同一份导出文件导入两次就会撞 id，
        // 手写的文件可能压根没有。清空让 addDevice 现分配一个。
        const QString importedId = e.id;
        e.id.clear();
        // 重名不再静默覆盖。以前覆盖的只是一条配置；现在会让原设备的密码
        // 在钥匙串里变成孤儿，而新设备又没有密码——坏得无声无息。
        if (m_store.find(e.name)) {
            int n = 2;
            QString candidate;
            do {
                candidate = tr("%1 (导入 %2)").arg(src.name).arg(n++);
            } while (m_store.find(candidate));
            e.name = candidate;
            ++renamed;
        }
        // cachedPassword 而非 resolved：只取导入文件自带的密码，
        // 不去解锁本机钥匙串（那里按 importedId 查也只会查到别人的东西）。
        e.password = imported.cachedPassword(importedId);
        m_store.addDevice(e);
    }
    refreshDeviceList();
    saveDevices();
    if (renamed > 0) {
        setStatus({QT_TR_NOOP("已导入 %1 个设备（%2 个重名已自动改名）"), QString::number(imported.count()), QString::number(renamed)});
    } else {
        setStatus({QT_TR_NOOP("已导入 %1 个设备"), QString::number(imported.count())});
    }
}

// ---------------------------------------------------------------------------
// 标签 / 分屏
// ---------------------------------------------------------------------------

void MainWindow::closeTabIn(QTabWidget *tabs, int index)
{
    QWidget *w = tabs->widget(index);
    if (!w)
        return;
    if (auto *page = qobject_cast<ManagerPage *>(w)) {
        closeManagerPage(page);
        return;
    }
    if (w && w == m_homePage)
        return;   // 首页常驻，不可关闭
    for (auto *page : m_managerPages)
        if (page->source() == w)
            page->setSourceAvailable(false);
#ifdef CUBESHELL_WITH_LOCALPROC
    // Workers retain an executor snapshot. Keep it (and its shared SshClient)
    // alive until managers have joined their jobs, even after the tab is gone.
    for (auto *executor : w->findChildren<CommandExecutor *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (executor->property("managerExecutor").toBool()) {
            executor->cancel();
            executor->setParent(this);
        }
    }
#endif
    // 先断底层 socket 再安排销毁：左侧 SFTP 浏览器的 deleteLater 先于 tab 执行，
    // 其析构要取消并 join 传输线程。socket 还活着时，走主 session 通道的传输流
    // 只能靠 EAGAIN 轮询看取消标志（每轮最长 5s），可能打穿 join 预算、
    // 逼得析构走泄漏兜底。shutdownSocket 幂等（~SshSessionTab 会再调一次），
    // 且只做 ::shutdown(fd)，与仍在跑的终端读循环并发安全。
    if (auto *session = qobject_cast<SshSessionTab *>(w)) {
        if (session->terminal() && session->terminal()->sshClient())
            session->terminal()->sshClient()->shutdownSocket();
    }
    // 先清理左侧挂接的文件浏览器（已 reparent 到 m_browserStack，
    // 不会随 tab 页销毁）。先于 tab 销毁，保证 SftpClient 早于 SshClient 析构。
    if (QWidget *browser = m_tabBrowsers.take(w)) {
        m_browserStack->removeWidget(browser);
        browser->deleteLater();
    }
#ifdef CUBESHELL_WITH_LOCALPROC
    // 会话标签被关闭：其 dockerExecutor 将随之销毁，先从 Docker 后端撤下。
    if (m_dockerManager && m_dockerExecutor && managerSource(m_dockerManagerDialog) == w) {
        m_dockerManager->setRemoteExecutor(nullptr);
        m_dockerExecutor = nullptr;
    }
    if (m_dockerCatalogSession == w) {
        m_dockerCatalogManager->setRemoteExecutor(nullptr);
        m_dockerCatalogExecutor = nullptr;
        m_dockerSoftDialog->setEnabled(false);
    }
    if (m_kubeManager && m_kubeExecutor && managerSource(m_kubeManagerDialog) == w) {
        m_kubeManager->stopPodLogs();
        for (const auto &forward : m_kubeManager->portForwards())
            m_kubeManager->stopPortForward(forward.id);
        m_kubeManager->setRemoteExecutor(nullptr);
        m_kubeManager->setExecutorFactory(nullptr);
        m_kubeExecutor = nullptr;
    }
    // 同理撤下该会话的 nginx executor。
    if (m_nginxManager && m_nginxExecutor && managerSource(m_nginxManagerDialog) == w) {
        m_nginxManager->setRemoteExecutor(nullptr);
        m_nginxExecutor = nullptr;
    }
#endif
    // 先取消进程管理的任务并撤下连接，再销毁它所属的标签页。
    if (m_processSession == w) {
        if (m_processManagerDialog)
            m_processManagerDialog->setClient(nullptr);
        m_processSession = nullptr;
    }
    // AI Agent 清理：标签关闭时销毁对应的 SshAiAgent（其 executor 随标签销毁，
    // 必须先于标签 deleteLater 停掉执行线程）。
    // 对应Python: cube-shell.py 标签关闭处 _ai_agents.pop()
    if (auto *session = qobject_cast<SshSessionTab *>(w)) {
        if (auto *agent = m_aiAgents.take(session)) {
            if (agent == m_activeAiAgent) {
                disconnectAiFromAgent(agent);
                m_activeAiAgent = nullptr;
                m_aiPanel->setStatus(false);
            }
            agent->shutdown();
            delete agent;
        }
    }
#ifdef CUBESHELL_WITH_RDP
    // RDP 标签关闭：先断开连接（停 FreeRDP 后端线程/外部客户端进程），再销毁面板。
    // 对应Python: cube-shell.py::off_rdp 里的 widget.stop()
    if (auto *rdp = qobject_cast<RdpPanel *>(w))
        rdp->client()->disconnectFromHost();
#endif
#ifdef CUBESHELL_WITH_SERIAL
    // 串口标签关闭：先关端口（顺带停日志文件），再销毁面板。
    if (auto *serial = qobject_cast<SerialTerminalWidget *>(w))
        serial->client()->close();
#endif
    // TCP/Telnet 标签关闭：先断 socket（顺带停日志文件），再销毁面板。
    // 放在 #ifdef 之外——这两个协议无条件编译。
    if (auto *net = qobject_cast<NetTerminalWidget *>(w))
        net->client()->disconnectFromHost();
    tabs->removeTab(index);
    if (w)
        w->deleteLater();
    pruneEmptyPanes();
    // 关闭标签后，活动 pane 可能已被清理（pruneEmptyPanes）——刷新时指定
    // 首个 pane，避免 activeTabWidget() 返回已销毁的 QPointer。
    updateLeftPanel(m_panes.isEmpty() ? nullptr : m_panes.first());
    updateWindowTitle();
}

void MainWindow::closeCurrentTab()
{
    QTabWidget *tabs = activeTabWidget();
    if (tabs && tabs->count() > 0)
        requestCloseTab(tabs, tabs->currentIndex());
}

// 用户主动关闭标签的统一入口：有活动连接时先确认。
// 程序自身触发的关闭（shell 退出、连接失败）直接走 closeTabIn，不打扰用户。
void MainWindow::requestCloseTab(QTabWidget *tabs, int index)
{
    if (!tabs || index < 0 || index >= tabs->count())
        return;
    requestCloseTabs(tabs, {tabs->widget(index)});
}

void MainWindow::requestCloseTabs(QPointer<QTabWidget> tabs, const QList<QPointer<QWidget>> &pages)
{
    if (!tabs || pages.isEmpty() || !confirmDiscardSessions(pages, false))
        return;
    // 确认框运行嵌套事件循环：会话可能自行结束，最后一个标签退出会连分屏一起销毁。
    // 只关闭原分屏中仍存活的目标；不按旧下标关，也不把新建/移入的标签算进去。
    for (const auto &page : pages) {
        if (!tabs)
            return;
        if (!page || page == m_homePage)
            continue;
        const int now = tabs->indexOf(page);
        if (now >= 0)
            closeTabIn(tabs, now);
    }
}

// page 是否承载着一条活着的连接/进程（关掉它会丢东西）。
//  - 本机终端：标签页本身就是 QTermWidget，shell 进程在跑；
//  - SSH / RDP / 串口 / TCP·Telnet：以标签左侧状态点为准（连上才算，
//    已断开或还没连上的标签关掉没有损失，不必确认）；
//  - Hermes / Claude Code 等管理面板：不是连接，不算。
bool MainWindow::isLiveSession(QWidget *page) const
{
    if (!page || page == m_homePage)
        return false;
    if (qobject_cast<QTermWidget *>(page))
        return true;
    bool connectable = qobject_cast<SshSessionTab *>(page) != nullptr
                       || qobject_cast<NetTerminalWidget *>(page) != nullptr;
#ifdef CUBESHELL_WITH_RDP
    connectable = connectable || qobject_cast<RdpPanel *>(page) != nullptr;
#endif
#ifdef CUBESHELL_WITH_SERIAL
    connectable = connectable || qobject_cast<SerialTerminalWidget *>(page) != nullptr;
#endif
    if (!connectable)
        return false;
    QTabWidget *tabs = paneOf(page);
    if (!tabs)
        return false;
    auto *dot = qobject_cast<TabStatusDot *>(
        tabs->tabBar()->tabButton(tabs->indexOf(page), QTabBar::LeftSide));
    // 找不到状态点时按"活动"处理：宁可多问一次，不要静默断连。
    return !dot || dot->isConnected();
}

// 关闭 pages / 退出应用前的确认。返回 true 表示继续。
// 没有活动会话、或用户此前勾过"不再提示"时不弹框直接放行。
bool MainWindow::confirmDiscardSessions(const QList<QPointer<QWidget>> &pages, bool quitting)
{
    for (const auto &page : pages) {
        auto *hermes = qobject_cast<HermesPanel *>(page.data());
        if (hermes && !hermes->confirmClose()) return false;
#ifdef CUBESHELL_WITH_LOCALPROC
        auto *dsh = qobject_cast<cubeshell::DshPanel *>(page.data());
        if (dsh && !dsh->confirmClose()) return false;
        auto *codex = qobject_cast<CodexPanel *>(page.data());
        if (codex && !codex->confirmClose()) return false;
#endif
    }
    QStringList liveNames;
    for (QWidget *page : pages) {
        if (!isLiveSession(page))
            continue;
        QTabWidget *tabs = paneOf(page);
        liveNames.append(tabs ? plainTabTitle(tabs, tabs->indexOf(page)) : QString());
    }
    if (liveNames.isEmpty())
        return true;

    const char *key = quitting ? app_settings::kConfirmQuit
                               : app_settings::kConfirmCloseSession;
    QSettings qs;
    if (!qs.value(QLatin1String(key), true).toBool())
        return true;

    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(quitting ? tr("退出") : tr("关闭会话"));
    if (quitting) {
        box.setText(tr("还有 %n 个活动会话，退出将断开全部连接。", nullptr,
                       int(liveNames.count())));
    } else if (liveNames.count() == 1) {
        box.setText(tr("确定关闭会话“%1”？").arg(liveNames.first()));
        box.setInformativeText(tr("连接将被断开，正在运行的任务会中止。"));
    } else {
        box.setText(tr("将关闭 %n 个活动会话，连接都会断开。", nullptr,
                       int(liveNames.count())));
    }
    if (quitting || liveNames.count() > 1) {
        // 列出会话名，让用户看清楚到底断哪些（过多时截断，免得对话框撑满屏幕）。
        const int kMaxListed = 8;
        QStringList listed = liveNames.mid(0, kMaxListed);
        if (liveNames.count() > kMaxListed)
            listed.append(tr("… 等 %1 个").arg(liveNames.count()));
        box.setInformativeText(listed.join(QLatin1Char('\n')));
    }
    QPushButton *proceed = box.addButton(quitting ? tr("退出") : tr("关闭"),
                                         QMessageBox::AcceptRole);
    QPushButton *cancel = box.addButton(QMessageBox::Cancel);
    // 默认按钮给"取消"：误触快捷键后用户往往还在继续敲命令，随手一个回车
    // 不应该把会话送走。Esc 同样是取消。
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    auto *dontAsk = new QCheckBox(tr("不再提示（可在“通用设置”中恢复）"), &box);
    box.setCheckBox(dontAsk);
    box.exec();

    if (box.clickedButton() != proceed)
        return false;
    // 只有确认执行时才记住"不再提示"——取消的同时关掉提示不符合直觉。
    if (dontAsk->isChecked())
        qs.setValue(QLatin1String(key), false);
    return true;
}

// 去掉广播成员标记"◉ "后的标签标题（用于窗口标题和确认框）。
QString MainWindow::plainTabTitle(QTabWidget *tabs, int index) const
{
    if (!tabs || index < 0 || index >= tabs->count())
        return QString();
    QString text = tabs->tabText(index);
    const QString marker = QStringLiteral("◉ ");
    if (text.startsWith(marker))
        text = text.mid(marker.length());
    return text;
}

void MainWindow::markTabDisconnected(QWidget *page)
{
    auto caption = page->property(kTabCaption).value<TabCaption>();
    caption.disconnected = true;
    page->setProperty(kTabCaption, QVariant::fromValue(caption));
    updateBroadcastMarkers();
    updateWindowTitle();
}

// 窗口标题：当前会话名 + 应用名。首页或没有标签时只显示应用名。
void MainWindow::updateWindowTitle()
{
    const QString app = QStringLiteral("cubeShell");
    QTabWidget *tabs = activeTabWidget();
    QWidget *page = tabs ? tabs->currentWidget() : nullptr;
    QString session;
    if (page && page != m_homePage)
        session = plainTabTitle(tabs, tabs->currentIndex());
    setWindowTitle(session.isEmpty() ? app
                                     : QStringLiteral("%1 — %2").arg(session, app));
}

// 给标签改名并同步窗口标题。连接建立后各协议都会把标签从占位名换成真实主机名，
// 当前标签的改名必须反映到窗口标题上；QTabWidget 没有"标题变了"的信号，
// 所以改名统一走这里。
void MainWindow::renameTab(QTabWidget *tabs, int index, const QString &text)
{
    if (!tabs || index < 0 || index >= tabs->count())
        return;
    QWidget *page = tabs->widget(index);
    page->setProperty(kTabCaption, QVariant::fromValue(TabCaption{text, {}}));
    tabs->setTabText(index, m_broadcastTargets.contains(page) ? QStringLiteral("◉ ") + text : text);
    updateWindowTitle();
}

// ---------------------------------------------------------------------------
// 窗口状态记忆 / 退出确认
// ---------------------------------------------------------------------------

void MainWindow::restoreWindowState()
{
    QSettings qs;
#ifndef CUBESHELL_PLATFORM_OHOS
    // 鸿蒙的窗口位置/大小由系统窗口管理器接管，这里不强行恢复几何。
    // restoreGeometry 自带越界保护：保存时的屏幕已拔掉会落回可用屏幕。
    const QByteArray geometry = qs.value(QLatin1String(app_settings::kWindowGeometry)).toByteArray();
    if (!geometry.isEmpty())
        restoreGeometry(geometry);
#endif
    // dock（AI 面板）与工具栏布局。restoreState 会连可见性一起恢复：
    //  - 片段按钮栏的显隐有自己的持久化开关且空片段集时要收起，恢复后重新裁决一次；
    //  - AI 面板若恢复为显示，补上"显示时绑定当前会话"那一步（见 toggleAiPanel）。
    const QByteArray state = qs.value(QLatin1String(app_settings::kWindowState)).toByteArray();
    if (!state.isEmpty() && restoreState(state)) {
        rebuildSnippetBar();
        if (m_aiDock && !m_aiDock->isHidden())
            connectAiToCurrentTab();
    }
    const QByteArray splitter = qs.value(QLatin1String(app_settings::kMainSplitter)).toByteArray();
    if (!splitter.isEmpty())
        m_splitter->restoreState(splitter);
}

void MainWindow::saveWindowState()
{
    QSettings qs;
    qs.setValue(QLatin1String(app_settings::kWindowGeometry), saveGeometry());
    qs.setValue(QLatin1String(app_settings::kWindowState), saveState());
    qs.setValue(QLatin1String(app_settings::kMainSplitter), m_splitter->saveState());
}

// 关窗 / 退出（菜单"退出"、Cmd+Q、窗口关闭按钮都会走到这里）。
void MainWindow::closeEvent(QCloseEvent *event)
{
    QList<QPointer<QWidget>> pages;
    for (QTabWidget *tabs : allPanes()) {
        for (int i = 0; i < tabs->count(); ++i)
            pages.append(tabs->widget(i));
    }
    if (!confirmDiscardSessions(pages, true)) {
        event->ignore();
        return;
    }
    saveWindowState();
    QMainWindow::closeEvent(event);
}

void MainWindow::nextTab()
{
    QTabWidget *tabs = activeTabWidget();
    if (tabs->count() > 1)
        tabs->setCurrentIndex((tabs->currentIndex() + 1) % tabs->count());
}

void MainWindow::prevTab()
{
    QTabWidget *tabs = activeTabWidget();
    if (tabs->count() > 1)
        tabs->setCurrentIndex((tabs->currentIndex() + tabs->count() - 1) % tabs->count());
}

// 标签右键菜单。对应Python: 标签栏右键（关闭/其他/分屏）
void MainWindow::showTabContextMenu(QTabWidget *tabs, const QPoint &pos)
{
    const int index = tabs->tabBar()->tabAt(pos);
    if (index < 0)
        return;
    if (tabs->widget(index) == m_homePage)
        return;   // 首页没有关闭/分屏菜单
    QMenu menu(this);
    const QPointer<QTabWidget> pane(tabs);
    const QPointer<QWidget> anchor(tabs->widget(index));
    // 菜单本身也有事件循环：用户点动作时锚点可能已经换了下标或退出。
    menu.addAction(tr("关闭"), this, [this, pane, anchor]() {
        requestCloseTabs(pane, {anchor});
    });
    const auto closeOthers = [this, pane, anchor](bool rightOnly) {
        if (!pane || !anchor)
            return;
        const int keep = pane->indexOf(anchor);
        if (keep < 0)
            return;
        QList<QPointer<QWidget>> pages;
        for (int i = pane->count() - 1; i >= (rightOnly ? keep + 1 : 0); --i) {
            QWidget *page = pane->widget(i);
            if (i != keep && page != m_homePage)
                pages.append(page);
        }
        requestCloseTabs(pane, pages);
    };
    menu.addAction(tr("关闭其他标签页"), this, [closeOthers]() { closeOthers(false); });
    menu.addAction(tr("关闭右侧标签页"), this, [closeOthers]() { closeOthers(true); });
    menu.addSeparator();
    menu.addAction(tr("水平分屏"), this, [this, tabs, index]() {
        splitTab(tabs, index, Qt::Horizontal);
    });
    menu.addAction(tr("垂直分屏"), this, [this, tabs, index]() {
        splitTab(tabs, index, Qt::Vertical);
    });
    // 多会话广播：把本标签加入/移出广播集合（集合非空时广播只发给集合内标签）。
    QWidget *menuPage = tabs->widget(index);
    // 只有含终端的会话标签才能参与广播（首页/RDP 无 QTermWidget）。
    QTermWidget *menuTerm = qobject_cast<QTermWidget *>(menuPage);
    if (!menuTerm && menuPage)
        menuTerm = menuPage->findChild<QTermWidget *>();
    if (menuTerm) {
        menu.addSeparator();
        const bool member = m_broadcastTargets.contains(QPointer<QWidget>(menuPage));
        menu.addAction(member ? tr("移出广播") : tr("加入广播"), this,
                       [this, menuPage]() { toggleBroadcastTarget(menuPage); });
    }

    // SSH 会话日志录制（审计追溯）。Telnet/串口面板里有自己的录制复选框，
    // SSH 终端没有面板工具栏，录制开关放在标签右键菜单里。
    if (auto *session = qobject_cast<SshSessionTab *>(menuPage)) {
        SshTerminalWidget *term = session->terminal();
        if (term) {
            const bool logging = term->isSessionLogging();
            menu.addAction(logging ? tr("停止录制日志") : tr("录制会话日志…"), this,
                           [this, term, menuPage]() {
                if (term->isSessionLogging()) {
                    const QString path = term->sessionLogPath();
                    term->setSessionLogging(false);
                    setStatus({QT_TR_NOOP("已停止录制：%1"), path});
                } else {
                    QString err;
                    if (term->setSessionLogging(true, &err))
                        setStatus({QT_TR_NOOP("录制中：%1"), term->sessionLogPath()});
                    else if (!err.isEmpty())
                        QMessageBox::warning(this, tr("录制失败"), err);
                }
                (void)menuPage;
            });
        }
    }
    // 已有多个分屏时，允许把标签直接搬到指定的另一个分屏（不新建 pane）。
    if (m_panes.count() > 1) {
        QMenu *moveMenu = menu.addMenu(tr("移动到分屏"));
        for (int p = 0; p < m_panes.count(); ++p) {
            TerminalTabWidget *dest = m_panes[p];
            if (dest == tabs)
                continue;   // 已在此分屏
            moveMenu->addAction(tr("分屏 %1").arg(p + 1), this,
                                [this, tabs, index, dest]() {
                if (index < 0 || index >= tabs->count())
                    return;
                if (tabs->widget(index) == m_homePage)
                    return;
                const QString title = tabs->tabText(index);
                const QIcon tabIcon = tabs->tabIcon(index);
                QWidget *w = tabs->widget(index);
                tabs->removeTab(index);
                const int newIdx = dest->addTab(w, tabIcon, title);
                decorateSessionTab(dest, newIdx);
                dest->setCurrentIndex(newIdx);
                pruneEmptyPanes();
                dest->setFocus();
            });
        }
    }
    menu.exec(tabs->tabBar()->mapToGlobal(pos));
}

// 把标签拆到一个新建的相邻分屏。对应Python: ui/ 拖拽分屏逻辑（简化为菜单驱动）
void MainWindow::splitTab(QTabWidget *source, int index, Qt::Orientation orientation)
{
    if (index < 0 || index >= source->count())
        return;
    if (source->widget(index) == m_homePage)
        return;   // 首页不参与分屏

    TerminalTabWidget *newPane = createPane();
    insertPaneNextTo(source, newPane, orientation);

    const QString title = source->tabText(index);
    const QIcon tabIcon = source->tabIcon(index);
    QWidget *w = source->widget(index);
    source->removeTab(index);
    const int newIdx = newPane->addTab(w, tabIcon, title);
    // removeTab 会销毁旧的 tabButton，移过去后重新装上圆点和关闭按钮。
    decorateSessionTab(newPane, newIdx);
    newPane->setCurrentIndex(newIdx);
    newPane->setFocus();
    // 刚从单分屏变多分屏时，原分屏的标题需要补上"分屏 1 ·"前缀。
    updatePaneHighlight();
}

// 在 source 所在的 splitter 中，于 source 之后插入 pane，方向为 orientation。
// 若 splitter 方向与 orientation 不符且不止一个子控件，则把 source 就地
// 替换为一个新的子 splitter（嵌套），实现水平+垂直混排的自由分屏。
void MainWindow::insertPaneNextTo(QTabWidget *source, TerminalTabWidget *pane,
                                  Qt::Orientation orientation)
{
    auto *splitter = qobject_cast<QSplitter *>(source->parentWidget());
    if (!splitter)
        return;   // source 不在 splitter 里（理论不应发生）

    const int sourceIdx = splitter->indexOf(source);
    if (sourceIdx < 0)
        return;

    // 当前 splitter 方向与目标方向一致，或只有一个子控件（可自由改方向）→ 直接插入。
    if (splitter->orientation() == orientation || splitter->count() == 1) {
        splitter->setOrientation(orientation);
        splitter->insertWidget(sourceIdx + 1, pane);
        equalizeSplitter(splitter);
        return;
    }

    // 方向不一致且 splitter 有多个子控件 → 不能改变现有 splitter 方向，
    // 否则会打乱其他 pane 的布局。解决：把 source 就地替换为一个嵌套的子 splitter，
    // 子 splitter 内装 source 和 pane，方向为 orientation。
    auto *subSplitter = new QSplitter(orientation, splitter);
    subSplitter->setChildrenCollapsible(false);
    // 先从父 splitter 摘下 source 的尺寸，再用子 splitter 换上去，
    // 保证嵌套前后父 splitter 其余子控件的尺寸不变。
    const QList<int> oldSizes = splitter->sizes();
    splitter->insertWidget(sourceIdx, subSplitter);
    source->setParent(subSplitter);
    subSplitter->addWidget(source);
    subSplitter->addWidget(pane);
    splitter->setSizes(oldSizes);   // 恢复父 splitter 原尺寸分布
    equalizeSplitter(subSplitter);  // 子 splitter 内两个 pane 均分
}

// 清理空 pane 并折叠只剩一个子控件的中间 splitter。
// 首个 pane（承载首页）常驻，其余 pane 空时自动移除。
void MainWindow::pruneEmptyPanes()
{
    // 逆序遍历 pane 列表，删除时不影响后续索引。
    for (int i = m_panes.count() - 1; i >= 1; --i) {
        TerminalTabWidget *pane = m_panes[i];
        if (pane->count() == 0) {
            m_panes.removeAt(i);
            // deleteLater leaves the old pane alive for another event turn.
            // A manager can be docked again before that deletion is delivered.
            if (m_activePane == pane)
                setActivePane(m_panes.first());
            // 从 splitter 树中摘下。QSplitter 没有 removeWidget()，
            // 标准做法是 setParent(nullptr)——先 hide 避免它短暂
            // 变成顶层窗口而闪一下。
            pane->hide();
            pane->setParent(nullptr);
            pane->deleteLater();
        }
    }

    // 折叠只剩一个子控件的中间 splitter：把该子控件提到祖父 splitter 替换掉
    // 该子 splitter，避免嵌套层级无限增长（反复分屏 + 关闭后容易留下空壳）。
    std::function<void(QSplitter *)> collapseSingleChild = [&](QSplitter *sp) {
        for (int i = 0; i < sp->count(); ++i) {
            if (auto *child = qobject_cast<QSplitter *>(sp->widget(i)))
                collapseSingleChild(child);
        }
        if (sp == m_termSplitter)
            return;   // 顶层 splitter 不折叠
        if (sp->count() == 1) {
            QWidget *only = sp->widget(0);
            auto *grandpa = qobject_cast<QSplitter *>(sp->parentWidget());
            if (!grandpa)
                return;
            const int spIdx = grandpa->indexOf(sp);
            const QList<int> oldSizes = grandpa->sizes();
            grandpa->insertWidget(spIdx, only);
            grandpa->setSizes(oldSizes);
            sp->deleteLater();
        }
    };
    collapseSingleChild(m_termSplitter);

    // pane 数量变了：高亮标记按"是否多分屏"重算（降回单分屏时清除所有高亮）。
    // 活动 pane 若刚被删除，QPointer 已归零，改指首个 pane。
    if (!m_activePane && !m_panes.isEmpty())
        m_activePane = m_panes.first();
    updatePaneHighlight();
}

// 把 splitter 的子控件尺寸重新均分（新建 pane 时保证不挤占其他 pane）。
void MainWindow::equalizeSplitter(QSplitter *splitter)
{
    const int n = splitter->count();
    if (n == 0)
        return;
    const int total = (splitter->orientation() == Qt::Horizontal)
                          ? splitter->width() : splitter->height();
    const int avg = qMax(1, total / n);
    QList<int> sizes;
    sizes.reserve(n);
    for (int i = 0; i < n; ++i)
        sizes << avg;
    splitter->setSizes(sizes);
}

QTabWidget *MainWindow::activeTabWidget() const
{
    // 返回最后获得焦点的 pane。若 m_activePane 已被销毁（QPointer 归零），
    // 则退回首个 pane（理论上不会发生，pruneEmptyPanes 保证首个 pane 常驻）。
    if (m_activePane)
        return m_activePane;
    return m_panes.isEmpty() ? nullptr : m_panes.first();
}

QTermWidget *MainWindow::currentTerminal() const
{
    QTabWidget *tabs = activeTabWidget();
    QWidget *w = tabs ? tabs->currentWidget() : nullptr;
    if (!w)
        return nullptr;
    // 会话标签页可能是 QTermWidget 本身，也可能是包了一层容器的（SSH/串口）。
    if (auto *term = qobject_cast<QTermWidget *>(w))
        return term;
    return w->findChild<QTermWidget *>();
}

void MainWindow::setActivePane(TerminalTabWidget *pane)
{
    if (m_activePane == pane)
        return;
    m_activePane = pane;
    updatePaneHighlight();
    updateWindowTitle();
    // 活动 pane 变了，广播转发源也要跟着换到新的当前终端。
    rewireBroadcast();
}

// ---------------------------------------------------------------------------
// 多会话广播输入
// ---------------------------------------------------------------------------

// term 所属会话是否正在就地问密码/MFA。沿父链找 SshTerminalWidget；
// 串口/TCP/本机终端没有 TerminalPrompt，自然返回 false。
bool MainWindow::terminalPromptActive(QTermWidget *term) const
{
    for (QWidget *p = term ? term->parentWidget() : nullptr; p; p = p->parentWidget()) {
        if (auto *stw = qobject_cast<SshTerminalWidget *>(p))
            return stw->isPromptActive();
    }
    return false;
}

QList<QTermWidget *> MainWindow::broadcastTargetTerminals(QTermWidget *source) const
{
    QList<QTermWidget *> out;
    // 集合非空 = 仅选中标签；为空 = 全部终端会话。
    const bool useSelected = !m_broadcastTargets.isEmpty();
    for (QTabWidget *pane : allPanes()) {
        for (int i = 0; i < pane->count(); ++i) {
            QWidget *page = pane->widget(i);
            if (!page || page == m_homePage)
                continue;
            if (useSelected && !m_broadcastTargets.contains(QPointer<QWidget>(page)))
                continue;
            QTermWidget *t = qobject_cast<QTermWidget *>(page);
            if (!t)
                t = page->findChild<QTermWidget *>();
            if (!t || t == source || out.contains(t))
                continue;
            // 目标正在就地问密码/MFA：它的键盘此刻喂给提示而非远端会话，
            // 把广播字节灌进去等于替别人输密码，必须跳过。
            if (terminalPromptActive(t))
                continue;
            out.append(t);
        }
    }
    return out;
}

// 转发源 emulation 已编码好的最终字节流到各目标终端。用 sendString 而不是
// sendText：sendText 会把字节当文本再走一遍目标 emulation 的键映射（方向键、
// 控制序列会被二次解释），sendString 原样 emit 目标自己的 sendData，由各目标
// 的 Bridge 按各自链路写出 —— 与真人在该终端敲键完全同路径，换行/回显语义正确。
void MainWindow::rewireBroadcast()
{
    if (m_broadcastConn)
        QObject::disconnect(m_broadcastConn);
    m_broadcastConn = QMetaObject::Connection();
    m_broadcastSource = nullptr;
    if (!m_broadcastEnabled)
        return;
    QTermWidget *src = currentTerminal();
    Konsole::Session *session = src ? src->session() : nullptr;
    Konsole::Emulation *emu = session ? session->emulation() : nullptr;
    if (!emu)
        return;
    m_broadcastSource = src;
    m_broadcastConn = connect(emu, &Konsole::Emulation::sendData, this,
                              [this, src](const char *data, int len) {
        if (!m_broadcastEnabled || !src || len <= 0)
            return;
        // 源正在就地问密码：这些字节是给密码框的，绝不能扇出到其他主机。
        if (terminalPromptActive(src))
            return;
        const QList<QTermWidget *> targets = broadcastTargetTerminals(src);
        for (QTermWidget *t : targets) {
            Konsole::Session *s = t->session();
            Konsole::Emulation *e = s ? s->emulation() : nullptr;
            if (e)
                e->sendString(data, len);
        }
    });
}

void MainWindow::toggleBroadcast(bool on)
{
    m_broadcastEnabled = on;
    if (m_broadcastAction && m_broadcastAction->isChecked() != on)
        m_broadcastAction->setChecked(on);
    if (on)
        rewireBroadcast();
    else if (m_broadcastConn) {
        QObject::disconnect(m_broadcastConn);
        m_broadcastConn = QMetaObject::Connection();
        m_broadcastSource = nullptr;
    }
    updateBroadcastMarkers();
    if (on)
        setStatus(m_broadcastTargets.isEmpty()
                      ? i18n::Message{QT_TR_NOOP("广播输入已开启：键入将同步到全部会话")}
                      : i18n::Message{QT_TR_NOOP("广播输入已开启：键入将同步到 %1 个选中会话"), QString::number(m_broadcastTargets.count())});
    else
        setStatus({QT_TR_NOOP("广播输入已关闭")});
}

void MainWindow::toggleBroadcastTarget(QWidget *page)
{
    if (!page)
        return;
    const QPointer<QWidget> key(page);
    if (m_broadcastTargets.contains(key))
        m_broadcastTargets.removeAll(key);
    else
        m_broadcastTargets.append(key);
    // 清掉已销毁页的空指针，保持集合干净。
    m_broadcastTargets.removeAll(QPointer<QWidget>(nullptr));
    updateBroadcastMarkers();
}

void MainWindow::updateBroadcastMarkers()
{
    const QString marker = QStringLiteral("◉ ");
    for (QTabWidget *pane : allPanes()) {
        for (int i = 0; i < pane->count(); ++i) {
            QWidget *page = pane->widget(i);
            const auto caption = page->property(kTabCaption);
            QString text = caption.isValid() ? caption.value<TabCaption>().text() : plainTabTitle(pane, i);
            if (m_broadcastTargets.contains(QPointer<QWidget>(page)))
                text = marker + text;
            pane->setTabText(i, text);
        }
    }
}

// ---------------------------------------------------------------------------
// 参数化片段（Snippets）
// ---------------------------------------------------------------------------

void MainWindow::showSnippets()
{
    if (!m_snippetsDialog) {
        auto *dlg = new SnippetsDialog(this);
        connect(dlg, &SnippetsDialog::runSnippetRequested,
                this, [this](const Snippet &s) { runSnippet(s.id); });
        // 片段增删改后：快捷键与按钮栏跟着重建。
        connect(dlg, &SnippetsDialog::snippetsChanged, this, [this]() {
            rebuildSnippetShortcuts();
            rebuildSnippetBar();
        });
        m_snippetsDialog = dlg;
    }
    m_snippetsDialog->show();
    m_snippetsDialog->raise();
    m_snippetsDialog->activateWindow();
}

void MainWindow::showSshKeyManager()
{
    if (!m_sshKeyManagerDialog) {
        // 传入 m_store：部署到设备要用同一份设备目录与 resolved() 凭据查询。
        m_sshKeyManagerDialog = new SshKeyManagerDialog(&m_store, this);
    }
    m_sshKeyManagerDialog->show();
    m_sshKeyManagerDialog->raise();
    m_sshKeyManagerDialog->activateWindow();
}

// 下发片段到当前活动终端：先按 {占位参数} 弹窗填参，再经 sendText 走与真人敲键
// 完全相同的链路。若广播输入已开启，sendText 会随之扇出到整个广播集合——
// 这就是"一条片段下发整个集群"。
void MainWindow::runSnippet(const QString &snippetId)
{
    SnippetsStore store;
    Snippet snippet;
    bool found = false;
    for (const Snippet &s : store.load()) {
        if (s.id == snippetId) {
            snippet = s;
            found = true;
            break;
        }
    }
    if (!found)
        return;

    QTermWidget *term = currentTerminal();
    if (!term) {
        setStatus({QT_TR_NOOP("没有活动会话可下发片段")});
        return;
    }
    QHash<QString, QString> values;
    if (!SnippetsDialog::promptParams(this, snippet, &values))
        return;   // 用户取消

    QString text = SnippetsStore::expand(snippet.body, values);
    if (snippet.appendNewline) {
#ifdef Q_OS_WIN
        text += QLatin1Char('\r');   // ConPTY
#else
        text += QLatin1Char('\n');
#endif
    }
    term->sendText(text);
}

void MainWindow::rebuildSnippetShortcuts()
{
    qDeleteAll(m_snippetShortcuts);
    m_snippetShortcuts.clear();
    SnippetsStore store;
    for (const Snippet &s : store.load()) {
        const QKeySequence ks = QKeySequence::fromString(s.shortcut);
        if (ks.isEmpty())
            continue;
        auto *sc = new QShortcut(ks, this);
        connect(sc, &QShortcut::activated, this,
                [this, id = s.id]() { runSnippet(id); });
        m_snippetShortcuts.append(sc);
    }
}

void MainWindow::rebuildSnippetBar()
{
    if (!m_snippetBar)
        return;
    m_snippetBar->clear();
    SnippetsStore store;
    for (const Snippet &s : store.load()) {
        QAction *a = m_snippetBar->addAction(s.name);
        a->setToolTip(s.body);
        connect(a, &QAction::triggered, this,
                [this, id = s.id]() { runSnippet(id); });
    }
    // 空片段集时收起按钮栏，免得占一条空工具栏。
    m_snippetBar->setVisible(m_snippetBarVisible && !m_snippetBar->actions().isEmpty());
}

void MainWindow::toggleSnippetBar(bool on)
{
    m_snippetBarVisible = on;
    QSettings().setValue(QStringLiteral("settings/snippet_bar_visible"), on);
    rebuildSnippetBar();
}


// 给活动分屏加高亮左边框，非活动分屏保持原样。只有一个分屏时不加任何标记
// （无需区分），避免单分屏用户看到多余的装饰。
void MainWindow::updatePaneHighlight()
{
    const bool multi = m_panes.count() > 1;
    for (TerminalTabWidget *pane : std::as_const(m_panes)) {
        const bool active = multi && (pane == m_activePane);
        // 在标签样式基础上追加高亮边框，切主题时 windowsTerminalTabStyle()
        // 会重新取色，这里跟着一起重建。
        QString qss = windowsTerminalTabStyle();
        if (active) {
            qss += QStringLiteral(
                "QTabWidget::pane { border-top: 1px solid palette(highlight); }");
        }
        pane->setStyleSheet(qss);
    }
    // 分屏数变化时徽章的显示条件（多分屏才显示）和序号都可能变，一并重算。
    refreshPaneIndicators();
}

// 焦点在分屏之间循环切换。delta=1 向后，delta=-1 向前。
// 对应快捷键 Ctrl+Alt+Tab / Ctrl+Alt+Shift+Tab（或菜单"下一个分屏"/"上一个分屏"）。
void MainWindow::focusNextPane(int delta)
{
    if (m_panes.count() <= 1)
        return;   // 只有一个 pane，无需切换
    const int current = m_activePane ? m_panes.indexOf(m_activePane) : 0;
    const int next = (current + delta + m_panes.count()) % m_panes.count();
    m_panes[next]->setFocus();
}

// 全部分屏合并回首个 pane：把其他 pane 的全部标签搬到首个 pane，再清空其他 pane。
void MainWindow::mergeAllPanes()
{
    if (m_panes.count() <= 1)
        return;
    TerminalTabWidget *first = m_panes.first();
    for (int i = 1; i < m_panes.count(); ++i) {
        QTabWidget *pane = m_panes[i];
        while (pane->count() > 0) {
            const QString title = pane->tabText(0);
            const QIcon tabIcon = pane->tabIcon(0);
            QWidget *w = pane->widget(0);
            pane->removeTab(0);
            const int idx = first->addTab(w, tabIcon, title);
            decorateSessionTab(first, idx);
        }
    }
    pruneEmptyPanes();
    first->setFocus();
    // 合并后只剩一个分屏 → 标题不再显示"分屏 1 ·"前缀，高亮也消失。
    updateLeftPanel(first);
    updatePaneHighlight();
}

QList<QTabWidget *> MainWindow::allPanes() const
{
    QList<QTabWidget *> result;
    result.reserve(m_panes.count());
    for (TerminalTabWidget *pane : m_panes)
        result.append(pane);
    return result;
}

QTabWidget *MainWindow::paneOf(QWidget *page) const
{
    for (QTabWidget *pane : allPanes()) {
        if (pane->indexOf(page) >= 0)
            return pane;
    }
    return nullptr;
}

// 新标签页的落点：当前活动 pane（无则首个 pane）。
TerminalTabWidget *MainWindow::targetPane() const
{
    if (m_activePane)
        return m_activePane.data();
    return m_panes.isEmpty() ? nullptr : m_panes.first();
}

// 状态栏终端信息（大小/编码）。
void MainWindow::updateTerminalInfo()
{
    QTabWidget *tabs = activeTabWidget();
    if (!tabs)
        return;
    QWidget *w = tabs->currentWidget();
    // 仅远程 SSH 会话标签页显示设备列表底部的两个会话开关。
    // 对应Python: 未连接时 follow_folder / remote_monitoring 不可见
    if (m_deviceList)
        m_deviceList->setSessionActive(qobject_cast<SshSessionTab *>(w) != nullptr);
    QTermWidget *term = qobject_cast<QTermWidget *>(w);
    if (!term && w)
        term = w->findChild<QTermWidget *>();
    // setupUi 里首页 addTab 会触发 currentChanged，此时 setupStatusBar 尚未
    // 运行，标签还不存在——早退避免解引用空指针。
    if (!m_termSizeLabel)
        return;
    if (term)
        m_termSizeLabel->setText(QStringLiteral("%1×%2")
                                     .arg(term->screenColumnsCount())
                                     .arg(term->screenLinesCount()));
    else
        m_termSizeLabel->clear();
}

// ---------------------------------------------------------------------------
// 左侧文件浏览器（设备列表下方）
// ---------------------------------------------------------------------------

// 左侧文件浏览器切到当前标签对应的页，并替换设备列表（仅留底部复选框）；
// 无对应页（首页/未连接）则收起浏览器、恢复设备列表。
// 对应Python: shell_tab_current_changed 里文件树随 Tab 切换/清空的逻辑
void MainWindow::updateLeftPanel(QTabWidget *pane)
{
    // 同 updateTerminalInfo：setupUi 中首页 addTab 触发的 currentChanged
    // 早于左栏控件创建，此处提前返回。
    if (!m_browserStack || !m_deviceList || !m_leftSplitter)
        return;
    // pane 非空表示由该 pane 的 currentChanged 触发 —— 必须用它，不能用
    // activeTabWidget()：焦点可能还留在另一个分屏上（在新分屏建终端后点
    // 首页，焦点仍属新分屏），那样会取错页面导致设备列表不显示。
    QTabWidget *tabs = pane ? pane : activeTabWidget();
    QWidget *page = tabs ? tabs->currentWidget() : nullptr;
    auto *managerPage = qobject_cast<ManagerPage *>(page);
    QWidget *browser = m_tabBrowsers.value(managerPage ? managerPage->source() : page);
    if (!browser) {
        m_leftSwitcher->setVisible(false);
        m_browserStack->setVisible(false);
        m_deviceList->setBrowserMode(false);
        return;
    }
    m_browserStack->setCurrentWidget(browser);
    m_leftSwitcher->setVisible(true);
    (m_leftShowDevices ? m_leftDevicesButton : m_leftFilesButton)->setChecked(true);
    if (m_leftShowDevices) {
        // 会话标签下临时看设备列表：文件树收起（页面保留，切回来不重载），
        // 设备树恢复；底部两个会话复选框照常由 setSessionActive 控制。
        m_browserStack->setVisible(false);
        m_deviceList->setBrowserMode(false);
        updatePaneIndicator(tabs, page);
        return;
    }
    m_deviceList->setBrowserMode(true);
    if (!m_browserStack->isVisible()) {
        m_browserStack->setVisible(true);
        if (!m_leftBrowserSized) {
            // 首次展开：文件树占满左栏，设备控件压缩到底部复选框行高度。
            m_leftSplitter->setSizes({m_leftSplitter->height(), 1});
            m_leftBrowserSized = true;
        }
    }
    // 更新浏览器路径栏的分屏徽章。
    updatePaneIndicator(tabs, page);
    // 本机终端 + 跟随目录：切回来时同步一次终端 cwd。
    // 对应Python: follow_folder 勾选时切 tab 自动 refreshDirs
    if (m_deviceList->followFolderEnabled())
        syncBrowserToTerminalCwd();
}

void MainWindow::setLeftShowDevices(bool on)
{
    if (m_leftShowDevices == on)
        return;
    m_leftShowDevices = on;
    updateLeftPanel();
}

// 快速连接入口（视图菜单 / 快捷键）：左栏换到设备列表，焦点进搜索框。
// 输入关键字后回车即连第一台命中的设备（DeviceListWidget::eventFilter）。
void MainWindow::focusDeviceSearch()
{
    if (!m_deviceList)
        return;
    // 设备列表可能被「视图 → 设备列表」关掉，或左栏被拖到了 0 宽。
    if (m_deviceList->isHidden())
        m_deviceList->setVisible(true);
    const QList<int> sizes = m_splitter->sizes();
    if (sizes.size() == 2 && sizes.at(0) < 120)
        m_splitter->setSizes({280, qMax(200, sizes.at(0) + sizes.at(1) - 280)});
    m_leftShowDevices = true;
    updateLeftPanel();
    m_deviceList->focusSearch();
}

// 刷新文件浏览器路径栏左侧的分屏徽章，让用户知道当前看的是谁的目录。
// 单分屏时徽章隐藏（无歧义），多分屏时显示序号 + tooltip 给出完整标签名。
void MainWindow::updatePaneIndicator(QTabWidget *pane, QWidget *page)
{
    if (!pane || !page)
        return;
    QWidget *browser = m_tabBrowsers.value(page);
    if (!browser)
        return;
    const int num = paneNumber(pane);
    const int idx = pane->indexOf(page);
    const QString tabTitle = (idx >= 0) ? pane->tabText(idx) : QString();
    const int total = m_panes.count();
    if (auto *sftp = qobject_cast<SftpBrowserWidget *>(browser))
        sftp->setPaneIndicator(num, total, tabTitle);
    else if (auto *local = qobject_cast<LocalFileBrowserWidget *>(browser))
        local->setPaneIndicator(num, total, tabTitle);
}

// 重刷全部标签的徽章：徽章可见性取决于分屏总数，分屏增减时整体重算，
// 否则刚分屏/合并时已有浏览器的徽章会停留在旧状态。
void MainWindow::refreshPaneIndicators()
{
    for (TerminalTabWidget *pane : std::as_const(m_panes)) {
        for (int i = 0; i < pane->count(); ++i)
            updatePaneIndicator(pane, pane->widget(i));
    }
}

// pane 在 m_panes 中的序号（从 1 开始，用于界面展示）；找不到返回 0。
int MainWindow::paneNumber(QTabWidget *pane) const
{
    const int idx = m_panes.indexOf(qobject_cast<TerminalTabWidget *>(pane));
    return (idx >= 0) ? (idx + 1) : 0;
}

// 把当前标签的文件浏览器同步到终端当前工作目录。
// 对应Python: _on_follow_folder_changed → refreshDirs
void MainWindow::syncBrowserToTerminalCwd()
{
    QWidget *page = activeTabWidget()->currentWidget();
    QWidget *browser = page ? m_tabBrowsers.value(page) : nullptr;
    if (!browser)
        return;
    if (auto *sftp = qobject_cast<SftpBrowserWidget *>(browser)) {
        // 远程：用最后一次 OSC7 报告的 cwd（cwdChanged 接线处记录）。
        const QString last = sftp->property("lastCwd").toString();
        if (!last.isEmpty())
            sftp->setCurrentPath(last);
    } else if (auto *local = qobject_cast<LocalFileBrowserWidget *>(browser)) {
        // 本机：qtermwidget 直接能拿到 shell 进程的 cwd。
        if (auto *term = qobject_cast<QTermWidget *>(page))
            local->setRootPath(term->workingDirectory());
    }
}

// ---------------------------------------------------------------------------
// 远程监控（状态栏 8 项指标）
// ---------------------------------------------------------------------------

// 订阅当前标签的 RemoteMonitor（跨线程信号 → 显式 QueuedConnection）。
// 对应Python: cube-shell.py 监控区随当前标签切换刷新
void MainWindow::bindMonitorToTab(QWidget *tabWidget)
{
    auto *tab = qobject_cast<SshSessionTab *>(tabWidget);
    if (tab == m_monitorTab) {
        if (tab && m_monitorSource != tab->monitor())
            subscribeCurrentMonitor();
        return;
    }

    disconnect(m_monitorReadyConnection);
    disconnect(m_monitorDisconnectedConnection);
    disconnect(m_monitorDestroyedConnection);
    m_monitorTab = tab;
    if (tab) {
        const QPointer<SshSessionTab> watched(tab);
        // 无论订阅时是否已有 monitor，都持续监听后续重连创建的新对象。
        m_monitorReadyConnection = connect(tab, &SshSessionTab::monitorReady, this,
                [this, watched]() {
                    if (watched && m_monitorTab == watched)
                        subscribeCurrentMonitor();
                });
        m_monitorDisconnectedConnection = connect(tab, &SshSessionTab::disconnected, this,
                [this, watched]() {
                    if (watched && m_monitorTab == watched)
                        clearMonitorSubscription();
                });
        m_monitorDestroyedConnection = connect(tab, &QObject::destroyed, this,
                [this, watched]() {
                    if (m_monitorTab == watched) {
                        m_monitorTab = nullptr;
                        clearMonitorSubscription();
                    }
                });
    }
    subscribeCurrentMonitor();
}

void MainWindow::clearMonitorSubscription()
{
    ++m_monitorGeneration;
    if (m_monitorSource)
        disconnect(m_monitorSource, nullptr, this, nullptr);
    m_monitorSource = nullptr;
    resetStatusItems();
}

void MainWindow::subscribeCurrentMonitor()
{
    clearMonitorSubscription();
    if (!m_monitorTab)
        return;

    m_monitorSource = m_monitorTab->monitor();
    if (m_monitorSource) {
        const auto source = m_monitorSource;
        const auto tab = m_monitorTab;
        const quint64 generation = m_monitorGeneration;
        connect(source, &RemoteMonitor::statsUpdated, this,
                [this, source, tab, generation](const RemoteStats &stats) {
                    // disconnect 无法撤回已经入队的信号；同时检查代次、对象和开关。
                    if (generation != m_monitorGeneration || !source || !tab
                        || m_monitorTab != tab || m_monitorSource != source
                        || tab->monitor() != source || !source->isRunning()
                        || !m_deviceList->remoteMonitoringEnabled())
                        return;
                    updateStatusStats(stats);
                }, Qt::QueuedConnection);
    }
    // 先安装订阅再启动采集；未连接时也记住复选框选择，供下一次重连使用。
    m_monitorTab->setMonitoringEnabled(m_deviceList->remoteMonitoringEnabled());
}

// 状态栏 8 项指标刷新（主线程，经 QueuedConnection 进入）。
// 对应Python: cube-shell.py::refreshSysInfo L4608-4691
void MainWindow::updateStatusStats(const RemoteStats &stats)
{
    if (m_monitorTab) {
        const DeviceEntry &dev = m_monitorTab->device();
        m_statusHostname->setText(dev.hostPort().host);
        m_statusUser->setText(dev.username);
    }
    if (stats.cpuValid) {
        // 一位小数足够：两位小数每秒都在跳，读不出趋势只添噪声。
        m_statusCpu->setText(QStringLiteral("CPU: %1%").arg(stats.cpu.totalUsage, 0, 'f', 1));
        m_statusCpu->setUsagePercent(stats.cpu.totalUsage);
    }
    m_statusMem->setText(QStringLiteral("MEM: %1%").arg(stats.memory.usagePercent, 0, 'f', 1));
    m_statusMem->setUsagePercent(stats.memory.usagePercent);
    if (stats.networkValid) {
        // 字节动态单位。对应Python: util.format_speed(transmit/receive_speed)
        m_statusUpload->setText(formatSpeed(stats.txSpeed));
        m_statusDownload->setText(formatSpeed(stats.rxSpeed));
    }
    if (!stats.uptimeText.isEmpty())
        m_statusUptime->setText(stats.uptimeText);

    // 磁盘：优先显示真实物理分区（关键挂载点白名单，过滤 tmpfs），
    // 最多 4 个，双空格连接；无命中时兜底显示全分区总用量。
    // 对应Python: cube-shell.py::refreshSysInfo L4646-4662
    static const QSet<QString> kKeyMounts = {
        QStringLiteral("/"), QStringLiteral("/data"), QStringLiteral("/boot"),
        QStringLiteral("/home"), QStringLiteral("/var"), QStringLiteral("/tmp"),
        QStringLiteral("/opt")};
    QStringList diskParts;
    double maxDiskUsage = 0.0;
    for (const DataParser::DiskPartition &p : stats.diskPartitions) {
        if (!kKeyMounts.contains(p.mountPoint)
            || p.filesystem.startsWith(QLatin1String("tmpfs")))
            continue;
        diskParts << QStringLiteral("%1: %2%").arg(p.mountPoint).arg(int(p.usagePercent));
        maxDiskUsage = qMax(maxDiskUsage, p.usagePercent);
        if (diskParts.size() == 4)   // 对应 real_parts[:4]
            break;
    }
    if (!diskParts.isEmpty()) {
        m_statusDisk->setText(diskParts.join(QStringLiteral("  ")));
        m_statusDisk->setUsagePercent(maxDiskUsage);
    } else {
        m_statusDisk->setText(QStringLiteral("/: %1%").arg(stats.diskTotalUsage, 0, 'f', 0));
        m_statusDisk->setUsagePercent(stats.diskTotalUsage);
    }

    // 首次数据到达后显示 8 个监控胶囊（状态栏本身常驻，不整体 show/hide）
    for (StatusBoxItem *item : {m_statusHostname, m_statusCpu, m_statusMem, m_statusUpload,
                                m_statusDownload, m_statusUptime, m_statusUser, m_statusDisk})
        item->setVisible(true);
}

// 断开/切换标签时复位并隐藏 8 项指标。对应Python: statusBar().hide()
void MainWindow::resetStatusItems()
{
    if (!m_statusHostname)
        return;   // setupStatusBar 尚未执行
    m_statusHostname->setText(QStringLiteral("—"));
    m_statusCpu->setText(QStringLiteral("CPU: —"));
    m_statusMem->setText(QStringLiteral("MEM: —"));
    m_statusUpload->setText(QStringLiteral("— MB/s"));
    m_statusDownload->setText(QStringLiteral("— MB/s"));
    m_statusUptime->setText(QStringLiteral("—"));
    m_statusUser->setText(QStringLiteral("—"));
    m_statusDisk->setText(QStringLiteral("/: —%"));
    for (StatusBoxItem *item : {m_statusHostname, m_statusCpu, m_statusMem, m_statusUpload,
                                m_statusDownload, m_statusUptime, m_statusUser, m_statusDisk}) {
        item->setAlertLevel(StatusBoxItem::AlertLevel::Normal);
        item->setVisible(false);
    }
}

// ---------------------------------------------------------------------------
// 终端 / 会话
// ---------------------------------------------------------------------------

#ifdef CUBESHELL_WITH_LOCALPTY
void MainWindow::openLocalTerminal()
{
    openLocalTerminalAt(QString());
}

// 在 path 目录新开本机终端，可选在 shell 就绪后自动执行 command。
// cubeshell://open-local 的落地点（Finder 快速操作 / Windows 右键菜单）。
// 对应Python: cube-shell.py::open_local_terminal_at_path
void MainWindow::openLocalTerminalAtPath(const QString &path, const QString &command)
{
    // 对应Python: if not os.path.isdir(path): logger.warning(...); return
    // parseCubeshellUrl 已校验过一次，但直接调用方（命令行传目录）没有，这里兜底。
    if (!QFileInfo(path).isDir()) {
        setStatus({QT_TR_NOOP("目录不存在：%1"), path});
        return;
    }

    // 窗口刚 show() 尚未完成布局时创建终端，PTY 会按错误的初始尺寸建窗；
    // 延到事件循环下一轮再开，冷启动（argv 带 URL）和已运行时都安全。
    // 对应Python: QTimer.singleShot(0, lambda: window.open_local_terminal_at_path(...))
    QTimer::singleShot(0, this, [this, path, command]() {
        QTermWidget *term = openLocalTerminalAt(path);
        if (!term)
            return;
        if (command.trimmed().isEmpty())
            return;
        // 对应Python: QTimer.singleShot(500, _send_terminal_line)；
        // Windows ConPTY 需要 \r 才能执行，macOS/Linux 用 \n（与 openClaudeTerminal 一致）。
        QTimer::singleShot(500, term, [term, command]() {
#ifdef Q_OS_WIN
            term->sendText(command + QStringLiteral("\r"));
#else
            term->sendText(command + QStringLiteral("\n"));
#endif
        });
    });
}

// startDir 非空时以其为 shell 初始工作目录（延迟启动：先设目录再 run）。
// 对应Python: cube-shell.py::open_local_terminal_in_selected_folder（start_dir）
// 鸿蒙：无本地 shell，本函数整体不编译（所有调用方均已按 LOCALPTY 摘除）。
QTermWidget *MainWindow::openLocalTerminalAt(const QString &startDir)
{
    return openLocalProgram(startDir, {}, {}, {});
}

QTermWidget *MainWindow::openLocalProgram(const QString &startDir, const QString &program,
                                          const QStringList &arguments, const QStringList &environment)
{
    const bool hasDir = !startDir.isEmpty() && QFileInfo(startDir).isDir();
    if (!program.isEmpty() && !hasDir) {
        setStatus({QT_TR_NOOP("目录不存在：%1"), startDir});
        return nullptr;
    }
    auto *term = new QTermWidget(0, this);
    if (!program.isEmpty()) {
        term->session()->setProcessCommand(program, arguments, startDir);
        term->setEnvironment(environment);
        // 保留 doctor、登录、更新等短命令的结果，便于用户核对输出。
        term->setAutoClose(false);
    } else if (hasDir) {
        term->setWorkingDirectory(startDir);
    }
    QFont font(GlobalState::instance().fontFamily(), GlobalState::instance().fontSize());
    if (font.family().isEmpty())
        font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    term->setTerminalFont(font);
    // Session::run derives COLORFGBG from the palette at shell startup.
    bindTerminalTheme(term);
    term->startShellProgram();
    // 回滚缓冲行数（同时决定“查找”能检索到多久以前的输出）。
    term->setHistorySize(GlobalState::instance().scrollbackLines());
    // 右键菜单"AI" → 切换 AI 助手面板。
    // 对应Python: ai_action → self.window()._toggle_ai_panel()
    connect(term, &QTermWidget::aiRequested, this, &MainWindow::toggleAiPanel);
    // Ctrl/Cmd+滚轮缩放后同步字号到内存主题，新开终端沿用。
    // 对应Python: zoom_in/zoom_out 中 util.THEME['font_size'] = size
    connect(term, &QTermWidget::fontSizeChanged, this,
            [](int size) { GlobalState::instance().setFontSize(size); });
    // 标签名带目录名后缀。对应Python: tab_name = f"本机终端 - {base}"
    QString suffix;
    if (hasDir) {
        const QString base = QFileInfo(startDir).fileName();
        suffix = QStringLiteral(" - ") + (base.isEmpty() ? startDir : base);
    }
    TerminalTabWidget *pane = targetPane();
    const int idx = addCaptionedTab(pane, term, {QT_TR_NOOP("本机终端"), suffix});
    decorateSessionTab(pane, idx);
    pane->setCurrentIndex(idx);
    updateTerminalInfo();

    // 左侧展示本地文件目录（初始 home）。
    // 对应Python: 本机终端 (is_local) 分支的 refreshDirs → 本地目录树
    auto *browser = new LocalFileBrowserWidget(m_browserStack);
    if (hasDir)
        browser->setRootPath(startDir);
    // 右键“新建位于文件夹位置的终端窗口”→ 以选中目录再开一个本机终端。
    // 对应Python: cube-shell.py::open_local_terminal_in_selected_folder
    connect(browser, &LocalFileBrowserWidget::newTerminalRequested,
            this, &MainWindow::openLocalTerminalAt);
    // 本地文件树「执行脚本」沿用远程文件树语义，把命令送进当前标签自己的
    // shell。这样输出、交互输入和 Ctrl-C 都留在用户正在查看的本机终端。
    connect(browser, &LocalFileBrowserWidget::terminalCommandRequested,
            this, [term](const QString &command) {
        if (!term || command.trimmed().isEmpty())
            return;
#ifdef Q_OS_WIN
        term->sendText(command + QStringLiteral("\r"));
#else
        term->sendText(command + QStringLiteral("\n"));
#endif
    });
    m_browserStack->addWidget(browser);
    m_tabBrowsers.insert(term, browser);
    updateLeftPanel();

    connect(term, &QTermWidget::finished, this, [this, term]() {
        for (QTabWidget *tabs : allPanes()) {
            const int i = tabs->indexOf(term);
            if (i >= 0) {
                closeTabIn(tabs, i);
                return;
            }
        }
        term->deleteLater();
    });
    return term;
}
#endif // CUBESHELL_WITH_LOCALPTY

void MainWindow::openSshSession(const DeviceEntry &stub)
{
    openSshSessionWithCommand(stub, QString());
}

void MainWindow::openSshSessionWithCommand(const DeviceEntry &stub, const QString &initialCommand)
{
    // 普通设备入口按名称补全凭据；使用 resolved() 在真正连接时才从钥匙串取密码，
    // 找不到设备则回落 stub，保留原有兜底行为。
    // 恢复命令入口已经携带来源 SSH 会话的完整配置，不能再按同名设备覆盖它的主机 / 凭据。
    const DeviceEntry full = initialCommand.isEmpty() ? m_store.resolved(stub.name) : DeviceEntry{};
    const DeviceEntry device = full.name.isEmpty() ? stub : full;
    if (!full.name.isEmpty() && !device.id.isEmpty())
        recordRecentDevice(device.id);

    // --- 协议分发 ---
    // 五种协议，按 device.protocol 显式分流。方法名叫 openSshSession 是历史
    // 遗留（它其实是所有协议的双击入口），SSH 留在末尾兜底。
    //
    // 串口：无 host/凭据，DeviceEntry 里存的是端口名与帧格式参数。
    if (device.isSerial()) {
#ifdef CUBESHELL_WITH_SERIAL
        openSerialTab(serialSettingsFromDevice(device));
#else
        QMessageBox::warning(this, tr("串口"),
                             tr("当前构建未启用串口支持（CUBESHELL_WITH_SERIAL=OFF）。"));
#endif
        return;
    }

    // RDP：对应Python: cube-shell.py::cd（行 3119-3206）中
    // device_protocol(conf)=="rdp" 走 open_rdp_tab 分支
    if (device.isRdp()) {
#ifdef CUBESHELL_WITH_RDP
        RdpSettings settings;
        const HostPort hp = device.hostPort();   // "host:port" → host/port（RDP 默认 3389）
        settings.host = hp.host;
        settings.port = hp.port;
        settings.username = device.username;
        settings.password = device.password;
        settings.domain = device.domain;
        openRdpTab(settings);   // 分辨率由 RdpPanel 决定（设备配置里没有这个字段）
#else
        QMessageBox::warning(this, tr("RDP"),
                             tr("当前构建未启用 RDP 支持（CUBESHELL_WITH_RDP=OFF）。"));
#endif
        return;
    }

    // Telnet / 裸 TCP：共用一个面板，模式由 TcpSettings::mode 区分。
    // 无 #ifdef 兜底分支——这两个协议在任何构建里都编进来了。
    if (device.isTelnet() || device.isTcp()) {
        openNetTab(netSettingsFromDevice(device));
        return;
    }

    // 兜底：SSH。protocol 为空的旧配置也走这里（见 DeviceEntry::isSsh）。
    auto *tab = new SshSessionTab(device, this);
    // 右键菜单"AI" → 切换 AI 助手面板。
    // 对应Python: ai_action → self.window()._toggle_ai_panel()
    if (tab->terminal() && tab->terminal()->terminal())
        connect(tab->terminal()->terminal(), &QTermWidget::aiRequested,
                this, &MainWindow::toggleAiPanel);
    TerminalTabWidget *pane = targetPane();
    const int idx = pane->addTab(tab, device.name.isEmpty() ? device.host : device.name);
    decorateSessionTab(pane, idx);
    setTabConnected(tab, false);   // 连上之前先亮红点
    pane->setCurrentIndex(idx);
    setStatus({QT_TR_NOOP("正在连接 %1@%2…"), device.username, device.host});

    connect(tab, &SshSessionTab::connected, this, [this, device, tab]() {
        setStatus({QT_TR_NOOP("已连接：%1@%2"), device.username, device.host});
        setTabConnected(tab, true);
        if (auto *agent = m_aiAgents.value(tab)) refreshAiConnection(tab, agent);
        if (activeTabWidget()->currentWidget() == tab && m_aiDock->isVisible()) connectAiToCurrentTab();
        // 连接成功 → 把会话的 SFTP 浏览器挂到左侧面板（reparent 到 stack）。
        // 对应Python: on_ssh_connected 后左侧 treeWidget 展示远程文件树
        if (SftpBrowserWidget *browser = tab->sftpBrowser()) {
            if (m_browserStack->indexOf(browser) < 0) {
                m_browserStack->addWidget(browser);
                m_tabBrowsers.insert(tab, browser);
            }
        }
        for (auto *page : m_managerPages)
            if (page->source() == tab)
                page->setSourceAvailable(true);
#ifdef CUBESHELL_WITH_LOCALPROC
        if (m_dockerManagerDialog && managerSource(m_dockerManagerDialog) == tab) {
            ensureDockerManager();
            m_dockerManagerDialog->refreshInfo();
        }
        if (m_dockerCatalogSession == tab && m_dockerCatalogManager) {
            m_dockerCatalogExecutor = new CommandExecutor(tab->terminal()->sshClient(), tab);
            m_dockerCatalogExecutor->setProperty("managerExecutor", true);
            m_dockerCatalogManager->setRemoteExecutor(m_dockerCatalogExecutor);
            m_dockerSoftDialog->setEnabled(true);
            m_dockerSoftDialog->refreshInfo();
        }
        if (m_kubeManagerDialog && managerSource(m_kubeManagerDialog) == tab) {
            ensureKubeManager();
            m_kubeManagerDialog->refreshInfo();
        }
        if (m_nginxManagerDialog && managerSource(m_nginxManagerDialog) == tab) {
            ensureNginxManager();
            m_nginxManagerDialog->refreshInfo();
        }
#endif
        // 对话框可以在重连过程中保持打开：按新 SshClient 重建执行器，不复用旧对象。
        if (m_processSession == tab && m_processManagerDialog) {
            m_processManagerDialog->setClient(tab->terminal()->sshClient());
            if (m_processManagerDialog->isVisible())
                m_processManagerDialog->refresh();
        }
        updateLeftPanel();
        updateTerminalInfo();
    });
    // 初始目录由 SFTP 自行解析；OSC7 只记录终端 cwd，并在勾选跟随时同步。
    // 不能让首个上报无条件覆盖已加载的目录，否则会触发第二次初始化。
    // 对应Python: _on_cwd_changed（follow_folder → refreshDirs）
    connect(tab, &SshSessionTab::cwdChanged, this, [this, tab](const QString &path) {
        SftpBrowserWidget *browser = tab->sftpBrowser();
        if (!browser)
            return;
        browser->setProperty("lastCwd", path);
        if (m_deviceList->followFolderEnabled())
            browser->setCurrentPath(path);
    });
    connect(tab, &SshSessionTab::connectionFailed, this, [this, tab](const QString &msg) {
        setStatus({QT_TR_NOOP("连接失败")});
        QMessageBox::warning(this, tr("SSH 连接失败"), msg);
        for (QTabWidget *tabs : allPanes()) {
            const int i = tabs->indexOf(tab);
            if (i >= 0) {
                closeTabIn(tabs, i);
                return;
            }
        }
        tab->deleteLater();
    });
    connect(tab, &SshSessionTab::closeRequested, this, [this, tab]() {
        for (QTabWidget *tabs : allPanes()) {
            const int i = tabs->indexOf(tab);
            if (i >= 0) {
                closeTabIn(tabs, i);
                return;
            }
        }
        tab->deleteLater();
    });
    connect(tab, &SshSessionTab::disconnected, this, [this, device, tab]() {
        setStatus({QT_TR_NOOP("已断开：%1"), device.host});
        setTabConnected(tab, false);
        if (auto *agent = m_aiAgents.value(tab)) {
            agent->setProperty("aiBridge", qulonglong(0));
            agent->connectionLost();
            if (m_activeAiAgent == agent) {
                m_aiPanel->setStatus(false);
                m_aiPanel->setBusy(agent->isBusy());
            }
        }
#ifdef CUBESHELL_WITH_LOCALPROC
        if (m_kubeManager && m_kubeExecutor && m_kubeExecutor->parent() == tab) {
            m_kubeManager->stopPodLogs();
            for (const auto &forward : m_kubeManager->portForwards())
                m_kubeManager->stopPortForward(forward.id);
            m_kubeManager->setRemoteExecutor(nullptr);
            m_kubeManager->setExecutorFactory(nullptr);
            m_kubeExecutor = nullptr;
        }
        // Docker 后端若正用着该会话的 executor，撤下避免悬垂
        // （DockerManager 持裸指针，凭 QPointer 判归属）。
        if (m_dockerManager && m_dockerExecutor && m_dockerExecutor->parent() == tab) {
            m_dockerManager->setRemoteExecutor(nullptr);
            m_dockerExecutor = nullptr;
        }
        if (m_dockerCatalogSession == tab && m_dockerCatalogManager) {
            m_dockerCatalogManager->setRemoteExecutor(nullptr);
            m_dockerCatalogExecutor = nullptr;
            m_dockerSoftDialog->setEnabled(false);
        }
        if (m_nginxManager && m_nginxExecutor && m_nginxExecutor->parent() == tab) {
            m_nginxManager->setRemoteExecutor(nullptr);
            m_nginxExecutor = nullptr;
        }
#endif
        for (auto *page : m_managerPages)
            if (page->source() == tab)
                page->setSourceAvailable(false);
        // 断开旧执行器但保留标签归属，便于该标签重连成功后自动重新绑定。
        if (m_processSession == tab && m_processManagerDialog)
            m_processManagerDialog->setClient(nullptr);
    });
    connect(tab, &SshSessionTab::mfaRequested, this, [this](const QString &prompt) {
        setStatus({QT_TR_NOOP("MFA 验证：%1"), prompt});
    });
    // 配置里没存密码（或上次认证失败重问）：终端里等输入，别一直挂着"正在连接…"。
    connect(tab, &SshSessionTab::awaitingPassword, this, [this]() {
        setStatus({QT_TR_NOOP("请在终端中输入密码…")});
    });

    // 仅首次连接成功后发送一次，重连不能重复执行恢复命令。
    // 延迟 500ms 给远端 shell 留出初始化时间；以 tab 为回调上下文，关闭标签页会取消回调。
    if (!initialCommand.isEmpty()) {
        connect(tab, &SshSessionTab::connected, tab, [tab, initialCommand] {
            QTimer::singleShot(500, tab, [tab, initialCommand] {
                if (tab->terminal() && tab->terminal()->sshClient()
                    && tab->terminal()->sshClient()->isConnected())
                    tab->terminal()->terminal()->sendText(initialCommand + QStringLiteral("\r"));
            });
        }, Qt::SingleShotConnection);
    }
    bindMonitorToTab(tab);
    tab->connectToHost();
}

#ifdef CUBESHELL_WITH_RDP

// 打开 RDP 远程桌面标签页。host 为空（“新建 RDP 连接”菜单）时只建空白面板，
// 用户填好表单后自行点“连接”；host 非空（rdp:// URL 分发）则立即建连。
// 对应Python: cube-shell.py::add_new_rdp_tab（行 1589-1610）+ open_rdp_tab（行 1640-1691）
// 注：Python 版还支持从设备列表打开 protocol == "rdp" 的设备；C++ 侧
// 由 openSshSession 按 DeviceEntry::isRdp() 分流到本方法（见上方分发逻辑）。
//
// 分辨率不在这里算：面板自己按画布尺寸/用户选择决定（RdpPanel::targetResolution）。
// 这里曾有个 computeRdpTargetResolution()，把主屏物理像素 ÷2 再夹进 [1280x800,…]
// ——那个 ÷2 是照搬 Python 的 RDP_DISPLAY_SCALE=2（只对 dpr=2 的 Retina 成立），
// 在 dpr=1 的普通屏上一律砍成 1280x800，正是用户反馈"分辨率太低"的根因；
// 而且它算出的值与面板下拉框互不相干，改了下拉框也不生效。
void MainWindow::openRdpTab(const RdpSettings &settings)
{
    auto *panel = new RdpPanel(this);
    panel->setSettings(settings);   // 只喂凭据

    // Tab 标题 "RDP: hostname"；空白面板先用占位名，连上后按实际主机改名。
    const i18n::Message title = settings.host.isEmpty()
        ? i18n::Message(QT_TR_NOOP("RDP 连接"))
        : i18n::Message(QStringLiteral("RDP: %1").arg(settings.host));
    TerminalTabWidget *pane = targetPane();
    const int idx = addCaptionedTab(pane, panel, {title, {}});
    decorateSessionTab(pane, idx);
    setTabConnected(panel, false);   // 连上之前先亮红点
    pane->setCurrentIndex(idx);

    RdpClient *client = panel->client();
    connect(client, &RdpClient::connected, this, [this, panel]() {
        setTabConnected(panel, true);
        const QString host = panel->client()->settings().host;
        setStatus({QT_TR_NOOP("RDP 已连接：%1"), host});
        // 标题跟随实际连接主机（空白面板手填 / 断开后重连均在此复位）。
        for (QTabWidget *tabs : allPanes()) {
            const int i = tabs->indexOf(panel);
            if (i >= 0) {
                renameTab(tabs, i, QStringLiteral("RDP: %1").arg(host));
                break;
            }
        }
    });
    connect(client, &RdpClient::disconnected, this, [this, panel]() {
        setTabConnected(panel, false);
        setStatus({QT_TR_NOOP("RDP 已断开：%1"), panel->client()->settings().host});
        // Tab 标题加“[断开]”前缀（面板内可重连，连上后由 connected 分支复位）。
        markTabDisconnected(panel);
    });

    // 密码非必填（见 AddDeviceDialog::validate）：没存密码就只把面板摊开，
    // 让用户在表单里现填后自己点「连接」（回车也行）——RDP 没有终端可以像
    // SSH 那样就地问，而弹对话框是用户明确否掉的做法。
    const bool needPassword = settings.password.isEmpty();
    if (!settings.host.isEmpty() && !needPassword) {
        setStatus({QT_TR_NOOP("正在连接 RDP %1:%2…"), settings.host, QString::number(settings.port)});
        // 走面板的唯一建连入口，分辨率由它统一决定（显示值 == 连接值）。
        // 必须延后一轮事件循环：标签页刚 addTab 还没走布局，面板画布此刻是
        // 假尺寸，「适应窗口」会量出一个远小于实际的分辨率。
        QTimer::singleShot(0, panel, &RdpPanel::beginConnect);
    } else if (!settings.host.isEmpty()) {
        setStatus({QT_TR_NOOP("请输入 RDP 密码后点击连接")});
    }
    panel->setFocus();
    // 必须在 panel->setFocus() 之后：否则焦点被面板抢回去，光标就不在密码框里了。
    if (!settings.host.isEmpty() && needPassword)
        panel->promptForPassword();
}

#endif // CUBESHELL_WITH_RDP

#ifdef CUBESHELL_WITH_SERIAL

// 打开串口标签页。portName 为空时只建空白面板（用户在工具栏选端口后点“连接”），
// 非空则立即建连。结构对照 openRdpTab。
void MainWindow::openSerialTab(const SerialSettings &settings)
{
    auto *panel = new SerialTerminalWidget(this);
    panel->setSettings(settings);

    const i18n::Message title = settings.portName.isEmpty()
        ? i18n::Message(QT_TR_NOOP("串口连接"))
        : i18n::Message(QStringLiteral("Serial: %1").arg(settings.portName));
    TerminalTabWidget *pane = targetPane();
    const int idx = addCaptionedTab(pane, panel, {title, {}});
    decorateSessionTab(pane, idx);
    setTabConnected(panel, false);   // 连上之前先亮红点
    pane->setCurrentIndex(idx);

    connect(panel, &SerialTerminalWidget::connected, this, [this, panel]() {
        setTabConnected(panel, true);
        const SerialSettings s = panel->client()->settings();
        setStatus({QT_TR_NOOP("串口已连接：%1 @%2 %3"), s.portName, QString::number(s.baudRate), s.frameFormat()});
        // 标题跟随实际连接的端口（空白面板手选 / 断开后重连均在此复位）。
        for (QTabWidget *tabs : allPanes()) {
            const int i = tabs->indexOf(panel);
            if (i >= 0) {
                renameTab(tabs, i, QStringLiteral("Serial: %1").arg(s.portName));
                break;
            }
        }
    });
    connect(panel, &SerialTerminalWidget::disconnected, this, [this, panel]() {
        setTabConnected(panel, false);
        setStatus({QT_TR_NOOP("串口已断开：%1"), panel->client()->settings().portName});
        // Tab 标题加“[断开]”前缀（面板内可重连，连上后由 connected 分支复位）。
        markTabDisconnected(panel);
    });
    connect(panel, &SerialTerminalWidget::connectionFailed, this,
            [this](const QString &message) { setStatus(message); });

    if (!settings.portName.isEmpty()) {
        setStatus({QT_TR_NOOP("正在打开串口 %1…"), settings.portName});
        panel->connectToPort();
    }
    panel->setFocus();
}

#endif // CUBESHELL_WITH_SERIAL

// 打开 TCP/Telnet 标签页。host 为空时只建空白面板（用户在工具栏填主机后点
// “连接”），非空则立即建连。结构对照 openSerialTab。
void MainWindow::openNetTab(const TcpSettings &settings)
{
    // 协议名是专有名词，标题里保持原样不翻译（与 "Serial: xxx" 一致）。
    const QString label = settings.isTelnet() ? QStringLiteral("Telnet")
                                              : QStringLiteral("TCP");
    auto *panel = new NetTerminalWidget(settings.mode, this);
    panel->setSettings(settings);

    const i18n::Message title = settings.host.isEmpty()
        ? i18n::Message(QT_TR_NOOP("%1 连接"), label)
        : i18n::Message(QStringLiteral("%1: %2").arg(label, settings.host));
    TerminalTabWidget *pane = targetPane();
    const int idx = addCaptionedTab(pane, panel, {title, {}});
    decorateSessionTab(pane, idx);
    setTabConnected(panel, false);   // 连上之前先亮红点
    pane->setCurrentIndex(idx);

    connect(panel, &NetTerminalWidget::connected, this, [this, panel, label]() {
        setTabConnected(panel, true);
        const TcpSettings s = panel->client()->settings();
        setStatus({QT_TR_NOOP("已连接：%1"), s.displayTarget()});
        // 标题跟随实际连上的目标（空白面板手填 / 断开后改地址重连均在此复位）。
        for (QTabWidget *tabs : allPanes()) {
            const int i = tabs->indexOf(panel);
            if (i >= 0) {
                renameTab(tabs, i, QStringLiteral("%1: %2").arg(label, s.host));
                break;
            }
        }
    });
    connect(panel, &NetTerminalWidget::disconnected, this, [this, panel]() {
        setTabConnected(panel, false);
        setStatus({QT_TR_NOOP("已断开：%1"), panel->client()->settings().displayTarget()});
        // Tab 标题加“[断开]”前缀（面板内可重连，连上后由 connected 分支复位）。
        markTabDisconnected(panel);
    });
    connect(panel, &NetTerminalWidget::connectionFailed, this,
            [this](const QString &message) { setStatus(message); });

    if (!settings.host.isEmpty()) {
        setStatus({QT_TR_NOOP("正在连接 %1…"), settings.displayTarget()});
        panel->connectToHost();
    }
    panel->setFocus();
}


// ---------------------------------------------------------------------------
// 对话框
// ---------------------------------------------------------------------------

// 对应Python: function/theme.py + cube-shell.py::show_language_settings
void MainWindow::showSettings(SettingsDialog::Page page)
{
    SettingsDialog dlg(this);
    dlg.setCurrentPage(page);
    // AI 页保存成功 → 立刻让面板和各会话的 Agent 用上新配置。
    connect(&dlg, &SettingsDialog::aiSettingsSaved, this, &MainWindow::applyAiPreferences);
    // 代理页需要设备存储才能填的两样东西（对话框自己不认识 DeviceConfigStore）。
    // hasStoredProxyPassword 会解锁钥匙串——这是用户主动打开设置页，不是启动期，
    // 弹一次授权框可以接受（启动期刻意不碰，见 DeviceConfigStore 的「密码」段）。
    dlg.setProxyDeviceCatalog(proxyDeviceCatalog(m_store));
    dlg.setHasStoredProxyPassword(m_store.hasGlobalProxyPassword());
    connect(&dlg, &SettingsDialog::fontChanged, this,
            [this](const QString &family, int pointSize) {
                // 即时应用到所有打开的终端。
                const QFont font(family, pointSize);
                const QList<QTermWidget *> terms = findChildren<QTermWidget *>();
                for (QTermWidget *t : terms)
                    t->setTerminalFont(font);
            });
    // 设备列表字号即时应用（不重建树，保留展开状态）。
    connect(&dlg, &SettingsDialog::deviceListFontSizeChanged, this,
            [this](int pointSize) {
                if (m_deviceList)
                    m_deviceList->setFontSize(pointSize);
            });
    // 文件列表字号即时应用到所有已打开面板；新建面板会在构造函数里读取
    // GlobalState。这里只改树控件字体，不重建节点，展开状态与选中状态不受影响。
    connect(&dlg, &SettingsDialog::sftpListFontSizeChanged, this,
            [this](int pointSize) {
                const QList<SftpBrowserWidget *> sftpBrowsers = findChildren<SftpBrowserWidget *>();
                for (SftpBrowserWidget *browser : sftpBrowsers)
                    browser->setFontSize(pointSize);
                const QList<LocalFileBrowserWidget *> localBrowsers = findChildren<LocalFileBrowserWidget *>();
                for (LocalFileBrowserWidget *browser : localBrowsers)
                    browser->setFontSize(pointSize);
            });
    // 标签页 QSS 随主题重建由构造函数里注册的 theme::onThemeChanged 负责
    //（预览、保存、取消回滚三条路径都会触发），这里不用再单独接 appearanceChanged。
    // 回滚行数即时应用到所有打开的终端。注意：Session 换 HistoryType 会丢弃
    // 已有的回滚内容（History.cpp 不做迁移），所以只在用户确实改了值时才下发。
    connect(&dlg, &SettingsDialog::scrollbackLinesChanged, this, [this](int lines) {
        const QList<QTermWidget *> terms = findChildren<QTermWidget *>();
        for (QTermWidget *t : terms)
            t->setHistorySize(lines);
    });
    // 命令补全开关即时应用到所有已打开会话的提示控制器（不必重开 Tab）。
    connect(&dlg, &SettingsDialog::commandCompletionEnabledChanged, this, [this](bool on) {
        const QList<TerminalCommandSuggest *> suggests =
            findChildren<TerminalCommandSuggest *>();
        for (TerminalCommandSuggest *s : suggests)
            s->setEnabled(on);
    });
    if (dlg.exec() != QDialog::Accepted)
        return;

    // 全局代理口令。语义同设备口令：只有用户真的动过口令框才覆盖已存的那份。
    if (dlg.proxyPasswordEdited()) {
        m_store.setGlobalProxyPassword(dlg.proxyPassword());
        QString err;
        if (!m_store.flushSecrets(&err)) {
            QMessageBox::warning(this, tr("保存代理口令失败"),
                                 tr("代理设置已保存，但口令未能写入系统钥匙串：%1").arg(err));
        }
    }
    // 推给建连路径：GlobalState 里那份代理配置不含口令（明文只进钥匙串），
    // 而工作线程不能直接问 m_store。见 GlobalState::setSshProxyPassword。
    publishGlobalProxyPassword();
    // 全局代理若是「跳转服务器」，它的 hopIds 刚才可能被改过，而设备集合没动，
    // refreshDeviceList 那条路走不到这里，所以要显式再发一次快照。
    publishJumpHostCatalog();
    refreshDashboard();
}

// AI 设置：统一设置窗口的 AI 页。
// 对应Python: cube-shell.py::show_ai_settings（L2445-2463）
void MainWindow::showAiSettings()
{
    showSettings(SettingsDialog::Page::Ai);
}

// AI 设置保存后刷新面板模型名，并把所有已缓存 Agent 的偏好重新从磁盘加载，
// 使新设置（模型/提供商/Base URL/API Key）无需重启立即生效。
void MainWindow::applyAiPreferences()
{
    if (m_aiPanel)
        m_aiPanel->refreshModelLabel();

    const AiPreferences freshPrefs = AiPreferences::load();
    for (SshAiAgent *agent : std::as_const(m_aiAgents)) {
        if (agent)
            agent->setPreferences(freshPrefs);
    }
}

// 隧道管理对话框（TunnelConfigWidget + AddTunnelDialog）。
// 对应Python: cube-shell.py::Tunnel（隧道管理窗）
void MainWindow::showTunnelManager()
{
    QDialog dlg(this);
    dlg.setWindowTitle(tr("SSH 隧道管理"));
    dlg.resize(640, 420);
    auto *widget = new TunnelConfigWidget(m_tunnelPool, &dlg);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto *layout = new QVBoxLayout(&dlg);
    layout->addWidget(widget, 1);
    layout->addWidget(buttons);
    connect(widget, &TunnelConfigWidget::addTunnelRequested, this, [this, widget]() {
        addTunnel();
        widget->refresh();
    });
    dlg.exec();
}

// 对应Python: cube-shell.py::AddTunnelConfig.addTunnel（新增SSH隧道 Shift+Ctrl+S）
void MainWindow::addTunnel()
{
    QStringList deviceNames;
    for (const DeviceEntry &e : m_store.devices())
        deviceNames << e.name;
    AddTunnelDialog dlg(deviceNames, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    m_tunnelPool->setEntry(dlg.tunnelName(), dlg.entry());
    setStatus({QT_TR_NOOP("隧道“%1”已保存"), dlg.tunnelName()});
}

// 对应Python: function/about.py::AboutDialog
void MainWindow::showAbout()
{
    AboutDialog dlg(this);
    // 关于对话框的"检查更新"按钮复用帮助菜单的入口。
    connect(&dlg, &AboutDialog::checkUpdateRequested,
            this, &MainWindow::checkForUpdates);
    dlg.exec();
}

// 对应Python: cube-shell.py::linux（Linux常用命令 Shift+Ctrl+P）
void MainWindow::showLinuxCommands()
{
    LinuxCommandsDialog dlg(this);
    dlg.exec();
}

// ---------------------------------------------------------------------------
// 更新检查
// ---------------------------------------------------------------------------

// 本机运行版本号 —— 取编译进二进制的 PROJECT_VERSION。
// 刻意不读 theme.json 的 "version"：该文件与 Python 版共用配置目录，
// 老配置里根本没有这个键（退化成 "0" → 每次都误报有新版本），
// 或者停在 Python 版的 2.8.0（→ 把 3.x 用户往回推）。
static QString localAppVersion()
{
    const QString v = QCoreApplication::applicationVersion();
    return v.isEmpty() ? QStringLiteral(CUBESHELL_VERSION) : v;
}

// 手动触发检查更新（帮助菜单项 + 关于对话框按钮共用入口）。
// 对应Python: cube-shell.py::check_for_update + _on_update_checked
void MainWindow::checkForUpdates()
{
    if (!m_updateChecker) {
        m_updateChecker = new UpdateChecker(this);
        connect(m_updateChecker, &UpdateChecker::updateAvailable, this,
                [this](const QString &version, const QString &url, const QString &changelog) {
            setStatus(QString());
            // 有更新：展示确认对话框（版本/说明），确认后打开下载页。
            QString text = tr("发现新版本 v%1，是否立即下载？").arg(version);
            if (!changelog.isEmpty())
                text += QStringLiteral("\n\n") + changelog.left(500);
            const auto ret = QMessageBox::question(
                this, tr("检查更新"), text,
                QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
            if (ret == QMessageBox::Yes)
                QDesktopServices::openUrl(QUrl(url));
        });
        connect(m_updateChecker, &UpdateChecker::noUpdateAvailable, this, [this]() {
            setStatus(QString());
            QMessageBox::information(this, tr("检查更新"),
                                     tr("已是最新版本(v%1)。").arg(localAppVersion()));
        });
        connect(m_updateChecker, &UpdateChecker::checkFailed, this,
                [this](const QString &error) {
            setStatus(QString());
            QMessageBox::warning(this, tr("检查更新"), error);
        });
    }
    if (m_updateChecker->isChecking())
        return;   // 防重复触发，对应Python: _update_worker.isRunning() 判断
    setStatus({QT_TR_NOOP("正在检查更新…")});
    m_updateChecker->checkForUpdates(localAppVersion());
}

// ---------------------------------------------------------------------------
// 平台右键菜单集成（macOS Finder / Windows 资源管理器）
// ---------------------------------------------------------------------------

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
// 通用的右键菜单集成设置对话框（macOS / Windows 共用）。
// 对应Python: cube-shell.py::_show_context_menu_integration
void MainWindow::showContextMenuIntegration(
    const QString &title, const QString &description,
    const QString &successMsg, const QString &uninstallConfirm,
    const QString &uninstallDone, bool installed,
    const std::function<bool(QString *)> &install,
    const std::function<bool(QString *)> &uninstall)
{
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    dialog.setModal(true);
    dialog.setFixedWidth(450);

    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(15);

    auto *titleLabel = new QLabel(title, &dialog);
    titleLabel->setStyleSheet(QStringLiteral("font-size: 16px; font-weight: bold;"));
    layout->addWidget(titleLabel);

    auto *desc = new QLabel(description, &dialog);
    desc->setWordWrap(true);
    layout->addWidget(desc);

    // 当前安装状态。
    auto *statusLabel = new QLabel(&dialog);
    statusLabel->setStyleSheet(QStringLiteral("font-weight: bold;"));
    if (installed) {
        statusLabel->setText(tr("● 当前状态：已安装"));
        theme::setTone(statusLabel, theme::Tone::Success);
    } else {
        statusLabel->setText(tr("● 当前状态：未安装"));
        theme::setTone(statusLabel, theme::Tone::Muted);
    }
    layout->addWidget(statusLabel);

    auto *btnLayout = new QHBoxLayout;
    btnLayout->addStretch();
    auto *actionBtn = new QPushButton(installed ? tr("卸载") : tr("安装"), &dialog);
    auto *closeBtn = new QPushButton(tr("关闭"), &dialog);
    btnLayout->addWidget(actionBtn);
    btnLayout->addWidget(closeBtn);
    layout->addLayout(btnLayout);

    connect(closeBtn, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(actionBtn, &QPushButton::clicked, &dialog,
            [&dialog, installed, title, successMsg, uninstallConfirm,
             uninstallDone, install, uninstall]() {
        QString err;
        if (installed) {
            if (QMessageBox::question(&dialog, title, uninstallConfirm) != QMessageBox::Yes)
                return;
            if (uninstall(&err))
                QMessageBox::information(&dialog, title, uninstallDone);
            else
                QMessageBox::warning(&dialog, title,
                                     err.isEmpty() ? tr("卸载失败") : err);
        } else {
            if (install(&err))
                QMessageBox::information(&dialog, title, successMsg);
            else
                QMessageBox::warning(&dialog, title,
                                     err.isEmpty() ? tr("安装失败") : err);
        }
        dialog.accept();
    });
    dialog.exec();
}
#endif // Q_OS_MACOS || Q_OS_WIN

#ifdef Q_OS_MACOS
// 对应Python: cube-shell.py::show_finder_integration
void MainWindow::showFinderIntegration()
{
    if (!FinderIntegration::isSupported())
        return;
    showContextMenuIntegration(
        tr("Finder 右键菜单集成"),
        tr("安装后，你可以在 Finder 中右键点击文件夹，\n"
           "选择「快速操作 → 在 CubeShell 中打开终端」\n"
           "即可在当前窗口新建该目录的本地终端 Tab。"),
        tr("Finder 右键菜单已安装！\n\n"
           "现在你可以在 Finder 中右键点击文件夹，\n"
           "选择「快速操作 → 在 CubeShell 中打开终端」。\n\n"
           "提示：如果右键菜单中未显示，请在\n"
           "「系统设置 → 键盘 → 快捷键 → 服务」中确认已启用。"),
        tr("确定要卸载 Finder 右键菜单集成吗？"),
        tr("Finder 右键菜单已卸载。"),
        FinderIntegration::isInstalled(),
        [](QString *err) { return FinderIntegration::installFinderExtension(err); },
        [](QString *err) { return FinderIntegration::uninstallFinderExtension(err); });
}
#endif // Q_OS_MACOS

#ifdef Q_OS_WIN
// 对应Python: cube-shell.py::show_windows_integration
void MainWindow::showWindowsIntegration()
{
    if (!WindowsIntegration::isSupported())
        return;
    showContextMenuIntegration(
        tr("Windows 右键菜单集成"),
        tr("安装后，你可以在资源管理器中右键点击文件夹，\n"
           "选择「在 CubeShell 中打开终端」\n"
           "即可在当前窗口新建该目录的本地终端 Tab。"),
        tr("Windows 右键菜单已安装！\n\n"
           "现在你可以在资源管理器中右键点击文件夹，\n"
           "选择「在 CubeShell 中打开终端」。"),
        tr("确定要卸载 Windows 右键菜单集成吗？"),
        tr("Windows 右键菜单已卸载。"),
        WindowsIntegration::isInstalled(),
        [](QString *err) { return WindowsIntegration::install(err); },
        [](QString *err) { return WindowsIntegration::uninstall(err); });
}
#endif // Q_OS_WIN

// ---------------------------------------------------------------------------
// Docker 管理 / 左侧工具栏占位入口
// ---------------------------------------------------------------------------

#ifdef CUBESHELL_WITH_LOCALPROC
// 显示 Docker 对话框前刷新后端上下文：懒建 DockerManager，并把当前活动
// SSH 会话的 CommandExecutor（objectName "dockerExecutor"，会话内复用）
// 喂给它；无活动 SSH 连接时置空 executor，回到"未连接"行为。
// 对应Python: cube-shell.py:1039-1045 的 isConnected 判定 +
// showClaudeCodePanel 的 executor 复用模式（见上方 569-589 行段落）
// 鸿蒙（LOCALPROC=OFF）：DockerManager 不编译，本节整体摘除。
void MainWindow::ensureDockerManager()
{
    if (!m_dockerManager)
        m_dockerManager = new DockerManager(this);

    auto *session = qobject_cast<SshSessionTab *>(managerSource(m_dockerManagerDialog));
    std::shared_ptr<SshClient> client;
    if (session && session->terminal())
        client = session->terminal()->sshClient();
    if (!client) {
        // 当前不是 SSH 会话或尚未连上 → 与 Python 未连接时不带上下文一致。
        m_dockerExecutor = nullptr;
        m_dockerManager->setRemoteExecutor(nullptr);
        return;
    }

    // 每个会话复用同一个 executor（随 session tab 销毁，QPointer 自动失效）。
    auto *executor = session->findChild<CommandExecutor *>(
        QStringLiteral("dockerExecutor"));
    if (executor && executor->client() != client.get()) {
        executor->cancel();
        executor->setObjectName(QStringLiteral("retiredManagerExecutor"));
        executor = nullptr;
    }
    if (!executor) {
        executor = new CommandExecutor(client, session);
        executor->setObjectName(QStringLiteral("dockerExecutor"));
        executor->setProperty("managerExecutor", true);
    }
    m_dockerExecutor = executor;
    m_dockerManager->setRemoteExecutor(executor);
    m_dockerManager->setRemoteUser(session->device().username);
}

// docker exec / kubectl exec 共用的转发：命令送进管理页记录的来源终端
// （命令已带 \n 结尾；Windows ConPTY 需要 \r 才能执行）。
// 对应Python: cube-shell.py:3767-3785 terminal.sendText
void MainWindow::sendManagerCommand(QDialog *dialog, const QString &command, bool remote)
{
    if (!dialog || !dialog->isEnabled())
        return;
    QWidget *source = managerSource(dialog);
    auto *session = qobject_cast<SshSessionTab *>(source);
    QTermWidget *term = nullptr;
    if (remote) {
        if (!session || !session->terminal() || !session->terminal()->sshClient()
            || !session->terminal()->sshClient()->isConnected())
            return;
        term = session->terminal()->terminal();
    } else {
        // A local kubectl/nginx command must run in a local shell even when the
        // manager was opened from an SSH tab and then switched to Local.
        term = qobject_cast<QTermWidget *>(source);
#ifdef CUBESHELL_WITH_LOCALPTY
        if (!term) {
            openLocalTerminalAtPath(QString(), command);
            return;
        }
#endif
    }
    if (!term)
        return;
    if (auto *pane = paneOf(source))
        pane->setCurrentWidget(source);
#ifdef Q_OS_WIN
    QString cmd = command;
    if (cmd.endsWith(QLatin1Char('\n')))
        cmd.chop(1);
    term->sendText(cmd + QStringLiteral("\r"));
#else
    term->sendText(command);
#endif
    term->setFocus();
}

// 对应Python: cube-shell.py:1039-1045 showDockerManagerDialog
void MainWindow::showDockerManager()
{
    if (activateManagerPage(m_dockerManagerDialog))
        return;
    prepareManagerPage(m_dockerManagerDialog);
    ensureDockerManager();
    if (!m_dockerManagerDialog) {
        m_dockerManagerDialog = new DockerManagerDialog(m_dockerManager, this);
        // docker exec / docker logs 命令转发到当前标签页的终端执行。
        connect(m_dockerManagerDialog, &DockerManagerDialog::terminalCommandRequested,
                this, [this](const QString &command) {
                    sendManagerCommand(m_dockerManagerDialog, command, m_dockerManager->isRemote());
                });
    }
    // Python 仅在 isConnected 时刷新（cube-shell.py:1041-1042）；这里无论
    // 是否连接都刷新——未设 executor 时后端直接回空列表，对话框显示
    // "没有可用的docker容器" 占位行，既避免残留上一会话的过期容器列表，
    // 也不让首次打开时呈现空白树。
    m_dockerManagerDialog->refreshInfo();
    showManagerPage(m_dockerManagerDialog);
}

// 对应Python: cube-shell.py:1069-1077 showDockerSoftDialog
void MainWindow::showDockerSoft()
{
    if (m_dockerSoftDialog && m_dockerSoftDialog->isVisible()) {
        m_dockerSoftDialog->raise();
        m_dockerSoftDialog->activateWindow();
        return;
    }
    // The catalog may be opened for another server while a manager tab remains
    // open. Its Compose editor must never change that tab's backend.
    if (!m_dockerCatalogManager)
        m_dockerCatalogManager = new DockerManager(this);
    m_dockerCatalogSession = qobject_cast<SshSessionTab *>(managerSource(nullptr));
    const auto client = m_dockerCatalogSession && m_dockerCatalogSession->terminal()
        ? m_dockerCatalogSession->terminal()->sshClient() : std::shared_ptr<SshClient>();
    m_dockerCatalogExecutor = client
        ? new CommandExecutor(client, m_dockerCatalogSession) : nullptr;
    if (m_dockerCatalogExecutor)
        m_dockerCatalogExecutor->setProperty("managerExecutor", true);
    m_dockerCatalogManager->setRemoteExecutor(m_dockerCatalogExecutor);
    m_dockerCatalogManager->setRemoteUser(m_dockerCatalogSession
        ? m_dockerCatalogSession->device().username : QString());
    if (!m_dockerSoftDialog)
        m_dockerSoftDialog = new DockerSoftDialog(m_dockerCatalogManager, this);
    m_dockerSoftDialog->setEnabled(true);
    // 每次显示前都刷新。对应Python: cube-shell.py:1071-1074
    m_dockerSoftDialog->refreshInfo();
    m_dockerSoftDialog->show();
    m_dockerSoftDialog->raise();
    m_dockerSoftDialog->activateWindow();
}

// ---------------------------------------------------------------------------
// Kubernetes 管理（对应 docs/Kubernetes功能实现方案.md §5.5）
// ---------------------------------------------------------------------------

// kubeconfig 路径按后端分别持久化：本机是宿主机文件，远程是远端服务器上的
// 绝对路径（两套配置互不覆盖）。切换后端时套用对应后端的记忆路径。
static QString kubeConfigPathKey(bool remote)
{
    return remote ? QStringLiteral("kube/remote/kubeconfigPath")
                  : QStringLiteral("kube/local/kubeconfigPath");
}

// 显示 K8s 对话框前刷新后端上下文：懒建 KubeManager 并恢复持久化配置；
// 仅在用户选择「SSH 会话」后端且有活动 SSH 会话时快照 executor
// （objectName "kubeExecutor"，会话内复用），否则回「本机 kubectl」。
void MainWindow::ensureKubeManager()
{
    if (!m_kubeManager) {
        m_kubeManager = new KubeManager(this);
        // 持久化恢复：上次上下文 / 每上下文命名空间 / 后端偏好。
        // （kubeconfig 路径不再在此恢复——它按后端分别存，见函数尾部统一套用。）
        QSettings settings;
        // 旧版单一 kube/kubeconfigPath 迁移为本机后端的 key（一次性）。
        const QString legacy = settings.value(QStringLiteral("kube/kubeconfigPath")).toString();
        if (!legacy.isEmpty()
            && !settings.contains(QStringLiteral("kube/local/kubeconfigPath"))) {
            settings.setValue(QStringLiteral("kube/local/kubeconfigPath"), legacy);
        }
        if (!legacy.isEmpty())
            settings.remove(QStringLiteral("kube/kubeconfigPath"));
        m_kubeManager->setCurrentContext(
            settings.value(QStringLiteral("kube/lastContext")).toString());
        m_kubeUseRemoteBackend =
            settings.value(QStringLiteral("kube/preferRemoteBackend"), false).toBool();
        const QString ctx = m_kubeManager->currentContext();
        if (!ctx.isEmpty()) {
            const QString ns = settings.value(
                QStringLiteral("kube/%1/namespace").arg(ctx)).toString();
            if (!ns.isEmpty())
                m_kubeManager->setNamespace(ns);
        }
        // 上下文切换即持久化，并恢复该上下文记忆的命名空间。
        connect(m_kubeManager, &KubeManager::contextChanged, this,
                [this](const QString &name) {
                    QSettings settings;
                    settings.setValue(QStringLiteral("kube/lastContext"), name);
                    const QString ns = settings.value(
                        QStringLiteral("kube/%1/namespace").arg(name)).toString();
                    m_kubeManager->setNamespace(
                        ns.isEmpty() ? QStringLiteral("default") : ns);
                });
        // 命名空间按上下文分别记忆。
        connect(m_kubeManager, &KubeManager::namespaceChanged, this,
                [this](const QString &ns) {
                    const QString context = m_kubeManager->currentContext();
                    if (!context.isEmpty()) {
                        QSettings().setValue(
                            QStringLiteral("kube/%1/namespace").arg(context), ns);
                    }
                });
    }

    // 远程后端上下文：活动标签页是已连接的 SSH 会话才可用。
    auto *session = qobject_cast<SshSessionTab *>(managerSource(m_kubeManagerDialog));
    std::shared_ptr<SshClient> client;
    if (session && session->terminal())
        client = session->terminal()->sshClient();

    if (client && m_kubeUseRemoteBackend) {
        // 每个会话复用同一个 executor（随 session tab 销毁，QPointer 自动失效）。
        auto *executor = session->findChild<CommandExecutor *>(
            QStringLiteral("kubeExecutor"));
        if (executor && executor->client() != client.get()) {
            executor->cancel();
            executor->setObjectName(QStringLiteral("retiredManagerExecutor"));
            executor = nullptr;
        }
        if (!executor) {
            executor = new CommandExecutor(client, session);
            executor->setObjectName(QStringLiteral("kubeExecutor"));
            executor->setProperty("managerExecutor", true);
        }
        m_kubeExecutor = executor;
        m_kubeManager->setRemoteExecutor(executor);
        m_kubeManager->setRemoteUser(session->device().username);
        // 独占流工厂：日志流 / port-forward 需要并行流时在同一 SshClient 上
        // 新建 CommandExecutor（execStream 单流约束，见 KubeManager 头注释）。
        QPointer<SshSessionTab> guard(session);
        m_kubeManager->setExecutorFactory([guard]() -> CommandExecutor * {
            if (!guard || !guard->terminal())
                return nullptr;
            std::shared_ptr<SshClient> c = guard->terminal()->sshClient();
            return c ? new CommandExecutor(c) : nullptr;
        });
    } else {
        // 本机后端，或选了远程但会话已断开 → 强制回本机并落盘。
        if (m_kubeUseRemoteBackend && !client) {
            m_kubeUseRemoteBackend = false;
            QSettings().setValue(QStringLiteral("kube/preferRemoteBackend"), false);
        }
        m_kubeExecutor = nullptr;
        m_kubeManager->setRemoteExecutor(nullptr);
        m_kubeManager->setExecutorFactory(nullptr);
    }

    // 套用当前生效后端记忆的 kubeconfig 路径（本机/远程各存一份，互不干扰）；
    // 空 = 该后端的默认解析。切后端即自动换对应配置。
    const bool remoteActive = (m_kubeExecutor != nullptr);
    const QString cfgPath = QSettings().value(kubeConfigPathKey(remoteActive)).toString();
    m_kubeManager->setKubeconfigPath(cfgPath);

    // 同步对话框：远程后端项可用性 + 选中态 + kubeconfig 提示。
    if (m_kubeManagerDialog) {
        if (client) {
            m_kubeManagerDialog->setRemoteBackendAvailable(
                true, tr("SSH 会话 (%1@%2)")
                          .arg(session->device().username, session->device().host));
        } else {
            m_kubeManagerDialog->setRemoteBackendAvailable(false, QString());
        }
        m_kubeManagerDialog->setBackendSelection(remoteActive);
        m_kubeManagerDialog->setKubeconfigPathDisplay(cfgPath);
    }
}

void MainWindow::onKubeBackendChanged(bool useRemote)
{
    m_kubeUseRemoteBackend = useRemote;
    QSettings().setValue(QStringLiteral("kube/preferRemoteBackend"), useRemote);
    ensureKubeManager(); // 换 executor + 同步对话框选中态
    if (m_kubeManagerDialog)
        m_kubeManagerDialog->refreshInfo();
}

void MainWindow::showKubeManager()
{
    if (activateManagerPage(m_kubeManagerDialog))
        return;
    prepareManagerPage(m_kubeManagerDialog);
    if (!m_kubeManagerDialog) {
        ensureKubeManager(); // manager 必须先建（持久化恢复在里面）
        m_kubeManagerDialog = new KubeManagerDialog(m_kubeManager, this);
        // kubectl exec 命令转发到当前标签页的终端执行（与 docker 共用助手）。
        connect(m_kubeManagerDialog, &KubeManagerDialog::terminalCommandRequested,
                this, [this](const QString &command) {
                    sendManagerCommand(m_kubeManagerDialog, command, m_kubeManager->isRemote());
                });
        connect(m_kubeManagerDialog, &KubeManagerDialog::backendChangeRequested,
                this, &MainWindow::onKubeBackendChanged);
        // kubeconfig 选择/清除：按当前生效后端分别持久化 + 立即生效。
        // 空串 = 恢复该后端的默认解析。
        connect(m_kubeManagerDialog, &KubeManagerDialog::kubeconfigSelected,
                this, [this](const QString &path) {
                    QSettings().setValue(kubeConfigPathKey(m_kubeManager->isRemote()), path);
                    m_kubeManager->setKubeconfigPath(path);
                    m_kubeManagerDialog->setKubeconfigPathDisplay(path);
                    m_kubeManagerDialog->refreshInfo();
                });
        // 首显时 manager 路径已由上面的 ensureKubeManager 按后端套好，直接回显。
        m_kubeManagerDialog->setKubeconfigPathDisplay(m_kubeManager->kubeconfigPath());
    }
    ensureKubeManager(); // 每次显示前刷新后端上下文（对齐 ensureDockerManager 语义）
    m_kubeManagerDialog->refreshInfo();
    showManagerPage(m_kubeManagerDialog);
}

// ---------------------------------------------------------------------------
// Nginx 站点管理（对应 docs/Nginx可视化管理实现方案.md §5.4）
// ---------------------------------------------------------------------------

// 配置目录按后端分别持久化（本机目录 vs 远端服务器目录），切后端自动换。
static QString nginxConfDirKey(bool remote)
{
    return remote ? QStringLiteral("nginx/remote/confDir")
                  : QStringLiteral("nginx/local/confDir");
}

// nginx 可执行文件路径同样按后端分别记忆（空 = 自动探测）。
static QString nginxBinPathKey(bool remote)
{
    return remote ? QStringLiteral("nginx/remote/binPath")
                  : QStringLiteral("nginx/local/binPath");
}

// 显示 Nginx 对话框前刷新后端上下文：懒建 NginxManager 并恢复持久化配置；
// 仅在用户选择「SSH 会话」后端且有活动 SSH 会话时快照 executor
// （objectName "nginxExecutor"，会话内复用），否则回「本机 nginx」。
void MainWindow::ensureNginxManager()
{
    if (!m_nginxManager) {
        m_nginxManager = new NginxManager(this);
        QSettings settings;
        m_nginxUseRemoteBackend =
            settings.value(QStringLiteral("nginx/preferRemoteBackend"), false).toBool();
    }

    auto *session = qobject_cast<SshSessionTab *>(managerSource(m_nginxManagerDialog));
    std::shared_ptr<SshClient> client;
    if (session && session->terminal())
        client = session->terminal()->sshClient();

    if (client && m_nginxUseRemoteBackend) {
        auto *executor = session->findChild<CommandExecutor *>(
            QStringLiteral("nginxExecutor"));
        if (executor && executor->client() != client.get()) {
            executor->cancel();
            executor->setObjectName(QStringLiteral("retiredManagerExecutor"));
            executor = nullptr;
        }
        if (!executor) {
            executor = new CommandExecutor(client, session);
            executor->setObjectName(QStringLiteral("nginxExecutor"));
            executor->setProperty("managerExecutor", true);
        }
        m_nginxExecutor = executor;
        m_nginxManager->setRemoteExecutor(executor);
        m_nginxManager->setRemoteUser(session->device().username);
    } else {
        // 无活动会话或选了本机：本次回退本机（不改写用户偏好，避免无会话时
        // 打开对话框就把偏好永久 flip 成 false）。
        m_nginxExecutor = nullptr;
        m_nginxManager->setRemoteExecutor(nullptr);
    }

    const bool remoteActive = (m_nginxExecutor != nullptr);
    m_nginxManager->setConfDir(
        QSettings().value(nginxConfDirKey(remoteActive)).toString());
    m_nginxManager->setNginxBin(
        QSettings().value(nginxBinPathKey(remoteActive)).toString());

    if (m_nginxManagerDialog) {
        if (client) {
            m_nginxManagerDialog->setRemoteBackendAvailable(
                true, tr("SSH 会话 (%1@%2)")
                          .arg(session->device().username, session->device().host));
        } else {
            m_nginxManagerDialog->setRemoteBackendAvailable(false, QString());
        }
        m_nginxManagerDialog->setBackendSelection(remoteActive);
        m_nginxManagerDialog->setConfDirDisplay(m_nginxManager->confDir());
    }
}

void MainWindow::onNginxBackendChanged(bool useRemote)
{
    m_nginxUseRemoteBackend = useRemote;
    QSettings().setValue(QStringLiteral("nginx/preferRemoteBackend"), useRemote);
    ensureNginxManager();
    if (m_nginxManagerDialog)
        m_nginxManagerDialog->refreshInfo();
}

void MainWindow::showNginxManager()
{
    if (activateManagerPage(m_nginxManagerDialog))
        return;
    prepareManagerPage(m_nginxManagerDialog);
    if (!m_nginxManagerDialog) {
        ensureNginxManager(); // manager 必须先建（持久化恢复在里面）
        m_nginxManagerDialog = new NginxManagerDialog(m_nginxManager, this);
        // systemctl status nginx / tail -f 等命令转发到当前终端（同 Docker/Kube）。
        connect(m_nginxManagerDialog, &NginxManagerDialog::terminalCommandRequested,
                this, [this](const QString &command) {
                    sendManagerCommand(m_nginxManagerDialog, command, m_nginxManager->isRemote());
                });
        connect(m_nginxManagerDialog, &NginxManagerDialog::backendChangeRequested,
                this, &MainWindow::onNginxBackendChanged);
        // 配置目录按当前生效后端持久化 + 立即生效。
        connect(m_nginxManagerDialog, &NginxManagerDialog::confDirSelected,
                this, [this](const QString &dir) {
                    QSettings().setValue(
                        nginxConfDirKey(m_nginxManager->isRemote()), dir);
                    m_nginxManager->setConfDir(dir);
                    m_nginxManagerDialog->setConfDirDisplay(m_nginxManager->confDir());
                    m_nginxManagerDialog->refreshInfo();
                });
        // nginx 可执行文件路径（空 = 自动探测），按后端持久化 + 立即重探。
        connect(m_nginxManagerDialog, &NginxManagerDialog::nginxBinarySelected,
                this, [this](const QString &path) {
                    QSettings().setValue(
                        nginxBinPathKey(m_nginxManager->isRemote()), path);
                    m_nginxManager->setNginxBin(path);
                    m_nginxManagerDialog->refreshInfo();
                });
    }
    ensureNginxManager(); // 每次显示前刷新后端上下文
    m_nginxManagerDialog->refreshInfo();
    showManagerPage(m_nginxManagerDialog);
}

// 对应Python: cube-shell.py::showNATDialog + _ensure_nat_dialog
void MainWindow::showNatDialog()
{
    // 懒加载：FrpManager 对应 Python 的 get_frp_manager() 单例，
    // NatDialog 对应 self._nat_dialog。
    if (!m_frpManager)
        m_frpManager = new FrpManager(this);
    if (!m_natDialog)
        m_natDialog = new NatDialog(m_frpManager, &m_store, this);
    // 对应Python: dlg.show(); dlg.raise_(); dlg.activateWindow()
    m_natDialog->show();
    m_natDialog->raise();
    m_natDialog->activateWindow();
}
#endif // CUBESHELL_WITH_LOCALPROC

QWidget *MainWindow::managerSource(QDialog *dialog) const
{
    if (auto *page = m_managerPages.value(dialog))
        return page->source();
    QWidget *current = activeTabWidget() ? activeTabWidget()->currentWidget() : nullptr;
    if (auto *page = qobject_cast<ManagerPage *>(current))
        return page->source();
    return current == m_homePage ? nullptr : current;
}

void MainWindow::prepareManagerPage(QDialog *dialog)
{
    if (auto *page = m_managerPages.value(dialog)) {
        QWidget *source = managerSource(nullptr);
        auto *pane = paneOf(source);
        page->setSource(source, pane ? pane->tabText(pane->indexOf(source)) : tr("本机"));
    }
}

bool MainWindow::activateManagerPage(QDialog *dialog)
{
    auto *page = m_managerPages.value(dialog);
    if (!page || (!paneOf(page) && !page->isVisible()))
        return false;
    if (auto *pane = paneOf(page))
        pane->setCurrentWidget(page);
    page->raise();
    page->activateWindow();
    return true;
}

void MainWindow::showManagerPage(QDialog *dialog)
{
    auto *page = m_managerPages.value(dialog);
    if (!page) {
        QWidget *source = managerSource(dialog);
        auto *pane = paneOf(source);
        const QString name = pane ? pane->tabText(pane->indexOf(source)) : tr("本机");
        page = new ManagerPage(dialog, this);
        page->setSource(source, name);
        m_managerPages.insert(dialog, page);
        connect(page, &ManagerPage::presentationChangeRequested, this, [this, page] {
            setManagerDetached(page, !page->isDetached());
        });
        connect(page, &ManagerPage::closeRequested, this, [this, page] { closeManagerPage(page); });
        connect(page, &QWidget::windowTitleChanged, this, [this, page](const QString &title) {
            if (auto *pane = paneOf(page))
                pane->setTabText(pane->indexOf(page), title);
        });
    }
    setManagerDetached(page, page->isDetached());
}

void MainWindow::setManagerDetached(ManagerPage *page, bool detached)
{
    QPointer<QTabWidget> previous = paneOf(page);
    if (previous)
        previous->removeTab(previous->indexOf(page));
    page->hide();
    page->setParent(this, detached ? Qt::Window : Qt::Widget);
    page->setDetached(detached);
    if (detached) {
        page->resize(1000, 680);
    } else {
        auto *target = previous ? previous.data() : activeTabWidget();
        const int index = target->addTab(page, page->windowIcon(), page->windowTitle());
        decorateSessionTab(target, index);
        target->setCurrentIndex(index);
    }
    page->reveal();
    page->raise();
    if (detached)
        page->activateWindow();
    pruneEmptyPanes();
    updateLeftPanel();
    updateWindowTitle();
}

void MainWindow::closeManagerPage(ManagerPage *page)
{
    if (auto *pane = paneOf(page))
        pane->removeTab(pane->indexOf(page));
    page->hide();
    page->setParent(this, Qt::Widget);
    pruneEmptyPanes();
    updateLeftPanel();
    updateWindowTitle();
}

// 对应Python: cube-shell.py:1390-1399 showProcessManagerDialog
void MainWindow::showProcessManager()
{
    if (activateManagerPage(m_processManagerDialog))
        return;
    prepareManagerPage(m_processManagerDialog);
    auto *session = qobject_cast<SshSessionTab *>(managerSource(m_processManagerDialog));
    const auto client = session && session->terminal()
        ? session->terminal()->sshClient() : std::shared_ptr<SshClient>();
    if (!m_processManagerDialog)
        m_processManagerDialog = new ProcessManagerDialog(this);
    m_processSession = session;
    m_processManagerDialog->setClient(client);
    m_processManagerDialog->refresh();
    showManagerPage(m_processManagerDialog);
}

} // namespace cubeshell
