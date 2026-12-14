// HermesPanel.cpp — see HermesPanel.h for the port map.
// 对应Python: core/hermes/hermes_panel.py + cron_widget.py + gateway_widget.py
//             + skills_widget.py 的 UI 部分

#include "widgets/FlowLayout.h"
#include "widgets/LiveUiText.h"
#include "hermes/HermesPanel.h"

#include <QCoreApplication>

#include "hermes/HermesBackend.h"
#include "ssh/CommandExecutor.h"
#include "util/DesignTokens.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextEdit>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVariant>

namespace cubeshell {

HermesPanel::HermesPanel(QWidget *parent)
    : QWidget(parent)
{
    m_backend = new HermesBackend(this);
    m_tasks = new HermesTaskModel(m_backend, this);
    m_gateway = new HermesGateway(m_backend, this);

    buildUi();

    // Worker 线程发出的信号,必须显式 Qt::QueuedConnection 回到 UI 线程
    connect(m_tasks, &HermesTaskModel::jobsLoaded,
            this, &HermesPanel::onJobsLoaded, Qt::QueuedConnection);
    connect(m_tasks, &HermesTaskModel::outputLoaded,
            this, &HermesPanel::onOutputLoaded, Qt::QueuedConnection);
    connect(m_tasks, &HermesTaskModel::commandDone,
            this, [this](const QString &desc, const QString &out) { onCommandDone(desc, out); }, Qt::QueuedConnection);
    connect(m_tasks, &HermesTaskModel::errorOccurred,
            this, [this](const QString &message) { onErrorOccurred(message); }, Qt::QueuedConnection);

    connect(m_gateway, &HermesGateway::configLoaded,
            this, &HermesPanel::onConfigLoaded, Qt::QueuedConnection);
    connect(m_gateway, &HermesGateway::statusChecked,
            this, &HermesPanel::onStatusChecked, Qt::QueuedConnection);
    connect(m_gateway, &HermesGateway::skillsLoaded,
            this, &HermesPanel::onSkillsLoaded, Qt::QueuedConnection);
    connect(m_gateway, &HermesGateway::commandDone,
            this, &HermesPanel::onCommandDone, Qt::QueuedConnection);
    connect(m_gateway, &HermesGateway::errorOccurred,
            this, &HermesPanel::onErrorOccurred, Qt::QueuedConnection);
}

// ---------------------------------------------------------------------------
// UI construction
// ---------------------------------------------------------------------------

void HermesPanel::buildUi()
{
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(theme::spacing::md, theme::spacing::md,
                                   theme::spacing::md, theme::spacing::md);
    rootLayout->setSpacing(theme::spacing::sm);

    // --- 连接模式选择 --- 对应Python: hermes_panel 顶部的连接下拉框
    //(与 ClaudeCodePanel 的连接模式同款;index 0 恒为"本地")
    auto *topLayout = new QHBoxLayout();
    topLayout->addWidget(i18n::text(new QLabel(this), [] { return tr("连接模式："); }));
    m_modeCombo = new QComboBox(this);
    m_modeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_modeCombo->setMinimumWidth(200);
    m_modeCombo->addItem(QString(), QStringLiteral("local"));
    i18n::bind(m_modeCombo, [this] {
        m_modeCombo->setItemText(0, tr("本地"));
        for (int i = 1; i < m_modeCombo->count(); ++i)
            m_modeCombo->setItemText(i, tr("远程: %1").arg(m_modeCombo->itemData(i, Qt::UserRole + 1).toString()));
    });
    topLayout->addWidget(m_modeCombo);
    topLayout->addStretch();
    rootLayout->addLayout(topLayout);

    auto *splitter = new QSplitter(Qt::Vertical, this);
    m_splitter = splitter;
    rootLayout->addWidget(splitter, 1);

    auto *tabs = new QTabWidget(splitter);
    m_tabWidget = tabs;

    // --- Agent 管理 Tab --- 对应Python: agent_widget.AgentWidget
    m_agentWidget = new HermesAgentWidget(tabs);
    m_agentWidget->setBackend(m_backend);
    i18n::addTab(tabs, m_agentWidget, [] { return QCoreApplication::translate("HermesPanel", "Agent 管理"); });

    // --- 部署状态 Tab --- 对应Python: status_widget.StatusWidget
    m_statusWidget = new HermesStatusWidget(tabs);
    m_statusWidget->setBackend(m_backend);
    connect(m_statusWidget, &HermesStatusWidget::logMessage,
            this, &HermesPanel::appendLog);
    i18n::addTab(tabs, m_statusWidget, [] { return QCoreApplication::translate("HermesPanel", "部署状态"); });

    // --- 配置管理 Tab --- 对应Python: config_widget.ConfigWidget
    m_configWidget = new HermesConfigWidget(tabs);
    m_configWidget->setBackend(m_backend);
    i18n::addTab(tabs, m_configWidget, [] { return QCoreApplication::translate("HermesPanel", "配置管理"); });

    // --- Memory 浏览 Tab --- 对应Python: memory_widget.MemoryWidget
    m_memoryWidget = new HermesMemoryWidget(tabs);
    m_memoryWidget->setBackend(m_backend);
    i18n::addTab(tabs, m_memoryWidget, [] { return QCoreApplication::translate("HermesPanel", "Memory 浏览"); });

    // --- 定时任务 Tab（外包 QScrollArea 避免小窗纵向拥挤） ---
    auto *cronScroll = new QScrollArea(tabs);
    cronScroll->setWidgetResizable(true);
    cronScroll->setFrameShape(QFrame::NoFrame);
    auto *cronTab = new QWidget(cronScroll);
    m_cronTab = cronScroll;
    auto *cronLayout = new QVBoxLayout(cronTab);
    cronLayout->setContentsMargins(theme::spacing::md, theme::spacing::md,
                                   theme::spacing::md, theme::spacing::md);
    cronLayout->setSpacing(theme::spacing::sm);

    m_jobTable = new QTableWidget(0, 6, cronTab);
    m_jobTable->setMinimumHeight(140);
    i18n::bind(m_jobTable, [this] {
        m_jobTable->setHorizontalHeaderLabels({QCoreApplication::translate("HermesPanel", "名称"), QCoreApplication::translate("HermesPanel", "计划"),
         QCoreApplication::translate("HermesPanel", "状态"), QCoreApplication::translate("HermesPanel", "上次运行"),
         QCoreApplication::translate("HermesPanel", "投递"), QStringLiteral("Profile")});
    });
    m_jobTable->horizontalHeader()->setStretchLastSection(true);
    m_jobTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_jobTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_jobTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    connect(m_jobTable, &QTableWidget::itemSelectionChanged,
            this, &HermesPanel::onJobRowChanged);
    cronLayout->addWidget(m_jobTable, 2);

    m_jobDetail = new QTextEdit(cronTab);
    m_jobDetail->setReadOnly(true);
    m_jobDetail->setMinimumHeight(90);
    i18n::bind(m_jobDetail, [this] {
        m_jobDetail->setPlaceholderText(QCoreApplication::translate("HermesPanel", "选择任务查看详情"));
    });
    cronLayout->addWidget(m_jobDetail, 1);

    // 新建任务表单 对应Python: CronWidget 的创建区域
    auto *formRow1 = new QHBoxLayout();
    m_scheduleEdit = new QLineEdit(cronTab);
    i18n::bind(m_scheduleEdit, [this] {
        m_scheduleEdit->setPlaceholderText(QCoreApplication::translate("HermesPanel", "Cron 表达式,如 0 9 * * * 或 @hourly"));
    });
    m_nameEdit = new QLineEdit(cronTab);
    i18n::bind(m_nameEdit, [this] {
        m_nameEdit->setPlaceholderText(QCoreApplication::translate("HermesPanel", "任务名称(可选)"));
    });
    formRow1->addWidget(i18n::text(new QLabel(cronTab), [] { return QCoreApplication::translate("HermesPanel", "计划:"); }));
    formRow1->addWidget(m_scheduleEdit, 2);
    formRow1->addWidget(i18n::text(new QLabel(cronTab), [] { return QCoreApplication::translate("HermesPanel", "名称:"); }));
    formRow1->addWidget(m_nameEdit, 1);
    cronLayout->addLayout(formRow1);

    auto *formRow2 = new QHBoxLayout();
    m_skillsEdit = new QLineEdit(cronTab);
    i18n::bind(m_skillsEdit, [this] {
        m_skillsEdit->setPlaceholderText(QCoreApplication::translate("HermesPanel", "技能列表,逗号分隔(可选)"));
    });
    m_deliverCombo = new QComboBox(cronTab);
    m_deliverCombo->addItems({QStringLiteral("none"), QStringLiteral("telegram"),
                              QStringLiteral("discord"), QStringLiteral("slack"),
                              QStringLiteral("feishu"), QStringLiteral("wecom"),
                              QStringLiteral("dingtalk")});
    formRow2->addWidget(i18n::text(new QLabel(cronTab), [] { return QCoreApplication::translate("HermesPanel", "技能:"); }));
    formRow2->addWidget(m_skillsEdit, 2);
    formRow2->addWidget(i18n::text(new QLabel(cronTab), [] { return QCoreApplication::translate("HermesPanel", "投递:"); }));
    formRow2->addWidget(m_deliverCombo, 1);
    cronLayout->addLayout(formRow2);

    m_promptEdit = new QPlainTextEdit(cronTab);
    i18n::bind(m_promptEdit, [this] {
        m_promptEdit->setPlaceholderText(QCoreApplication::translate("HermesPanel", "任务提示词"));
    });
    m_promptEdit->setMinimumHeight(56);
    m_promptEdit->setMaximumHeight(84);
    cronLayout->addWidget(m_promptEdit);

    auto *cronBtnRow = new QHBoxLayout();
    auto *refreshJobsBtn = i18n::text(new QPushButton(cronTab), [] { return QCoreApplication::translate("HermesPanel", "刷新"); });
    auto *createJobBtn = i18n::text(new QPushButton(cronTab), [] { return QCoreApplication::translate("HermesPanel", "创建任务"); });
    auto *deleteJobBtn = i18n::text(new QPushButton(cronTab), [] { return QCoreApplication::translate("HermesPanel", "删除"); });
    auto *pauseResumeBtn = i18n::text(new QPushButton(cronTab), [] { return QCoreApplication::translate("HermesPanel", "暂停/恢复"); });
    auto *runNowBtn = i18n::text(new QPushButton(cronTab), [] { return QCoreApplication::translate("HermesPanel", "立即运行"); });
    theme::setVariant(createJobBtn, theme::Variant::Primary);
    theme::setVariant(deleteJobBtn, theme::Variant::Danger);
    connect(refreshJobsBtn, &QPushButton::clicked,
            m_tasks, &HermesTaskModel::loadJobs);
    connect(createJobBtn, &QPushButton::clicked,
            this, &HermesPanel::onCreateJobClicked);
    connect(deleteJobBtn, &QPushButton::clicked,
            this, &HermesPanel::onDeleteJobClicked);
    connect(pauseResumeBtn, &QPushButton::clicked,
            this, &HermesPanel::onPauseResumeClicked);
    connect(runNowBtn, &QPushButton::clicked,
            this, &HermesPanel::onRunNowClicked);
    cronBtnRow->addWidget(refreshJobsBtn);
    cronBtnRow->addWidget(createJobBtn);
    cronBtnRow->addWidget(deleteJobBtn);
    cronBtnRow->addWidget(pauseResumeBtn);
    cronBtnRow->addWidget(runNowBtn);
    cronBtnRow->addStretch(1);
    cronLayout->addLayout(cronBtnRow);
    cronScroll->setWidget(cronTab);

    i18n::addTab(tabs, cronScroll, [] { return QCoreApplication::translate("HermesPanel", "定时任务"); });

    // --- 网关 Tab ---
    auto *gatewayTab = new QWidget(tabs);
    m_gatewayTab = gatewayTab;
    auto *gatewayLayout = new QVBoxLayout(gatewayTab);
    gatewayLayout->setContentsMargins(theme::spacing::md, theme::spacing::md,
                                      theme::spacing::md, theme::spacing::md);
    gatewayLayout->setSpacing(10);

    auto *gwStatusRow = new QHBoxLayout();
    m_gatewayStatusLabel = i18n::text(new QLabel(gatewayTab), [] { return tr("网关状态：未知"); });
    m_gatewayStatusLabel->setStyleSheet(QStringLiteral("font-weight: bold;"));
    gwStatusRow->addWidget(m_gatewayStatusLabel);
    gwStatusRow->addStretch();

    m_gatewayStartBtn = i18n::text(new QPushButton(gatewayTab), [] { return tr("启动网关"); });
    theme::setVariant(m_gatewayStartBtn, theme::Variant::Primary);
    connect(m_gatewayStartBtn, &QPushButton::clicked,
            this, &HermesPanel::onStartGatewayClicked);
    gwStatusRow->addWidget(m_gatewayStartBtn);

    m_gatewayStopBtn = i18n::text(new QPushButton(gatewayTab), [] { return tr("停止网关"); });
    theme::setVariant(m_gatewayStopBtn, theme::Variant::Danger);
    connect(m_gatewayStopBtn, &QPushButton::clicked,
            this, &HermesPanel::onStopGatewayClicked);
    gwStatusRow->addWidget(m_gatewayStopBtn);

    auto *gwRefreshBtn = i18n::text(new QPushButton(gatewayTab), [] { return tr("刷新状态"); });
    connect(gwRefreshBtn, &QPushButton::clicked,
            m_gateway, &HermesGateway::checkStatus);
    gwStatusRow->addWidget(gwRefreshBtn);
    gatewayLayout->addLayout(gwStatusRow);

    // 主体: 响应式 FlowLayout 平台卡片网格，展开某张卡的配置表单不影响同行高度
    auto *gwScroll = new QScrollArea(gatewayTab);
    gwScroll->setWidgetResizable(true);
    gwScroll->setFrameShape(QFrame::NoFrame);
    auto *gwScrollContent = new QWidget(gwScroll);
    auto *gwFlow = new FlowLayout(gwScrollContent, 10, 260, 380);
    buildPlatformCards(gwFlow, gwScrollContent);
    gwScroll->setWidget(gwScrollContent);
    gatewayLayout->addWidget(gwScroll, 1);

    // --- 技能 Tab --- 对应Python: skills_widget.SkillsWidget
    auto *skillsTab = new QWidget(tabs);
    m_skillsTab = skillsTab;
    auto *skillsLayout = new QHBoxLayout(skillsTab);
    skillsLayout->setContentsMargins(theme::spacing::md, theme::spacing::md,
                                     theme::spacing::md, theme::spacing::md);

    auto *skillLeft = new QVBoxLayout();
    m_skillList = new QListWidget(skillsTab);
    connect(m_skillList, &QListWidget::currentRowChanged,
            this, &HermesPanel::onSkillRowChanged);
    skillLeft->addWidget(m_skillList, 1);

    auto *skillOpRow = new QHBoxLayout();
    m_skillNameEdit = new QLineEdit(skillsTab);
    i18n::bind(m_skillNameEdit, [this] {
        m_skillNameEdit->setPlaceholderText(QCoreApplication::translate("HermesPanel", "技能名称"));
    });
    auto *installSkillBtn = i18n::text(new QPushButton(skillsTab), [] { return QCoreApplication::translate("HermesPanel", "安装"); });
    auto *removeSkillBtn = i18n::text(new QPushButton(skillsTab), [] { return QCoreApplication::translate("HermesPanel", "删除"); });
    auto *refreshSkillsBtn = i18n::text(new QPushButton(skillsTab), [] { return QCoreApplication::translate("HermesPanel", "刷新"); });
    theme::setVariant(installSkillBtn, theme::Variant::Primary);
    theme::setVariant(removeSkillBtn, theme::Variant::Danger);
    connect(installSkillBtn, &QPushButton::clicked,
            this, &HermesPanel::onInstallSkillClicked);
    connect(removeSkillBtn, &QPushButton::clicked,
            this, &HermesPanel::onRemoveSkillClicked);
    connect(refreshSkillsBtn, &QPushButton::clicked,
            m_gateway, &HermesGateway::loadSkills);
    skillOpRow->addWidget(m_skillNameEdit, 1);
    skillOpRow->addWidget(installSkillBtn);
    skillOpRow->addWidget(removeSkillBtn);
    skillOpRow->addWidget(refreshSkillsBtn);
    skillLeft->addLayout(skillOpRow);
    skillsLayout->addLayout(skillLeft, 1);

    m_skillContent = new QTextEdit(skillsTab);
    m_skillContent->setReadOnly(true);
    i18n::bind(m_skillContent, [this] {
        m_skillContent->setPlaceholderText(QCoreApplication::translate("HermesPanel", "选择技能查看 SKILL.md"));
    });
    skillsLayout->addWidget(m_skillContent, 2);

    i18n::addTab(tabs, skillsTab, [] { return QCoreApplication::translate("HermesPanel", "Skills 管理"); });
    i18n::addTab(tabs, gatewayTab, [] { return QCoreApplication::translate("HermesPanel", "消息网关"); });

    // --- 下半部: 统一可折叠共享日志抽屉（收口状态/定时任务/技能/网关全部日志） ---
    m_logDrawer = new QWidget(splitter);
    m_logDrawer->setObjectName(QStringLiteral("hermesLogDrawer"));
    auto *drawerLayout = new QVBoxLayout(m_logDrawer);
    drawerLayout->setContentsMargins(0, 2, 0, 0);
    drawerLayout->setSpacing(4);

    auto *drawerHeader = new QHBoxLayout();
    drawerHeader->setContentsMargins(0, 0, 0, 0);
    m_logToggleBtn = new QToolButton(m_logDrawer);
    m_logToggleBtn->setObjectName(QStringLiteral("hermesLogToggle"));
    m_logToggleBtn->setCheckable(true);
    m_logToggleBtn->setAutoRaise(true);
    m_logToggleBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    connect(m_logToggleBtn, &QToolButton::toggled,
            this, &HermesPanel::setLogDrawerExpanded);
    drawerHeader->addWidget(m_logToggleBtn);
    drawerHeader->addStretch(1);

    auto *clearLogBtn = i18n::text(new QPushButton(m_logDrawer), [] { return tr("清空日志"); });
    theme::setVariant(clearLogBtn, theme::Variant::Ghost);
    drawerHeader->addWidget(clearLogBtn);
    drawerLayout->addLayout(drawerHeader);

    m_logView = new QTextEdit(m_logDrawer);
    m_logView->setReadOnly(true);
    i18n::bind(m_logView, [this] {
        m_logView->setPlaceholderText(QCoreApplication::translate("HermesPanel", "执行状态与操作日志"));
    });
    connect(clearLogBtn, &QPushButton::clicked, m_logView, &QTextEdit::clear);
    drawerLayout->addWidget(m_logView, 1);

    i18n::bind(m_logToggleBtn, [this] {
        m_logToggleBtn->setText(
            (m_logExpanded ? QStringLiteral("▾ ") : QStringLiteral("▸ "))
            + tr("操作日志"));
    });

    splitter->addWidget(tabs);
    splitter->addWidget(m_logDrawer);
    splitter->setStretchFactor(0, 4);
    splitter->setStretchFactor(1, 1);
    splitter->setChildrenCollapsible(false);
    setLogDrawerExpanded(false);

    // Tab 切换懒加载 + 连接模式切换 + Agent 页"在终端中打开"转发。
    connect(m_tabWidget, &QTabWidget::currentChanged,
            this, &HermesPanel::onTabChanged);
    connect(m_modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &HermesPanel::onModeChanged);
    connect(m_agentWidget, &HermesAgentWidget::openTerminalRequested,
            this, &HermesPanel::openTerminalRequested);

    setupCursors();
}

void HermesPanel::setupCursors()
{
    for (QTabWidget *tw : findChildren<QTabWidget *>())
        tw->tabBar()->setCursor(Qt::PointingHandCursor);
    for (QPushButton *btn : findChildren<QPushButton *>())
        btn->setCursor(Qt::PointingHandCursor);
    for (QToolButton *btn : findChildren<QToolButton *>())
        btn->setCursor(Qt::PointingHandCursor);
    for (QComboBox *cb : findChildren<QComboBox *>())
        cb->setCursor(Qt::PointingHandCursor);
}

void HermesPanel::setLogDrawerExpanded(bool expanded)
{
    m_logExpanded = expanded;
    if (m_logToggleBtn && m_logToggleBtn->isChecked() != expanded) {
        const QSignalBlocker blocker(m_logToggleBtn);
        m_logToggleBtn->setChecked(expanded);
    }
    if (m_logToggleBtn) {
        m_logToggleBtn->setText(
            (m_logExpanded ? QStringLiteral("▾ ") : QStringLiteral("▸ "))
            + tr("操作日志"));
    }
    if (m_logView)
        m_logView->setVisible(expanded);
    if (m_logDrawer) {
        if (expanded) {
            m_logDrawer->setMinimumHeight(110);
            m_logDrawer->setMaximumHeight(QWIDGETSIZE_MAX);
            if (m_splitter)
                m_splitter->setSizes({480, 150});
        } else {
            const int headerH = qMax(28, m_logToggleBtn->sizeHint().height() + 6);
            m_logDrawer->setMinimumHeight(headerH);
            m_logDrawer->setMaximumHeight(headerH);
        }
    }
}

void HermesPanel::appendLog(const QString &text)
{
    if (!m_logView || text.isEmpty())
        return;
    m_logView->append(text);
    if (!m_logExpanded)
        setLogDrawerExpanded(true);
}

// ---------------------------------------------------------------------------
// gateway platform cards
// ---------------------------------------------------------------------------

void HermesPanel::buildPlatformCards(FlowLayout *flow, QWidget *parent)
{
    const QList<GatewayPlatform> all = HermesGateway::platforms();
    for (const GatewayPlatform &platform : all)
        flow->addWidget(createPlatformCard(platform, parent));
}

// 对应Python: core/hermes/gateway_widget.py:330-405 _create_platform_card
QFrame *HermesPanel::createPlatformCard(const GatewayPlatform &platform,
                                       QWidget *parent)
{
    const QString platformId = platform.id;

    auto *card = new QFrame(parent);
    card->setFrameShape(QFrame::StyledPanel);

    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setSpacing(6);

    // 平台名称(中文名来自 HermesGateway::platforms(),如 飞书/企业微信/钉钉)
    auto *nameLabel = new QLabel(platform.name, card);
    QFont nameFont = nameLabel->font();
    nameFont.setBold(true);
    nameLabel->setFont(nameFont);
    nameLabel->setStyleSheet(QStringLiteral("border: none;"));
    cardLayout->addWidget(nameLabel);

    // 启用/禁用。Python 用 stateChanged,该信号自 Qt 6.7 起已废弃,这里用语义
    // 等价的 toggled(bool)(非三态复选框下两者一致),避免引入废弃告警。
    auto *enableCb = new QCheckBox(tr("启用"), card);
    connect(enableCb, &QCheckBox::toggled, this,
            [this, platformId](bool checked) {
                onPlatformToggled(platformId, checked);
            });
    cardLayout->addWidget(enableCb);

    // Token 状态
    auto *tokenLabel = new QLabel(tr("Token: 未配置"), card);
    // 颜色走 theme::setTone（随主题切换），样式表里只留与颜色无关的声明
    tokenLabel->setStyleSheet(QStringLiteral("border: none;"));
    theme::setTone(tokenLabel, theme::Tone::Muted);
    cardLayout->addWidget(tokenLabel);

    // 按钮行
    auto *btnRow = new QHBoxLayout();
    auto *configBtn = new QPushButton(tr("配置"), card);
    connect(configBtn, &QPushButton::clicked, this,
            [this, platformId]() { onToggleConfigForm(platformId); });
    btnRow->addWidget(configBtn);

    auto *testBtn = new QPushButton(tr("测试"), card);
    connect(testBtn, &QPushButton::clicked, this,
            [this, platformId]() { onTestPlatformClicked(platformId); });
    btnRow->addWidget(testBtn);
    cardLayout->addLayout(btnRow);

    // 配置表单(默认隐藏)
    auto *formWidget = new QWidget(card);
    auto *formLayout = new QFormLayout(formWidget);
    formLayout->setContentsMargins(0, 6, 0, 0);

    GatewayCard info;
    for (const QString &field : platform.fields) {
        auto *lineEdit = new QLineEdit(formWidget);
        // Token/Secret 类字段使用密码模式 对应Python: _SECRET_KEYWORDS
        if (HermesGateway::isSecretField(field))
            lineEdit->setEchoMode(QLineEdit::Password);
        lineEdit->setPlaceholderText(field);
        formLayout->addRow(new QLabel(field + QLatin1Char(':'), formWidget),
                           lineEdit);
        info.fieldInputs.insert(field, lineEdit);
    }

    auto *saveBtn = new QPushButton(tr("保存配置"), formWidget);
    connect(saveBtn, &QPushButton::clicked, this,
            [this, platformId]() { onSavePlatformConfigClicked(platformId); });
    formLayout->addRow(QString(), saveBtn);

    formWidget->setVisible(false);
    cardLayout->addWidget(formWidget);

    // 记录卡片组件引用 对应Python: _platform_cards / _expanded
    info.card = card;
    info.enableCb = enableCb;
    info.tokenLabel = tokenLabel;
    info.formWidget = formWidget;
    m_gatewayCards.insert(platformId, info);
    m_gatewayExpanded.insert(platformId, false);

    return card;
}

// ---------------------------------------------------------------------------
// refresh / mode / lazy loading
// ---------------------------------------------------------------------------

// 对应Python: 各 widget 的 refresh(只刷新当前可见 Tab,懒加载)
void HermesPanel::refresh()
{
    onTabChanged(m_tabWidget->currentIndex());
}

// 主窗口注入已建立的 SSH 会话(index 0 恒为"本地",其余重建)。
void HermesPanel::setAvailableConnections(const QStringList &hosts,
                                          const QList<CommandExecutor *> &executors)
{
    while (m_modeCombo->count() > 1)
        m_modeCombo->removeItem(1);
    for (int i = 0; i < hosts.size() && i < executors.size(); ++i) {
        m_modeCombo->addItem(tr("远程: %1").arg(hosts.at(i)),
                             QVariant::fromValue(executors.at(i)));
        m_modeCombo->setItemData(i + 1, hosts.at(i), Qt::UserRole + 1);
    }
}

// index 0 = 本地(executor 置空);index > 0 = 远程(itemData 里的 executor)
void HermesPanel::onModeChanged(int index)
{
    if (index <= 0) {
        m_backend->setRemoteExecutor(nullptr);
    } else {
        auto *executor = m_modeCombo->itemData(index).value<CommandExecutor *>();
        m_backend->setRemoteExecutor(executor);
    }
    // 切换后端后重新加载当前可见 Tab
    onTabChanged(m_tabWidget->currentIndex());
}

// Tab 激活时才加载对应数据。对应Python: 各 widget.refresh(Tab 切换触发)
void HermesPanel::onTabChanged(int index)
{
    QWidget *w = m_tabWidget->widget(index);
    if (w == m_agentWidget) {
        m_agentWidget->refresh();
    } else if (w == m_statusWidget) {
        m_statusWidget->refresh();
    } else if (w == m_configWidget) {
        m_configWidget->refresh();
    } else if (w == m_memoryWidget) {
        m_memoryWidget->refresh();
    } else if (w == m_cronTab) {
        m_tasks->loadJobs();
    } else if (w == m_gatewayTab) {
        // 对应Python: gateway_widget.refresh 只触发 load_config,
        // 状态检查由 _on_config_loaded 串起来(避免重复的 CLI 调用)
        m_gateway->loadConfig();
    } else if (w == m_skillsTab) {
        m_gateway->loadSkills();
    }
}

// ---------------------------------------------------------------------------
// cron slots
// ---------------------------------------------------------------------------

const HermesCronJob *HermesPanel::selectedJob() const
{
    const int row = m_jobTable->currentRow();
    if (row < 0 || row >= m_jobs.size())
        return nullptr;
    return &m_jobs.at(row);
}

void HermesPanel::onCreateJobClicked()
{
    const QString schedule = m_scheduleEdit->text().trimmed();
    const QString prompt = m_promptEdit->toPlainText().trimmed();
    if (schedule.isEmpty() || prompt.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Hermes"),
                             QCoreApplication::translate("HermesPanel", "计划表达式与提示词不能为空"));
        return;
    }
    QString cronError;
    if (!HermesTaskModel::validateCronExpression(schedule, &cronError)) {
        QMessageBox::warning(this, QStringLiteral("Hermes"),
                             QCoreApplication::translate("HermesPanel", "Cron 表达式无效:%1").arg(cronError));
        return;
    }
    m_tasks->createJob(schedule, prompt, m_nameEdit->text().trimmed(),
                       m_skillsEdit->text().trimmed(),
                       m_deliverCombo->currentText());
}

