#pragma once

#include <QJsonObject>
#include <QStringList>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace cubeshell {

struct CodexClient;

// 两个页面共用列表、筛选和选中态。MCP 只写用户层，Skills 由 Codex 按项目解析。
class CodexExtensionsPanel : public QWidget {
    Q_OBJECT
public:
    enum class Kind { Mcp, Skills };
    CodexExtensionsPanel(const CodexClient *client, Kind kind, QWidget *parent = nullptr);
    void refresh(const QString &project = {});

private:
    void populate(const QJsonObject &result);
    void populateSkills();
    void appendRow(const QString &name, const QString &source, bool enabled,
                   const QString &path = {}, const QString &description = {});
    void filterRows();
    void updateActions();
    void toggleSelected();
    void addServer();
    void removeServer();
    void writeServer(const QString &key, const QJsonValue &value);
    void finishWrite(const QString &error);

    const CodexClient *m_client;
    Kind m_kind;
    QString m_project;
    QString m_version;
    QLineEdit *m_filter;
    QCheckBox *m_onlyCodex = nullptr;
    QTableWidget *m_table;
    QLabel *m_details;
    QPushButton *m_refresh;
    QPushButton *m_toggle;
    QPushButton *m_add = nullptr;
    QPushButton *m_remove = nullptr;
    QString m_error;
    QJsonObject m_skillEntry;
    QStringList m_skillErrors;
    bool m_busy = false;
};

} // namespace cubeshell
