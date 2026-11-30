#include "browser_file_tree.h"
#include "file_browser_common.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QStandardPaths>
#include "widgets/LiveUiText.h"
#include <QDrag>
#include <QStyle>
#include <QDropEvent>
#include <QFileInfo>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

namespace cubeshell {

BrowserFileTree::BrowserFileTree(QWidget *parent) : QTreeWidget(parent)
{
    i18n::bind(this, [this] {
        setToolTip(QCoreApplication::translate("BrowserFileTree", "跨会话复制：按住文件，悬停目标会话标签，再拖入左侧目录。"));
    });
    setAutoExpandDelay(700);
    setDragDropMode(DragDrop);
    setDefaultDropAction(Qt::CopyAction);
    setDropIndicatorShown(false); // a model insertion line isn't a filesystem destination
}

// Finder/Explorer do not acknowledge when they have finished reading the URLs.
// Keep potential external handoffs beyond app exit. A marker distinguishes
// them from private directories still owned by another running session.
DragFilesLease BrowserFileTree::newExportDirectory()
{
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cache.isEmpty()) return {};
    const QDir root(QDir(cache).filePath("file-exports"));
    if (!QDir().mkpath(root.path())) return {};
    const auto cutoff = QDateTime::currentDateTimeUtc().addDays(-1);
    for (const auto &dir : root.entryInfoList({"drag-*"}, QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot)) {
        const QFileInfo marker(QDir(dir.absoluteFilePath()).filePath("released"));
        if (marker.isFile() && !marker.isSymLink() && marker.lastModified() < cutoff)
            QDir(dir.absoluteFilePath()).removeRecursively();
    }
    return std::make_shared<QTemporaryDir>(root.filePath("drag-XXXXXX"));
}

QStringList BrowserFileTree::localFiles(const QMimeData *mime)
{
    QStringList files;
    for (const auto &url : mime->urls()) {
        const QString path = url.toLocalFile();
        if (path.isEmpty() || !QDir::isAbsolutePath(path)) return {};
        files << path;
    }
    return files;
}

void BrowserFileTree::mousePressEvent(QMouseEvent *event)
{
    ++m_gesture;
    QTreeWidget::mousePressEvent(event);
}

void BrowserFileTree::mouseReleaseEvent(QMouseEvent *event)
{
    ++m_gesture; // a later press in another window is not the original pending drag
    QTreeWidget::mouseReleaseEvent(event);
}

void BrowserFileTree::startDrag(Qt::DropActions)
{
    QStringList paths;
    for (auto *item : selectedItems()) {
        const QString path = item->data(0, kPathRole).toString();
        if (!path.isEmpty() && !item->data(0, kIsUpRole).toBool()
            && !item->data(0, kIsPlaceholderRole).toBool()) paths << path;
    }
    m_origins = pruneNestedPaths(paths);
    if (m_origins.isEmpty()) return;
    if (exportSelection) exportSelection(m_origins);
    else dragFiles(m_origins);
}

void BrowserFileTree::dragFiles(const QStringList &files, DragFilesLease lease)
{
    if (files.isEmpty()) return;
    auto *mime = new QMimeData;
    QList<QUrl> urls;
    for (const auto &file : files) urls << QUrl::fromLocalFile(file);
    mime->setUrls(urls);
    auto *drag = new QDrag(this);
    drag->setMimeData(mime);
    const QString name = QFileInfo(files.first()).fileName();
    const QString label = fontMetrics().elidedText(name, Qt::ElideMiddle, 180)
        + (files.size() > 1 ? QStringLiteral("  +%1").arg(files.size()-1) : QString());
    const int h = fontMetrics().height() + 10;
    const QSize size(fontMetrics().horizontalAdvance(label) + h + 14, h);
    QPixmap pix(size * devicePixelRatioF());
    pix.setDevicePixelRatio(devicePixelRatioF());
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(palette().highlight());
    p.drawRoundedRect(QRect(QPoint(), size), 5, 5);
    style()->standardIcon(QFileInfo(files.first()).isDir() ? QStyle::SP_DirIcon : QStyle::SP_FileIcon)
        .paint(&p, QRect(4, 3, h-6, h-6));
    p.setFont(font());
    p.setPen(palette().highlightedText().color());
    p.drawText(QRect(h, 0, size.width()-h, h), Qt::AlignVCenter, label);
    p.end();
    drag->setPixmap(pix);
    drag->setHotSpot(QPoint(0, 0));
    m_receivedByBrowser = false;
    m_lease = lease;
    QPointer<BrowserFileTree> alive(this);
    const auto result = drag->exec(Qt::CopyAction, Qt::CopyAction);
    bool mayHaveExternalReader = result == Qt::CopyAction;
#ifdef Q_OS_MACOS
    // Qt Cocoa can leave an external drop's result at IgnoreAction even when
    // Finder accepted the URLs. It is indistinguishable from a cancelled drag;
    // expiring the private copy later is safer than deleting Finder's source (-8058).
    mayHaveExternalReader |= result == Qt::IgnoreAction;
#endif
    // In-app receivers already hold a lease through the end of their copy.
    if (lease && mayHaveExternalReader && (!alive || !m_receivedByBrowser)) {
        QFile marker(lease->filePath("released"));
        if (marker.open(QIODevice::WriteOnly | QIODevice::NewOnly)) lease->setAutoRemove(false);
        QTimer::singleShot(std::chrono::hours(24), qApp, [lease] { lease->remove(); });
    }
    if (alive) m_lease.reset();
}