void HermesPanel::onDeleteJobClicked()
{
    const HermesCronJob *job = selectedJob();
    if (!job)
        return;
    if (QMessageBox::question(this, QStringLiteral("Hermes"),
                              QCoreApplication::translate("HermesPanel", "确定删除任务 %1 ?")
                                  .arg(job->name.isEmpty() ? job->id : job->name))
        != QMessageBox::Yes)
        return;
    m_tasks->removeJob(job->id, job->profileSource);
}

void HermesPanel::onPauseResumeClicked()
{
    const HermesCronJob *job = selectedJob();
    if (!job)
        return;
    // 对应Python: CronWidget 依 enabled/state 决定 pause 还是 resume
    const bool paused = !job->enabled
        || job->state.compare(QLatin1String("paused"), Qt::CaseInsensitive) == 0;
    if (paused)
        m_tasks->resumeJob(job->id, job->profileSource);
    else
        m_tasks->pauseJob(job->id, job->profileSource);
}

void HermesPanel::onRunNowClicked()
{
    const HermesCronJob *job = selectedJob();
    if (!job)
        return;
    m_logView->append(QCoreApplication::translate("HermesPanel", "[%1] 触发运行:%2 ...")
                          .arg(QDateTime::currentDateTime()
                                   .toString(QStringLiteral("HH:mm:ss")),
                               job->name.isEmpty() ? job->id : job->name));
    m_tasks->runJobNow(job->id, job->profileSource);
}

