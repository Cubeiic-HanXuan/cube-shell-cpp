#pragma once

#include <QJsonObject>
#include <QMap>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;

namespace cubeshell {

struct CodexClient;

// 编辑用户层的显式覆盖值，空值表示删除该键、继承默认设置。
class CodexSettingsPanel : public QWidget {
    Q_OBJECT
public:
    explicit CodexSettingsPanel(const CodexClient *client, QWidget *parent = nullptr);
    void refresh();
    bool confirmClose();

private:
    void load();
    void save();
    void loadModels();
    void updateEfforts();
    QJsonObject changes() const;
    void updateActions();

    const CodexClient *m_client;
    QMap<QString, QComboBox *> m_fields;
    QMap<QString, QStringList> m_efforts;
    bool m_loadingModels = false;
    QLabel *m_path;
    QLabel *m_status;
    QPushButton *m_reload;
    QPushButton *m_save;
    QString m_version;
    QJsonObject m_original;
    bool m_busy = false;
};

} // namespace cubeshell
