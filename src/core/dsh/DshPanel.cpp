// DshPanel.cpp — DeepSeek Harness 管理面板。见 DshPanel.h 的布局说明。

#include "widgets/LiveUiText.h"
#include "dsh/DshPanel.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <utility>

#include "dsh/DshPluginPanel.h"
#include "dsh/DshSessionPanel.h"
#include "dsh/DshSettingsPanel.h"
#include "util/DesignTokens.h"
#include "util/UiIcons.h"

namespace cubeshell {

DshPanel::DshPanel(QWidget *parent)
    : QWidget(parent)
{
    m_manager = new DshManager(this);
    buildUi();
    loadSettings();

    connect(m_manager, &DshManager::statusChanged, this, &DshPanel::onStatusChanged);
    connect(m_manager, &DshManager::started, this, &DshPanel::onStarted);
    connect(m_manager, &DshManager::stopped, this, &DshPanel::onStopped);
    connect(m_manager, &DshManager::webReady, this, &DshPanel::onWebReady);
    connect(m_manager, &DshManager::logOutput, this, &DshPanel::onLogLine);
    connect(m_manager, &DshManager::errorOccurred, this, &DshPanel::onError);
    connect(m_manager, &DshManager::installLog, this, &DshPanel::onInstallLog);
    connect(m_manager, &DshManager::installFinished, this, &DshPanel::onInstallFinished);
    connect(m_manager, &DshManager::latestVersionChecked,
            this, &DshPanel::onLatestVersionChecked);
    connect(m_manager, &DshManager::environmentDetected,
            this, &DshPanel::onEnvironmentDetected);

    // 环境检测起 4 个子进程（登录 shell 取 PATH 一项就近 1 秒），必须异步，
    // 否则首次打开面板会卡住 UI 线程。这里只把界面置成「检测中」。
    refreshEnvironment();
    i18n::bind(this, [this] {
        showEnvironment();
        refreshVersionUi();
        updateStatusUi();
        onCliModeChanged(m_cliModeCombo->currentIndex());
    });
    // 状态圆点的颜色取自主题变量，切主题时按当前状态重算一次（幂等，开销很小）。
    theme::onThemeChanged(this, [this]() { updateStatusUi(); });
}

// ---------------------------------------------------------------------------
// UI 构建
// ---------------------------------------------------------------------------

// 面板骨架：QTabWidget 容器 + 四个功能页（切换时懒加载，见 onTabChanged）。
void DshPanel::buildUi()
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);

    m_tabWidget = new QTabWidget(this);
    i18n::addTab(m_tabWidget, buildStatusTab(), [] { return tr("状态"); });

    m_pluginPanel = new DshPluginPanel(m_manager, this);
    i18n::addTab(m_tabWidget, m_pluginPanel, [] { return tr("插件"); });

    m_sessionPanel = new DshSessionPanel(m_manager, this);
    i18n::addTab(m_tabWidget, m_sessionPanel, [] { return tr("会话"); });
    // 会话页的「在终端恢复」与状态页共用同一个出口。
    connect(m_sessionPanel, &DshSessionPanel::openCliRequested,
            this, &DshPanel::openCliRequested);

    m_settingsPanel = new DshSettingsPanel(this);
    i18n::addTab(m_tabWidget, m_settingsPanel, [] { return tr("设置"); });

    outer->addWidget(m_tabWidget);

    connect(m_tabWidget, &QTabWidget::currentChanged, this, &DshPanel::onTabChanged);

    // 所有子页都已建好，这里统一设手指光标（递归覆盖各 Tab 内控件）。
    setupCursors();
}

bool DshPanel::confirmClose()
{
    if (m_settingsPanel->confirmChanges()) return true;
    m_tabWidget->setCurrentWidget(m_settingsPanel);
    return false;
}

