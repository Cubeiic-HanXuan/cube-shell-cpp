#include "widgets/LiveUiText.h"
#include "sftp_browser_widget.h"

#include <QApplication>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QTimer>
#include "browser_file_tree.h"
#include "sftp_transfer_panel.h"
#include "util/DesignTokens.h"
#include "util/UiIcons.h"

#include <QAction>
#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QResizeEvent>
#include <QRegularExpression>
#include <QShortcut>
#include <QSizePolicy>
#include <QStyle>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTreeWidgetItemIterator>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

#include "config/GlobalState.h"
#include "ssh/SshClient.h"
#include "ssh/CommandExecutor.h"
#include "ssh/SftpUploaderCore.h"
#include "util/FileUtil.h"
#include "dialogs/CompressDialog.h"
#include "editors/TextEditor.h"
#include "file_browser_common.h"
#include "file_browser_path_bar.h"
#include "file_icons.h"
#include "pane_badge.h"

namespace cubeshell {

// 析构时对每个存活 worker 的最长等待；超时则泄漏其引用对象而非无限阻塞 UI。
static constexpr int kWorkerJoinTimeoutMs = 5000;

// SFTP 目录节点的请求序号。加载状态与占位角色由 file_browser_common.h
// 统一提供，本地树和 SFTP 树使用同一套状态定义。
constexpr int kDirLoadSeqRole = Qt::UserRole + 21;

// 条目角色布局（kPathRole/kIsDirRole/kIsUpRole/kModeRole/kSymlinkTargetRole
// 及排序用的 kSizeRole/kMtimeRole）统一由 file_browser_common.h 提供，
// 与本地文件面板共用同一套，便于 sortFileTree/applyFileFilter 直接读。

// 脚本扩展名 → 解释器（没有可执行位时补在命令前）。
// 这张表同时就是右键菜单「执行脚本」的显示白名单：命中即为脚本文件，一处维护。
// 只收 POSIX 侧脚本类型：远端 SFTP 路径按 '/' 拼接，Windows 远端的 .bat/.ps1
// 连路径形态都不一样，硬塞进来只会拼出跑不了的命令。
static const QHash<QString, QString> &scriptInterpreters()
{
    static const QHash<QString, QString> map = {
        {QStringLiteral("sh"), QStringLiteral("bash")},
        {QStringLiteral("bash"), QStringLiteral("bash")},
        {QStringLiteral("zsh"), QStringLiteral("zsh")},
        {QStringLiteral("ksh"), QStringLiteral("ksh")},
        {QStringLiteral("fish"), QStringLiteral("fish")},
        {QStringLiteral("py"), QStringLiteral("python3")},
        {QStringLiteral("pl"), QStringLiteral("perl")},
        {QStringLiteral("rb"), QStringLiteral("ruby")},
        {QStringLiteral("lua"), QStringLiteral("lua")},
        {QStringLiteral("php"), QStringLiteral("php")},
        {QStringLiteral("js"), QStringLiteral("node")},
    };
    return map;
}

// 文件名 → 扩展名（小写，不含点）；无扩展名或以点结尾返回空串。
// 隐藏文件的前导点不算扩展名分隔符（".sh" 是个没有扩展名的文件，不是脚本）。
static QString scriptExtension(const QString &name)
{
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0 || dot == name.size() - 1)
        return QString();
    return name.mid(dot + 1).toLower();
}

bool SftpBrowserWidget::looksLikeScript(const QString &name, bool isDir)
{
    if (isDir || name.isEmpty())
        return false;
    return scriptInterpreters().contains(scriptExtension(name));
}

QString SftpBrowserWidget::scriptRunCommand(const QString &path, quint32 perm, bool isSymlink)
{
    const QString quoted = FileUtil::shellQuote(path);
    // 符号链接不走"直跑"：链接自身的权限位恒为 rwxrwxrwx，说明不了目标能不能
    // 执行，补上解释器才不会在目标没有 x 位时撞 "Permission denied"。
    if (!isSymlink && (perm & 0111) != 0)
        return quoted;
    const QString interp =
        scriptInterpreters().value(scriptExtension(path.section(QLatin1Char('/'), -1)));
    // 白名单外理论到不了这里（菜单项不显示），兜底直跑而不是拼出半条命令。
    return interp.isEmpty() ? quoted : (interp + QLatin1Char(' ') + quoted);
}

// 文件大小人类可读格式。对应Python: function/util.py::format_file_size
static QString formatFileSize(qint64 bytes)
{
    if (bytes < 1024)
        return QCoreApplication::translate("sftp_browser_widget", "%1 字节").arg(bytes);
    if (bytes < 1024LL * 1024)
        return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 2);
    if (bytes < 1024LL * 1024 * 1024)
        return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 2);
    return QStringLiteral("%1 GB").arg(bytes / (1024.0 * 1024.0 * 1024.0), 0, 'f', 3);
}

// ls 风格权限串（类型位 + rwx 九位），优先取 readdir longname 首列（与远端 ls 完全一致）。
// 对应Python: handle_file_tree_updated 里 item.setText(3, n[0])
static QString permissionText(const SftpFileInfo &e)
{
    const QStringList parts = e.longname.simplified().split(QLatin1Char(' '));
    if (!parts.isEmpty() && parts.first().size() >= 10)
        return parts.first();
    QString s(e.isDirectory() ? QLatin1Char('d')
                              : e.isSymlink() ? QLatin1Char('l') : QLatin1Char('-'));
    static const char bits[] = "rwxrwxrwx";
    for (int i = 0; i < 9; ++i)
        s += (e.mode & (1u << (8 - i))) ? QLatin1Char(bits[i]) : QLatin1Char('-');
    return s;
}

// 所有者/组列：longname 第 3 列为属主名，取不到时退回 uid 数字。
// 对应Python: handle_file_tree_updated 里 item.setText(4, n[3])（仅属主，不含组）
static QString ownerText(const SftpFileInfo &e)
{
    const QStringList parts = e.longname.simplified().split(QLatin1Char(' '));
    if (parts.size() >= 3)
        return parts.at(2);
    return QString::number(e.uid);
}

SftpBrowserWidget::SftpBrowserWidget(QWidget *parent)
    : QWidget(parent)
{
    // 本地/SFTP 共用快捷操作与可编辑面包屑，徽章和筛选仍属于各自面板。
    m_paneBadge = createPaneBadge(this);
    m_pathBar = new FileBrowserPathBar(FileBrowserPathBar::PathKind::Remote, this);
    m_pathEdit = m_pathBar->editor();
    i18n::bind(m_pathEdit, [this] {
        m_pathEdit->setPlaceholderText(m_homeLookupFailed ? tr("请输入远程目录路径") : tr("正在加载用户目录…"));
    });

    // 筛选开关：点击在路径栏下方弹出检索框，再次点击（或检索框里 Esc）收起。
    m_filterBtn = new QToolButton(this);
    m_filterBtn->setIcon(uiicon::icon(uiicon::Icon::Search));
    i18n::bind(m_filterBtn, [this] {
        m_filterBtn->setToolTip(tr("筛选已加载的文件和目录（Ctrl+F）"));
    });
    m_filterBtn->setCheckable(true);
    m_filterBtn->setAutoRaise(true);

    auto *pathBar = new QWidget(this);
    auto *pathLayout = new QHBoxLayout(pathBar);
    pathLayout->setContentsMargins(0, 0, 0, 0);
    pathLayout->setSpacing(4);
    pathLayout->addWidget(m_paneBadge);
    pathLayout->addWidget(m_pathBar, 1);
    pathLayout->addWidget(m_filterBtn);

    // 检索框行（默认隐藏）：输入即筛选所有已加载层级，Enter 定位第一个匹配项。
    m_filterBar = new QWidget(this);
    auto *filterLayout = new QHBoxLayout(m_filterBar);
    filterLayout->setContentsMargins(0, 2, 0, 2);
    filterLayout->setSpacing(4);
    m_filterEdit = new QLineEdit(m_filterBar);
    i18n::bind(m_filterEdit, [this] {
        m_filterEdit->setPlaceholderText(tr("筛选已加载的文件和目录，Enter 定位，Esc 关闭"));
    });
    m_filterEdit->setClearButtonEnabled(true);
    filterLayout->addWidget(m_filterEdit, 1);
    m_filterBar->setVisible(false);

    // 多层级目录树：目录节点首次展开时才请求子项，其他已展开分支保持可见。
    // 双击由 onItemDoubleClicked 自己切换展开态，避免 Qt 默认行为重复切换。
    auto *tree = new BrowserFileTree(this);
    m_tree = tree;
    tree->rootDirectory = [this] { return m_cwd; };
    tree->exportSelection = [this](const QStringList &paths) { prepareDrag(paths); };
    tree->canReceive = [this](const QStringList &, const QString &) {
        return m_uploader && !m_sftpUnavailable && !m_transfers->cancelling();
    };
    tree->receiveFiles = [this](const QStringList &paths, const QString &dir, DragFilesLease lease) {
        return receiveDrop(paths, dir, std::move(lease));
    };
    // 目录确定前禁止右键写操作和拖放，路径栏仍可用于手动导航/重试。
    m_tree->setEnabled(false);
    m_filterBtn->setEnabled(false);
    m_pathBar->setFileActionsEnabled(false);
    m_tree->setColumnCount(5);
    i18n::bind(m_tree, [this] {
        m_tree->setHeaderLabels({tr("文件名"), tr("文件大小"), tr("修改日期"),
                             tr("权限"), tr("所有者/组")});
        if (m_sftpUnavailable && m_tree->topLevelItemCount())
            setUnavailableText(m_tree->topLevelItem(0));
        // Reuse the cached metadata; switching languages must not issue a directory listing.
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
            auto *item = *it;
            const auto size = item->data(0, kSizeRole);
            if (size.isValid())
                item->setText(1, formatFileSize(size.toLongLong()));
            else if (item->data(0, kIsPlaceholderRole).toBool())
                item->setText(0, tr("正在加载…"));
        }
    });
    m_tree->setRootIsDecorated(true);
    m_tree->setIndentation(16);
    m_tree->setExpandsOnDoubleClick(false);
    // 构造时读取全局设置；运行中由 MainWindow 接收设置信号并调 setFontSize。
    setFontSize(GlobalState::instance().sftpListFontSize());
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionMode(QTreeWidget::ExtendedSelection);
    // 列宽可拖动、总宽超出面板时出现水平滚动条。
    // 对应Python: QTreeWidget 默认 Interactive 表头 + header.setSectionsMovable(True)
    m_tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(QHeaderView::Interactive);
    m_tree->header()->setSectionsMovable(true);
    m_tree->setColumnWidth(0, 200);
    m_tree->setColumnWidth(1, 90);
    m_tree->setColumnWidth(2, 130);
    m_tree->setColumnWidth(3, 100);
    m_tree->setColumnWidth(4, 110);
    // 表头排序：不开 QTreeWidget 内建排序（它只比显示文本，"4.00 KB" 会排在
    // "1 GB" 前），改由 sectionClicked 驱动 sortFileTree 按裸值 role 重排，
    // ".." 条目恒置顶；名称列目录在文件前，其余列全列单调混排（见
    // fileTreeSortLess 注释）。指示箭头由我们手动维护。
    // 注意：QHeaderView 的 sectionsClickable 默认是 false（内建排序开启时会被
    // 顺手置 true），自己接管排序必须显式打开，否则点击表头不发 sectionClicked。
    m_tree->header()->setSectionsClickable(true);
    m_tree->header()->setSortIndicatorShown(true);
    m_tree->header()->setSortIndicator(m_sortColumn, m_sortOrder);

    m_transfers = new SftpTransferPanel(this);
    connect(m_transfers, &SftpTransferPanel::taskFinished, this, &SftpBrowserWidget::dragTaskFinished);
    connect(m_transfers, &SftpTransferPanel::cancelRequested, this, &SftpBrowserWidget::cancelTransfers);
    connect(m_transfers, &SftpTransferPanel::retryRequested, this, &SftpBrowserWidget::retryTransfers);
    m_status = new QLabel(this);
    i18n::bind(m_status, [this] { refreshStatusText(); });
    theme::setTone(m_status, theme::Tone::Muted);
    // 长文本（如一整段 SFTP 错误信息）会把 label 的 sizeHint 撑得很宽，
    // 进而撑宽左侧文件面板、挤压右侧终端。水平方向改用 Ignored 策略，
    // 让 label 只占据布局实际分给它的宽度，超出部分省略号截断，
    // 完整内容放进 tooltip（见 setStatusText）。
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_status->setMinimumWidth(0);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(0);
    layout->addWidget(pathBar);
    layout->addWidget(m_filterBar);
    layout->addWidget(m_tree, 1);
    layout->addWidget(m_transfers);
    layout->addWidget(m_status);

    connect(m_pathBar, &FileBrowserPathBar::pathRequested, this, &SftpBrowserWidget::onPathEdited);
    connect(m_pathBar, &FileBrowserPathBar::upRequested, this, &SftpBrowserWidget::goUp);
    connect(m_pathBar, &FileBrowserPathBar::refreshRequested, this, &SftpBrowserWidget::refresh);
    connect(m_pathBar, &FileBrowserPathBar::newFolderRequested, this, &SftpBrowserWidget::mkdir);
    connect(m_pathBar, &FileBrowserPathBar::hiddenFilesToggled, this, &SftpBrowserWidget::applyFilter);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, &SftpBrowserWidget::onItemDoubleClicked);
    connect(m_tree, &QTreeWidget::itemExpanded, this, &SftpBrowserWidget::onItemExpanded);
    connect(m_tree->header(), &QHeaderView::sectionClicked,
            this, &SftpBrowserWidget::onHeaderSectionClicked);

    // 筛选：按钮弹出/收起检索框，输入即筛，回车定位首个匹配。
    connect(m_filterBtn, &QToolButton::toggled, this, &SftpBrowserWidget::setFilterBarVisible);
    connect(m_filterEdit, &QLineEdit::textChanged, this, [this]() { applyFilter(); });
    connect(m_filterEdit, &QLineEdit::returnPressed, this, &SftpBrowserWidget::focusFirstFilterMatch);
    // Ctrl+F 唤起检索框。作用域限定在本面板内（WidgetWithChildren），
    // 避免抢占终端自己的 Ctrl+F 搜索。
    auto *findShortcut = new QShortcut(QKeySequence::Find, this);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, m_filterBtn, &QToolButton::toggle);

    // 右键菜单。对应Python: cube-shell.py::treeRight（已连接分支）
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested,
            this, &SftpBrowserWidget::showContextMenu);

    // 检索框里的 Esc 走 eventFilter（QLineEdit 自身不消化 Esc）。
    m_filterEdit->installEventFilter(this);
    // 树上的键盘操作（F2 / Delete / 回车 / 退格 / F5），见 eventFilter。
    m_tree->installEventFilter(this);
}

