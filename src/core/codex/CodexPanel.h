#pragma once

#include "codex/CodexClient.h"

#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;

namespace cubeshell {

class CodexExtensionsPanel;
class CodexSessionPanel;
class CodexSettingsPanel;

// 交互交给终端，目录和程序参数始终分开传递。仅传需要覆盖的环境项。
struct CodexLaunch {
    QString program;
    QStringList arguments;
    QStringList environment;
    QString directory;
    QString displayCommand;
};

class CodexPanel : public QWidget {
    Q_OBJECT
public:
    explicit CodexPanel(QWidget *parent = nullptr);
    bool confirmClose();

signals:
    void openTerminalRequested(const cubeshell::CodexLaunch &launch);

private:
    QWidget *buildStatusPage();
    void refreshEnvironment();
    void showStatus();
    void refreshPage();
    void launch(const QStringList &args, const QString &directory);

    CodexClient m_client;
    QTabWidget *m_tabs;
    QWidget *m_status;
    CodexSessionPanel *m_sessions;
    CodexSettingsPanel *m_settings;
    CodexExtensionsPanel *m_mcp;
    CodexExtensionsPanel *m_skills;
    QLineEdit *m_project;
    QLabel *m_version;
    QLabel *m_executable;
    QLabel *m_account;
    QLabel *m_home;
    QPushButton *m_refresh;
    QPushButton *m_install;
    QWidget *m_actions;
    QString m_accountType;
    QString m_accountPlan;
    bool m_requiresAuth = false;
    QString m_error;
    bool m_detecting = false;
};

} // namespace cubeshell
