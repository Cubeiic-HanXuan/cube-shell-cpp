#pragma once

#include <QPersistentModelIndex>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QTreeWidget>
#include <functional>
#include <memory>

class QMimeData;
class QMessageBox;
class QTemporaryDir;

namespace cubeshell {

using DragFilesLease = std::shared_ptr<QTemporaryDir>;
using DragFilesReady = std::function<void(const QStringList &, DragFilesLease)>;
struct RemoteDragFile {
    QString path, name;
    qint64 size;
    bool isDirectory;
};

class BrowserFileTree : public QTreeWidget {
public:
    explicit BrowserFileTree(QWidget *parent);
    std::function<QString()> rootDirectory;
    std::function<QString(const QString &)> describeDirectory;
    std::function<void(const QList<RemoteDragFile> &, DragFilesReady)> downloadSelection;
    std::function<bool(const QStringList &, const QString &, DragFilesLease)> receiveFiles;
    // localSources is empty until a remote selection has been downloaded.
    std::function<bool(const QStringList &localSources, const QString &destination)> canReceive;
    std::unique_ptr<QMimeData> selectionMimeData();
    static DragFilesLease newExportDirectory();
    static QStringList localFiles(const QMimeData *mime);
    static bool hasFileSelection(const QDropEvent *event);
    void invalidateSession();
    QString highlightedDirectory() const { return m_target; }
    QRect folderIconRect(const QModelIndex &index) const;
protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void startDrag(Qt::DropActions) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
private:
    struct Selection;
    struct RemoteMimeData;
    static Selection selectionFrom(const QDropEvent *event);
    void execFileDrag(std::unique_ptr<QMimeData> mime, const QString &name, int count,
                      bool isDirectory);
    bool rejectRightButtonDrag(QDropEvent *event);
    bool resolve(QDropEvent *event, const Selection &files);
    void confirmCopy(const Selection &files, const QString &target);
    void clearFeedback();
    QString m_target;
    QPersistentModelIndex m_row;
    QPersistentModelIndex m_iconPressIndex;
    QPoint m_iconPressPos;
    QPointer<QMimeData> m_dragMime;
    QPointer<QMessageBox> m_copyPrompt;
    bool m_rightButtonDrop = false;
    bool m_leftDragArmed = false;
    quint64 m_session = 0;
};

} // namespace cubeshell