// 对应 ClaudeCodePanel::setupCursors：按钮/Tab 栏/下拉框为手指光标。
void DshPanel::setupCursors()
{
    setCursor(Qt::ArrowCursor);
    // Tab 栏
    m_tabWidget->tabBar()->setCursor(Qt::PointingHandCursor);
    // 递归设置所有按钮（含插件/会话/设置页内的按钮）
    const QList<QPushButton *> buttons = findChildren<QPushButton *>();
    for (QPushButton *btn : buttons)
        btn->setCursor(Qt::PointingHandCursor);
    // 递归设置所有下拉框（CLI 模式、profile 选择等）
    const QList<QComboBox *> combos = findChildren<QComboBox *>();
    for (QComboBox *combo : combos)
        combo->setCursor(Qt::PointingHandCursor);
}

// Tab 激活时刷新当前页（懒加载，避免打开面板就扫全部目录）。
void DshPanel::onTabChanged(int index)
{
    QWidget *w = m_tabWidget->widget(index);
    if (w == m_pluginPanel)
        m_pluginPanel->refresh();
    else if (w == m_sessionPanel)
        m_sessionPanel->refresh();
    else if (w == m_settingsPanel)
        m_settingsPanel->refresh();
    else
        onCliModeChanged(m_cliModeCombo->currentIndex());
}