bool BrowserFileTree::resolve(QDropEvent *event, QStringList &files)
{
    files = localFiles(event->mimeData());
    auto *row = itemAt(event->position().toPoint());
    if (row && !row->data(0, kIsDirRole).toBool()) row = row->parent();
    const QString target = row ? row->data(0, kPathRole).toString()
                               : rootDirectory ? rootDirectory() : QString();
    bool ok = isEnabled() && receiveFiles && !target.isEmpty() && !files.isEmpty()
        && event->possibleActions().testFlag(Qt::CopyAction);
    if (ok && event->source() == this) {
        for (const auto &path : m_origins) {
            if (path == target || QFileInfo(path).path() == target
                || target.startsWith(path + '/')) { ok = false; break; }
        }
    }
    if (ok && canReceive) ok = canReceive(files, target);
    if (ok) {
        m_target = target;
        m_row = indexFromItem(row);
        event->setDropAction(Qt::CopyAction);
        event->accept();
        viewport()->update();
    } else {
        clearFeedback();
        event->ignore();
    }
    return ok;
}

void BrowserFileTree::dragEnterEvent(QDragEnterEvent *event)
{
    QStringList files;
    // Accept entering even over an invalid row so the pointer can travel to a valid one.
    if (!resolve(event, files) && !files.isEmpty() && event->possibleActions().testFlag(Qt::CopyAction))
        event->accept();
}
void BrowserFileTree::dragMoveEvent(QDragMoveEvent *event)
{
    QStringList files;
    // Let QTreeView run its native edge scrolling and hover-to-expand timers;
    // its model drop decision is then replaced by the filesystem decision.
    QTreeWidget::dragMoveEvent(event);
    resolve(event, files);
}
void BrowserFileTree::clearFeedback()
{
    m_target.clear();
    m_row = QModelIndex();
    viewport()->update();
}
void BrowserFileTree::dragLeaveEvent(QDragLeaveEvent *event)
{
    QTreeWidget::dragLeaveEvent(event);
    clearFeedback();
    event->accept();
}
void BrowserFileTree::dropEvent(QDropEvent *event)
{
    QStringList files;
    stopAutoScroll();
    setState(NoState);
    if (!resolve(event, files)) return;
    const QString target = m_target;
    clearFeedback();
    QPointer<BrowserFileTree> source = dynamic_cast<BrowserFileTree *>(event->source());
    if (!receiveFiles(files, target, source ? source->m_lease : DragFilesLease{})) event->ignore();
    else if (source) source->m_receivedByBrowser = true;
}

void BrowserFileTree::paintEvent(QPaintEvent *event)
{
    QTreeWidget::paintEvent(event);
    if (m_target.isEmpty()) return;
    QPainter p(viewport());
    const QColor accent = palette().highlight().color();
    QRect box = viewport()->rect().adjusted(1, 1, -2, -2);
    if (m_row.isValid()) {
        const QRect row = visualRect(m_row);
        box.setTop(row.top()+1);
        box.setBottom(row.bottom()-1);
    }
    QColor tint = accent;
    tint.setAlpha(65);
    p.setBrush(tint);
    p.setPen(QPen(accent, 2));
    p.drawRect(box);
    const int h = fontMetrics().height() + 8;
    // Keep the destination badge away from the highlighted row.
    const int y = m_row.isValid() && box.bottom() > viewport()->height()-h-8 ? 2 : viewport()->height()-h-2;
    const QRect badge(2, y, viewport()->width()-4, h);
    p.fillRect(badge, accent);
    p.setPen(palette().highlightedText().color());
    p.drawText(badge.adjusted(6, 0, -6, 0), Qt::AlignVCenter,
               fontMetrics().elidedText(QStringLiteral("→  ") + m_target, Qt::ElideMiddle, badge.width()-12));
}

} // namespace cubeshell
