#pragma once

#include <QPersistentModelIndex>
#include <QTreeWidget>
#include <functional>
#include <memory>

class QMimeData;
class QTemporaryDir;

namespace cubeshell {

// Both browsers use real file URLs. Remote entries acquire URLs only after the
// complete selection has been downloaded into a private staging directory.
using DragFilesLease = std::shared_ptr<QTemporaryDir>;
class BrowserFileTree : public QTreeWidget {
public:
    explicit BrowserFileTree(QWidget *parent);
    std::function<QString()> rootDirectory;
    std::function<void(const QStringList &)> exportSelection;
    std::function<bool(const QStringList &, const QString &, DragFilesLease)> receiveFiles;
    std::function<bool(const QStringList &, const QString &)> canReceive;
    void dragFiles(const QStringList &files, DragFilesLease lease = {});
    static DragFilesLease newExportDirectory();
    static QStringList localFiles(const QMimeData *mime);
    quint64 gesture() const { return m_gesture; }
    QString highlightedDirectory() const { return m_target; }
protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void startDrag(Qt::DropActions) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
private:
    bool resolve(QDropEvent *event, QStringList &files);
    void clearFeedback();
    QString m_target;
    QPersistentModelIndex m_row;
    QStringList m_origins;
    DragFilesLease m_lease;
    bool m_receivedByBrowser = false;
    quint64 m_gesture = 0;
};

} // namespace cubeshell