SftpBrowserWidget::~SftpBrowserWidget()
{
    releaseClient();
}

void SftpBrowserWidget::releaseClient()
{
    // 先让旧信号/排队回调失效，再停任务。disconnect 不能撤销已投递的信号，
    // 所以各回调还要检查它捕获的这一代关停标志。
    m_shuttingDown->store(true);
    if (m_scanCancel) m_scanCancel->store(true);
    ++m_loadSeq;
    if (m_sftp)
        m_sftp->disconnect(this);
    if (m_uploader)
        m_uploader->disconnect(this);
    if (m_client)
        m_client->shutdownSocket(); // 唤醒旧连接上的阻塞 I/O，不释放 session
    if (m_sftp)
        m_sftp->beginTeardown();

    bool joinTimedOut = false;
    if (m_uploader && !m_uploader->shutdown(kWorkerJoinTimeoutMs, true))
        joinTimedOut = true;
    if (m_sftp && !m_sftp->joinTransferWorkers(kWorkerJoinTimeoutMs))
        joinTimedOut = true;
    for (const QPointer<QThread> &worker : std::as_const(m_workers)) {
        if (worker) {
            worker->quit();
            if (!worker->wait(kWorkerJoinTimeoutMs)) {
                qWarning() << "SftpBrowserWidget: worker thread did not finish within"
                           << kWorkerJoinTimeoutMs << "ms, leaking its referenced objects";
                joinTimedOut = true;
            }
        }
    }
    m_workers.clear();
    if (joinTimedOut) {
        // 极端超时下不能拆掉仍有租约的连接池，也不能释放其裸指针指向的 SSH。
        // 沿用关闭路径的泄漏兜底，但必须把旧连接一并保留，而非仅泄漏 SFTP。
        if (m_sftp)
            m_sftp->setParent(nullptr);
        if (m_uploader)
            m_uploader->setParent(nullptr);
        (void)new std::shared_ptr<SshClient>(m_client);
    } else {
        // 底层 socket 已断，不再向旧会话发送 SFTP shutdown。必须在 m_client
        // 释放前显式删除子对象，不能等 ~QObject（那时成员 shared_ptr 已析构）。
        if (m_sftp)
            m_sftp->abandon();
        delete m_sftp;
        delete m_uploader;
    }
    m_sftp = nullptr;
    m_uploader = nullptr;
    m_client.reset();
    m_activeUploads.clear();
    m_downloadQueue.clear();
    m_currentDownload = -1;
    m_scanCancel.reset();
    m_dragBatch.reset();
    m_uploadedDirectories.clear();
    m_transfers->reset();
    m_pathBar->setFileActionsEnabled(false);
}

// 登记并启动自建 worker 线程：finished 后 deleteLater，QPointer 随删除自动置空；
// 启动前顺手清理登记表中已置空的条目，避免长期会话下无限增长。
void SftpBrowserWidget::startWorker(QThread *worker)
{
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    m_workers.removeAll(QPointer<QThread>());
    m_workers.append(QPointer<QThread>(worker));
    worker->start();
}

void SftpBrowserWidget::setClient(std::shared_ptr<SshClient> client)
{
    if (client == m_client)
        return;
    releaseClient();
    m_client = std::move(client);
    m_shuttingDown = std::make_shared<std::atomic<bool>>(false);
    m_sftpUnavailable = false;
    setEnabled(bool(m_client));
    if (!m_client) {
        setStatusText({QT_TR_NOOP("连接已断开")});
        return;
    }
    const auto connection = m_shuttingDown;
    SshClient *raw = m_client.get();
    if (!m_sftp) {
        m_sftp = new SftpClient(raw, this);
        const auto current = [this, connection](const QString &path) {
            return !connection->load() && m_currentDownload >= 0
                && m_transfers->task(m_currentDownload).kind == SftpTransferPanel::Download
                && m_transfers->task(m_currentDownload).remote == path;
        };
        connect(m_sftp, &SftpClient::downloadStarted, this,
                [this, current](const QString &path, qint64 offset, qint64 size) {
            if (current(path)) m_transfers->started(m_currentDownload, offset, size);
        });
        connect(m_sftp, &SftpClient::transferProgress, this,
                [this, current](const QString &path, qint64 done, qint64 size) {
            if (current(path)) m_transfers->progress(m_currentDownload, done, size);
        });
        connect(m_sftp, &SftpClient::transferFinished, this,
                [this, current](const QString &path, bool ok, const QString &error) {
            if (!current(path)) return;
            const bool cancelled = m_transfers->cancelling() || error == QLatin1String("cancelled");
            const auto state = ok ? SftpTransferPanel::Succeeded
                : cancelled ? SftpTransferPanel::Cancelled : SftpTransferPanel::Failed;
            if (ok && m_transfers->task(m_currentDownload).temporaryExport
                && !QFile::rename(m_dragBatch->storage->filePath(QStringLiteral("incoming-%1").arg(m_currentDownload)), m_transfers->task(m_currentDownload).local)) {
                m_transfers->finish(m_currentDownload, SftpTransferPanel::Failed, tr("无法拖出：%1").arg(path));
            } else {
                m_transfers->finish(m_currentDownload, state, state == SftpTransferPanel::Failed ? error : QString());
            }
            m_currentDownload = -1;
            dispatchNextDownload();
        });
        connect(m_sftp, &SftpClient::operationFailed, this, [this, connection](const QString &op, const QString &, const QString &msg) {
            if (connection->load())
                return;
            setStatusText({QT_TR_NOOP("%1 失败：%2"), op, msg});
        });
    }
    if (!m_uploader) {
        // 分片上传核心（进度信号已在内部回投到本线程，按工程约定仍显式 QueuedConnection）。
        // 对应Python: core/uploader/sftp_uploader_core.py 的进度信号接线
        m_uploader = new SftpUploaderCore(raw, this);
        connect(m_uploader, &SftpUploaderCore::uploadStarted, this,
                [this, connection](const QString &key, const QString &, qint64 size, qint64 offset) {
            if (!connection->load() && m_activeUploads.contains(key))
                m_transfers->started(m_activeUploads.value(key), offset, size);
        }, Qt::QueuedConnection);
        connect(m_uploader, &SftpUploaderCore::progressChanged, this,
                [this, connection](const QString &key, qint64 done, qint64 size) {
            if (!connection->load() && m_activeUploads.contains(key))
                m_transfers->progress(m_activeUploads.value(key), done, size);
        }, Qt::QueuedConnection);
        connect(m_uploader, &SftpUploaderCore::uploadCompleted, this,
                [this, connection](const QString &key, const QString &) {
            if (connection->load()) return;
            if (m_activeUploads.contains(key))
                m_transfers->finish(m_activeUploads.take(key), SftpTransferPanel::Succeeded);
            m_uploadedDirectories.insert(key.section('/', 0, -2));
            if (m_activeUploads.isEmpty()) refreshUploadedDirectories();
        }, Qt::QueuedConnection);
        connect(m_uploader, &SftpUploaderCore::uploadFailed, this,
                [this, connection](const QString &key, const QString &, const QString &error, bool wasCancelled) {
            if (!connection->load() && m_activeUploads.contains(key)) {
                const bool cancelled = m_transfers->cancelling() || wasCancelled;
                m_transfers->finish(m_activeUploads.take(key), cancelled ? SftpTransferPanel::Cancelled
                    : SftpTransferPanel::Failed, cancelled ? QString() : error);
                if (m_activeUploads.isEmpty()) refreshUploadedDirectories();
            }
        }, Qt::QueuedConnection);
    }
    // 后台预建并行传输连接：每条要走完整 SSH 握手，等用户点上传时再建
    // 会把握手成本压在首次传输上（高延迟链路上足以让并行反而更慢）。
    m_uploader->prewarmConnections();
    // 首次连接 m_cwd 为空：工作线程先解析 SFTP 登录目录，再一次性展示。
    // 显式指定路径或重连时已有 m_cwd，直接恢复它，不重新定位到用户目录。
    loadPath(m_cwd, LoadReason::Initial);
}