void HermesPanel::onJobRowChanged()
{
    const HermesCronJob *job = selectedJob();
    if (!job) {
        m_jobDetail->clear();
        return;
    }
    // 详情 = 原始 JSON 美化输出
    const QJsonDocument doc(job->raw);
    m_jobDetail->setPlainText(
        QString::fromUtf8(doc.toJson(QJsonDocument::Indented)));
    m_tasks->loadOutput(job->id, job->profileSource);
}

void HermesPanel::onJobsLoaded(const QList<HermesCronJob> &jobs)
{
    m_jobs = jobs;
    m_jobTable->setRowCount(jobs.size());
    for (int i = 0; i < jobs.size(); ++i) {
        const HermesCronJob &job = jobs.at(i);
        const QString state = job.enabled
            ? (job.state.isEmpty() ? QStringLiteral("active") : job.state)
            : QStringLiteral("paused");
        m_jobTable->setItem(i, 0, new QTableWidgetItem(
            job.name.isEmpty() ? job.id : job.name));
        m_jobTable->setItem(i, 1, new QTableWidgetItem(job.schedule));
        m_jobTable->setItem(i, 2, new QTableWidgetItem(state));
        m_jobTable->setItem(i, 3, new QTableWidgetItem(job.lastRun));
        m_jobTable->setItem(i, 4, new QTableWidgetItem(job.deliver));
        m_jobTable->setItem(i, 5, new QTableWidgetItem(job.profileSource));
    }
    m_logView->append(QCoreApplication::translate("HermesPanel", "已加载 %1 个定时任务").arg(jobs.size()));
}

