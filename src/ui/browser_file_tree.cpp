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
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <utility>

namespace cubeshell {

struct BrowserFileTree::Selection {
    QStringList paths;
    QList<RemoteDragFile> remote;
    QPointer<BrowserFileTree> source;
    quint64 session = 0;
    PreparedExport prepared;

    bool isCurrent() const {
        return remote.isEmpty() || (source && source->m_session == session && source->isEnabled());
    }
    QStringList localPaths() const { return remote.isEmpty() ? paths : prepared.local; }
};

struct BrowserFileTree::RemoteMimeData final : QMimeData {
    Selection selection;
    RemoteMimeData() { setData(QStringLiteral("application/x-cubeshell-remote-files"), "1"); }
};

static QList<QUrl> fileUrls(const QStringList &paths)
{
    QList<QUrl> urls;
    for (const auto &path : paths) urls << QUrl::fromLocalFile(path);
    return urls;
}

BrowserFileTree::BrowserFileTree(QWidget *parent) : QTreeWidget(parent)
{
    i18n::bind(this, [this] {
        setToolTip(QCoreApplication::translate("BrowserFileTree", "跨会话复制：按住文件，悬停目标会话标签，再拖入左侧目录。"));
    });
    setAutoExpandDelay(700);
    setDragDropMode(DragDrop);
    setDefaultDropAction(Qt::CopyAction);
    setDropIndicatorShown(false); // a model insertion line isn't a filesystem destination
    // Some platforms show the context menu during the press.
    connect(this, &QWidget::customContextMenuRequested, this, [this] { m_leftDragArmed = false; });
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
    m_leftDragArmed = event->button() == Qt::LeftButton && event->buttons() == Qt::LeftButton;
#ifdef Q_OS_MACOS
    // A physical Control-click is also a context click on macOS.
    const auto control = QCoreApplication::testAttribute(Qt::AA_MacDontSwapCtrlAndMeta)
        ? Qt::ControlModifier : Qt::MetaModifier;
    if (event->modifiers().testFlag(control))
        m_leftDragArmed = false;
#endif
    QTreeWidget::mousePressEvent(event);
}

void BrowserFileTree::mouseMoveEvent(QMouseEvent *event)
{
    if (event->buttons() != Qt::LeftButton)
        m_leftDragArmed = false;
    if (!m_leftDragArmed && event->buttons() != Qt::NoButton) {
        event->accept();
        return;
    }
    QTreeWidget::mouseMoveEvent(event);
}

void BrowserFileTree::mouseReleaseEvent(QMouseEvent *event)
{
    m_leftDragArmed = false;
    QTreeWidget::mouseReleaseEvent(event);
}

std::unique_ptr<QMimeData> BrowserFileTree::selectionMimeData()
{
    Selection selected;
    QHash<QString, QTreeWidgetItem *> byPath;
    for (auto *item : selectedItems()) {
        const QString path = item->data(0, kPathRole).toString();
        if (!path.isEmpty() && !item->data(0, kIsUpRole).toBool()
            && !item->data(0, kIsPlaceholderRole).toBool()) {
            selected.paths << path;
            byPath.insert(path, item);
        }
    }
    selected.paths = pruneNestedPaths(selected.paths);
    if (selected.paths.isEmpty()) return {};
    if (!downloadSelection) {
        auto mime = std::make_unique<QMimeData>();
        mime->setUrls(fileUrls(selected.paths));
        return mime;
    }

    selected.source = this;
    selected.session = m_session;
    for (const auto &path : std::as_const(selected.paths)) {
        const auto *item = byPath.value(path);
        selected.remote.append({path, item->text(0), item->data(0, kSizeRole).toLongLong(),
                                item->data(0, kIsDirRole).toBool()});
    }
    auto mime = std::make_unique<RemoteMimeData>();
    if (m_prepared.storage && m_prepared.paths == selected.paths) {
        selected.prepared = m_prepared;
        mime->setUrls(fileUrls(m_prepared.local));
    }
    mime->selection = std::move(selected);
    return mime;
}

void BrowserFileTree::clearPreparedExport()
{
    if (!m_prepared.storage) return;
    m_prepared = {};
    if (externalDragReadyChanged) externalDragReadyChanged(false);
}

void BrowserFileTree::prepareExternalDrag()
{
    auto mime = selectionMimeData();
    auto *remote = dynamic_cast<RemoteMimeData *>(mime.get());
    if (!remote || !remote->selection.isCurrent()) return;
    const auto request = ++m_prepareRequest;
    const auto &selection = remote->selection;
    clearPreparedExport();
    downloadSelection(selection.remote, [self = QPointer(this), paths = selection.paths, request]
                      (const QStringList &local, DragFilesLease storage) {
        if (!self || request != self->m_prepareRequest || local.isEmpty() || !storage) return;
        self->m_prepared = {paths, local, std::move(storage)};
        QTimer::singleShot(std::chrono::minutes(2), self, [self, request] {
            if (self->m_prepareRequest == request) self->clearPreparedExport();
        });
        if (self->externalDragReadyChanged) self->externalDragReadyChanged(true);
    });
}

void BrowserFileTree::startDrag(Qt::DropActions)
{
    if (!m_leftDragArmed) return;
    m_leftDragArmed = false;
    auto mime = selectionMimeData();
    if (!mime) return;
    if (auto *remote = dynamic_cast<RemoteMimeData *>(mime.get())) {
        const auto &selection = remote->selection;
        const auto &first = selection.remote.first();
        if (selection.prepared.storage) clearPreparedExport();
        execFileDrag(std::move(mime), first.name, selection.remote.size(), first.isDirectory, selection.prepared.storage);
    } else {
        const auto paths = localFiles(mime.get());
        const QFileInfo first(paths.first());
        execFileDrag(std::move(mime), first.fileName(), paths.size(), first.isDir());
    }
}

void BrowserFileTree::execFileDrag(std::unique_ptr<QMimeData> mime, const QString &name, int count,
                                   bool isDirectory, DragFilesLease lease)
{
    auto *drag = new QDrag(this);
    drag->setMimeData(mime.release());
    const QString label = fontMetrics().elidedText(name, Qt::ElideMiddle, 180)
        + (count > 1 ? QStringLiteral("  +%1").arg(count-1) : QString());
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
    style()->standardIcon(isDirectory ? QStyle::SP_DirIcon : QStyle::SP_FileIcon)
        .paint(&p, QRect(4, 3, h-6, h-6));
    p.setFont(font());
    p.setPen(palette().highlightedText().color());
    p.drawText(QRect(h, 0, size.width()-h, h), Qt::AlignVCenter, label);
    p.end();
    drag->setPixmap(pix);
    drag->setHotSpot(QPoint(0, 0));
    m_receivedByBrowser = false;
    m_dragMime = drag->mimeData();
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
    if (alive) m_dragMime.clear();
}

bool BrowserFileTree::rejectRightButtonDrag(QDropEvent *event)
{
    // External drops can report NoButton after release. Remember a right button
    // seen on entry or while hovering until the next drag enters the tree.
    m_rightButtonDrop |= event->buttons().testFlag(Qt::RightButton);
    if (!m_rightButtonDrop) return false;
    stopAutoScroll();
    clearFeedback();
    event->ignore();
    return true;
}

BrowserFileTree::Selection BrowserFileTree::selectionFrom(const QDropEvent *event)
{
    // A platform plugin can wrap the MIME object. For a drag from our own tree,
    // read the original object. An external MIME marker alone cannot identify a session.
    auto *source = dynamic_cast<BrowserFileTree *>(event->source());
    const QMimeData *mime = source && source->m_dragMime ? source->m_dragMime.data() : event->mimeData();
    if (auto *remote = dynamic_cast<const RemoteMimeData *>(mime)) return remote->selection;
    Selection selected;
    selected.paths = localFiles(mime);
    return selected;
}

bool BrowserFileTree::hasFileSelection(const QDropEvent *event)
{
    const auto files = selectionFrom(event);
    return !files.paths.isEmpty() && files.isCurrent();
}

bool BrowserFileTree::resolve(QDropEvent *event, const Selection &files)
{
    auto *row = itemAt(event->position().toPoint());
    if (row && !row->data(0, kIsDirRole).toBool()) row = row->parent();
    const QString target = row ? row->data(0, kPathRole).toString()
                               : rootDirectory ? rootDirectory() : QString();
    bool ok = isEnabled() && !m_copyPrompt && receiveFiles && !target.isEmpty()
        && !files.paths.isEmpty() && files.isCurrent()
        && event->possibleActions().testFlag(Qt::CopyAction);
    if (ok && (event->source() == this || files.source == this)) {
        for (const auto &path : files.paths) {
            if (path == target || target.startsWith(path + '/')) { ok = false; break; }
        }
    }
    if (ok && canReceive) ok = canReceive(files.localPaths(), target);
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
    m_rightButtonDrop = false;
    if (rejectRightButtonDrag(event)) return;
    const auto files = selectionFrom(event);
    // Accept entering even over an invalid row so the pointer can travel to a valid one.
    if (!resolve(event, files) && !files.paths.isEmpty() && files.isCurrent()
        && event->possibleActions().testFlag(Qt::CopyAction))
        event->accept();
}
void BrowserFileTree::dragMoveEvent(QDragMoveEvent *event)
{
    if (rejectRightButtonDrag(event)) return;
    // Let QTreeView run its native edge scrolling and hover-to-expand timers;
    // its model drop decision is then replaced by the filesystem decision.
    QTreeWidget::dragMoveEvent(event);
    resolve(event, selectionFrom(event));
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
    stopAutoScroll();
    setState(NoState);
    if (rejectRightButtonDrag(event)) return;
    auto files = selectionFrom(event);
    if (!resolve(event, files)) return;
    const QString target = m_target;
    clearFeedback();
    if (files.source) files.source->m_receivedByBrowser = true;
    files.paths = pruneNestedPaths(files.paths);
    confirmCopy(files, target);
}

void BrowserFileTree::confirmCopy(const Selection &files, const QString &target)
{
    Selection pending;
    pending.source = files.source;
    pending.session = files.session;
    pending.prepared.storage = files.prepared.storage;
    const bool remote = !files.remote.isEmpty();
    const bool sameFilesystem = remote ? files.source == this : !downloadSelection;
    QStringList names;
    for (qsizetype i = 0; i < files.paths.size(); ++i) {
        const auto &path = files.paths.at(i);
        const QFileInfo info(path);
        names << (remote ? files.remote.at(i).name : info.fileName());
        if (sameFilesystem && (remote ? info.path() == target : info.dir() == QDir(target))) continue;
        pending.paths << path;
        if (remote) pending.remote << files.remote.at(i);
        if (files.prepared.storage) pending.prepared.local << files.prepared.local.at(i);
    }

    const QString copyText = QCoreApplication::translate("BrowserFileTree", "复制");
    const QString destination = describeDirectory ? describeDirectory(target) : target;
    const QString inPlaceText = QCoreApplication::translate("BrowserFileTree", "已在目标文件夹的项目将保留在原位。");
    const bool allInPlace = pending.paths.isEmpty();
    const QString question = allInPlace ? inPlaceText + '\n' + destination
        : QCoreApplication::translate("BrowserFileTree", "将以下 %1 项复制到此文件夹？\n%2")
              .arg(files.paths.size()).arg(destination);
    auto *box = new QMessageBox(QMessageBox::Question, copyText, question, QMessageBox::Cancel, this);
    m_copyPrompt = box;
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::PlainText);
    QString details = summarizeFileNames(names);
    if (!allInPlace && pending.paths.size() != files.paths.size()) details += "\n\n" + inPlaceText;
    box->setInformativeText(details);
    auto *copy = allInPlace ? box->addButton(QMessageBox::Ok) : box->addButton(copyText, QMessageBox::AcceptRole);
    box->setDefaultButton(QMessageBox::Cancel);
    box->setEscapeButton(QMessageBox::Cancel);
    connect(box, &QDialog::finished, this, [this, box, copy, files = std::move(pending), target](int) {
        if (m_copyPrompt != box) return;
        m_copyPrompt.clear();
        if (box->clickedButton() != copy || files.paths.isEmpty() || !isEnabled() || !files.isCurrent() || !receiveFiles
            || (canReceive && !canReceive(files.localPaths(), target))) return;
        if (files.remote.isEmpty() || files.prepared.storage) {
            receiveFiles(files.localPaths(), target, files.prepared.storage);
            return;
        }
        // Staging can outlive either tab. Bind the write to the receiving session
        // and directory the user saw in the confirmation.
        files.source->downloadSelection(files.remote,
            [dest = QPointer(this), session = m_session, target](const QStringList &paths, DragFilesLease storage) {
                if (dest && dest->m_session == session && dest->isEnabled() && !paths.isEmpty()
                    && dest->receiveFiles && (!dest->canReceive || dest->canReceive(paths, target)))
                    dest->receiveFiles(paths, target, std::move(storage));
            });
    });
    box->open();
}

void BrowserFileTree::invalidateSession()
{
    ++m_session;
    ++m_prepareRequest;
    m_prepared = {};
    if (!m_copyPrompt) return;
    auto *box = m_copyPrompt.data();
    m_copyPrompt.clear();
    box->reject();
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