QString SftpBrowserWidget::joinPath(const QString &dir, const QString &name)
{
    if (dir == QLatin1String("/"))
        return QLatin1String("/") + name;
    return dir + QLatin1Char('/') + name;
}

// 对应Python: downloadFile 对 is_dir 的过滤（目录不进下载队列）
void SftpBrowserWidget::partitionDownloadSelection(
    const QList<QPair<QString, bool>> &selected, QStringList &files, QStringList &dirs)
{
    files.clear();
    dirs.clear();
    for (const auto &entry : selected) {
        if (entry.first.isEmpty())
            continue;
        (entry.second ? dirs : files).append(entry.first);
    }
}

QString SftpBrowserWidget::downloadTargetPath(const QString &dir, const QString &remotePath)
{
    const QString name = QFileInfo(remotePath).fileName();
    if (dir.endsWith(QLatin1Char('/')))
        return dir + name;
    return dir + QLatin1Char('/') + name;
}

// 对应Python: cube-shell.py::_on_cwd_changed（路径没变则不刷新）
void SftpBrowserWidget::setCurrentPath(const QString &path)
{
    QString clean = path;
    while (clean.size() > 1 && clean.endsWith(QLatin1Char('/')))
        clean.chop(1);
    if (clean.isEmpty())
        clean = QStringLiteral("/");
    if (!m_sftp) {
        // 连接尚未就绪：记下路径，setClient 时作为初始目录加载。
        m_cwd = clean;
        m_pathBar->setPath(clean);
        return;
    }
    if (clean == m_cwd)
        return;
    // 已判定该通道不提供文件系统：终端每换一次目录都去试一遍只会白费往返，
    // 还会把说明行刷掉又刷回来。
    if (m_sftpUnavailable)
        return;
    // CwdSync：终端 cwd 与 SFTP 通道未必是同一命名空间，失败不弹错误。
    loadPath(clean, LoadReason::CwdSync);
}

void SftpBrowserWidget::setFontSize(int pointSize)
{
    setFileTreeFontSize(m_tree, pointSize);
}

// 刷新路径栏左侧的分屏徽章。单分屏时隐藏，完整信息走 tooltip。
void SftpBrowserWidget::setPaneIndicator(int paneNumber, int totalPanes,
                                         const QString &tabTitle)
{
    updatePaneBadge(m_paneBadge, paneNumber, totalPanes, tabTitle);
}

void SftpBrowserWidget::setStatusText(i18n::Message message)
{
    m_statusMessage = std::move(message);
    refreshStatusText();
}

void SftpBrowserWidget::refreshStatusText()
{
    const QString text = m_statusMessage.render(staticMetaObject);
    // 按当前可用宽度做省略号截断；完整文本放 tooltip，鼠标悬停可看全。
    // 布局尚未给出宽度（构造初期）时先放全文，随后 resizeEvent 会按实际宽度截断。
    const int w = m_status->width();
    m_status->setText(w > 0 ? m_status->fontMetrics().elidedText(text, Qt::ElideMiddle, w)
                            : text);
    m_status->setToolTip(text);
}

void SftpBrowserWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // 面板宽度变化（拖动分栏等）后按新宽度重新截断状态栏文本。
    if (m_status)
        refreshStatusText();
}

void SftpBrowserWidget::loadPath(const QString &path, LoadReason reason, bool preserveTree)
{
    if (!m_sftp)
        return;
    // 关键：不在此处清空树、也不改路径栏。网络等待期间旧目录内容与路径栏
    // 保持一致（均为 m_cwd），依赖 m_cwd 的操作（新建/上传等）不会被误导；
    // 数据就绪后由 populate() 在挂起重绘的状态下一次性原子替换，消除“先空后满”的闪烁。
    // 对应Python: refreshDirs/handle_file_tree_updated（新数据就绪前不动旧树）
    const bool resolveHome = path.isEmpty();
    setStatusText(resolveHome ? i18n::Message{QT_TR_NOOP("正在加载用户目录…")} : i18n::Message{QT_TR_NOOP("正在加载 %1 …"), path});

    // 陈旧响应防护：每次加载递增序号，回调只接受最新一次请求的结果，
    // 防止快速连续切换根目录时乱序返回的旧数据覆盖新目录。
    const quint64 seq = ++m_loadSeq;

    // Fetch on a worker thread (listdirAttr is blocking under the session lock).
    SftpClient *sftp = m_sftp;
    const auto connection = m_shuttingDown;
    QPointer<SftpBrowserWidget> self(this);
    QThread *worker = QThread::create([this, self, sftp, path, seq, reason, preserveTree,
                                       resolveHome, connection]() {
        SshError err;
        const QString targetPath = resolveHome ? sftp->realpath(QStringLiteral("."), err) : path;
        SftpFileInfoList entries;
        if (!targetPath.isEmpty() && !connection->load())
            entries = sftp->listdirAttr(targetPath, err);
        const QString errMsg = err.message;
        if (connection->load() || !self)
            return;
        // 回主线程渲染（与 editSelected/decompressSelected 同款接线）。
        QMetaObject::invokeMethod(self, [this, path = targetPath, seq, reason, preserveTree,
                                        resolveHome, entries, errMsg, connection]() {
            if (connection->load() || seq != m_loadSeq) // 换连接或已有更新的请求
                return;
            if (entries.isEmpty() && !errMsg.isEmpty()) {
                if (resolveHome) {
                    // 初始目录失败时允许刷新/手动输入路径，不隐式加载并展示 "/"。
                    setStatusText({QT_TR_NOOP("无法加载用户目录：%1"), errMsg});
                    m_pathBar->setPath(m_cwd);
                    m_homeLookupFailed = true;
                    m_pathEdit->setPlaceholderText(tr("请输入远程目录路径"));
                    return;
                }
                if (reason == LoadReason::UserRequested) {
                    // 用户主动去的地方去不了，必须说清楚：旧树原样保留，路径栏
                    // 回退到 m_cwd（手输无效路径时残留的错误文本会破坏
                    // “路径栏 == m_cwd == 树内容”不变量），状态栏给出目标路径
                    // 与失败原因，避免误认旧内容为目标目录。
                    setStatusText({QT_TR_NOOP("加载 %1 失败：%2"), path, errMsg});
                    m_pathBar->setPath(m_cwd);
                    return;
                }
                // 推测性加载（终端 cwd 联动 / 首次加载）失败：这是我们替用户猜的，
                // 不能弹错误。终端 cwd 与 SFTP 通道可能不是同一个命名空间——
                // 跳板机代理、chroot 过的 sftp 子系统都会这样。
                qInfo("SFTP: 推测性加载 %s 失败（%s），退回根目录",
                      qPrintable(path), qPrintable(errMsg));
                m_pathBar->setPath(m_cwd);
                // 退回根目录，让面板落到一个可用的位置，而不是留着陈旧空树。
                // 已经在试根目录了就别再递归，直接判定这条通道没有文件系统。
                if (path != QLatin1String("/")) {
                    loadPath(QStringLiteral("/"), LoadReason::Initial);
                    return;
                }
                if (m_bastionProxied) {
                    // 树里放的不再是任何目录的内容，路径栏跟着落到刚探测过的根
                    // 目录（此处 path 恒为 "/"），否则会停在探测失败的旧路径上，
                    // 破坏“路径栏 == m_cwd == 树内容”不变量。
                    m_cwd = path;
                    m_pathBar->setPath(m_cwd);
                    showUnavailableNotice();
                } else
                    setStatusText({QT_TR_NOOP("无法列出目录：%1"), errMsg});
                return;
            }
            // 代理端连根目录都是空的 ⇒ 它不提供资产文件系统，给出准确说明，
            // 而不是让用户对着一棵空树猜。
            if (sftpLooksUnavailable(m_bastionProxied, path, int(entries.size()))) {
                m_cwd = path;
                m_pathBar->setPath(m_cwd);
                showUnavailableNotice();
                return;
            }
            // 成功后才一次性提交：保证任意时刻路径栏 == m_cwd == 树内容所属目录
            m_sftpUnavailable = false;
            // 换了目录就清掉旧筛选词（留在原样会让用户误以为新目录是空的）；
            // 同目录刷新（path == m_cwd）保留筛选，populate 会重应用。
            if (path != m_cwd && !m_filterEdit->text().isEmpty())
                m_filterEdit->clear();
            const bool preserveLoadedTree = preserveTree && path == m_cwd;
            m_cwd = path;
            m_pathBar->setPath(m_cwd);
            populate(path, entries, preserveLoadedTree);
        }, Qt::QueuedConnection);
    });
    startWorker(worker);
}

// 只在 path 为根时判定：非根路径列不出来可能只是权限或路径不存在。
bool SftpBrowserWidget::sftpLooksUnavailable(bool bastionProxied, const QString &path,
                                             int entryCount)
{
    return bastionProxied && path == QLatin1String("/") && entryCount == 0;
}

// 对应Python: cube-shell.py::_on_file_tree_unavailable
void SftpBrowserWidget::setUnavailableText(QTreeWidgetItem *item)
{
    item->setText(0, tr("此连接经 JumpServer 代理，代理端未提供 SFTP 文件浏览。"
                        "文件传输请在 JumpServer 网页端进行。"));
}

void SftpBrowserWidget::showUnavailableNotice()
{
    m_sftpUnavailable = true;
    m_tree->setEnabled(true);
    // 没有文件系统可给：筛选无意义，入口禁掉并收起检索框（说明行不该被筛选藏掉）。
    m_filterEdit->clear();
    m_filterBtn->setChecked(false);
    m_filterBtn->setEnabled(false);
    m_pathBar->setFileActionsEnabled(false);
    m_tree->setUpdatesEnabled(false);
    m_tree->clear();
    // 一行不可选中的说明，占位在原本列目录的地方（Python 侧是 add_line_edit）。
    auto *item = new QTreeWidgetItem(m_tree);
    item->setFirstColumnSpanned(true);
    setUnavailableText(item);
    item->setFlags(Qt::NoItemFlags);   // 不可选中/不可双击，避免当成目录点进去
    m_tree->setUpdatesEnabled(true);
    setStatusText({QT_TR_NOOP("已连接 · SFTP 不可用")});
}

