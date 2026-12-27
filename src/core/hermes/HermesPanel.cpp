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
#include "util/UiIcons.h"

#include <QResizeEvent>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTextCursor>
#include <QTimeEdit>
#include <QTimer>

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

namespace {
class ConnectionCombo final : public QComboBox {
public:
    explicit ConnectionCombo(HermesPanel *panel) : QComboBox(panel), m_panel(panel) {}
    void showPopup() override
    {
        emit m_panel->connectionsRequested();
        QComboBox::showPopup();
    }
private:
    HermesPanel *m_panel;
};

QLineEdit *searchField(QWidget *parent, const QString &name)
{
    auto *edit = new QLineEdit(parent);
    edit->setObjectName(name);
    edit->setClearButtonEnabled(true);
    edit->addAction(uiicon::icon(uiicon::Icon::Search), QLineEdit::LeadingPosition);
    i18n::bind(edit, [edit] { edit->setPlaceholderText(HermesMemoryWidget::tr("搜索")); });
    return edit;
}

bool paused(const HermesCronJob &job)
{
    return !job.enabled || job.state.compare("paused", Qt::CaseInsensitive) == 0;
}

// The combo shows localized frequencies. Only the corresponding cron fields go to Hermes.
const QStringList kFrequencies{"* * *", "* * 1-5", "hourly", "* * 1", "1 * *"};

QStringList frequencyLabels()
{
    return {HermesPanel::tr("每天"), HermesPanel::tr("周一至周五"), HermesPanel::tr("每小时"),
            HermesPanel::tr("每周一"), HermesPanel::tr("每月 1 日")};
}

QString scheduleLabel(const QString &schedule)
{
    const auto fields = HermesTaskModel::normalizedSchedule(schedule).split(' ');
    if (fields.size() != 5)
        return schedule;
    if (fields.join(' ') == "0 * * * *")
        return HermesPanel::tr("每小时");
    const int index = kFrequencies.indexOf(fields.mid(2).join(' '));
    bool hour = false, minute = false;
    const QTime time(fields[1].toInt(&hour), fields[0].toInt(&minute));
    if (index < 0 || !hour || !minute || !time.isValid())
        return schedule;
    return frequencyLabels().at(index) + ' ' + time.toString("HH:mm");
}
} // namespace

HermesPanel::HermesPanel(QWidget *parent)
    : QWidget(parent)
{
    m_backend = new HermesBackend(this);
    m_tasks = new HermesTaskModel(m_backend, this);
    m_gateway = new HermesGateway(m_backend, this);

    buildUi();
    connect(m_backend, &HermesBackend::busyChanged, this, [this](bool busy) {
        m_modeCombo->setEnabled(!busy);
        m_profileCombo->setEnabled(!busy);
        if (!busy && m_deferredPage)
            refresh();
    });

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
    connect(m_gateway, &HermesGateway::statusUnavailable, this, [this](const QString &message) {
        m_gatewayChanging = false;
        setGatewayBusy(false);
        setGatewayStatusPending(tr("网关状态：未知"));
        m_gatewayStartBtn->show();
        m_gatewayStopBtn->show();
        m_gatewayStartBtn->setEnabled(true);
        m_gatewayStopBtn->setEnabled(true);
        onErrorOccurred(message);
    }, Qt::QueuedConnection);
    connect(m_gateway, &HermesGateway::platformToggleFinished, this,
            [this](const QString &id, bool enabled, bool ok) {
        setGatewayBusy(false);
        if (!ok) {
            auto *check = m_gatewayCards.value(id).enableCb;
            const QSignalBlocker block(check);
            check->setChecked(!enabled);
            return;
        }
        recordLog(tr("平台 %1 %2").arg(id, enabled ? tr("已启用") : tr("已禁用"))
            + " · " + tr("重启网关后生效"));
    }, Qt::QueuedConnection);
    connect(m_gateway, &HermesGateway::platformSaveFinished, this, [this](const QString &id, bool ok) {
        setGatewayBusy(false);
        if (!ok)
            return;
        const auto &card = m_gatewayCards.value(id);
        for (auto *field : card.fieldInputs)
            field->setModified(false);
        loadGateway();
    }, Qt::QueuedConnection);
    connect(m_gateway, &HermesGateway::skillsLoaded,
            this, &HermesPanel::onSkillsLoaded, Qt::QueuedConnection);
    connect(m_gateway, &HermesGateway::commandDone,
            this, &HermesPanel::onCommandDone, Qt::QueuedConnection);
    connect(m_gateway, &HermesGateway::errorOccurred,
            this, &HermesPanel::onErrorOccurred, Qt::QueuedConnection);
}