void HermesPanel::onOutputLoaded(const QString &logContent)
{
    if (logContent.isEmpty())
        return;
    m_jobDetail->append(QCoreApplication::translate("HermesPanel", "\n--- 最近输出 ---\n") + logContent);
}

// ---------------------------------------------------------------------------
// gateway slots
// ---------------------------------------------------------------------------

// 对应Python: core/hermes/gateway_widget.py:431-437 _start_gateway
void HermesPanel::onStartGatewayClicked()
{
    appendGatewayLog(tr("正在启动网关..."));
    setGatewayStatusPending(tr("网关状态：启动中..."));
    m_gateway->startGateway();
}

// 对应Python: core/hermes/gateway_widget.py:439-445 _stop_gateway
void HermesPanel::onStopGatewayClicked()
{
    appendGatewayLog(tr("正在停止网关..."));
    setGatewayStatusPending(tr("网关状态：停止中..."));
    m_gateway->stopGateway();
}

// 对应Python: core/hermes/gateway_widget.py:447-452 _set_status_pending
// 启停过程中显示过渡状态,并禁用启停按钮避免重复操作
void HermesPanel::setGatewayStatusPending(const QString &text)
{
    m_gatewayStatusLabel->setText(text);
    // 粗体样式在创建时已设置，这里只换语义色
    theme::setTone(m_gatewayStatusLabel, theme::Tone::Warning);
    m_gatewayStartBtn->setEnabled(false);
    m_gatewayStopBtn->setEnabled(false);
}