// 写操作闸门：不可用态下统一给说明，别让用户逐个撞 libssh2 原始错误。
bool SftpBrowserWidget::blockedByUnavailable(const QString &title)
{
    if (!m_sftpUnavailable)
        return false;
    QMessageBox::information(this, title,
                             tr("此连接经 JumpServer 代理，代理端未提供 SFTP 文件传输。"
                                "请在 JumpServer 网页端进行文件传输。"));
    return true;
}

// 渲染根目录。preserveTree=true 时按名称更新顶层条目，保留各目录已加载的
// 子孙与展开状态；切换根目录则仍一次性替换整棵树，避免旧数据闪烁。
void SftpBrowserWidget::populate(const QString &path, const SftpFileInfoList &entries,
                                 bool preserveTree)
{
    m_tree->setUpdatesEnabled(false);

    if (!preserveTree) {
        m_tree->clear();
        // ".." 只出现在树根，用于把整棵树切换到上级目录；展开树内节点不再
        // 改变根目录，因此子目录里不需要重复的 ".." 行。
        if (path != QLatin1String("/")) {
            QString up = path.section(QLatin1Char('/'), 0, -2);
            if (up.isEmpty())
                up = QStringLiteral("/");
            auto *upItem = new QTreeWidgetItem(m_tree);
            upItem->setText(0, QStringLiteral(".."));
            upItem->setIcon(0, iconForFile(QString(), true));
            upItem->setData(0, kPathRole, up);
            upItem->setData(0, kIsDirRole, true);
            upItem->setData(0, kIsUpRole, true);
        }
    }

    populateDirectory(nullptr, path, entries);
    // 排序与筛选跨刷新保持，递归应用到所有已经加载的目录。
    sortFileTree(m_tree, m_sortColumn, m_sortOrder);
    applyFilter();
    // 成功列出目录 ⇒ 通道可用，开放文件操作与筛选。
    m_tree->setEnabled(true);
    m_filterBtn->setEnabled(true);
    m_pathBar->setFileActionsEnabled(true);
    m_tree->setUpdatesEnabled(true);
}

// 填充某一层的直接子项。刷新时复用同名同类型节点，已加载子树不会被清掉；
// 新目录先挂一个不可选占位子项，QTreeWidget 因而立即显示展开箭头。
void SftpBrowserWidget::populateDirectory(QTreeWidgetItem *parent, const QString &path,
                                          const SftpFileInfoList &entries)
{
    QHash<QString, QTreeWidgetItem *> existing;
    const int oldCount = parent ? parent->childCount() : m_tree->topLevelItemCount();
    for (int i = oldCount - 1; i >= 0; --i) {
        QTreeWidgetItem *item = parent ? parent->child(i) : m_tree->topLevelItem(i);
        if (item->data(0, kIsUpRole).toBool())
            continue;
        if (item->data(0, kIsPlaceholderRole).toBool()
            || item->data(0, kPathRole).toString().isEmpty()) {
            delete item;
            continue;
        }
        existing.insert(item->text(0), item);
    }

    for (const SftpFileInfo &e : entries) {
        QTreeWidgetItem *item = existing.take(e.filename);
        if (item && item->data(0, kIsDirRole).toBool() != e.isDirectory()) {
            delete item; // 远端条目换了类型，旧子树不能沿用
            item = nullptr;
        }
        const bool isNew = !item;
        if (!item)
            item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);

        const QString fullPath = joinPath(path, e.filename);
        item->setText(0, e.filename);
        // 目录也展示大小（4096 → "4.00 KB"），与 Python 侧 ls 一致
        item->setText(1, formatFileSize(e.size));
        item->setText(2, QDateTime::fromSecsSinceEpoch(e.mtime).toString(QStringLiteral("yyyy-MM-dd HH:mm")));
        item->setText(3, permissionText(e));
        item->setText(4, ownerText(e));
        item->setData(0, kPathRole, fullPath);
        item->setData(0, kIsDirRole, e.isDirectory());
        item->setData(0, kIsHiddenRole, e.filename.startsWith(QLatin1Char('.')));
        item->setData(0, kModeRole, e.permissions());
        item->setData(0, kSymlinkTargetRole, e.symlinkTarget);
        // 排序用裸值：显示列是格式化文本，直接比字符串会把 "1 GB" 排到 "4.00 KB" 前。
        item->setData(0, kSizeRole, e.size);
        item->setData(0, kMtimeRole, e.mtime);
        item->setIcon(0, iconForFile(e.filename, e.isDirectory(), e.isSymlink(), e.mode));

        if (e.isDirectory()) {
            if (isNew)
                item->setData(0, kChildrenStateRole, ChildrenNotLoaded);
            const int state = item->data(0, kChildrenStateRole).toInt();
            if (state != ChildrenLoaded && item->childCount() == 0) {
                auto *placeholder = new QTreeWidgetItem(item);
                placeholder->setText(0, tr("正在加载…"));
                placeholder->setData(0, kIsPlaceholderRole, true);
                placeholder->setFlags(Qt::NoItemFlags);
            }
        }
    }
    // 远端已经不存在的条目连同其子树一起移除。
    for (QTreeWidgetItem *item : std::as_const(existing))
        delete item;
}

QTreeWidgetItem *SftpBrowserWidget::findDirectoryItem(const QString &path) const
{
    QTreeWidgetItemIterator it(m_tree);
    while (*it) {
        QTreeWidgetItem *item = *it;
        if (!item->data(0, kIsUpRole).toBool()
            && item->data(0, kIsDirRole).toBool()
            && item->data(0, kPathRole).toString() == path)
            return item;
        ++it;
    }
    return nullptr;
}

// 文件操作的目标目录：选中目录就是该目录，选中文件就是其父目录；
// 空白或 ".." 仍回落到路径栏所示的树根目录。
QString SftpBrowserWidget::currentDirectoryPath() const
{
    const QTreeWidgetItem *item = m_tree->currentItem();
    if (!item || item->data(0, kIsUpRole).toBool())
        return m_cwd;
    const QString path = item->data(0, kPathRole).toString();
    if (path.isEmpty())
        return item->parent() ? item->parent()->data(0, kPathRole).toString() : m_cwd;
    if (item->data(0, kIsDirRole).toBool())
        return path;
    QString parent = path.section(QLatin1Char('/'), 0, -2);
    return parent.isEmpty() ? QStringLiteral("/") : parent;
}

// 展开目录的独立懒加载请求。不能复用根目录的“只接受最后一次请求”策略：
// 树里允许同时有多个目录在加载，每个节点只淘汰自己的旧请求。
void SftpBrowserWidget::loadChildren(QTreeWidgetItem *item, bool force)
{
    if (!item || !m_sftp || item->data(0, kIsUpRole).toBool()
        || !item->data(0, kIsDirRole).toBool())
        return;
    const int oldState = item->data(0, kChildrenStateRole).toInt();
    if (oldState == ChildrenLoading || (!force && oldState == ChildrenLoaded))
        return;

    const bool hadLoadedChildren = oldState == ChildrenLoaded;
    const QString path = item->data(0, kPathRole).toString();
    const quint64 seq = ++m_dirLoadSeq;
    item->setData(0, kDirLoadSeqRole, seq);
    item->setData(0, kChildrenStateRole, ChildrenLoading);
    setStatusText({QT_TR_NOOP("正在加载 %1 …"), path});

    SftpClient *sftp = m_sftp;
    const auto connection = m_shuttingDown;
    QPointer<SftpBrowserWidget> self(this);
    QThread *worker = QThread::create([this, self, sftp, path, seq,
                                       hadLoadedChildren, connection]() {
        SshError err;
        const SftpFileInfoList entries = sftp->listdirAttr(path, err);
        const QString errMsg = err.message;
        if (connection->load() || !self)
            return;
        QMetaObject::invokeMethod(self, [this, path, seq, hadLoadedChildren,
                                         entries, errMsg, connection]() {
            if (connection->load())
                return;
            // 不直接捕获 QTreeWidgetItem：刷新/换根可能已把它删除。结果回来后
            // 按完整路径找当前节点，再核对节点上的请求序号。
            QTreeWidgetItem *target = findDirectoryItem(path);
            if (!target || target->data(0, kDirLoadSeqRole).toULongLong() != seq)
                return;
            target->setData(0, kDirLoadSeqRole, qulonglong(0));
            if (entries.isEmpty() && !errMsg.isEmpty()) {
                target->setData(0, kChildrenStateRole,
                                hadLoadedChildren ? ChildrenLoaded : ChildrenNotLoaded);
                if (!hadLoadedChildren)
                    target->setExpanded(false); // 保留占位子项，下次展开可重试
                setStatusText({QT_TR_NOOP("加载 %1 失败：%2"), path, errMsg});
                return;
            }
            populateDirectory(target, path, entries);
            target->setData(0, kChildrenStateRole, ChildrenLoaded);
            sortFileTree(m_tree, m_sortColumn, m_sortOrder);
            applyFilter();
        }, Qt::QueuedConnection);
    });
    startWorker(worker);
}

void SftpBrowserWidget::onItemExpanded(QTreeWidgetItem *item)
{
    if (item && item->data(0, kIsDirRole).toBool()
        && item->data(0, kChildrenStateRole).toInt() == ChildrenNotLoaded)
        loadChildren(item);
}

void SftpBrowserWidget::onItemDoubleClicked(QTreeWidgetItem *item, int)
{
    if (!item)
        return;
    if (item->data(0, kIsUpRole).toBool()) {
        loadPath(item->data(0, kPathRole).toString());
        return;
    }
    if (!item->data(0, kIsDirRole).toBool())
        return;
    m_tree->setCurrentItem(item);
    const bool expand = !item->isExpanded();
    item->setExpanded(expand); // itemExpanded 会在首次展开时启动懒加载
    if (expand && item->data(0, kChildrenStateRole).toInt()
            == ChildrenNotLoaded)
        loadChildren(item);
}

void SftpBrowserWidget::goUp()
{
    if (m_cwd.isEmpty() || m_cwd == QLatin1String("/"))
        return;
    QString up = m_cwd.section(QLatin1Char('/'), 0, -2);
    if (up.isEmpty())
        up = QStringLiteral("/");
    loadPath(up);
}

void SftpBrowserWidget::refresh()
{
    QTreeWidgetItem *item = m_tree->currentItem();
    if (item && !item->data(0, kIsUpRole).toBool()) {
        QTreeWidgetItem *directory = item->data(0, kIsDirRole).toBool()
            ? item : item->parent();
        if (directory) {
            loadChildren(directory, true);
            return;
        }
    }
    // 当前项位于顶层：刷新树根，但保留已加载/展开的分支。
    loadPath(m_cwd, LoadReason::UserRequested, true);
}

