#pragma once

// HermesPanel.h — Hermes Agent management panel.
// 对应Python: core/hermes/hermes_panel.py + cron_widget.py + gateway_widget.py
//             + skills_widget.py 的 UI 部分(合并为单面板,QSplitter 布局)
//
// 顶部:连接模式选择(本地/远程 executor)
// 上半部:QTabWidget(Agent 管理 / 部署状态 / 配置管理 / Memory 浏览
//                    / 定时任务 / Skills 管理 / 消息网关)
// 下半部:执行状态 + 操作日志
// Tab 切换时才刷新当前页(懒加载),与 Python 各 widget.refresh 一致。
// The Python multi-widget layout collapses into one panel per the porting
// contract; all worker signals are consumed with Qt::QueuedConnection.

#include <QList>
#include <QMap>
#include <QStringList>
#include <QWidget>

#include "hermes/HermesAgentWidget.h"
#include "hermes/HermesConfigWidget.h"
#include "hermes/HermesGateway.h"
#include "hermes/HermesMemoryWidget.h"
#include "hermes/HermesStatusWidget.h"
#include "hermes/HermesTaskModel.h"

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSplitter;
class QTabWidget;
class QTableWidget;
class QTextEdit;
class QTimeEdit;
class QToolButton;

namespace cubeshell {

class CommandExecutor;
class FlowLayout;
class HermesBackend;

class HermesPanel : public QWidget {
    Q_OBJECT
public:
    explicit HermesPanel(QWidget *parent = nullptr);
    ~HermesPanel() override;

    HermesBackend *backend() const { return m_backend; }
    HermesTaskModel *taskModel() const { return m_tasks; }
    HermesGateway *gateway() const { return m_gateway; }
    bool confirmClose();

    // 主窗口把已建立的 SSH 会话喂进连接模式下拉框(与 ClaudeCodePanel 的
    // addRemoteConnection 同源;index 0 恒为"本地")。
    void setAvailableConnections(const QStringList &hosts,
                                 const QList<CommandExecutor *> &executors);

public slots:
    // 对应Python: 各 widget 的 refresh(Tab 激活时调用,只刷新当前可见页)
    void refresh();

signals:
    void connectionsRequested();
    // 对应Python: AgentWidget.open_terminal_requested(转发给主窗口开终端)
    void openTerminalRequested(const QString &profileName);
    void remoteTerminalRequested(const QString &profileName, CommandExecutor *source);

protected:
    void resizeEvent(QResizeEvent *event) override;

private slots:
    // --- cron ---
    void onCreateJobClicked();
    void onDeleteJobClicked();
    void onPauseResumeClicked();
    void onRunNowClicked();
    void onJobRowChanged();
    void onJobsLoaded(const QList<cubeshell::HermesCronJob> &jobs);
    void onOutputLoaded(const QString &logContent, const QString &jobId, const QString &profile);
    // --- gateway ---
    void onStartGatewayClicked();
    void onStopGatewayClicked();
    void onConfigLoaded(const QList<cubeshell::GatewayPlatformConfig> &configs);
    void onStatusChecked(bool isRunning);
    // 平台卡片上的交互 对应Python: gateway_widget.py 的 _toggle_platform /
    // _toggle_config_form / _save_platform_config / _test_platform
    void onPlatformToggled(const QString &platformId, bool enabled);
    void onSavePlatformConfigClicked(const QString &platformId);
    void onTestPlatformClicked(const QString &platformId);
    // --- skills ---
    void onSkillsLoaded(const QList<cubeshell::HermesSkillInfo> &skills);
    void onSkillRowChanged(int row);
    void onInstallSkillClicked();
    void onRemoveSkillClicked();
    // --- shared ---
    void onCommandDone(const QString &description, const QString &output, bool skillOperation = false);
    void onErrorOccurred(const QString &message, bool skillOperation = false);
    // --- mode / lazy loading ---
    void onModeChanged(int index);
    void onTabChanged(int index);

private:
    void buildUi();
    void syncNavigation();
    void setupCursors();
    bool canChangeScope();
    bool hasDraft() const;
    void resetScope();
    void updateJobActions();
    void loadJobs();
    void setJobPending(bool pending);
    QString jobSchedule() const;
    void updateJobForm();
    void showJobDetail();
    void filterJobs();
    void filterSkills();
    void setSkillPending(bool pending);
    void loadSkills();
    void updateProfileChoices(const QStringList &names, const QString &active);
    void recordLog(const QString &text);
    void appendLog(const QString &text);
    void setLogDrawerExpanded(bool expanded);
    const HermesCronJob *selectedJob() const;