// 对应Python: core/hermes/gateway_widget.py:454-459 _toggle_platform
// Python 把 enabled 写进内存里的 _gateway_config,但自身从不读取该值(保存时另
// 取复选框状态,worker 也丢弃 enabled),所以这里只保留等价的日志输出,不引入
// 一份没人消费的状态。
void HermesPanel::onPlatformToggled(const QString &platformId, bool enabled)
{
    appendGatewayLog(tr("平台 %1 %2")
                         .arg(platformId,
                              enabled ? tr("已启用") : tr("已禁用")));
}

// 对应Python: core/hermes/gateway_widget.py:461-468 _toggle_config_form
void HermesPanel::onToggleConfigForm(const QString &platformId)
{
    auto it = m_gatewayCards.find(platformId);
    if (it == m_gatewayCards.end())
        return;
    const bool expanded = !m_gatewayExpanded.value(platformId, false);
    m_gatewayExpanded.insert(platformId, expanded);
    it->formWidget->setVisible(expanded);
}

// 对应Python: core/hermes/gateway_widget.py:470-488 _save_platform_config
void HermesPanel::onSavePlatformConfigClicked(const QString &platformId)
{
    auto it = m_gatewayCards.find(platformId);
    if (it == m_gatewayCards.end())
        return;

    // 只提交非空值(与 Python 一致:空输入不写入 .env)
    QMap<QString, QString> fields;
    for (auto fit = it->fieldInputs.cbegin(); fit != it->fieldInputs.cend();
         ++fit) {
        const QString value = fit.value()->text().trimmed();
        if (!value.isEmpty())
            fields.insert(fit.key(), value);
    }

    appendGatewayLog(tr("正在保存 %1 配置...").arg(platformId));
    m_gateway->savePlatformConfig(platformId, fields);
}