// 「状态」页：运行状态 + 运行配置（同一行）+ 操作按钮 + 运行日志。
QWidget *DshPanel::buildStatusTab()
{
    auto *page = new QWidget(this);
    auto *root = new QVBoxLayout(page);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(10);

    auto *statusRow = new QHBoxLayout;
    auto *brand = new QLabel(page);
    brand->setPixmap(uiicon::brandIcon(uiicon::Brand::DeepSeek).pixmap(28, 28));
    statusRow->addWidget(brand);
    auto *title = new QLabel("DeepSeek Harness", page);
    auto titleFont = title->font();
    titleFont.setBold(true);
    title->setFont(titleFont);
    statusRow->addWidget(title);
    statusRow->addSpacing(theme::spacing::sm);
    m_statusDot = new QLabel(this);
    m_statusDot->setFixedSize(12, 12);
    m_statusText = new QLabel(this);
    statusRow->addWidget(m_statusDot);
    statusRow->addWidget(m_statusText);
    m_pidLabel = new QLabel(this);
    theme::setTone(m_pidLabel, theme::Tone::Muted);
    statusRow->addWidget(m_pidLabel);
    statusRow->addStretch();
    root->addLayout(statusRow);

    auto *envRow = new QHBoxLayout;
    m_urlLabel = new QLabel(this);
    m_urlLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_envLabel = new QLabel(this);
    m_envLabel->setWordWrap(true);
    m_envLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_versionLabel = new QLabel(this);
    m_versionLabel->setWordWrap(true);
    m_versionLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    envRow->addWidget(m_versionLabel, 1);
    envRow->addWidget(m_envLabel, 1);
    m_envLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    root->addLayout(envRow);

    auto *project = new QHBoxLayout;
    project->addWidget(i18n::text(new QLabel(this), [] { return tr("工作目录"); }));
    m_project = new QLineEdit(this);
    m_project->setObjectName("dshProject");
    m_project->setClearButtonEnabled(true);
    i18n::bind(m_project, [this] { m_project->setPlaceholderText(tr("选择项目文件夹")); });
    project->addWidget(m_project, 1);
    auto *browse = new QToolButton(this);
    browse->setIcon(uiicon::icon(uiicon::Icon::Folder, uiicon::Role::Semantic));
    i18n::bind(browse, [browse] { browse->setToolTip(tr("选择项目文件夹")); });
    connect(browse, &QToolButton::clicked, this, &DshPanel::chooseProject);
    connect(m_project, &QLineEdit::editingFinished, this, &DshPanel::saveSettings);
    project->addWidget(browse);
    root->addLayout(project);

    auto *confBox = new QGroupBox(page);
    confBox->setTitle("Web");
    auto *web = new QVBoxLayout(confBox);
    auto *confLay = new QHBoxLayout;
    confLay->addWidget(i18n::text(new QLabel(this), [] { return tr("监听地址:"); }));
    m_hostEdit = new QLineEdit(this);
    m_hostEdit->setObjectName("dshHost");
    m_hostEdit->setPlaceholderText(QStringLiteral("127.0.0.1"));
    confLay->addWidget(m_hostEdit, 1);
    confLay->addWidget(i18n::text(new QLabel(this), [] { return tr("监听端口:"); }));
    m_portSpin = new QSpinBox(this);
    m_portSpin->setObjectName("dshPort");
    m_portSpin->setRange(0, 65535);
    i18n::bind(m_portSpin, [this] { m_portSpin->setSpecialValueText(tr("自动")); });
    confLay->addWidget(m_portSpin);
    m_autoOpen = i18n::text(new QCheckBox(this), [] { return tr("启动后打开浏览器"); });
    m_autoOpen->setObjectName("dshAutoOpen");
    confLay->addWidget(m_autoOpen);
    web->addLayout(confLay);
    root->addWidget(confBox);

    auto *cliBox = new QGroupBox("CLI", page);
    auto *cli = new QHBoxLayout(cliBox);
    m_cliModeCombo = new QComboBox(this);
    m_cliModeCombo->setObjectName("dshCliMode");
    m_cliModeCombo->addItem(QString(), QStringLiteral("headless"));
    m_cliModeCombo->addItem(QString(), QStringLiteral("tui"));
    i18n::bind(m_cliModeCombo, [this] {
        m_cliModeCombo->setItemText(0, tr("一次性问答 (headless)"));
        m_cliModeCombo->setItemText(1, tr("交互式界面 (tui)"));
    });
    cli->addWidget(m_cliModeCombo);
    m_cliTaskEdit = new QLineEdit(this);
    m_cliTaskEdit->setObjectName("dshTask");
    m_cliTaskEdit->setClearButtonEnabled(true);
    cli->addWidget(m_cliTaskEdit, 1);
    connect(m_cliModeCombo, &QComboBox::currentIndexChanged,
            this, &DshPanel::onCliModeChanged);
    connect(m_cliTaskEdit, &QLineEdit::returnPressed, this, [this] { m_openCliBtn->click(); });
    root->addWidget(cliBox);

    auto *btnRow = new QHBoxLayout();
    m_startBtn = new QPushButton(this);
    m_startBtn->setObjectName("dshWebAction");
    theme::setVariant(m_startBtn, theme::Variant::Primary);
    m_stopBtn = i18n::text(new QPushButton(this), [] { return tr("停止"); });
    m_stopBtn->setIcon(uiicon::fixedIcon(uiicon::Icon::Stop, theme::tokens().onFill));
    theme::setVariant(m_stopBtn, theme::Variant::Danger);
    m_restartBtn = i18n::text(new QPushButton(this), [] { return tr("重启"); });
    m_restartBtn->setObjectName("dshRestart");
    m_restartBtn->setIcon(uiicon::icon(uiicon::Icon::Restart));
    m_openCliBtn = new QPushButton(this);
    m_openCliBtn->setObjectName("dshRunCli");
    cli->addWidget(m_openCliBtn);

    m_moreBtn = new QToolButton(this);
    m_moreBtn->setObjectName(QStringLiteral("dshMoreMenuButton"));
    m_moreBtn->setPopupMode(QToolButton::InstantPopup);
    m_moreBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_moreBtn->setCursor(Qt::PointingHandCursor);
    i18n::bind(m_moreBtn, [this] { m_moreBtn->setText(tr("更多操作")); });

    auto *moreMenu = new QMenu(m_moreBtn);
    m_installAction = moreMenu->addAction(QString());
    m_updateAction = moreMenu->addAction(QString());
    m_checkUpdateAction = moreMenu->addAction(QString());
    moreMenu->addSeparator();
    m_refreshEnvAction = moreMenu->addAction(QString());
    i18n::bind(moreMenu, [this] {
        m_installAction->setText(m_env.dshGlobalInstalled ? tr("已安装") : tr("全局安装 dsh"));
        m_updateAction->setText(tr("更新 dsh"));
        m_checkUpdateAction->setText(tr("检查更新"));
        m_refreshEnvAction->setText(tr("刷新环境"));
    });
    m_moreBtn->setMenu(moreMenu);

    btnRow->addWidget(m_startBtn);
    btnRow->addWidget(m_restartBtn);
    btnRow->addWidget(m_stopBtn);
    btnRow->addWidget(m_urlLabel, 1, Qt::AlignRight | Qt::AlignVCenter);
    statusRow->addWidget(m_moreBtn);
    web->addLayout(btnRow);

    connect(m_startBtn, &QPushButton::clicked, this, &DshPanel::onStartClicked);
    connect(m_stopBtn, &QPushButton::clicked, this, &DshPanel::onStopClicked);
    connect(m_restartBtn, &QPushButton::clicked, this, &DshPanel::onRestartClicked);
    connect(m_openCliBtn, &QPushButton::clicked, this, &DshPanel::onOpenCliClicked);
    connect(m_installAction, &QAction::triggered, this, &DshPanel::onInstallGlobalClicked);
    connect(m_updateAction, &QAction::triggered, this, &DshPanel::onUpdateClicked);
    connect(m_checkUpdateAction, &QAction::triggered, this, &DshPanel::onCheckUpdateClicked);
    connect(m_refreshEnvAction, &QAction::triggered, this, &DshPanel::onRefreshEnvClicked);

    // --- 日志区 ---
    auto *logBtnRow = new QHBoxLayout();
    logBtnRow->addWidget(i18n::text(new QLabel(this), [] { return tr("运行日志"); }));
    logBtnRow->addStretch();
    m_clearLogBtn = i18n::text(new QPushButton(this), [] { return tr("清空日志"); });
    theme::setVariant(m_clearLogBtn, theme::Variant::Ghost);
    logBtnRow->addWidget(m_clearLogBtn);
    root->addLayout(logBtnRow);
    m_logView = new QPlainTextEdit(this);
    m_logView->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(5000); // 限制行数，避免长时间运行占内存
    root->addWidget(m_logView, 1);

    connect(m_clearLogBtn, &QPushButton::clicked, this, &DshPanel::onClearLogClicked);

    return page;
}