void SftpBrowserWidget::onPathEdited(const QString &path)
{
    if (path.isEmpty())
        refresh();
    else
        loadPath(path);
}

// 表头点击：同列再点切换升降序，换列从升序开始（文件管理器惯例）。
void SftpBrowserWidget::onHeaderSectionClicked(int logical)
{
    if (logical == m_sortColumn) {
        m_sortOrder = (m_sortOrder == Qt::AscendingOrder) ? Qt::DescendingOrder
                                                          : Qt::AscendingOrder;
    } else {
        m_sortColumn = logical;
        m_sortOrder = Qt::AscendingOrder;
    }
    m_tree->header()->setSortIndicator(m_sortColumn, m_sortOrder);
    sortFileTree(m_tree, m_sortColumn, m_sortOrder);
}

void SftpBrowserWidget::setFilterBarVisible(bool on)
{
    m_filterBar->setVisible(on);
    if (on) {
        m_filterEdit->setFocus();
        m_filterEdit->selectAll();
    } else {
        // 收起即还原完整列表；text 为空时 clear 不发 textChanged，手动补一次。
        if (!m_filterEdit->text().isEmpty())
            m_filterEdit->clear();
        else
            applyFilter();
        m_tree->setFocus();
    }
}

void SftpBrowserWidget::applyFilter()
{
    if (m_sftpUnavailable)
        return;
    const QString needle = m_filterEdit->text().trimmed();
    const int visible = applyFileFilter(m_tree, m_filterEdit->text(), m_pathBar->showsHiddenFiles());
    // 有筛选词时状态栏报匹配数；清空后还原成目录条目计数。
    if (!needle.isEmpty())
        setStatusText({QT_TR_NOOP("%1 · 匹配 %2 项"), m_cwd, QString::number(visible)});
    else {
        int entries = 0;
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
            const auto *item = m_tree->topLevelItem(i);
            entries += !item->isHidden() && !item->data(0, kIsUpRole).toBool();
        }
        setStatusText({QT_TR_NOOP("%1 · %2 项"), m_cwd, QString::number(entries)});
    }
}

// 回车定位：在所有已加载层级中选中第一个可见匹配项，展开其祖先并滚动到
// 该节点；随后把焦点还给树，用户可直接用方向键继续移动。
void SftpBrowserWidget::focusFirstFilterMatch()
{
    const QString needle = m_filterEdit->text().trimmed();
    QTreeWidgetItemIterator it(m_tree);
    while (*it) {
        QTreeWidgetItem *item = *it;
        if (!item->isHidden() && !item->data(0, kIsUpRole).toBool()
            && !item->data(0, kIsPlaceholderRole).toBool()
            && fileMatchesFilter(item->text(0), needle)) {
            for (QTreeWidgetItem *p = item->parent(); p; p = p->parent())
                p->setExpanded(true);
            m_tree->setCurrentItem(item);
            m_tree->scrollToItem(item);
            m_tree->setFocus();
            return;
        }
        ++it;
    }
}

QString SftpBrowserWidget::selectedRemotePath() const
{
    QTreeWidgetItem *item = m_tree->currentItem();
    // ".." 不参与针对选中项的操作（删除/重命名/下载等）。
    if (!item || item->data(0, kIsUpRole).toBool())
        return QString();
    return item->data(0, kPathRole).toString();
}

// 批量选中项的远端路径。对应本地侧 LocalFileBrowserWidget::selectedPaths。
QStringList SftpBrowserWidget::selectedRemotePaths() const
{
    QStringList paths;
    const QList<QTreeWidgetItem *> items = m_tree->selectedItems();
    for (QTreeWidgetItem *item : items) {
        if (item->data(0, kIsUpRole).toBool())
            continue;
        const QString p = item->data(0, kPathRole).toString();
        if (!p.isEmpty())
            paths.append(p);
    }
    return paths;
}

void SftpBrowserWidget::mkdir()
{
    if (blockedByUnavailable(tr("创建文件夹")))
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("创建文件夹"), tr("文件夹名称："),
                                               QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    const QString path = joinPath(currentDirectoryPath(), name.trimmed());
    SshError err;
    // Quick op; run directly (short under the lock).
    if (m_sftp->mkdir(path, 0755, &err))
        refresh();
    else
        QMessageBox::warning(this, tr("创建文件夹"), err.message);
}

// 删除：支持批量（多选时逐个递归删除）。对应Python: remove（批量 + 确认框）
void SftpBrowserWidget::removeSelected()
{
    const QStringList paths = selectedRemotePaths();
    if (paths.isEmpty())
        return;
    // 多选可能横跨多个已展开目录；删除后逐个刷新这些父目录，而不是刷新
    // 可能已经消失的选中目录自身。
    QStringList refreshPaths;
    const QList<QTreeWidgetItem *> selectedItems = m_tree->selectedItems();
    for (QTreeWidgetItem *item : selectedItems) {
        if (item->data(0, kIsUpRole).toBool())
            continue;
        QTreeWidgetItem *parent = item->parent();
        const QString parentPath = parent ? parent->data(0, kPathRole).toString() : m_cwd;
        if (!refreshPaths.contains(parentPath))
            refreshPaths.append(parentPath);
    }
    // 单项沿用原文案（含完整路径），多项时给出数量与文件名清单。
    QString prompt;
    if (paths.size() == 1) {
        prompt = tr("确定要递归删除 %1 吗？").arg(paths.first());
    } else {
        QStringList names;
        for (const QString &p : paths)
            names.append(p.section(QLatin1Char('/'), -1));
        prompt = tr("确定要递归删除选中的 %1 项吗？\n\n%2")
                     .arg(paths.size())
                     .arg(names.join(QLatin1Char('\n')));
    }
    if (QMessageBox::question(this, tr("删除"), prompt) != QMessageBox::Yes)
        return;
    SftpClient *sftp = m_sftp;
    // 整批在同一 worker 里顺序删除：SftpClient 内部串行化 libssh2，
    // 并发多线程删除无收益且会争锁。失败项收集后一次性汇报。
    QThread *worker = QThread::create([sftp, paths]() {
        QStringList failed;
        for (const QString &path : paths) {
            SshError err;
            if (!sftp->removeRecursive(path, &err))
                failed.append(path.section(QLatin1Char('/'), -1));
        }
        if (!failed.isEmpty()) {
            const QString msg = failed.join(QStringLiteral(", "));
            QMetaObject::invokeMethod(sftp, [sftp, msg]() {
                emit sftp->operationFailed(QStringLiteral("remove"), QString(), msg);
            }, Qt::QueuedConnection);
        }
    });
    const auto connection = m_shuttingDown;
    connect(worker, &QThread::finished, this, [this, connection, refreshPaths]() {
        if (connection->load())
            return;
        for (const QString &path : refreshPaths) {
            if (path == m_cwd) {
                loadPath(m_cwd, LoadReason::UserRequested, true);
            } else if (QTreeWidgetItem *directory = findDirectoryItem(path)) {
                loadChildren(directory, true);
            }
        }
    });
    startWorker(worker);
}

void SftpBrowserWidget::uploadFiles()
{
    if (!m_uploader)
        return;
    if (blockedByUnavailable(tr("上传文件")))
        return;
    if (m_transfers->cancelling()) return;
    const auto connection = m_shuttingDown;
    const QString targetDir = currentDirectoryPath();
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("上传文件"));
    if (connection->load() || m_transfers->cancelling()) return;
    for (const QString &local : files)
        enqueueUpload(local, joinPath(targetDir, QFileInfo(local).fileName()));
}

// 单个上传任务入队：进度记账 + 分发到 SftpUploaderCore 线程池。
// 分片上传（断点续传）；fileId 用远端路径。多文件会被线程池并行分发到不同
// 传输连接，单个大文件还会再拆成多条流并行 —— 见 SftpTransferPool.h。
// 对应Python: sftp_uploader_core.py::upload_file
void SftpBrowserWidget::enqueueUpload(const QString &local, const QString &remote, DragFilesLease lease)
{
    if (!m_uploader || m_transfers->cancelling()) return;
    submitUpload(m_transfers->add(SftpTransferPanel::Upload, local, remote, QFileInfo(local).size(), false, std::move(lease)));
}

void SftpBrowserWidget::submitUpload(int id)
{
    const auto &t = m_transfers->task(id);
    if (m_activeUploads.contains(t.remote)) {
        m_transfers->finish(id, SftpTransferPanel::Failed, tr("同一远端目标已有上传任务，请在其结束后重试"));
        return;
    }
    m_activeUploads.insert(t.remote, id);
    m_uploader->uploadFile(t.remote, t.local, t.remote);
}