// 对应Python: core/hermes/gateway_widget.py:490-496 _test_platform
//(hermes send --to <platform> "Test from CubeShell")
void HermesPanel::onTestPlatformClicked(const QString &platformId)
{
    appendGatewayLog(tr("正在测试 %1 ...").arg(platformId));
    m_gateway->testPlatform(platformId);
}

// 对应Python: core/hermes/gateway_widget.py:514-520 _on_config_loaded
void HermesPanel::onConfigLoaded(const QList<GatewayPlatformConfig> &configs)
{
    updateCardsFromConfig(configs);
    appendGatewayLog(tr("网关配置已加载"));
    // 加载完配置后自动检查状态
    m_gateway->checkStatus();
}

// 对应Python: core/hermes/gateway_widget.py:547-579 _update_cards_from_config
void HermesPanel::updateCardsFromConfig(
    const QList<GatewayPlatformConfig> &configs)
{
    // configs 只包含 .env 里有值的平台;其余平台按"空配置"处理
    QMap<QString, const GatewayPlatformConfig *> byId;
    for (const GatewayPlatformConfig &cfg : configs)
        byId.insert(cfg.id, &cfg);

    for (auto it = m_gatewayCards.begin(); it != m_gatewayCards.end(); ++it) {
        const GatewayPlatformConfig *cfg = byId.value(it.key(), nullptr);
        const bool connected = cfg && cfg->connected;
        bool hasAnyValue = false;
        if (cfg) {
            for (auto fit = it->fieldInputs.cbegin();
                 fit != it->fieldInputs.cend(); ++fit) {
                if (!cfg->values.value(fit.key()).isEmpty()) {
                    hasAnyValue = true;
                    break;
                }
            }
        }

        // 更新启用状态(有配置且已连接 → 启用);blockSignals 防止误触发日志
        it->enableCb->blockSignals(true);
        it->enableCb->setChecked(connected);
        it->enableCb->blockSignals(false);

        // 更新 Token 状态显示
        if (connected) {
            it->tokenLabel->setText(tr("状态: 已连接"));
            theme::setTone(it->tokenLabel, theme::Tone::Success);
        } else if (hasAnyValue) {
            it->tokenLabel->setText(tr("Token: 已配置"));
            theme::setTone(it->tokenLabel, theme::Tone::Warning);
        } else {
            it->tokenLabel->setText(tr("Token: 未配置"));
            theme::setTone(it->tokenLabel, theme::Tone::Muted);
        }

        // 填充字段值
        for (auto fit = it->fieldInputs.cbegin(); fit != it->fieldInputs.cend();
             ++fit) {
            fit.value()->setText(cfg ? cfg->values.value(fit.key()) : QString());
        }
    }
}