// ---------------------------------------------------------------------------
// 配置持久化（QSettings，org=CubeShell app=cube-shell）
// ---------------------------------------------------------------------------

void DshPanel::loadSettings()
{
    const QSettings s;
    m_hostEdit->setText(s.value(QStringLiteral("dsh/host"),
                                QLatin1String(DshManager::kDefaultHost)).toString());
    m_portSpin->setValue(s.value(QStringLiteral("dsh/port"), 0).toInt());
    m_project->setText(s.value(QStringLiteral("dsh/lastCliDir")).toString());
    m_autoOpen->setChecked(s.value("dsh/autoOpen", true).toBool());
    m_cliModeCombo->setCurrentIndex(s.value("dsh/cliMode").toString() == "tui" ? 1 : 0);
}

void DshPanel::saveSettings()
{
    QSettings s;
    s.setValue(QStringLiteral("dsh/host"), m_hostEdit->text().trimmed());
    s.setValue(QStringLiteral("dsh/port"), m_portSpin->value());
    s.setValue("dsh/lastCliDir", m_project->text().trimmed());
    s.setValue("dsh/autoOpen", m_autoOpen->isChecked());
    s.setValue("dsh/cliMode", m_cliModeCombo->currentData());
}

// ---------------------------------------------------------------------------
// 环境检测
// ---------------------------------------------------------------------------

// 发起异步环境检测；结果到达时走 onEnvironmentDetected。
// 检测期间不清空已有结果（刷新时界面不闪回“未知”），只把提示置为检测中。
void DshPanel::refreshEnvironment()
{
    m_envDetecting = true;
    m_manager->detectEnvironmentAsync();
    showEnvironment();
    refreshVersionUi();
    updateStatusUi();
}

