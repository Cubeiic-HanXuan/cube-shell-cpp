#pragma once
#include <QDialog>
#include "docker/DockerManager.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QScrollArea;
namespace cubeshell {
class FlowLayout;
class DockerSoftDialog : public QDialog {
    Q_OBJECT
public:
    explicit DockerSoftDialog(DockerManager *manager, QWidget *parent = nullptr);
public slots:
    void refreshInfo();
private slots:
    void onCommonContainersReady(const QList<cubeshell::CommonServiceInfo> &services, bool hasDocker);
private:
    QWidget *createCard(const CommonServiceInfo &service);
    void applyFilter();
    static int category(const QString &key);
    static QString categoryText(int category);
    DockerManager *m_manager;
    QLineEdit *m_search;
    QComboBox *m_category;
    QLabel *m_message;
    QScrollArea *m_scroll;
    FlowLayout *m_cards;
    bool m_loading = false;
    bool m_hasDocker = false;
};
}