    // --- gateway tab helpers ---
    // 使用 FlowLayout 自适应排布平台卡片，展开单项配置表单不再撑爆同行高度。
    void buildPlatformCards(FlowLayout *flow, QWidget *parent);
    QFrame *createPlatformCard(const cubeshell::GatewayPlatform &platform,
                               QWidget *parent);
    void updateCardsFromConfig(
        const QList<cubeshell::GatewayPlatformConfig> &configs);
    void setGatewayStatusPending(const QString &text);
    void loadGateway();
    void setGatewayBusy(bool busy);
    void appendGatewayLog(const QString &text);

    // 对应Python: gateway_widget.GatewayWidget._platform_cards 的一项
    struct GatewayCard {
        QFrame *card = nullptr;
        QCheckBox *enableCb = nullptr;
        QLabel *tokenLabel = nullptr;
        QPushButton *configure = nullptr;
        QMap<QString, QLineEdit *> fieldInputs; // field -> 输入框
    };

    HermesBackend *m_backend = nullptr;
    HermesTaskModel *m_tasks = nullptr;
    HermesGateway *m_gateway = nullptr;

    QList<HermesCronJob> m_jobs;
    QList<HermesSkillInfo> m_skills;

    // 连接模式 + 主 Tab(懒加载依赖 currentChanged)
    int m_modeIndex = 0;
    QComboBox *m_profileCombo = nullptr;
    QComboBox *m_navigation = nullptr;
    QComboBox *m_modeCombo = nullptr;
    QTabWidget *m_tabWidget = nullptr;
    // 新增 4 个功能页
    HermesAgentWidget *m_agentWidget = nullptr;
    HermesStatusWidget *m_statusWidget = nullptr;
    HermesConfigWidget *m_configWidget = nullptr;
    HermesMemoryWidget *m_memoryWidget = nullptr;
    // 既有 3 个 Tab 的页面容器(onTabChanged 里按指针识别)
    QWidget *m_previousPage = nullptr;
    QWidget *m_deferredPage = nullptr;
    QWidget *m_cronTab = nullptr;
    QWidget *m_gatewayTab = nullptr;
    QWidget *m_skillsTab = nullptr;

    // cron tab
    QLineEdit *m_jobSearch = nullptr;
    QCheckBox *m_allJobs = nullptr;
    QPushButton *m_refreshJobs = nullptr;
    QPushButton *m_submitJob = nullptr;
    QLabel *m_scheduleHint = nullptr;
    QToolButton *m_jobJson = nullptr;
    QString m_jobOutput;
    bool m_jobPending = false;
    QPushButton *m_runJob = nullptr;
    QPushButton *m_pauseJob = nullptr;
    QPushButton *m_removeJob = nullptr;
    QPushButton *m_createJob = nullptr;
    QWidget *m_jobForm = nullptr;
    QTableWidget *m_jobTable = nullptr;
    QTextEdit *m_jobDetail = nullptr;
    QComboBox *m_schedule = nullptr;
    QTimeEdit *m_jobTime = nullptr;
    QLineEdit *m_nameEdit = nullptr;
    QLineEdit *m_skillsEdit = nullptr;
    QComboBox *m_deliverCombo = nullptr;
    QPlainTextEdit *m_promptEdit = nullptr;
    // gateway tab
    QLineEdit *m_platformFilter = nullptr;
    QLabel *m_gatewayStatusLabel = nullptr;
    QPushButton *m_gatewayStartBtn = nullptr;
    QPushButton *m_gatewayStopBtn = nullptr;
    QPushButton *m_gatewayRefresh = nullptr;
    bool m_gatewayChanging = false;
    // platform_id -> 卡片控件 / 表单展开状态
    // 对应Python: _platform_cards / _expanded
    QMap<QString, GatewayCard> m_gatewayCards;
    // skills tab
    QSplitter *m_skillSplit = nullptr;
    QLineEdit *m_skillSearch = nullptr;
    QPushButton *m_removeSkill = nullptr;
    QPushButton *m_installSkill = nullptr;
    bool m_installingSkill = false;
    QPushButton *m_refreshSkills = nullptr;
    QLabel *m_skillCount = nullptr;
    QListWidget *m_skillList = nullptr;
    QTextEdit *m_skillContent = nullptr;
    QLineEdit *m_skillNameEdit = nullptr;
    // shared collapsible log drawer
    QSplitter *m_splitter = nullptr;
    QWidget *m_logDrawer = nullptr;
    QToolButton *m_logToggleBtn = nullptr;
    QTextEdit *m_logView = nullptr;
    QLabel *m_logSummary = nullptr;
    bool m_logExpanded = false;
};

} // namespace cubeshell
