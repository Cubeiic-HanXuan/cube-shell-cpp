#pragma once

#include <QElapsedTimer>
#include <QQueue>
#include <QSet>
#include <QVector>
#include <QWidget>
#include <memory>

class QTemporaryDir;

class QLabel;
class QProgressBar;
class QPushButton;
class QTimer;
class QToolButton;
class QTreeWidget;

namespace cubeshell {

// 每个 SFTP 会话一份。终态行保留到显式清除或更换连接；汇总只计算当前批次。
class SftpTransferPanel : public QWidget {
    Q_OBJECT
public:
    enum Kind { Upload, Download, Scan, UploadDirectory };
    enum State { Queued, Running, Succeeded, Failed, Cancelled };
    struct Task {
        Kind kind;
        QString local, remote;
        qint64 total, done = 0;
        State state = Queued;
        QString error;
        int batch = 0;
        bool temporaryExport = false;
        std::shared_ptr<QTemporaryDir> sourceLease; // keep staged upload input through a retry
        bool retryable() const { return !temporaryExport && (state == Failed || state == Cancelled); }
    };
    explicit SftpTransferPanel(QWidget *parent);
    int add(Kind kind, const QString &local, const QString &remote, qint64 size,
            bool temporaryExport = false, std::shared_ptr<QTemporaryDir> sourceLease = {});
    const Task &task(int id) const { return m_tasks.at(id); }
    bool requeue(int id);
    void started(int id, qint64 offset, qint64 size);
    void progress(int id, qint64 done, qint64 size);
    void finish(int id, State state, const QString &error = {});
    void reset();
    bool cancelling() const { return m_cancelling; }

signals:
    void taskFinished(int id);
    void cancelRequested();
    void retryRequested(const QList<int> &ids);

protected:
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    void enlist(int id);
    void render();
    void retry(bool selectedOnly);
    void updateProgressFormat();
    QVector<Task> m_tasks;
    QVector<int> m_batchIds;
    int m_batch = 0, m_pending = 0;
    bool m_cancelling = false;
    QElapsedTimer m_clock;
    qint64 m_wireBytes = 0;
    QQueue<QPair<qint64, qint64>> m_samples;
    QSet<int> m_dirty;
    QProgressBar *m_bar;
    QString m_progressFormat;
    QLabel *m_summary;
    QToolButton *m_cancel;
    QTimer *m_timer;
    QToolButton *m_details;
    QWidget *m_drawer;
    QTreeWidget *m_list;
    QPushButton *m_retrySelected, *m_retryAll, *m_clear;
};

} // namespace cubeshell