// 对应Python: core/hermes/gateway_widget.py:522-532 _on_status_checked
void HermesPanel::onStatusChecked(bool isRunning)
{
    if (isRunning) {
        m_gatewayStatusLabel->setText(tr("网关状态：运行中"));
        theme::setTone(m_gatewayStatusLabel, theme::Tone::Success);
    } else {
        m_gatewayStatusLabel->setText(tr("网关状态：已停止"));
        theme::setTone(m_gatewayStatusLabel, theme::Tone::Danger);
    }
    // 运行中:仅允许停止;已停止:仅允许启动
    m_gatewayStartBtn->setEnabled(!isRunning);
    m_gatewayStopBtn->setEnabled(isRunning);
}

// 对应Python: core/hermes/gateway_widget.py:581-583 _append_log
void HermesPanel::appendGatewayLog(const QString &text)
{
    appendLog(text);
}

// ---------------------------------------------------------------------------
// skills slots
// ---------------------------------------------------------------------------

void HermesPanel::onSkillsLoaded(const QList<HermesSkillInfo> &skills)
{
    m_skills = skills;
    m_skillList->clear();
    for (const HermesSkillInfo &s : skills) {
        QString label = s.name;
        if (!s.version.isEmpty())
            label += QStringLiteral(" (%1)").arg(s.version);
        m_skillList->addItem(label);
    }
    m_logView->append(QCoreApplication::translate("HermesPanel", "已加载 %1 个技能").arg(skills.size()));
}