HermesPanel::~HermesPanel()
{
    // The widgets and models join their workers before the shared backend goes away.
    delete m_splitter;
    delete m_tasks;
    delete m_gateway;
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

    auto *topLayout = new QHBoxLayout;
    auto *logo = new QLabel(this);
    auto updateLogo = [logo] {
        logo->setPixmap(uiicon::brandIcon(uiicon::Brand::Hermes).pixmap(26, 26));
    };
    updateLogo();
    theme::onThemeChanged(logo, updateLogo);
    topLayout->addWidget(logo);
    auto *title = new QLabel("Hermes Agent", this);
    auto titleFont = title->font();
    titleFont.setPixelSize(theme::fontPx::title);
    titleFont.setBold(true);
    title->setFont(titleFont);
    topLayout->addWidget(title);
    topLayout->addStretch();
    m_modeCombo = new ConnectionCombo(this);
    m_modeCombo->setObjectName("hermesConnection");
    m_modeCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_modeCombo->setMinimumContentsLength(7);
    m_modeCombo->setMaximumWidth(240);
    m_modeCombo->addItem(QString(), QStringLiteral("local"));
    i18n::bind(m_modeCombo, [this] {
        m_modeCombo->setAccessibleName(tr("连接模式："));
        m_modeCombo->setItemText(0, tr("本地"));
        for (int i = 1; i < m_modeCombo->count(); ++i)
            m_modeCombo->setItemText(i, tr("远程: %1").arg(m_modeCombo->itemData(i, Qt::UserRole + 1).toString()));
    });
    topLayout->addWidget(m_modeCombo, 1);
    m_profileCombo = new QComboBox(this);
    m_profileCombo->setObjectName("hermesProfileScope");
    m_profileCombo->setAccessibleName("Profile");
    m_profileCombo->setMinimumContentsLength(8);
    m_profileCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_profileCombo->setMaximumWidth(240);
    m_profileCombo->addItem("default");
    m_profileCombo->hide();
    topLayout->addWidget(m_profileCombo, 1);
    connect(m_profileCombo, &QComboBox::currentTextChanged, this, [this](const QString &name) {
        if (name.isEmpty() || name == m_backend->profile())
            return;
        if (!canChangeScope()) {
            const QSignalBlocker block(m_profileCombo);
            m_profileCombo->setCurrentText(m_backend->profile());
            return;
        }
        m_backend->setProfile(name);
        m_agentWidget->selectProfile(name);
        resetScope();
        refresh();
    });
    rootLayout->addLayout(topLayout);

    m_navigation = new QComboBox(this);
    m_navigation->setObjectName("hermesNavigation");
    m_navigation->hide();
    rootLayout->addWidget(m_navigation);
    auto *splitter = new QSplitter(Qt::Vertical, this);
    m_splitter = splitter;
    rootLayout->addWidget(splitter, 1);

    auto *tabs = new QTabWidget(splitter);
    m_tabWidget = tabs;
    tabs->setObjectName("hermesTabs");
    tabs->setDocumentMode(true);
    tabs->setUsesScrollButtons(true);
    tabs->tabBar()->setExpanding(false);

    // --- Agent 管理 Tab --- 对应Python: agent_widget.AgentWidget
    m_agentWidget = new HermesAgentWidget(tabs);
    m_previousPage = m_agentWidget;
    m_agentWidget->setBackend(m_backend);
    connect(m_agentWidget, &HermesAgentWidget::configurationRequested, this,
            [this] { m_tabWidget->setCurrentWidget(m_configWidget); });
    connect(m_agentWidget, &HermesAgentWidget::deploymentRequested, this,
            [this] { m_tabWidget->setCurrentWidget(m_statusWidget); });
    connect(m_agentWidget, &HermesAgentWidget::profilesLoaded,
            this, &HermesPanel::updateProfileChoices);
    i18n::addTab(tabs, m_agentWidget, [] { return QCoreApplication::translate("HermesPanel", "Agent 管理"); });

    // --- 部署状态 Tab --- 对应Python: status_widget.StatusWidget
    m_statusWidget = new HermesStatusWidget(tabs);
    m_statusWidget->setBackend(m_backend);
    connect(m_statusWidget, &HermesStatusWidget::statusLog, this, &HermesPanel::recordLog);
    connect(m_statusWidget, &HermesStatusWidget::logMessage,
            this, &HermesPanel::appendLog);
    i18n::addTab(tabs, m_statusWidget, [] { return QCoreApplication::translate("HermesPanel", "部署状态"); });

    // --- 配置管理 Tab --- 对应Python: config_widget.ConfigWidget
    m_configWidget = new HermesConfigWidget(tabs);
    m_configWidget->setBackend(m_backend);
    connect(m_configWidget, &HermesConfigWidget::saved, this, &HermesPanel::recordLog);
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

    auto *jobHeader = new QHBoxLayout;
    m_jobSearch = searchField(cronTab, "hermesJobSearch");
    connect(m_jobSearch, &QLineEdit::textChanged, this, &HermesPanel::filterJobs);
    jobHeader->addWidget(m_jobSearch, 1);
    m_allJobs = i18n::text(new QCheckBox(cronTab), [] { return tr("所有 Profile"); });
    m_allJobs->setObjectName("hermesAllProfiles");
    connect(m_allJobs, &QCheckBox::toggled, this, &HermesPanel::filterJobs);
    jobHeader->addWidget(m_allJobs);
    m_refreshJobs = new QPushButton(uiicon::icon(uiicon::Icon::Refresh), {}, cronTab);
    m_refreshJobs->setObjectName("hermesRefreshJobs");
    i18n::bind(m_refreshJobs, [this] {
        m_refreshJobs->setToolTip(tr("刷新"));
        m_refreshJobs->setAccessibleName(tr("刷新"));
    });
    connect(m_refreshJobs, &QPushButton::clicked, this, &HermesPanel::loadJobs);
    jobHeader->addWidget(m_refreshJobs);
    m_createJob = new QPushButton(cronTab);
    i18n::text(m_createJob, [this] {
        return m_createJob->isChecked() ? HermesStatusWidget::tr("取消")
            : QCoreApplication::translate("HermesPanel", "创建任务");
    });
    m_createJob->setObjectName("hermesJobToggle");
    m_createJob->setCheckable(true);
    m_createJob->setIcon(uiicon::fixedIcon(uiicon::Icon::Plus, Qt::white));
    theme::setVariant(m_createJob, theme::Variant::Primary);
    jobHeader->addWidget(m_createJob);
    cronLayout->addLayout(jobHeader);
    m_jobTable = new QTableWidget(0, 6, cronTab);
    m_jobTable->setObjectName("hermesJobs");
    m_jobTable->verticalHeader()->hide();
    m_jobTable->setShowGrid(false);
    m_jobTable->horizontalHeader()->setMinimumSectionSize(85);
    m_jobTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_jobTable->setColumnWidth(1, 148);
    m_jobTable->horizontalHeader()->moveSection(5, 1);
    m_jobTable->setColumnWidth(3, 160);
    m_jobTable->setMinimumHeight(140);
    i18n::bind(m_jobTable, [this] {
        m_jobTable->setHorizontalHeaderLabels({QCoreApplication::translate("HermesPanel", "名称"), QCoreApplication::translate("HermesPanel", "计划"),
         QCoreApplication::translate("HermesPanel", "状态"), QCoreApplication::translate("HermesPanel", "上次运行"),
         QCoreApplication::translate("HermesPanel", "投递"), QStringLiteral("Profile")});
    });

    m_jobTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_jobTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_jobTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    connect(m_jobTable, &QTableWidget::itemSelectionChanged,
            this, &HermesPanel::onJobRowChanged);
    cronLayout->addWidget(m_jobTable, 2);

    auto *jobActions = new FlowLayout(nullptr);
    m_runJob = i18n::text(new QPushButton(cronTab), [] { return QCoreApplication::translate("HermesPanel", "立即运行"); });
    m_pauseJob = new QPushButton(cronTab);
    m_removeJob = i18n::text(new QPushButton(cronTab), [] { return QCoreApplication::translate("HermesPanel", "删除"); });
    m_pauseJob->setObjectName("hermesPauseJob");
    m_removeJob->setObjectName("hermesRemoveJob");
    m_runJob->setObjectName("hermesRunJob");
    m_runJob->setIcon(uiicon::icon(uiicon::Icon::Play, uiicon::Role::Success));
    m_removeJob->setIcon(uiicon::icon(uiicon::Icon::Trash, uiicon::Role::Danger));
    connect(m_runJob, &QPushButton::clicked, this, &HermesPanel::onRunNowClicked);
    connect(m_pauseJob, &QPushButton::clicked, this, &HermesPanel::onPauseResumeClicked);
    connect(m_removeJob, &QPushButton::clicked, this, &HermesPanel::onDeleteJobClicked);
    for (auto *btn : {m_runJob, m_pauseJob, m_removeJob})
        jobActions->addWidget(btn);
    m_jobJson = new QToolButton(cronTab);
    m_jobJson->setObjectName("hermesJobJson");
    m_jobJson->setText("JSON");
    m_jobJson->setCheckable(true);
    jobActions->addWidget(m_jobJson);
    connect(m_jobJson, &QToolButton::toggled, this, &HermesPanel::showJobDetail);
    i18n::bind(m_pauseJob, [this] { updateJobActions(); });
    cronLayout->addLayout(jobActions);
    m_jobDetail = new QTextEdit(cronTab);
    m_jobDetail->setObjectName("hermesJobDetail");
    m_jobDetail->setReadOnly(true);
    m_jobDetail->setMinimumHeight(90);
    i18n::bind(m_jobDetail, [this] {
        m_jobDetail->setPlaceholderText(QCoreApplication::translate("HermesPanel", "选择任务查看详情"));
        for (int i = 0; i < m_jobs.size(); ++i)
            m_jobTable->item(i, 1)->setText(scheduleLabel(m_jobs.at(i).schedule));
        showJobDetail();
    });
    cronLayout->addWidget(m_jobDetail, 1);

    // 新建任务表单 对应Python: CronWidget 的创建区域
    m_jobForm = new QWidget(cronTab);
    m_jobForm->setObjectName("hermesJobForm");
    auto *form = new QVBoxLayout(m_jobForm);
    form->setContentsMargins(0, 0, 0, 0);
    auto *formRow1 = new QHBoxLayout();
    m_schedule = new QComboBox(m_jobForm);
    m_schedule->setObjectName("hermesSchedule");
    m_schedule->setEditable(true);
    m_schedule->setCompleter(nullptr);
    m_schedule->setInsertPolicy(QComboBox::NoInsert);
    m_schedule->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_schedule->addItems(frequencyLabels());
    m_schedule->addItem("Cron…");
    m_schedule->lineEdit()->setPlaceholderText("0 9 * * * / every 2h / 30m");
    m_jobTime = new QTimeEdit(QTime(9, 0), m_jobForm);
    m_jobTime->setDisplayFormat("HH:mm");
    m_jobTime->setObjectName("hermesJobTime");
    m_nameEdit = new QLineEdit(m_jobForm);
    i18n::bind(m_nameEdit, [this] {
        m_nameEdit->setPlaceholderText(QCoreApplication::translate("HermesPanel", "任务名称(可选)"));
    });
    formRow1->addWidget(i18n::text(new QLabel(cronTab), [] { return QCoreApplication::translate("HermesPanel", "计划:"); }));
    formRow1->addWidget(m_schedule, 2);
    formRow1->addWidget(m_jobTime);
    formRow1->addWidget(i18n::text(new QLabel(cronTab), [] { return QCoreApplication::translate("HermesPanel", "名称:"); }));
    formRow1->addWidget(m_nameEdit, 1);
    form->addLayout(formRow1);

    auto *formRow2 = new QHBoxLayout();
    m_skillsEdit = new QLineEdit(m_jobForm);
    i18n::bind(m_skillsEdit, [this] {
        m_skillsEdit->setPlaceholderText(QCoreApplication::translate("HermesPanel", "技能列表,逗号分隔(可选)"));
    });
    m_deliverCombo = new QComboBox(m_jobForm);
    m_deliverCombo->addItems({QStringLiteral("none"), QStringLiteral("telegram"),
                              QStringLiteral("discord"), QStringLiteral("slack"),
                              QStringLiteral("feishu"), QStringLiteral("wecom"),
                              QStringLiteral("dingtalk")});
    formRow2->addWidget(i18n::text(new QLabel(cronTab), [] { return QCoreApplication::translate("HermesPanel", "技能:"); }));
    formRow2->addWidget(m_skillsEdit, 2);
    formRow2->addWidget(i18n::text(new QLabel(cronTab), [] { return QCoreApplication::translate("HermesPanel", "投递:"); }));
    formRow2->addWidget(m_deliverCombo, 1);
    form->addLayout(formRow2);

    m_promptEdit = new QPlainTextEdit(m_jobForm);
    i18n::bind(m_promptEdit, [this] {
        m_promptEdit->setPlaceholderText(QCoreApplication::translate("HermesPanel", "任务提示词"));
    });
    m_promptEdit->setMinimumHeight(56);
    m_promptEdit->setMaximumHeight(84);
    form->addWidget(m_promptEdit);

    auto *submitRow = new QHBoxLayout;
    m_scheduleHint = new QLabel(m_jobForm);
    m_scheduleHint->setObjectName("hermesScheduleHint");
    m_scheduleHint->setTextFormat(Qt::PlainText);
    m_scheduleHint->setWordWrap(true);
    m_scheduleHint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    submitRow->addWidget(m_scheduleHint, 1);
    m_submitJob = i18n::text(new QPushButton(m_jobForm), [] { return QCoreApplication::translate("HermesPanel", "创建任务"); });
    m_submitJob->setObjectName("hermesSubmitJob");
    theme::setVariant(m_submitJob, theme::Variant::Primary);
    connect(m_submitJob, &QPushButton::clicked, this, &HermesPanel::onCreateJobClicked);
    submitRow->addWidget(m_submitJob);
    form->addLayout(submitRow);
    connect(m_schedule, &QComboBox::activated, this, [this](int index) {
        if (index == kFrequencies.size()) {
            m_schedule->clearEditText();
            m_schedule->setFocus();
        }
    });
    connect(m_schedule, &QComboBox::editTextChanged, this, &HermesPanel::updateJobForm);
    connect(m_jobTime, &QTimeEdit::timeChanged, this, &HermesPanel::updateJobForm);
    connect(m_promptEdit, &QPlainTextEdit::textChanged, this, &HermesPanel::updateJobForm);
    i18n::bind(m_schedule, [this] {
        const QSignalBlocker block(m_schedule);
        const auto text = m_schedule->currentText();
        const int previous = m_schedule->findText(text);
        const auto labels = frequencyLabels();
        for (int i = 0; i < labels.size(); ++i)
            m_schedule->setItemText(i, labels.at(i));
        m_schedule->setEditText(previous >= 0 ? m_schedule->itemText(previous) : text);
        updateJobForm();
    });
    cronLayout->insertWidget(1, m_jobForm);
    m_jobForm->hide();
    connect(m_createJob, &QPushButton::toggled, this, [this](bool creating) {
        m_jobForm->setVisible(creating);
        m_jobDetail->setVisible(!creating);
        for (auto *button : {m_runJob, m_pauseJob, m_removeJob})
            button->setVisible(!creating);
        m_jobJson->setVisible(!creating);
        m_createJob->setText(creating ? HermesStatusWidget::tr("取消")
                                     : QCoreApplication::translate("HermesPanel", "创建任务"));
        m_createJob->setIcon(uiicon::fixedIcon(creating ? uiicon::Icon::Close : uiicon::Icon::Plus, Qt::white));
        if (creating) {
            updateJobForm();
            m_promptEdit->setFocus();
        }
    });
    cronScroll->setWidget(cronTab);

    i18n::addTab(tabs, cronScroll, [] { return QCoreApplication::translate("HermesPanel", "定时任务"); });

    // --- 网关 Tab ---
    auto *gatewayTab = new QWidget(tabs);
    m_gatewayTab = gatewayTab;
    auto *gatewayLayout = new QVBoxLayout(gatewayTab);
    gatewayLayout->setContentsMargins(theme::spacing::md, theme::spacing::md,
                                      theme::spacing::md, theme::spacing::md);
    gatewayLayout->setSpacing(10);

    auto *gwStatusRow = new FlowLayout(nullptr);
    m_gatewayStatusLabel = i18n::text(new QLabel(gatewayTab), [] { return tr("网关状态：未知"); });
    m_gatewayStatusLabel->setStyleSheet(QStringLiteral("font-weight: bold;"));
    gwStatusRow->addWidget(m_gatewayStatusLabel);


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

    m_gatewayRefresh = i18n::text(new QPushButton(gatewayTab), [] { return tr("刷新状态"); });
    connect(m_gatewayRefresh, &QPushButton::clicked, this, &HermesPanel::loadGateway);
    gwStatusRow->addWidget(m_gatewayRefresh);
    gatewayLayout->addLayout(gwStatusRow);

    m_platformFilter = searchField(gatewayTab, "hermesPlatformSearch");
    gatewayLayout->addWidget(m_platformFilter);
    connect(m_platformFilter, &QLineEdit::textChanged, this, [this](const QString &text) {
        for (auto it = m_gatewayCards.cbegin(); it != m_gatewayCards.cend(); ++it)
            it->card->setVisible((it.key() + ' ' + it->card->accessibleName()).contains(text.trimmed(), Qt::CaseInsensitive));
    });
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
    auto *skillsLayout = new QVBoxLayout(skillsTab);
    auto *skillHeader = new QHBoxLayout;
    m_skillSearch = searchField(skillsTab, "hermesSkillSearch");
    connect(m_skillSearch, &QLineEdit::textChanged, this, &HermesPanel::filterSkills);
    skillHeader->addWidget(m_skillSearch, 1);
    m_skillCount = new QLabel(skillsTab);
    theme::setTone(m_skillCount, theme::Tone::Muted);
    skillHeader->addWidget(m_skillCount);
    m_refreshSkills = i18n::text(new QPushButton(skillsTab), [] { return QCoreApplication::translate("HermesPanel", "刷新"); });
    connect(m_refreshSkills, &QPushButton::clicked, this, &HermesPanel::loadSkills);
    skillHeader->addWidget(m_refreshSkills);
    skillsLayout->addLayout(skillHeader);
    m_skillSplit = new QSplitter(skillsTab);
    m_skillSplit->setChildrenCollapsible(false);
    m_skillList = new QListWidget(m_skillSplit);
    m_skillList->setObjectName("hermesSkillList");
    connect(m_skillList, &QListWidget::currentRowChanged, this, &HermesPanel::onSkillRowChanged);
    m_skillContent = new QTextEdit(m_skillSplit);
    m_skillContent->setObjectName("hermesSkillContent");
    m_skillContent->setReadOnly(true);
    i18n::bind(m_skillContent, [this] {
        m_skillContent->setPlaceholderText(QCoreApplication::translate("HermesPanel", "选择技能查看 SKILL.md"));
    });
    m_skillSplit->setSizes({260, 560});
    skillsLayout->addWidget(m_skillSplit, 1);
    auto *skillOpRow = new QHBoxLayout;
    m_skillNameEdit = new QLineEdit(skillsTab);
    m_skillNameEdit->setObjectName("hermesSkillName");
    m_skillNameEdit->setClearButtonEnabled(true);
    i18n::bind(m_skillNameEdit, [this] {
        m_skillNameEdit->setPlaceholderText(QCoreApplication::translate("HermesPanel", "技能名称"));
    });
    m_installSkill = i18n::text(new QPushButton(skillsTab), [] { return QCoreApplication::translate("HermesPanel", "安装"); });
    m_removeSkill = i18n::text(new QPushButton(skillsTab), [] { return QCoreApplication::translate("HermesPanel", "删除"); });
    m_removeSkill->setObjectName("hermesRemoveSkill");
    m_removeSkill->setEnabled(false);
    m_installSkill->setEnabled(false);
    theme::setVariant(m_installSkill, theme::Variant::Primary);
    m_removeSkill->setIcon(uiicon::icon(uiicon::Icon::Trash, uiicon::Role::Danger));
    connect(m_skillNameEdit, &QLineEdit::textChanged, this, [this](const QString &value) {
        m_installSkill->setEnabled(!value.trimmed().isEmpty());
    });
    m_installSkill->setObjectName("hermesInstallSkill");
    connect(m_skillNameEdit, &QLineEdit::returnPressed, m_installSkill, &QPushButton::click);
    connect(m_installSkill, &QPushButton::clicked, this, &HermesPanel::onInstallSkillClicked);
    connect(m_removeSkill, &QPushButton::clicked, this, &HermesPanel::onRemoveSkillClicked);
    skillOpRow->addWidget(m_skillNameEdit, 1);
    skillOpRow->addWidget(m_installSkill);
    skillOpRow->addWidget(m_removeSkill);
    skillsLayout->addLayout(skillOpRow);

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
    m_logSummary = new QLabel(m_logDrawer);
    m_logSummary->setTextFormat(Qt::PlainText);
    m_logSummary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    theme::setTone(m_logSummary, theme::Tone::Muted);
    drawerHeader->addWidget(m_logSummary, 1);

    auto *clearLogBtn = i18n::text(new QPushButton(m_logDrawer), [] { return tr("清空日志"); });
    theme::setVariant(clearLogBtn, theme::Variant::Ghost);
    drawerHeader->addWidget(clearLogBtn);
    drawerLayout->addLayout(drawerHeader);

    m_logView = new QTextEdit(m_logDrawer);
    m_logView->setReadOnly(true);
    m_logView->document()->setMaximumBlockCount(2000);
    i18n::bind(m_logView, [this] {
        m_logView->setPlaceholderText(QCoreApplication::translate("HermesPanel", "执行状态与操作日志"));
    });
    connect(clearLogBtn, &QPushButton::clicked, m_logView, &QTextEdit::clear);
    connect(clearLogBtn, &QPushButton::clicked, m_logSummary, &QLabel::clear);
    connect(m_logToggleBtn, &QToolButton::toggled, clearLogBtn, &QPushButton::setVisible);
    clearLogBtn->hide();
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
    connect(m_agentWidget, &HermesAgentWidget::openTerminalRequested, this,
            [this](const QString &name) {
        if (m_backend->isRemote())
            emit remoteTerminalRequested(name, m_modeCombo->currentData().value<CommandExecutor *>());
        else
            emit openTerminalRequested(name);
    });
    connect(m_navigation, &QComboBox::activated, tabs, &QTabWidget::setCurrentIndex);
    connect(tabs, &QTabWidget::currentChanged, m_navigation, &QComboBox::setCurrentIndex);
    i18n::bind(m_navigation, [this] {
        // Wait until all page bindings have translated their respective tab.
        if (m_navigation->count())
            QTimer::singleShot(0, this, &HermesPanel::syncNavigation);
        else
            syncNavigation();
    });
    auto *find = new QShortcut(QKeySequence::Find, this);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find, &QShortcut::activated, this, [this] {
        auto *page = m_tabWidget->currentWidget();
        QLineEdit *edit = nullptr;
        if (page == m_cronTab) edit = m_jobSearch;
        else if (page == m_skillsTab) edit = m_skillSearch;
        else if (page == m_gatewayTab) edit = m_platformFilter;
        else if (page == m_configWidget) edit = page->findChild<QLineEdit *>("hermesEnvFilter");
        else if (page == m_agentWidget) edit = page->findChild<QLineEdit *>("hermesProfileSearch");
        else if (page == m_memoryWidget) edit = page->findChild<QLineEdit *>("hermesMemorySearch");
        if (edit && edit->isVisible()) {
            edit->setFocus();
            edit->selectAll();
        }
    });

    setupCursors();
}

void HermesPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    m_jobTable->setColumnHidden(3, width() < 700);
    m_jobTable->setColumnHidden(4, width() < 700);
    m_skillSplit->setOrientation(width() < 600 ? Qt::Vertical : Qt::Horizontal);
    syncNavigation();
}

void HermesPanel::syncNavigation()
{
    const QSignalBlocker block(m_navigation);
    for (int i = 0; i < m_tabWidget->count(); ++i) {
        if (i == m_navigation->count())
            m_navigation->addItem(m_tabWidget->tabText(i));
        else if (m_navigation->itemText(i) != m_tabWidget->tabText(i))
            m_navigation->setItemText(i, m_tabWidget->tabText(i));
    }
    m_navigation->setCurrentIndex(m_tabWidget->currentIndex());
    const bool compact = width() < m_tabWidget->tabBar()->sizeHint().width() + 36;
    m_navigation->setVisible(compact);
    m_tabWidget->tabBar()->setVisible(!compact);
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
        m_logToggleBtn->setChecked(expanded);
        return;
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

void HermesPanel::recordLog(const QString &text)
{
    auto cursor = m_logView->textCursor();
    cursor.movePosition(QTextCursor::End);
    if (!m_logView->document()->isEmpty())
        cursor.insertBlock();
    cursor.insertText(text);
    m_logView->setTextCursor(cursor);
    m_logSummary->setText(text.section('\n', 0, 0).left(100));
}

void HermesPanel::appendLog(const QString &text)
{
    if (!m_logView || text.isEmpty())
        return;
    recordLog(text);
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
    card->setObjectName("hermesGatewayCard");
    card->setAccessibleName(platform.name);
    theme::bindStyle(card, [](const theme::Tokens &t) {
        return QStringLiteral("QFrame#hermesGatewayCard { background: %1; border: 1px solid %2;"
                              " border-radius: 8px; }").arg(theme::css(t.surface), theme::css(t.border));
    });

    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setSpacing(6);

    // 平台名称(中文名来自 HermesGateway::platforms(),如 飞书/企业微信/钉钉)
    auto *nameLabel = new QLabel(platform.name, card);
    QFont nameFont = nameLabel->font();
    nameFont.setBold(true);
    nameLabel->setFont(nameFont);
    nameLabel->setStyleSheet(QStringLiteral("border: none;"));
    auto *heading = new QHBoxLayout;
    auto *brand = new QLabel(card);
    brand->setPixmap(uiicon::icon(uiicon::Icon::NatNetwork, uiicon::Role::Accent).pixmap(18, 18));
    heading->addWidget(brand);
    heading->addWidget(nameLabel, 1);

    // 启用/禁用。Python 用 stateChanged,该信号自 Qt 6.7 起已废弃,这里用语义
    // 等价的 toggled(bool)(非三态复选框下两者一致),避免引入废弃告警。
    auto *enableCb = i18n::text(new QCheckBox(card), [] { return tr("启用"); });
    enableCb->setObjectName("hermesEnable_" + platformId);
    i18n::bind(enableCb, [enableCb] { enableCb->setToolTip(tr("重启网关后生效")); });
    connect(enableCb, &QCheckBox::toggled, this,
            [this, platformId](bool checked) {
                onPlatformToggled(platformId, checked);
            });
    heading->addWidget(enableCb);
    cardLayout->addLayout(heading);

    // Token 状态
    auto *tokenLabel = new QLabel(tr("Token: 未配置"), card);
    // 颜色走 theme::setTone（随主题切换），样式表里只留与颜色无关的声明
    tokenLabel->setStyleSheet(QStringLiteral("border: none;"));
    theme::setTone(tokenLabel, theme::Tone::Muted);
    cardLayout->addWidget(tokenLabel);

    // 按钮行
    auto *btnRow = new QHBoxLayout();
    auto *configBtn = i18n::text(new QPushButton(card), [] { return tr("配置"); });
    configBtn->setObjectName("hermesConfigure_" + platformId);
    configBtn->setCheckable(true);
    btnRow->addWidget(configBtn);

    auto *testBtn = i18n::text(new QPushButton(card), [] { return tr("测试"); });
    testBtn->setObjectName("hermesTest_" + platformId);
    connect(testBtn, &QPushButton::clicked, this,
            [this, platformId]() { onTestPlatformClicked(platformId); });
    btnRow->addWidget(testBtn);
    cardLayout->addLayout(btnRow);

    // 配置表单(默认隐藏)
    auto *formWidget = new QWidget(card);
    auto *formLayout = new QFormLayout(formWidget);
    formLayout->setContentsMargins(0, 6, 0, 0);
    formLayout->setRowWrapPolicy(QFormLayout::WrapLongRows);
    formLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    GatewayCard info;
    for (const QString &field : platform.fields) {
        auto *lineEdit = new QLineEdit(formWidget);
        lineEdit->setObjectName(platformId + "_" + field);
        // Token/Secret 类字段使用密码模式 对应Python: _SECRET_KEYWORDS
        if (HermesGateway::isSecretField(field))
            lineEdit->setEchoMode(QLineEdit::Password);
        lineEdit->setPlaceholderText(field);
        formLayout->addRow(new QLabel(field + QLatin1Char(':'), formWidget),
                           lineEdit);
        info.fieldInputs.insert(field, lineEdit);
    }

    auto *saveBtn = i18n::text(new QPushButton(formWidget), [] { return tr("保存配置"); });
    saveBtn->setObjectName("hermesSave_" + platformId);
    connect(saveBtn, &QPushButton::clicked, this,
            [this, platformId]() { onSavePlatformConfigClicked(platformId); });
    formLayout->addRow(QString(), saveBtn);

    formWidget->setVisible(false);
    cardLayout->addWidget(formWidget);

    // 记录卡片组件引用 对应Python: _platform_cards / _expanded
    info.card = card;
    info.enableCb = enableCb;
    info.tokenLabel = tokenLabel;
    connect(configBtn, &QPushButton::toggled, formWidget, &QWidget::setVisible);
    info.configure = configBtn;
    m_gatewayCards.insert(platformId, info);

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
    const QSignalBlocker block(m_modeCombo);
    auto *current = m_modeIndex ? m_modeCombo->currentData().value<CommandExecutor *>() : nullptr;
    const auto previousHost = m_modeCombo->currentData(Qt::UserRole + 1).toString();
    // Do not silently route a disconnected profile's edits back to localhost.
    for (int i = 1; i < m_modeCombo->count(); ++i) {
        auto *old = m_modeCombo->itemData(i).value<CommandExecutor *>();
        if (old && old != current && old->parent() == this && !executors.contains(old))
            old->deleteLater();
    }
    while (m_modeCombo->count() > 1)
        m_modeCombo->removeItem(1);
    m_modeIndex = 0;
    for (int i = 0; i < hosts.size() && i < executors.size(); ++i) {
        if (!executors.at(i))
            continue;
        m_modeCombo->addItem(tr("远程: %1").arg(hosts.at(i)),
                             QVariant::fromValue(executors.at(i)));
        const int index = m_modeCombo->count() - 1;
        m_modeCombo->setItemData(index, hosts.at(i), Qt::UserRole + 1);
        if (current == executors.at(i))
            m_modeIndex = index;
    }
    if (current && !m_modeIndex) {
        m_modeIndex = m_modeCombo->count();
        m_modeCombo->addItem(uiicon::icon(uiicon::Icon::Close, uiicon::Role::Danger),
            tr("远程: %1").arg(previousHost), QVariant::fromValue(current));
        m_modeCombo->setItemData(m_modeIndex, previousHost, Qt::UserRole + 1);
    }
    m_modeCombo->setCurrentIndex(m_modeIndex);
}

bool HermesPanel::hasDraft() const
{
    bool dirty = m_configWidget->hasDraft() || m_memoryWidget->hasDraft()
        || !m_promptEdit->toPlainText().isEmpty() || !m_nameEdit->text().isEmpty()
        || !m_skillsEdit->text().isEmpty() || !m_skillNameEdit->text().trimmed().isEmpty()
        || (m_createJob->isChecked() && (jobSchedule() != "0 9 * * *" || m_deliverCombo->currentIndex() != 0));
    for (const auto &card : std::as_const(m_gatewayCards))
        for (auto *field : card.fieldInputs)
            dirty |= field->isModified();
    return dirty;
}

bool HermesPanel::confirmClose()
{
    return !hasDraft() || QMessageBox::question(this, "Hermes Agent", tr("有未保存的内容，确定关闭吗？"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

bool HermesPanel::canChangeScope()
{
    if (m_backend->busy() || m_statusWidget->processRunning())
        return false;
    return !hasDraft() || QMessageBox::question(this, "Hermes Agent",
        HermesConfigWidget::tr("当前有未保存的修改，重新载入会丢弃它们。继续?"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

void HermesPanel::resetScope()
{
    m_configWidget->resetScope();
    m_memoryWidget->resetScope();
    m_skillSearch->clear();
    m_skillNameEdit->setText({});
    m_skills.clear();
    m_skillList->clear();
    m_skillContent->clear();
    m_platformFilter->clear();
    for (auto it = m_gatewayCards.begin(); it != m_gatewayCards.end(); ++it) {
        it->configure->setChecked(false);
        for (auto *field : it->fieldInputs)
            field->setModified(false);
    }
    updateCardsFromConfig({});
    setGatewayStatusPending(tr("网关状态：未知"));
    m_createJob->setChecked(false);
    m_promptEdit->clear();
    m_nameEdit->clear();
    m_skillsEdit->clear();
    m_schedule->setCurrentIndex(0);
    m_schedule->setEditText(m_schedule->itemText(0));
    m_jobTime->setTime(QTime(9, 0));
    m_deliverCombo->setCurrentIndex(0);
    m_allJobs->setChecked(false);
    m_jobTable->setRowCount(0);
    m_jobs.clear();
    m_jobSearch->clear();
    m_jobDetail->clear();
    updateJobActions();
    m_logView->clear();
    m_logSummary->clear();
    setLogDrawerExpanded(false);
}

void HermesPanel::updateProfileChoices(const QStringList &names, const QString &active)
{
    const QSignalBlocker block(m_profileCombo);
    m_profileCombo->clear();
    for (const auto &name : names) {
        m_profileCombo->addItem(name);
        if (name == active)
            m_profileCombo->setItemIcon(m_profileCombo->count() - 1, uiicon::icon(uiicon::Icon::StatusUser, uiicon::Role::Accent));
    }
    if (!names.contains("default"))
        m_profileCombo->insertItem(0, "default");
    const auto previous = m_backend->profile();
    if (!names.contains(previous) && previous != "default")
        m_profileCombo->addItem(previous);
    m_profileCombo->setCurrentText(previous);

}

void HermesPanel::onModeChanged(int index)
{
    if (index < 0 || index == m_modeIndex)
        return;
    if (!canChangeScope()) {
        const QSignalBlocker block(m_modeCombo);
        m_modeCombo->setCurrentIndex(m_modeIndex);
        return;
    }
    m_modeIndex = index;
    m_backend->setRemoteExecutor(index ? m_modeCombo->itemData(index).value<CommandExecutor *>() : nullptr);
    m_backend->setProfile("default");
    m_agentWidget->resetScope();
    updateProfileChoices({}, {});
    resetScope();
    if (m_tabWidget->currentWidget() != m_agentWidget)
        m_agentWidget->refresh();
    refresh();
}

// Tab 激活时才加载对应数据。对应Python: 各 widget.refresh(Tab 切换触发)
void HermesPanel::onTabChanged(int index)
{
    QWidget *w = m_tabWidget->widget(index);
    if (m_deferredPage) {
        m_deferredPage->setEnabled(true);
        m_deferredPage = nullptr;
    }
    m_profileCombo->setVisible(w != m_agentWidget);
    const auto selected = m_agentWidget->currentProfileName();
    // A fast tab change must not load the previous profile while profile list is in flight.
    if (m_previousPage == m_agentWidget && w != m_agentWidget && m_backend->busy()
        && (selected.isEmpty() || selected != m_backend->profile())) {
        m_deferredPage = w;
        w->setEnabled(false);
        return;
    }
    if (m_previousPage == m_agentWidget && w != m_agentWidget && !selected.isEmpty()
        && selected != m_backend->profile()) {
        if (canChangeScope()) {
            m_backend->setProfile(selected);
            const QSignalBlocker block(m_profileCombo);
            m_profileCombo->setCurrentText(selected);
            resetScope();
        } else {
            const QSignalBlocker block(m_tabWidget);
            m_tabWidget->setCurrentWidget(m_agentWidget);
            m_navigation->setCurrentIndex(m_tabWidget->currentIndex());
            m_profileCombo->hide();
            return;
        }
    }
    m_previousPage = w;
    if (w == m_agentWidget) {
        m_agentWidget->refresh();
    } else if (w == m_statusWidget) {
        m_statusWidget->refresh();
    } else if (w == m_configWidget) {
        m_configWidget->refresh();
    } else if (w == m_memoryWidget) {
        m_memoryWidget->refresh();
    } else if (w == m_cronTab) {
        loadJobs();
    } else if (w == m_gatewayTab) {
        // 对应Python: gateway_widget.refresh 只触发 load_config,
        // 状态检查由 _on_config_loaded 串起来(避免重复的 CLI 调用)
        loadGateway();
    } else if (w == m_skillsTab) {
        loadSkills();
    }
}

// ---------------------------------------------------------------------------
// cron slots
// ---------------------------------------------------------------------------

const HermesCronJob *HermesPanel::selectedJob() const
{
    const int row = m_jobTable->currentRow();
    if (row < 0 || row >= m_jobs.size() || m_jobTable->isRowHidden(row)
        || !m_jobTable->selectionModel()->isRowSelected(row))
        return nullptr;
    return &m_jobs.at(row);
}

void HermesPanel::loadJobs()
{
    if (m_jobPending || !m_refreshJobs->isEnabled())
        return;
    m_refreshJobs->setEnabled(false);
    updateJobActions();
    updateJobForm();
    m_tasks->loadJobs();
}

void HermesPanel::setJobPending(bool pending)
{
    m_jobPending = pending;
    m_createJob->setEnabled(!pending);
    m_jobForm->setEnabled(!pending);
    m_refreshJobs->setEnabled(!pending);
    updateJobActions();
}

QString HermesPanel::jobSchedule() const
{
    const QString text = m_schedule->currentText().trimmed();
    const int preset = m_schedule->findText(text);
    if (preset < 0 || preset >= kFrequencies.size())
        return text;
    const auto suffix = kFrequencies.at(preset);
    if (suffix == "hourly")
        return "0 * * * *";
    const auto time = m_jobTime->time();
    return QStringLiteral("%1 %2 %3").arg(time.minute()).arg(time.hour()).arg(suffix);
}

void HermesPanel::updateJobForm()
{
    const int preset = m_schedule->findText(m_schedule->currentText().trimmed());
    m_jobTime->setVisible(preset >= 0 && preset < kFrequencies.size() && kFrequencies.at(preset) != "hourly");
    const auto expression = jobSchedule();
    QString error;
    const bool valid = HermesTaskModel::validateCronExpression(expression, &error);
    m_submitJob->setEnabled(valid && m_refreshJobs->isEnabled() && !m_promptEdit->toPlainText().trimmed().isEmpty());
    m_scheduleHint->setText(valid ? m_backend->profile() + "  ·  " + HermesTaskModel::normalizedSchedule(expression)
                                  : error);
    theme::setTone(m_scheduleHint, valid ? theme::Tone::Muted : theme::Tone::Danger);
}

void HermesPanel::onCreateJobClicked()
{
    if (!m_submitJob->isEnabled())
        return;
    setJobPending(true);
    m_tasks->createJob(jobSchedule(), m_promptEdit->toPlainText().trimmed(), m_nameEdit->text().trimmed(),
                       m_skillsEdit->text().trimmed(),
                       m_deliverCombo->currentText());
}

void HermesPanel::onDeleteJobClicked()
{
    const HermesCronJob *job = selectedJob();
    if (!job)
        return;
    const auto target = *job;
    if (QMessageBox::question(this, QStringLiteral("Hermes"),
                              QCoreApplication::translate("HermesPanel", "确定删除任务 %1 ?")
                                  .arg(target.profileSource + " / " + (target.name.isEmpty() ? target.id : target.name)),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
        != QMessageBox::Yes)
        return;
    setJobPending(true);
    m_tasks->removeJob(target.id, target.profileSource);
}

void HermesPanel::onPauseResumeClicked()
{
    const HermesCronJob *job = selectedJob();
    if (!job)
        return;
    // 对应Python: CronWidget 依 enabled/state 决定 pause 还是 resume
    setJobPending(true);
    if (paused(*job))
        m_tasks->resumeJob(job->id, job->profileSource);
    else
        m_tasks->pauseJob(job->id, job->profileSource);
}

void HermesPanel::onRunNowClicked()
{
    const HermesCronJob *job = selectedJob();
    if (!job)
        return;
    recordLog(QCoreApplication::translate("HermesPanel", "[%1] 触发运行:%2 ...")
                          .arg(QDateTime::currentDateTime()
                                   .toString(QStringLiteral("HH:mm:ss")),
                               job->name.isEmpty() ? job->id : job->name));
    setJobPending(true);
    m_tasks->runJobNow(job->id, job->profileSource);
}

void HermesPanel::updateJobActions()
{
    const auto *job = selectedJob();
    const bool ready = job && !job->id.isEmpty() && !m_jobPending && m_refreshJobs->isEnabled();
    m_jobJson->setEnabled(job != nullptr);
    for (auto *btn : {m_pauseJob, m_runJob, m_removeJob})
        btn->setEnabled(ready);
    m_pauseJob->setText(job && paused(*job) ? QCoreApplication::translate("HermesTaskModel", "恢复任务")
                                            : QCoreApplication::translate("HermesTaskModel", "暂停任务"));
}

void HermesPanel::filterJobs()
{
    const auto query = m_jobSearch->text().trimmed();
    const QSignalBlocker block(m_jobTable);
    m_jobTable->setColumnHidden(5, !m_allJobs->isChecked());
    int count = 0;
    for (int row = 0; row < m_jobs.size(); ++row) {
        const auto &job = m_jobs.at(row);
        const QStringList values{job.id, job.name, job.state, job.profileSource, job.schedule,
                                 m_jobTable->item(row, 1)->text(), job.prompt, job.deliver};
        const bool match = (m_allJobs->isChecked() || job.profileSource == m_backend->profile())
            && values.join(' ').contains(query, Qt::CaseInsensitive);
        m_jobTable->setRowHidden(row, !match);
        count += match;
    }
    m_jobDetail->setPlaceholderText(count ? QCoreApplication::translate("HermesPanel", "选择任务查看详情")
        : query.isEmpty() ? tr("暂无任务") : HermesAgentWidget::tr("无匹配结果"));
    if (!selectedJob()) {
        m_jobTable->setCurrentCell(-1, -1);
        m_jobDetail->clear();
    }
    updateJobActions();
}

void HermesPanel::onJobRowChanged()
{
    updateJobActions();
    m_jobOutput.clear();
    showJobDetail();
    const auto *job = selectedJob();
    if (job && !job->id.isEmpty())
        m_tasks->loadOutput(job->id, job->profileSource);
}

void HermesPanel::showJobDetail()
{
    const HermesCronJob *job = selectedJob();
    if (!job) {
        m_jobDetail->clear();
        return;
    }
    if (m_jobJson->isChecked()) {
        m_jobDetail->setPlainText(QString::fromUtf8(QJsonDocument(job->raw).toJson(QJsonDocument::Indented)));
        return;
    }
    QString summary = job->profileSource + " / " + (job->name.isEmpty() ? job->id : job->name)
        + "  ·  " + scheduleLabel(job->schedule);
    const auto zone = job->raw.value("timezone").toString();
    if (!zone.isEmpty())
        summary += "  " + zone;
    if (!job->lastRun.isEmpty())
        summary += '\n' + QCoreApplication::translate("HermesPanel", "上次运行") + "  " + job->lastRun;
    if (!job->deliver.isEmpty() && job->deliver != "none")
        summary += "  ·  " + QCoreApplication::translate("HermesPanel", "投递") + "  " + job->deliver;
    if (!job->prompt.isEmpty())
        summary += '\n' + job->prompt;
    m_jobDetail->setPlainText(summary + QCoreApplication::translate("HermesPanel", "\n--- 最近输出 ---\n")
        + (m_jobOutput.isEmpty() ? HermesAgentWidget::tr("加载中...") : m_jobOutput));
}

void HermesPanel::onJobsLoaded(const QList<HermesCronJob> &jobs)
{
    m_refreshJobs->setEnabled(!m_jobPending);
    updateJobForm();
    const auto previous = selectedJob() ? *selectedJob() : HermesCronJob{};
    QSignalBlocker block(m_jobTable);
    m_jobTable->setRowCount(0);
    m_jobs = jobs;
    m_jobTable->setRowCount(jobs.size());
    for (int i = 0; i < jobs.size(); ++i) {
        const HermesCronJob &job = jobs.at(i);
        const QString state = job.enabled
            ? (job.state.isEmpty() ? QStringLiteral("active") : job.state)
            : QStringLiteral("paused");
        m_jobTable->setItem(i, 0, new QTableWidgetItem(
            job.name.isEmpty() ? job.id : job.name));
        m_jobTable->setItem(i, 1, new QTableWidgetItem(scheduleLabel(job.schedule)));
        m_jobTable->setItem(i, 2, new QTableWidgetItem(state));
        m_jobTable->setItem(i, 3, new QTableWidgetItem(job.lastRun));
        m_jobTable->setItem(i, 4, new QTableWidgetItem(job.deliver));
        m_jobTable->setItem(i, 5, new QTableWidgetItem(job.profileSource));
        for (int c = 0; c < 6; ++c)
            m_jobTable->item(i, c)->setToolTip(m_jobTable->item(i, c)->text());
        m_jobTable->item(i, 1)->setToolTip(job.schedule);
        if (!previous.id.isEmpty() && previous.id == job.id && previous.profileSource == job.profileSource)
            m_jobTable->setCurrentCell(i, 0);
    }
    block.unblock();
    filterJobs();
    onJobRowChanged();
    recordLog(QCoreApplication::translate("HermesPanel", "已加载 %1 个定时任务").arg(jobs.size()));
}

void HermesPanel::onOutputLoaded(const QString &logContent, const QString &jobId, const QString &profile)
{
    const auto *job = selectedJob();
    if (!job || job->id != jobId || job->profileSource != profile || logContent.isEmpty())
        return;
    m_jobOutput = logContent;
    if (!m_jobJson->isChecked())
        showJobDetail();
}

// ---------------------------------------------------------------------------
// gateway slots
// ---------------------------------------------------------------------------

void HermesPanel::setGatewayBusy(bool busy)
{
    m_gatewayRefresh->setEnabled(!busy);
    for (const auto &card : std::as_const(m_gatewayCards))
        card.card->setEnabled(!busy);
    m_gatewayStartBtn->setEnabled(!busy);
    m_gatewayStopBtn->setEnabled(!busy);
}

void HermesPanel::loadGateway()
{
    if (!m_gatewayRefresh->isEnabled())
        return;
    setGatewayBusy(true);
    setGatewayStatusPending(tr("网关状态：未知"));
    m_gateway->loadConfig();
}

// 对应Python: core/hermes/gateway_widget.py:431-437 _start_gateway
void HermesPanel::onStartGatewayClicked()
{
    m_gatewayChanging = true;
    setGatewayBusy(true);
    appendGatewayLog(tr("正在启动网关..."));
    setGatewayStatusPending(tr("网关状态：启动中..."));
    m_gateway->startGateway();
}

// 对应Python: core/hermes/gateway_widget.py:439-445 _stop_gateway
void HermesPanel::onStopGatewayClicked()
{
    m_gatewayChanging = true;
    setGatewayBusy(true);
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
void HermesPanel::onPlatformToggled(const QString &platformId, bool enabled)
{
    setGatewayBusy(true);
    m_gateway->setPlatformEnabled(platformId, enabled);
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

    if (fields.isEmpty()) {
        recordLog(HermesConfigWidget::tr("没有需要保存的改动"));
        return;
    }
    setGatewayBusy(true);
    recordLog(tr("正在保存 %1 配置...").arg(platformId));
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
    recordLog(tr("网关配置已加载"));
    // 加载完配置后自动检查状态
    m_gateway->checkStatus();
}

// 对应Python: core/hermes/gateway_widget.py:547-579 _update_cards_from_config
void HermesPanel::updateCardsFromConfig(
    const QList<GatewayPlatformConfig> &configs)
{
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

        // Configured preference and live connection status can differ until a restart.
        it->enableCb->blockSignals(true);
        it->enableCb->setChecked(cfg && cfg->enabled);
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
            if (!fit.value()->isModified())
                fit.value()->setText(cfg ? cfg->values.value(fit.key()) : QString());
        }
    }
}

// 对应Python: core/hermes/gateway_widget.py:522-532 _on_status_checked
void HermesPanel::onStatusChecked(bool isRunning)
{
    m_gatewayChanging = false;
    setGatewayBusy(false);
    if (isRunning) {
        m_gatewayStatusLabel->setText(tr("网关状态：运行中"));
        theme::setTone(m_gatewayStatusLabel, theme::Tone::Success);
    } else {
        m_gatewayStatusLabel->setText(tr("网关状态：已停止"));
        theme::setTone(m_gatewayStatusLabel, theme::Tone::Danger);
    }
    // 运行中:仅允许停止;已停止:仅允许启动
    m_gatewayStartBtn->setVisible(!isRunning);
    m_gatewayStopBtn->setVisible(isRunning);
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

void HermesPanel::loadSkills()
{
    if (!m_refreshSkills->isEnabled())
        return;
    m_refreshSkills->setEnabled(false);
    m_skillCount->setText(HermesAgentWidget::tr("加载中..."));
    m_gateway->loadSkills();
}

void HermesPanel::onSkillsLoaded(const QList<HermesSkillInfo> &skills)
{
    m_refreshSkills->setEnabled(true);
    const int row = m_skillList->currentRow();
    const auto previous = row >= 0 ? m_skills.value(row) : HermesSkillInfo{};
    m_skills = skills;
    m_skillList->clear();
    for (const auto &skill : skills) {
        auto *item = new QListWidgetItem(skill.name + (skill.version.isEmpty() ? QString()
            : QStringLiteral(" (%1)").arg(skill.version)), m_skillList);
        item->setToolTip(skill.description);
        if (previous.name == skill.name && previous.category == skill.category)
            m_skillList->setCurrentItem(item);
    }
    filterSkills();
    recordLog(QCoreApplication::translate("HermesPanel", "已加载 %1 个技能").arg(skills.size()));
}

void HermesPanel::filterSkills()
{
    const auto filter = m_skillSearch->text().trimmed();
    int first = -1, count = 0;
    for (int row = 0; row < m_skills.size(); ++row) {
        const auto &s = m_skills.at(row);
        const QStringList fields{s.name, s.dirName, s.category, s.description, s.tags.join(' ')};
        const bool match = fields.join(' ').contains(filter, Qt::CaseInsensitive);
        m_skillList->item(row)->setHidden(!match);
        if (match) {
            if (first < 0)
                first = row;
            ++count;
        }
    }
    if (!m_skillList->currentItem() || m_skillList->currentItem()->isHidden())
        m_skillList->setCurrentRow(first);
    m_skillCount->setText(count ? QStringLiteral("%1 / %2").arg(count).arg(m_skills.size())
        : HermesAgentWidget::tr("无匹配结果"));
    onSkillRowChanged(m_skillList->currentRow());
}

void HermesPanel::onSkillRowChanged(int row)
{
    const bool valid = row >= 0 && row < m_skills.size() && !m_skillList->item(row)->isHidden();
    m_removeSkill->setEnabled(valid && m_skillNameEdit->isEnabled());
    if (!valid) {
        m_skillContent->clear();
        return;
    }
    const auto &s = m_skills.at(row);
    m_skillContent->setPlainText(s.content);
}

void HermesPanel::setSkillPending(bool pending)
{
    m_skillNameEdit->setEnabled(!pending);
    m_installSkill->setEnabled(!pending && !m_skillNameEdit->text().trimmed().isEmpty());
    m_removeSkill->setEnabled(!pending && m_skillList->currentItem() && !m_skillList->currentItem()->isHidden());
}

void HermesPanel::onInstallSkillClicked()
{
    const QString name = m_skillNameEdit->text().trimmed();
    if (name.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Hermes"),
                             QCoreApplication::translate("HermesPanel", "请输入技能名称"));
        return;
    }
    m_installingSkill = true;
    setSkillPending(true);
    m_gateway->installSkill(name);
}

void HermesPanel::onRemoveSkillClicked()
{
    const int row = m_skillList->currentRow();
    if (row < 0 || row >= m_skills.size())
        return;
    const HermesSkillInfo s = m_skills.at(row);
    if (QMessageBox::question(this, QStringLiteral("Hermes"),
                              QCoreApplication::translate("HermesPanel", "确定删除技能 %1 ?").arg(s.name),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
        != QMessageBox::Yes)
        return;
    m_installingSkill = false;
    setSkillPending(true);
    m_gateway->removeSkill(s.dirName.isEmpty() ? s.name : s.dirName);
}

// ---------------------------------------------------------------------------
// shared slots
// ---------------------------------------------------------------------------

void HermesPanel::onCommandDone(const QString &description, const QString &output, bool skillOperation)
{
    recordLog(QStringLiteral("[%1] %2\n%3")
                  .arg(QDateTime::currentDateTime()
                           .toString(QStringLiteral("HH:mm:ss")),
                       description, output.trimmed()));
    // 任务操作完成后自动刷新列表
    if (sender() == m_tasks) {
        if (m_jobPending && m_createJob->isChecked()) {
            m_createJob->setChecked(false);
            m_promptEdit->clear();
            m_nameEdit->clear();
            m_skillsEdit->clear();
        }
        setJobPending(false);
        loadJobs();
    } else if (skillOperation) {
        if (m_installingSkill)
            m_skillNameEdit->setText({});
        setSkillPending(false);
        loadSkills();
    }
}

void HermesPanel::onErrorOccurred(const QString &message, bool skillOperation)
{
    if (sender() == m_tasks)
        setJobPending(false);
    if (skillOperation)
        setSkillPending(false);
    appendLog(QCoreApplication::translate("HermesPanel", "[错误] %1").arg(message));
    if (sender() == m_gateway && !skillOperation && m_gatewayChanging) {
        m_gatewayChanging = false;
        m_gateway->checkStatus();
    }
}

} // namespace cubeshell