bool SftpBrowserWidget::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == m_filterEdit && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        // Esc：收起检索框并还原列表（清空由 setFilterBarVisible 负责）。
        if (ke->key() == Qt::Key_Escape) {
            m_filterBtn->setChecked(false);
            return true;
        }
    }
    // 键盘操作：此前只有 Ctrl+F，其余全靠右键菜单。
    //   F2 重命名 · Delete / Ctrl+退格（macOS 为 ⌘⌫）删除 · 回车 = 双击
    //   退格 回上级 · F5 刷新
    // 删除沿用 removeSelected 自带的确认框，键盘不会绕过确认。
    if (obj == m_tree && event->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(event);
        const Qt::KeyboardModifiers mods =
            ke->modifiers() & ~(Qt::KeypadModifier | Qt::GroupSwitchModifier);
        const bool plain = mods == Qt::NoModifier;
        switch (ke->key()) {
        case Qt::Key_F2:
            if (plain) { renameSelected(); return true; }
            break;
        case Qt::Key_F5:
            if (plain) { refresh(); return true; }
            break;
        case Qt::Key_Delete:
            if (plain) { removeSelected(); return true; }
            break;
        case Qt::Key_Backspace:
            if (mods == Qt::ControlModifier) { removeSelected(); return true; }
            if (plain) { goUp(); return true; }
            break;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (plain && m_tree->currentItem()) {
                onItemDoubleClicked(m_tree->currentItem(), 0);
                return true;
            }
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(obj, event);
}

QString SftpBrowserWidget::dropTargetDir(const QString &itemPath, bool itemIsDir,
                                         const QString &cwd)
{
    // 落在目录条目上进该目录；".." 条目的 kPathRole 即上级路径，天然覆盖。
    return itemIsDir ? itemPath : cwd;
}

QList<QPair<QString, QString>>
SftpBrowserWidget::collectUploadTasks(const QString &targetDir, const QStringList &localPaths,
                                      QStringList *emptyDirs)
{
    // 目标目录去掉尾斜杠（根 "/" 除外），免得 joinPath 拼出 "//name"。
    QString base = targetDir;
    while (base.size() > 1 && base.endsWith(QLatin1Char('/')))
        base.chop(1);
    QList<QPair<QString, QString>> tasks;
    for (const QString &local : localPaths) {
        if (local.isEmpty())
            continue;
        const QFileInfo info(local);
        if (info.isDir()) {
            // 文件夹递归：远端 = 目标目录 + 顶层文件夹名 + 相对路径，
            // 保留目录结构；远端父目录由 SftpUploaderCore 上传时自动补建。
            const QString topName = info.fileName();
            const QString basePath = info.absoluteFilePath();
            const QString remoteRoot = joinPath(base, topName);
            QSet<QString> leaves{remoteRoot};
            QDirIterator it(basePath, QDir::Dirs | QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot
                                | QDir::NoSymLinks, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString filePath = it.next();
                const QString rel = QDir(basePath).relativeFilePath(filePath);
                const QString remote = joinPath(remoteRoot, rel);
                leaves.remove(remote.section('/', 0, -2));
                if (it.fileInfo().isDir()) leaves.insert(remote);
                else tasks.append({filePath, remote});
            }
            if (emptyDirs) *emptyDirs += leaves.values();
        } else if (info.isFile()) {
            tasks.append({info.absoluteFilePath(), joinPath(base, info.fileName())});
        }
    }
    return tasks;
}

// Refresh the directory actually written to, not whichever row happens to be selected.
void SftpBrowserWidget::refreshUploadedDirectories()
{
    const auto directories = std::exchange(m_uploadedDirectories, {});
    for (const auto &dir : directories) {
        if ((dir.isEmpty() ? QStringLiteral("/") : dir) == m_cwd)
            loadPath(m_cwd, LoadReason::UserRequested, true);
        else if (auto *row = findDirectoryItem(dir)) loadChildren(row, true);
    }
}

bool SftpBrowserWidget::receiveDrop(const QStringList &paths, const QString &target, DragFilesLease lease)
{
    if (!m_uploader || m_sftpUnavailable || m_transfers->cancelling()) return false;
    // Snapshot the destination and the session before doing filesystem I/O. A user
    // can change tabs, navigate or reconnect while a large dropped directory is scanned.
    const auto connection = m_shuttingDown;
    SftpClient *sftp = m_sftp;
    startWorker(QThread::create([this, paths, target, lease, connection, sftp] {
        QStringList empty, conflicts;
        SshError error;
        QSet<QString> names;
        for (const auto &entry : sftp->listdirAttr(target, error)) names.insert(entry.filename);
        QStringList sources;
        for (const auto &path : pruneNestedPaths(paths)) {
            const QString name = QFileInfo(path).fileName();
            if (names.contains(name)) conflicts << name;
            else if (!name.isEmpty()) sources << path;
            names.insert(name);
        }
        const auto tasks = error.message.isEmpty() ? collectUploadTasks(target, sources, &empty)
                                                   : QList<QPair<QString, QString>>{};
        if (connection->load()) return;
        QMetaObject::invokeMethod(this, [this, target, lease, connection, tasks, empty, conflicts, error] {
            if (connection->load() || m_transfers->cancelling()) return;
            if (!error.message.isEmpty()) {
                setStatusText({QT_TR_NOOP("%1 失败：%2"), tr("上传文件"), error.message});
                return;
            }
            if (!conflicts.isEmpty()) {
                // Dragging is always a copy. Do not silently truncate an existing remote
                // file or merge into an existing directory (which might be a symlink).
                auto *notice = new QMessageBox(QMessageBox::Information, tr("上传文件"),
                    tr("已跳过目标位置的同名项：%1").arg(summarizeFileNames(conflicts)), QMessageBox::Ok, this);
                notice->setTextFormat(Qt::PlainText);
                notice->setAttribute(Qt::WA_DeleteOnClose);
                notice->open();
            }
            if (tasks.isEmpty() && empty.isEmpty()) {
                if (conflicts.isEmpty()) setStatusText({QT_TR_NOOP("没有可上传的文件")});
                return;
            }
            m_uploadedDirectories.insert(target);
            for (const auto &task : tasks) enqueueUpload(task.first, task.second, lease);
            for (const auto &dir : empty)
                m_downloadQueue.enqueue(m_transfers->add(SftpTransferPanel::UploadDirectory, {}, dir, 0));
            dispatchNextDownload();
        }, Qt::QueuedConnection);
    }));
    return true;
}

// Never project a remote filename containing path components onto the local filesystem.
static bool safeLocalName(const QString &name)
{
    if (name.isEmpty() || name == "." || name == ".." || name.contains('/') || name.contains(QChar::Null)) return false;
#ifdef Q_OS_WIN
    if (name.contains('\\') || name.contains(':') || name.endsWith('.') || name.endsWith(' ')) return false;
    static const QRegularExpression device(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\\.|$)"),
                                            QRegularExpression::CaseInsensitiveOption);
    if (device.match(name).hasMatch()) return false;
#endif
    return true;
}

void SftpBrowserWidget::prepareDrag(const QStringList &paths)
{
    if (!m_sftp || m_sftpUnavailable || m_transfers->cancelling() || paths.isEmpty()) return;
    auto *tree = static_cast<BrowserFileTree *>(m_tree);
    if (m_dragBatch && !m_dragBatch->pending.isEmpty()) return;
    if (m_dragBatch && m_dragBatch->remote == paths && !m_dragBatch->failed) {
        sendPreparedDrag();
        return;
    }
    auto batch = std::make_shared<DragBatch>();
    batch->remote = paths;
    batch->gesture = tree->gesture();
    batch->storage = BrowserFileTree::newExportDirectory();
    if (!batch->storage || !batch->storage->isValid()) {
        setStatusText({QT_TR_NOOP("无法拖出：%1"), QStandardPaths::writableLocation(QStandardPaths::CacheLocation)});
        return;
    }
    QHash<QString, QTreeWidgetItem *> selection;
    for (auto *item : tree->selectedItems()) selection.insert(item->data(0, kPathRole).toString(), item);
    for (const auto &path : paths) {
        auto *item = selection.value(path);
        // Trust the entry name, not a basename sliced off an untrusted server path.
        const QString name = item ? item->text(0) : QString();
        const QString dir = batch->storage->filePath(QString::number(batch->local.size()));
        if (!safeLocalName(name) || !QDir().mkdir(dir)) {
            setStatusText({QT_TR_NOOP("无法拖出：%1"), path});
            return;
        }
        batch->local << QDir(dir).filePath(name);
    }
    m_dragBatch = batch;
    for (int i = 0; i < paths.size(); ++i) {
        auto *row = selection.value(paths[i]);
        enqueueDownload(paths[i], batch->local[i], row->data(0, kSizeRole).toLongLong(),
                        row->data(0, kIsDirRole).toBool(), true);
    }
    setStatusText({QT_TR_NOOP("正在准备拖出文件，可在传输面板取消…")});
    dispatchNextDownload();
}

void SftpBrowserWidget::dragTaskFinished(int id)
{
    auto batch = m_dragBatch;
    if (!batch || !batch->pending.remove(id)) return;
    if (m_transfers->task(id).state != SftpTransferPanel::Succeeded) batch->failed = true;
    if (!batch->pending.isEmpty()) return;
    if (batch->failed) {
        setStatusText({QT_TR_NOOP("未拖出文件，请查看传输详情")});
        m_dragBatch.reset();
        return;
    }
    // Do not enter the native drag loop inside a transfer-finished signal; let the
    // queue advance first. If the user released the button, the next drag reuses the batch.
    QTimer::singleShot(0, this, [this, batch] {
        if (m_dragBatch != batch) return;
        auto *tree = static_cast<BrowserFileTree *>(m_tree);
        if (isVisible() && tree->gesture() == batch->gesture && QApplication::mouseButtons().testFlag(Qt::LeftButton))
            sendPreparedDrag();
        else {
            setStatusText({QT_TR_NOOP("文件已就绪，再次拖动即可复制")});
            // Only reuse the snapshot for the immediate retry, not a drag hours later.
            std::weak_ptr<DragBatch> ready = batch;
            QTimer::singleShot(std::chrono::minutes(2), this, [this, ready] {
                if (m_dragBatch && ready.lock() == m_dragBatch) {
                    m_dragBatch.reset();
                    applyFilter();
                }
            });
        }
    });
}

void SftpBrowserWidget::sendPreparedDrag()
{
    const auto batch = std::exchange(m_dragBatch, {});
    applyFilter();
    static_cast<BrowserFileTree *>(m_tree)->dragFiles(batch->local, batch->storage);
}

