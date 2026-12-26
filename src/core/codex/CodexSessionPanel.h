#pragma once

#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTableWidget;

namespace cubeshell {

struct CodexClient;
class SessionDetailPanel;

class CodexSessionPanel : public QWidget {
    Q_OBJECT
public:
    explicit CodexSessionPanel(const CodexClient *client, QWidget *parent = nullptr);
    void refresh();
    void reset();

signals:
    void openRequested(const QStringList &args, const QString &directory);

protected:
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void updateTableMetrics();
    void loadPage(const QString &cursor);
    void filterRows();
    void updateActions();
    void showDetail(int row);
    int adjacentRow(int delta) const;
    void showList();
    void openSession(bool fork);
    void toggleArchive();
    QString selectedId() const;

    const CodexClient *m_client;
    QStackedWidget *m_stack;
    QWidget *m_list;
    SessionDetailPanel *m_detail;
    QTableWidget *m_table;
    QLineEdit *m_filter;
    QCheckBox *m_archived;
    QLabel *m_summary;
    QPushButton *m_refresh;
    QPushButton *m_more;
    QPushButton *m_view;
    QPushButton *m_resume;
    QPushButton *m_fork;
    QPushButton *m_copy;
    QPushButton *m_archive;
    QString m_cursor;
    QString m_error;
    quint64 m_generation = 0;
    bool m_busy = false;
};

} // namespace cubeshell