void HermesPanel::onSkillRowChanged(int row)
{
    if (row < 0 || row >= m_skills.size()) {
        m_skillContent->clear();
        return;
    }
    const HermesSkillInfo &s = m_skills.at(row);
    m_skillContent->setPlainText(s.content);
    m_skillNameEdit->setText(s.name);
}

void HermesPanel::onInstallSkillClicked()
{
    const QString name = m_skillNameEdit->text().trimmed();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Hermes"),
                             QCoreApplication::translate("HermesPanel", "请输入技能名称"));
        return;
    }
    m_gateway->installSkill(name);
}

void HermesPanel::onRemoveSkillClicked()
{
    const int row = m_skillList->currentRow();
    if (row < 0 || row >= m_skills.size())
        return;
    const HermesSkillInfo &s = m_skills.at(row);
    if (QMessageBox::question(this, QStringLiteral("Hermes"),
                              QCoreApplication::translate("HermesPanel", "确定删除技能 %1 ?").arg(s.name))
        != QMessageBox::Yes)
        return;
    m_gateway->removeSkill(s.dirName.isEmpty() ? s.name : s.dirName);
}

// ---------------------------------------------------------------------------
// shared slots
// ---------------------------------------------------------------------------

void HermesPanel::onCommandDone(const QString &description, const QString &output, bool skillOperation)
{
    Q_UNUSED(skillOperation);
    appendLog(QStringLiteral("[%1] %2\n%3")
                  .arg(QDateTime::currentDateTime()
                           .toString(QStringLiteral("HH:mm:ss")),
                       description, output.trimmed()));
    // 任务操作完成后自动刷新列表
    if (sender() == m_tasks)
        m_tasks->loadJobs();
}

void HermesPanel::onErrorOccurred(const QString &message, bool skillOperation)
{
    appendLog(QCoreApplication::translate("HermesPanel", "[错误] %1").arg(message));
    if (sender() == m_gateway && !skillOperation)
        m_gateway->checkStatus();
}

} // namespace cubeshell
