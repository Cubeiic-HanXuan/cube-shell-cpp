#pragma once

#include "dsh/DshConfig.h"
#include <QWidget>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTimer;

namespace cubeshell {

class DshSettingsPanel : public QWidget {
    Q_OBJECT
public:
    explicit DshSettingsPanel(QWidget *parent = nullptr);
    bool hasChanges() const;
    bool confirmChanges();

public slots:
    void refresh();

private:
    void load(const QString &profile);
    void updateSummary();
    void editModel();
    bool save();

    DshConfig m_config;
    QComboBox *m_profile;
    QLabel *m_path;
    QLabel *m_summary;
    QPlainTextEdit *m_editor;
    QPushButton *m_model;
    QPushButton *m_reload;
    QPushButton *m_save;
    QTimer *m_delay;
};

} // namespace cubeshell