void DshPanel::onEnvironmentDetected(const DshManager::Environment &env)
{
    m_envDetecting = false;
    m_env = env;
    showEnvironment();
    refreshVersionUi();
    updateStatusUi();
}

void DshPanel::showEnvironment()
{
    theme::setTone(m_envLabel, theme::Tone::Muted);
    if (m_envDetecting) {
        m_envLabel->setText(tr("正在检测 Node 环境…"));
    } else if (!m_env.canRun()) {
        m_envLabel->setText(tr("未检测到 Node.js。请先安装 Node.js（自带 npm/npx）："
                               "https://nodejs.org"));
        theme::setTone(m_envLabel, theme::Tone::Danger);
    } else {
        QString text = tr("Node %1 · npm %2")
            .arg(m_env.nodeVersion.isEmpty() ? tr("未知") : m_env.nodeVersion,
                 m_env.npmVersion.isEmpty() ? tr("未知") : m_env.npmVersion);
        if (!DshManager::supportsNode(m_env.nodeVersion)) {
            text += "\n" + tr("建议使用 Node.js %1").arg("^24.22.3 || >=26.13.1");
            theme::setTone(m_envLabel, theme::Tone::Warning);
        }
        m_envLabel->setText(text);
    }
}

// 按 已装/最新 版本刷新版本行与安装/更新按钮。
void DshPanel::refreshVersionUi()
{
    const bool busy = m_manager->isInstalling() || m_envDetecting;
    const bool canNpm = !busy && !m_env.npmPath.isEmpty();
    const bool updateAvailable = DshManager::newerVersion(m_latestVersion, m_env.dshVersion);
    m_refreshEnvAction->setEnabled(!busy);
    m_installAction->setEnabled(canNpm && !m_env.dshGlobalInstalled);
    m_installAction->setText(m_env.dshGlobalInstalled ? tr("已安装") : tr("全局安装 dsh"));
    m_updateAction->setEnabled(canNpm && m_env.dshGlobalInstalled && updateAvailable);
    m_checkUpdateAction->setEnabled(canNpm && !m_manager->isCheckingVersion());
    m_openCliBtn->setEnabled(!busy && m_env.canRun());
    if (m_envDetecting) {
        m_versionLabel->setText(tr("检测中…"));
        return;
    }
    if (m_manager->isCheckingVersion()) {
        m_versionLabel->setText(tr("正在查询最新版本…"));
        return;
    }

    // 版本行：已装版本 + 最新版本（若已查询）。
    QString installedText;
    if (!m_env.canRun())
        installedText = tr("不可用（缺 Node.js）");
    else if (m_env.dshGlobalInstalled)
        installedText = m_env.dshVersion.isEmpty() ? tr("已安装（版本未知）")
                                               : tr("已安装 %1").arg(m_env.dshVersion);
    else
        installedText = tr("未全局安装（将经 npx 运行最新版）");

    if (!m_latestVersion.isEmpty()) {
        QString cmp;
        if (m_env.dshGlobalInstalled && !m_env.dshVersion.isEmpty()) {
            cmp = !updateAvailable
                      ? tr("已是最新")
                      : tr("可更新 → %1").arg(m_latestVersion);
        } else {
            cmp = tr("最新 %1").arg(m_latestVersion);
        }
        installedText = tr("%1 · %2").arg(installedText, cmp);
    }

    m_versionLabel->setText("dsh · " + installedText);
}

// ---------------------------------------------------------------------------
// 状态刷新
// ---------------------------------------------------------------------------