// 下载：支持批量。单选文件保持"另存为"行为不变；多选时选目标文件夹，
// 入队后串行逐文件下载（队列语义见 .h 的 m_downloadQueue 注释）。
// 对应Python: downloadFile（多选时逐个下载到所选目录）
void SftpBrowserWidget::downloadSelected()
{
    if (!m_sftp || m_transfers->cancelling()) return;
    const auto connection = m_shuttingDown;
    QList<QPair<QString, bool>> selected;
    QHash<QString, qint64> sizes;
    for (auto *item : m_tree->selectedItems()) {
        const QString path = item->data(0, kPathRole).toString();
        if (path.isEmpty() || item->data(0, kIsUpRole).toBool()) continue;
        selected.append({path, item->data(0, kIsDirRole).toBool()});
        sizes.insert(path, item->data(0, kSizeRole).toLongLong());
    }
    QStringList files, dirs;
    partitionDownloadSelection(selected, files, dirs);
    if (files.isEmpty() && dirs.isEmpty()) return;
    const bool single = files.size() == 1 && dirs.isEmpty();
    const QString dest = single
        ? QFileDialog::getSaveFileName(this, tr("另存为"), QFileInfo(files.first()).fileName())
        : QFileDialog::getExistingDirectory(this, tr("选择保存文件夹"), {},
                                            QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (dest.isEmpty() || connection->load() || m_transfers->cancelling()) return;
    // 先扫描再下载，拿到整批分母再显示百分比。新操作追加，不丢弃在传队列。
    for (const auto &dir : dirs)
        enqueueDownload(dir, downloadTargetPath(dest, dir), 0, true);
    for (const auto &file : files)
        enqueueDownload(file, single ? dest : downloadTargetPath(dest, file), sizes.value(file));
    dispatchNextDownload();
}

void SftpBrowserWidget::enqueueDownload(const QString &remote, const QString &local, qint64 size, bool directory, bool dragExport)
{
    const int id = m_transfers->add(directory ? SftpTransferPanel::Scan : SftpTransferPanel::Download,
                                    local, remote, size, dragExport);
    if (dragExport) m_dragBatch->pending.insert(id);
    m_downloadQueue.enqueue(id);
}

void SftpBrowserWidget::dispatchNextDownload()
{
    if (!m_sftp || m_currentDownload >= 0 || m_downloadQueue.isEmpty()) return;
    m_currentDownload = m_downloadQueue.dequeue();
    const auto &t = m_transfers->task(m_currentDownload);
    m_transfers->started(m_currentDownload, 0, t.total);
    if (t.kind == SftpTransferPanel::Scan || t.kind == SftpTransferPanel::UploadDirectory) scanDirectory(m_currentDownload);
    else if (t.temporaryExport) {
        // Keep resumable .part/.meta sidecars outside the exported directory; legal
        // sibling names like report.part must not collide with transfer bookkeeping.
        m_sftp->download(t.remote, m_dragBatch->storage->filePath(QStringLiteral("incoming-%1").arg(m_currentDownload)));
    } else m_sftp->download(t.remote, t.local);
}

void SftpBrowserWidget::scanDirectory(int id)
{
    const auto task = m_transfers->task(id);
    const auto connection = m_shuttingDown;
    auto cancel = m_scanCancel = std::make_shared<std::atomic<bool>>(false);
    SftpClient *sftp = m_sftp;
    QPointer<SftpBrowserWidget> self(this);
    startWorker(QThread::create([self, sftp, task, id, connection, cancel] {
        QList<DownloadTask> files;
        if (task.kind == SftpTransferPanel::UploadDirectory) {
            SshError error;
            SftpFileInfo info;
            if (!cancel->load() && (!sftp->mkdirP(task.remote, 0777, &error)
                    || !sftp->stat(task.remote, info, error) || !info.isDirectory()))
                files.append({task.remote, {}, 0, error.message.isEmpty() ? task.remote : error.message});
        } else collectDownloadRecursive(sftp, task.remote, task.local, files, *cancel);
        if (connection->load() || !self) return;
        QMetaObject::invokeMethod(self, [self, id, files = std::move(files), connection, cancel] {
            if (connection->load()) return;
            auto *panel = self->m_transfers;
            QString rootError;
            if (!cancel->load()) {
                for (const auto &file : files) {
                    if (file.scanError.isEmpty()) {
                        self->enqueueDownload(file.remote, file.local, file.size, false, panel->task(id).temporaryExport);
                    } else if (file.remote == panel->task(id).remote) {
                        rootError = file.scanError;
                    } else {
                        // 只重试列举失败的子目录，不会重新下载成功的兄弟分支。
                        const bool staged = panel->task(id).temporaryExport;
                        int child = panel->add(SftpTransferPanel::Scan, file.local, file.remote, 0, staged);
                        if (staged) self->m_dragBatch->pending.insert(child);
                        panel->finish(child, SftpTransferPanel::Failed, file.scanError);
                    }
                }
            }
            panel->finish(id, cancel->load() ? SftpTransferPanel::Cancelled :
                rootError.isEmpty() ? SftpTransferPanel::Succeeded : SftpTransferPanel::Failed, rootError);
            if (panel->task(id).kind == SftpTransferPanel::UploadDirectory && rootError.isEmpty()) {
                // A deep empty leaf may have created intermediate directories too.
                QString path = panel->task(id).remote;
                while (path.contains('/')) {
                    path = path.section('/', 0, -2);
                    self->m_uploadedDirectories.insert(path);
                }
                if (self->m_activeUploads.isEmpty()) self->refreshUploadedDirectories();
            }
            self->m_scanCancel.reset();
            self->m_currentDownload = -1;
            self->dispatchNextDownload();
        }, Qt::QueuedConnection);
    }));
}

void SftpBrowserWidget::collectDownloadRecursive(SftpClient *sftp, const QString &remoteDir,
                                                 const QString &localDir, QList<DownloadTask> &out,
                                                 const std::atomic<bool> &cancel)
{
    if (cancel.load()) return;
    if (!QDir().mkpath(localDir)) {
        out.append({remoteDir, localDir, 0, tr("无法创建本地目录 %1").arg(localDir)});
        return;
    }
    SshError e;
    const auto entries = sftp->listdirAttr(remoteDir, e);
    if (!e.message.isEmpty()) {
        out.append({remoteDir, localDir, 0, e.message});
        return;
    }
    for (const auto &info : entries) {
        if (cancel.load()) return;
        if (!safeLocalName(info.filename)) {
            out.append({remoteDir, localDir, 0, tr("无法拖出：%1").arg(info.filename)});
            continue;
        }
        if (info.isSymlink()) continue;
        const QString remote = joinPath(remoteDir, info.filename);
        const QString local = localDir + QLatin1Char('/') + info.filename;
        if (info.isDirectory()) collectDownloadRecursive(sftp, remote, local, out, cancel);
        else out.append({remote, local, info.size, {}});
    }
}

void SftpBrowserWidget::retryTransfers(const QList<int> &ids)
{
    if (!m_sftp || !m_uploader || m_transfers->cancelling()) return;
    for (int id : ids) {
        if (!m_transfers->requeue(id)) continue;
        if (m_transfers->task(id).kind == SftpTransferPanel::Upload) submitUpload(id);
        else m_downloadQueue.enqueue(id);
    }
    dispatchNextDownload();
}

void SftpBrowserWidget::cancelTransfers()
{
    while (!m_downloadQueue.isEmpty())
        m_transfers->finish(m_downloadQueue.dequeue(), SftpTransferPanel::Cancelled);
    if (m_scanCancel) m_scanCancel->store(true);
    else if (m_currentDownload >= 0 && m_sftp) m_sftp->cancelTransfer();
    if (m_uploader) {
        for (const auto &key : m_activeUploads.keys()) m_uploader->cancelUpload(key);
    }
}

// 右键菜单：与 Python 已连接分支逐字对齐（项目、顺序、分隔线）。
// 对应Python: cube-shell.py::treeRight elif self.isConnected 分支
void SftpBrowserWidget::showContextMenu(const QPoint &pos)
{
    if (!m_sftp)
        return;
    // 右键定位当前项，但不能破坏既有多选：setCurrentItem 的单参重载在
    // ExtendedSelection 下等价于 ClearAndSelect，会把批量选中的文件全部取消。
    // 点在已选中项上时用 NoUpdate 只移动 current、保留整个选区（与系统文件
    // 管理器一致）；点在未选中项上才重设选择为该项。
    QTreeWidgetItem *clicked = m_tree->itemAt(pos);
    if (clicked && clicked->data(0, kIsPlaceholderRole).toBool())
        return;
    if (clicked) {
        if (clicked->isSelected())
            m_tree->setCurrentItem(clicked, 0, QItemSelectionModel::NoUpdate);
        else
            m_tree->setCurrentItem(clicked);
    }

    QMenu menu(this);
    // 图标与文字的间距样式与 Python 侧一致
    menu.setStyleSheet(QStringLiteral(
        "QMenu::item { padding-left: 5px; }"
        "QMenu::icon { padding-right: 0px; }"));
    // macOS 默认隐藏菜单图标，需逐项 setIconVisibleInMenu(true)。
    // 对应Python: 每个 QAction 均调用 setIconVisibleInMenu(True)
    const auto addItem = [this, &menu](const QString &icon, const QString &text,
                                       void (SftpBrowserWidget::*slot)()) {
        QAction *act = menu.addAction(QIcon(icon), text, this, slot);
        act->setIconVisibleInMenu(true);
        return act;
    };
    addItem(QStringLiteral(":/Download.svg"), tr("下载文件"), &SftpBrowserWidget::downloadSelected);
    addItem(QStringLiteral(":/Upload.svg"), tr("上传文件"), &SftpBrowserWidget::uploadFiles);
    addItem(QStringLiteral(":/Edit.svg"), tr("编辑文本"), &SftpBrowserWidget::editSelected);
    // 「执行脚本」只在右键点到的那个条目是脚本文件时出现（目录、普通文件、
    // ".." 行都不显示）。刻意不放在首项：首项是"下载文件"，用户对菜单第一项
    // 有肌肉记忆，把"真的会在远端跑起来"的动作摆那儿容易误触。
    if (clicked && !clicked->data(0, kIsUpRole).toBool()
        && looksLikeScript(clicked->text(0), clicked->data(0, kIsDirRole).toBool()))
        addItem(QStringLiteral(":/icons8-exec-48.svg"), tr("执行脚本"),
                &SftpBrowserWidget::runScriptSelected);
    addItem(QStringLiteral(":/createdirector.svg"), tr("创建文件夹"), &SftpBrowserWidget::mkdir);
    addItem(QStringLiteral(":/createfile.svg"), tr("创建文件"), &SftpBrowserWidget::createFileHere);
    addItem(QStringLiteral(":/refresh.svg"), tr("刷新"), &SftpBrowserWidget::refresh);
    addItem(QStringLiteral(":/permissions-48.svg"), tr("权限"), &SftpBrowserWidget::showPermissions);
    menu.addSeparator();
    addItem(QStringLiteral(":/remove.svg"), tr("删除"), &SftpBrowserWidget::removeSelected);
    addItem(QStringLiteral(":/icons-rename-48.svg"), tr("重命名"), &SftpBrowserWidget::renameSelected);
    menu.addSeparator();
    addItem(QStringLiteral(":/icons-unzip-48.svg"), tr("解压"), &SftpBrowserWidget::decompressSelected);
    addItem(QStringLiteral(":/icons8-zip-48.svg"), tr("新建压缩"), &SftpBrowserWidget::compressSelected);
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

// 创建空文件。对应Python: cube-shell.py::createFile（sftp.file(path,'w') 空写）
void SftpBrowserWidget::createFileHere()
{
    if (!m_sftp)
        return;
    if (blockedByUnavailable(tr("创建文件")))
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("创建文件"), tr("文件名字:"),
                                               QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    const QString path = joinPath(currentDirectoryPath(), name.trimmed());
    SshError err;
    if (m_sftp->writeFile(path, QByteArray(), err))
        refresh();
    else
        QMessageBox::warning(this, tr("创建文件"), err.message);
}

// 权限对话框：用户/分组/其他 × R/W/X 九个复选框 → chmod。
// 对应Python: cube-shell.py::show_auth + Auth.ok_auth（ui/auth.py）
void SftpBrowserWidget::showPermissions()
{
    QTreeWidgetItem *item = m_tree->currentItem();
    const QString path = selectedRemotePath();
    if (path.isEmpty() || !item || !m_sftp)
        return;
    const quint32 perm = item->data(0, kModeRole).toUInt();

    QDialog dlg(this);
    dlg.setWindowTitle(tr("权限设置"));
    auto *grid = new QGridLayout;
    const QStringList rows = {tr("用户"), tr("分组"), tr("其他")};
    const QStringList cols = {QStringLiteral("R"), QStringLiteral("W"), QStringLiteral("X")};
    QVector<QCheckBox *> boxes;   // 顺序：rwxrwxrwx（高位在前）
    for (int r = 0; r < 3; ++r) {
        grid->addWidget(new QLabel(rows[r], &dlg), r, 0);
        for (int c = 0; c < 3; ++c) {
            auto *box = new QCheckBox(cols[c], &dlg);
            const int bit = 8 - (r * 3 + c);   // 8..0
            box->setChecked(perm & (1u << bit));
            grid->addWidget(box, r, c + 1);
            boxes.append(box);
        }
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto *layout = new QVBoxLayout(&dlg);
    layout->addLayout(grid);
    layout->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return;

    // 对应Python: util.symbolic_to_octal 后 chmod
    int mode = 0;
    for (int i = 0; i < boxes.size(); ++i)
        if (boxes[i]->isChecked())
            mode |= 1 << (8 - i);
    SshError err;
    if (m_sftp->chmod(path, mode, &err)) {
        // 权限列属于父目录中的该条目；刷新目录自身只会更新子项，更新不了它。
        QTreeWidgetItem *parent = m_tree->currentItem()
            ? m_tree->currentItem()->parent() : nullptr;
        if (parent)
            loadChildren(parent, true);
        else
            loadPath(m_cwd, LoadReason::UserRequested, true);
    } else
        QMessageBox::warning(this, tr("权限设置"), err.message);
}

// 远端解压：按后缀选择 unzip/tar 在远端执行。
// 对应Python: cube-shell.py::unzip → core/compressor.py::DecompressThread
void SftpBrowserWidget::decompressSelected()
{
    const QString path = selectedRemotePath();
    if (path.isEmpty() || !m_client)
        return;

    const QString targetDir = currentDirectoryPath();
    QString cmd;
    if (path.endsWith(QLatin1String(".zip")))
        cmd = QStringLiteral("unzip -o '%1' -d '%2'").arg(path, targetDir);
    else if (path.endsWith(QLatin1String(".tar.gz")) || path.endsWith(QLatin1String(".tgz")))
        cmd = QStringLiteral("tar -xzvf '%1' -C '%2'").arg(path, targetDir);
    else if (path.endsWith(QLatin1String(".tar")))
        cmd = QStringLiteral("tar -xvf '%1' -C '%2'").arg(path, targetDir);
    else {
        QMessageBox::warning(this, tr("解压"),
                             tr("不支持的压缩格式：%1").arg(path.section(QLatin1Char('/'), -1)));
        return;
    }

    setStatusText({QT_TR_NOOP("正在解压...")});
    SshClient *client = m_client.get();
    // 关停标志以共享指针捕获：析构置位后 runCommand 在下一轮读循环退出，
    // 且超时泄漏的线程读到的标志仍有效。
    auto shuttingDown = m_shuttingDown;
    QPointer<SftpBrowserWidget> self(this);
    QThread *worker = QThread::create([this, self, client, cmd, shuttingDown]() {
        const ExecResult res = CommandExecutor::runCommand(client, cmd, false, 120000, {},
                                                           shuttingDown.get());
        if (shuttingDown->load() || !self)
            return;   // 关停中：this 可能已析构，不再回投
        const bool ok = res.ok() && res.exitCode == 0;
        const QString msg = ok ? QString() : (res.errorMessage.isEmpty() ? res.stderrText : res.errorMessage);
        QMetaObject::invokeMethod(self, [this, ok, msg, shuttingDown]() {
            if (shuttingDown->load())
                return;
            setStatusText(ok ? i18n::Message{QT_TR_NOOP("解压任务已完成")} : i18n::Message{QT_TR_NOOP("解压失败：%1"), msg});
            if (ok)
                refresh();
        }, Qt::QueuedConnection);
    });
    startWorker(worker);
}

// 「执行脚本」：拼出命令行交给本会话的终端执行（接线见 SshSessionTab）。
// 与解压/压缩走 CommandExecutor 不同——脚本可能跑很久、可能要交互、可能要
// Ctrl-C，这些只有在真终端里才成立，所以这里只负责把命令递出去。
void SftpBrowserWidget::runScriptSelected()
{
    QTreeWidgetItem *item = m_tree->currentItem();
    const QString path = selectedRemotePath();
    if (!item || path.isEmpty())
        return;
    // 菜单项本就只在脚本上显示，这里再校验一次：防守住后续可能新增的入口
    // （快捷键、工具栏）把非脚本也送去执行。
    if (!looksLikeScript(item->text(0), item->data(0, kIsDirRole).toBool()))
        return;
    // 符号链接判定取权限列首字符：kModeRole 只存了 mode & 07777，类型位没留下；
    // 权限列由 permissionText() 生成（优先用远端 ls 的 longname 首列），
    // 是本面板对条目类型的既有事实来源。
    const bool isSymlink = item->text(3).startsWith(QLatin1Char('l'));
    const QString cmd = scriptRunCommand(path, item->data(0, kModeRole).toUInt(), isSymlink);
    emit terminalCommandRequested(cmd);
    setStatusText({QT_TR_NOOP("已在终端执行：%1"), cmd});
}

// 对应Python: cube-shell.py::rename_file
void SftpBrowserWidget::renameSelected()
{
    const QString path = selectedRemotePath();
    if (path.isEmpty())
        return;
    const QString oldName = path.section(QLatin1Char('/'), -1);
    bool ok = false;
    const QString newName = QInputDialog::getText(this, tr("重命名"), tr("新名称："),
                                                  QLineEdit::Normal, oldName, &ok);
    if (!ok || newName.trimmed().isEmpty() || newName == oldName)
        return;
    const QString dir = path.section(QLatin1Char('/'), 0, -2);
    SshError err;
    if (m_sftp->rename(path, joinPath(dir.isEmpty() ? QStringLiteral("/") : dir, newName.trimmed()), &err)) {
        // 目录自身可能被重命名，不能再用旧路径刷新它；刷新其父目录。
        QTreeWidgetItem *parent = m_tree->currentItem()
            ? m_tree->currentItem()->parent() : nullptr;
        if (parent)
            loadChildren(parent, true);
        else
            loadPath(m_cwd, LoadReason::UserRequested, true);
    } else
        QMessageBox::warning(this, tr("重命名"), err.message);
}

// 远程文件编辑：读取 → TextEditor → 保存回写。
// 对应Python: cube-shell.py::edit_file + text_editor 保存回调
void SftpBrowserWidget::editSelected()
{
    const QString remote = selectedRemotePath();
    if (remote.isEmpty() || !m_sftp)
        return;
    QTreeWidgetItem *item = m_tree->currentItem();
    if (item && item->data(0, kIsDirRole).toBool())
        return;

    setStatusText({QT_TR_NOOP("正在打开 %1 …"), remote});
    SftpClient *sftp = m_sftp;
    const auto connection = m_shuttingDown;
    QPointer<SftpBrowserWidget> self(this);
    QThread *worker = QThread::create([this, self, sftp, remote, connection]() {
        SshError err;
        const QByteArray data = sftp->readFile(remote, err);
        const QString errMsg = err.message;
        if (connection->load() || !self)
            return;
        // 回主线程开编辑器（跨线程 → QueuedConnection）。
        QMetaObject::invokeMethod(self, [this, remote, data, errMsg, connection]() {
            if (connection->load())
                return;
            if (!errMsg.isEmpty()) {
                setStatusText({QT_TR_NOOP("打开失败：%1"), errMsg});
                return;
            }
            setStatusText(m_cwd);
            auto *editor = new TextEditor(nullptr);
            editor->setAttribute(Qt::WA_DeleteOnClose);
            editor->setFileLabel(remote);
            editor->setPlainText(QString::fromUtf8(data));
            QPointer<TextEditor> editorGuard(editor);
            connect(editor, &TextEditor::saveRequested, this,
                    [this, editorGuard, remote](const QString &content) {
                        SftpClient *sftp = m_sftp;
                        if (!sftp) {
                            if (editorGuard)
                                editorGuard->notifySaveFailed(tr("连接已断开"));
                            return;
                        }
                        const QByteArray bytes = content.toUtf8();
                        const auto connection = m_shuttingDown;
                        QPointer<SftpBrowserWidget> self(this);
                        QThread *w = QThread::create(
                            [this, self, editorGuard, sftp, remote, bytes, content, connection]() {
                                SshError err;
                                const bool ok = sftp->writeFile(remote, bytes, err);
                                const QString msg = err.message;
                                if (connection->load() || !self)
                                    return;
                                QMetaObject::invokeMethod(
                                    self,
                                    [this, editorGuard, remote, content, ok, msg, connection]() {
                                        if (connection->load())
                                            return;
                                        setStatusText(ok ? i18n::Message{QT_TR_NOOP("已保存：%1"), remote}
                                                         : i18n::Message{QT_TR_NOOP("保存失败：%1"), msg});
                                        // 编辑器可能在后台 I/O 期间被销毁，QPointer 防止悬空回调。
                                        // content 用于识别写回期间是否又产生了新修改。
                                        if (editorGuard) {
                                            if (ok)
                                                editorGuard->notifySaveSucceeded(content);
                                            else
                                                editorGuard->notifySaveFailed(msg);
                                        }
                                    },
                                    Qt::QueuedConnection);
                            });
                        startWorker(w);
                    });
            editor->show();
        }, Qt::QueuedConnection);
    });
    startWorker(worker);
}

// 远端压缩：tar/zip 命令在远端执行。对应Python: cube-shell.py::compress_file
void SftpBrowserWidget::compressSelected()
{
    const QString path = selectedRemotePath();
    if (path.isEmpty() || !m_client)
        return;
    const QString baseName = path.section(QLatin1Char('/'), -1);

    CompressDialog dlg(this, baseName);
    if (dlg.exec() != QDialog::Accepted)
        return;

    const QString dir = currentDirectoryPath();
    QString cmd;
    if (dlg.format() == QLatin1String(".zip"))
        cmd = QStringLiteral("cd '%1' && zip -r '%2' '%3'").arg(dir, dlg.fileName(), baseName);
    else
        cmd = QStringLiteral("tar -czf '%1' -C '%2' '%3'")
                  .arg(joinPath(dir, dlg.fileName()), dir, baseName);

    setStatusText({QT_TR_NOOP("正在压缩 %1 …"), baseName});
    SshClient *client = m_client.get();
    // 阻塞执行（无信号，线程安全的静态入口）；关停标志接线同 decompressSelected。
    auto shuttingDown = m_shuttingDown;
    QPointer<SftpBrowserWidget> self(this);
    QThread *worker = QThread::create([this, self, client, cmd, shuttingDown]() {
        const ExecResult res = CommandExecutor::runCommand(client, cmd, false, 120000, {},
                                                           shuttingDown.get());
        if (shuttingDown->load() || !self)
            return;   // 关停中：this 可能已析构，不再回投
        const bool ok = res.ok() && res.exitCode == 0;
        const QString msg = ok ? QString() : (res.errorMessage.isEmpty() ? res.stderrText : res.errorMessage);
        QMetaObject::invokeMethod(self, [this, ok, msg, shuttingDown]() {
            if (shuttingDown->load())
                return;
            setStatusText(ok ? i18n::Message{QT_TR_NOOP("压缩完成")} : i18n::Message{QT_TR_NOOP("压缩失败：%1"), msg});
            if (ok)
                refresh();
        }, Qt::QueuedConnection);
    });
    startWorker(worker);
}

} // namespace cubeshell