void DshPanel::updateStatusUi()
{
    using Status = DshManager::Status;
    const Status st = m_manager->status();

    const theme::Tokens t = theme::tokens();
    QColor color = t.muted;
    QString text;
    switch (st) {
    case Status::Stopped:  color = t.muted;   text = tr("未运行");   break;
    case Status::Starting: color = t.warning; text = tr("启动中…"); break;
    case Status::Running:  color = t.success; text = tr("运行中");   break;
    case Status::Stopping: color = t.warning; text = tr("正在停止服务..."); break;
    case Status::Failed:   color = t.danger;  text = tr("失败");     break;
    }
    m_statusDot->setStyleSheet(
        QStringLiteral("background:%1;border-radius:6px;").arg(theme::css(color)));
    m_statusText->setText(text);

    const bool ready = st == Status::Running;
    const bool idle = st == Status::Stopped || st == Status::Failed;
    const bool canStart = idle && m_env.canRun() && !m_envDetecting && !m_manager->isInstalling();
    m_startBtn->setText(ready ? tr("打开 Web 界面") : tr("启动"));
    m_startBtn->setIcon(uiicon::fixedIcon(ready ? uiicon::Icon::ExternalLink : uiicon::Icon::Play, t.onFill));
    m_startBtn->setEnabled(ready || canStart);
    m_restartBtn->setEnabled(ready && !m_manager->isInstalling());
    m_stopBtn->setEnabled(ready || st == Status::Starting);
    m_hostEdit->setEnabled(idle || ready);
    m_portSpin->setEnabled(idle || ready);
    m_autoOpen->setEnabled(idle || ready);
    m_urlLabel->setText(ready ? m_manager->webUrl() : QString());
    if (st == Status::Failed) m_openWhenReady = false;
    if (idle) m_pidLabel->clear();
}

// ---------------------------------------------------------------------------
// 操作按钮
// ---------------------------------------------------------------------------

void DshPanel::onStartClicked()
{
    if (m_manager->status() == DshManager::Status::Running) {
        onOpenWebClicked();
        return;
    }
    prepareWebLaunch();
    const QString port = m_portSpin->value() ? QString::number(m_portSpin->value()) : tr("自动");
    appendLog(tr("▶ 启动 dsh web（%1）…").arg(m_manager->host() + ":" + port));
    if (m_manager->start()) saveSettings();
    else m_openWhenReady = false;
}

void DshPanel::prepareWebLaunch()
{
    m_manager->setListen(m_hostEdit->text(), m_portSpin->value());
    m_manager->setWorkingDirectory(m_project->text().trimmed());
    m_openWhenReady = m_autoOpen->isChecked();
}

void DshPanel::onStopClicked()
{
    m_openWhenReady = false;
    appendLog(tr("■ 停止 dsh web…"));
    m_manager->stop();
}

void DshPanel::onRestartClicked()
{
    prepareWebLaunch();
    if (m_manager->restart()) {
        saveSettings();
        appendLog(tr("↻ 重启 dsh web…"));
    } else {
        m_openWhenReady = false;
    }
}

void DshPanel::onOpenWebClicked()
{
    if (!m_manager->openWeb()) appendLog(tr("无法打开 %1").arg(m_manager->webUrl()));
}

void DshPanel::onCliModeChanged(int)
{
    // tui 是交互式界面，不需要任务文本；headless 才需要。
    const bool isTui = (m_cliModeCombo->currentData().toString() == QStringLiteral("tui"));
    m_cliTaskEdit->setVisible(!isTui);
    m_cliTaskEdit->setPlaceholderText(tr("交给 dsh 的任务（仅 headless 需要）"));
    const bool install = isTui && !DshManager::hasTui();
    m_openCliBtn->setText(install ? tr("安装插件") : tr("终端运行 CLI"));
    m_openCliBtn->setIcon(uiicon::icon(install ? uiicon::Icon::Download : uiicon::Icon::Play));
}

void DshPanel::chooseProject()
{
    const auto current = m_project->text().trimmed();
    const auto dir = QFileDialog::getExistingDirectory(this, tr("选择项目文件夹"),
        QFileInfo(current).isDir() ? current : QDir::homePath());
    if (dir.isEmpty()) return;
    m_project->setText(dir);
    saveSettings();
}

void DshPanel::onOpenCliClicked()
{
    const bool isTui = (m_cliModeCombo->currentData().toString() == QStringLiteral("tui"));
    const auto profile = m_cliModeCombo->currentData().toString();
    const auto command = DshManager::cliCommand(m_env.dshGlobalInstalled, profile, m_cliTaskEdit->text());
    if (command.isEmpty()) {
        QMessageBox::information(this, tr("DeepSeek Harness"),
                                 tr("请先在「CLI 任务」里填写要交给 dsh 的任务。"));
        return;
    }
    if (isTui && !DshManager::hasTui()) {
        m_tabWidget->setCurrentWidget(m_pluginPanel);
        m_pluginPanel->selectProfile("tui");
        return;
    }
    if (!QFileInfo(m_project->text().trimmed()).isDir()) chooseProject();
    const QFileInfo dir(m_project->text().trimmed());
    if (!dir.isDir()) return;
    saveSettings();
    appendLog(tr("▶ 终端运行 CLI（%1）：%2").arg(dir.absoluteFilePath(), profile));
    emit openCliRequested(command, dir.absoluteFilePath());
}

void DshPanel::onInstallGlobalClicked()
{
    m_installAction->setEnabled(false);
    appendLog(tr("开始全局安装 dsh…"));
    m_manager->installGlobal();
    refreshVersionUi();
    updateStatusUi();
}

void DshPanel::onUpdateClicked()
{
    m_updateAction->setEnabled(false);
    appendLog(tr("开始更新 dsh 到最新版本…"));
    m_manager->updateGlobal();
    refreshVersionUi();
    updateStatusUi();
}

void DshPanel::onCheckUpdateClicked()
{
    m_checkUpdateAction->setEnabled(false);
    m_versionLabel->setText(tr("正在查询最新版本…"));
    m_manager->checkLatestVersion();
}

void DshPanel::onRefreshEnvClicked()
{
    refreshEnvironment();
    appendLog(tr("正在重新检测 Node 环境…"));
}

void DshPanel::onClearLogClicked()
{
    m_logView->clear();
}

// ---------------------------------------------------------------------------
// DshManager 信号
// ---------------------------------------------------------------------------

void DshPanel::onStatusChanged(DshManager::Status)
{
    updateStatusUi();
}

void DshPanel::onStarted(qint64 pid)
{
    m_pidLabel->setText("PID " + QString::number(pid));
}

void DshPanel::onStopped(int exitCode)
{
    appendLog(tr("进程已退出(code=%1)。").arg(exitCode));
    updateStatusUi();
}

void DshPanel::onWebReady(const QString &url)
{
    appendLog(tr("✓ %1").arg(url));
    updateStatusUi();
    if (std::exchange(m_openWhenReady, false)) onOpenWebClicked();
}

void DshPanel::onLogLine(const QString &line)
{
    appendLog(line);
}

void DshPanel::onError(const QString &message)
{
    appendLog(tr("✗ %1").arg(message));
    updateStatusUi();
}

void DshPanel::onInstallLog(const QString &line)
{
    appendLog(line);
}

void DshPanel::onInstallFinished(bool ok, const QString &message)
{
    appendLog(ok ? tr("✓ %1").arg(message) : tr("✗ %1").arg(message));
    refreshEnvironment(); // 重新检测（dsh 安装状态/版本可能变了）
    // 安装/更新成功后再校准一次 latest，让“可更新”状态立刻收敛。
    if (ok)
        m_manager->checkLatestVersion();
}

void DshPanel::onLatestVersionChecked(bool ok, const QString &latestVersion)
{
    m_latestVersion = ok ? latestVersion : QString();
    if (ok) {
        if (DshManager::newerVersion(latestVersion, m_env.dshVersion))
            appendLog(tr("发现新版本：%1（当前 %2），可点「更新 dsh」。")
                          .arg(latestVersion, m_env.dshVersion));
        else
            appendLog(tr("最新版本：%1。").arg(latestVersion));
    } else {
        appendLog(tr("查询最新版本失败（网络或 npm registry 不可达）。"));
    }
    refreshVersionUi();
}

void DshPanel::appendLog(const QString &text)
{
    m_logView->appendPlainText(text);
}

} // namespace cubeshell
