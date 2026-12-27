#include "widgets/LiveUiText.h"
#include "local_file_browser_widget.h"
#include "file_browser_path_bar.h"
#include "util/UiIcons.h"

#include <QCoreApplication>

#include "config/GlobalState.h"
#include "file_browser_common.h"
#include "browser_file_tree.h"
#include "file_icons.h"
#include "pane_badge.h"
#include "util/FileUtil.h"
#include "dialogs/CompressDialog.h"
#include "editors/TextEditor.h"

#include <QAction>
#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#ifndef CUBESHELL_PLATFORM_OHOS
#include <QProcess>
#endif
#include <QSaveFile>
#include <QFutureWatcher>
#include <QPair>
#include <QProgressDialog>
#include <QPromise>
#include <QPushButton>
#include <QShortcut>
#ifndef CUBESHELL_PLATFORM_OHOS
#include <QStandardPaths>
#endif
#include <QStyle>
#ifndef CUBESHELL_PLATFORM_OHOS
#include <QThread>
#endif
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>

namespace cubeshell {

namespace {

// 文件名 → 扩展名（小写，不含点）；无扩展名或以点结尾返回空串。
// 隐藏文件的前导点不算扩展名分隔符（“.sh” 是个没有扩展名的文件）。
QString localScriptExtension(const QString &name)
{
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0 || dot == name.size() - 1)
        return QString();
    return name.mid(dot + 1).toLower();
}

// 本机文件树只把常见脚本类型暴露为可执行入口。扩展名白名单的作用是
// 避免把普通可执行文件或动态库也变成“一键执行”菜单项。
const QHash<QString, QString> &localScriptInterpreters()
{
    static const QHash<QString, QString> map = {
        {QStringLiteral("sh"), QStringLiteral("sh")},
        {QStringLiteral("command"), QStringLiteral("sh")},
        {QStringLiteral("bash"), QStringLiteral("bash")},
        {QStringLiteral("zsh"), QStringLiteral("zsh")},
        {QStringLiteral("ksh"), QStringLiteral("ksh")},
        {QStringLiteral("fish"), QStringLiteral("fish")},
        {QStringLiteral("py"), QStringLiteral("python3")},
        {QStringLiteral("pyw"), QStringLiteral("python3")},
        {QStringLiteral("pl"), QStringLiteral("perl")},
        {QStringLiteral("rb"), QStringLiteral("ruby")},
        {QStringLiteral("lua"), QStringLiteral("lua")},
        {QStringLiteral("php"), QStringLiteral("php")},
        {QStringLiteral("js"), QStringLiteral("node")},
        {QStringLiteral("mjs"), QStringLiteral("node")},
#ifdef Q_OS_WIN
        {QStringLiteral("bat"), QString()},
        {QStringLiteral("cmd"), QString()},
        {QStringLiteral("ps1"), QString()},
#endif
    };
    return map;
}

#ifdef Q_OS_WIN
// Windows 本地终端默认优先使用 PowerShell，最后才回退到 cmd。双引号路径
// 同时可被 PowerShell 与 cmd 解析，Windows 文件名本身不能包含双引号。
QString windowsShellQuote(const QString &path)
{
    QString quoted = path;
    quoted.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QLatin1Char('"') + quoted + QLatin1Char('"');
}

QString windowsInterpreter(const QString &name)
{
    const QString executable = QStandardPaths::findExecutable(name + QStringLiteral(".exe"));
    return executable.isEmpty() ? name : windowsShellQuote(executable);
}
#endif

} // namespace

// 条目角色布局（kPathRole/kIsDirRole/kIsUpRole 及排序用的 kSizeRole/kMtimeRole）
// 统一由 file_browser_common.h 提供，与 SFTP 面板共用同一套，
// 便于 sortFileTree/applyFileFilter 直接读。

// 文件大小人类可读格式。对应Python: function/util.py::format_file_size
static QString formatFileSize(qint64 bytes)
{
    if (bytes < 1024)
        return QCoreApplication::translate("local_file_browser_widget", "%1 字节").arg(bytes);
    if (bytes < 1024LL * 1024)
        return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 2);
    if (bytes < 1024LL * 1024 * 1024)
        return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 2);
    return QStringLiteral("%1 GB").arg(bytes / (1024.0 * 1024.0 * 1024.0), 0, 'f', 3);
}

// ls 风格权限串（类型位 + rwx 九位），由 QFileInfo 权限位拼出。
// 对应Python: _get_local_dir_now 里 stat.filemode(st.st_mode)
static QString permissionText(const QFileInfo &fi)
{
    QString s(fi.isSymLink() ? QLatin1Char('l')
                             : fi.isDir() ? QLatin1Char('d') : QLatin1Char('-'));
    const QFile::Permissions p = fi.permissions();
    s += (p & QFile::ReadOwner) ? QLatin1Char('r') : QLatin1Char('-');
    s += (p & QFile::WriteOwner) ? QLatin1Char('w') : QLatin1Char('-');
    s += (p & QFile::ExeOwner) ? QLatin1Char('x') : QLatin1Char('-');
    s += (p & QFile::ReadGroup) ? QLatin1Char('r') : QLatin1Char('-');
    s += (p & QFile::WriteGroup) ? QLatin1Char('w') : QLatin1Char('-');
    s += (p & QFile::ExeGroup) ? QLatin1Char('x') : QLatin1Char('-');
    s += (p & QFile::ReadOther) ? QLatin1Char('r') : QLatin1Char('-');
    s += (p & QFile::WriteOther) ? QLatin1Char('w') : QLatin1Char('-');
    s += (p & QFile::ExeOther) ? QLatin1Char('x') : QLatin1Char('-');
    return s;
}

// 所有者/组：取不到名称时退回数字 uid/gid。
// 对应Python: _get_local_dir_now 里 _owner_name/_group_name
static QString ownerText(const QFileInfo &fi)
{
    QString owner = fi.owner();
    if (owner.isEmpty())
        owner = QString::number(fi.ownerId());
    QString group = fi.group();
    if (group.isEmpty())
        group = QString::number(fi.groupId());
    return owner + QLatin1Char('/') + group;
}

// 面板销毁后，仍在线程池里跑的复制在当前文件结束后停下（见 startCopy）。
LocalFileBrowserWidget::~LocalFileBrowserWidget()
{
    m_copyAbort->store(true);
}

// 对应Python: 本机终端时左侧 treeWidget 展示本地目录（与远程文件树同款五列）
LocalFileBrowserWidget::LocalFileBrowserWidget(QWidget *parent)
    : QWidget(parent)
{
    // 本地/SFTP 共用快捷操作与可编辑面包屑。
    m_paneBadge = createPaneBadge(this);
    m_pathBar = new FileBrowserPathBar(FileBrowserPathBar::PathKind::Local, this);

    // 筛选开关：点击在路径栏下方弹出检索框，再次点击（或检索框里 Esc）收起。
    m_filterBtn = new QToolButton(this);
    m_filterBtn->setIcon(uiicon::icon(uiicon::Icon::Search));
    m_filterBtn->setIconSize(QSize(16, 16));
    m_filterBtn->setFixedSize(26, 26);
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

    // 与 SFTP 面板一致的多层级目录树：单击文件夹图标或展开箭头按需展开/收起子级，
    // 双击目录直接进入该目录（关闭 Qt 默认的双击展开，由 onItemDoubleClicked 处理）。
    auto *tree = new BrowserFileTree(this);
    m_tree = tree;
    tree->rootDirectory = [this] { return m_rootPath; };
    tree->canReceive = [](const QStringList &paths, const QString &target) {
        const QFileInfo dst(target);
        if (!dst.isDir() || !dst.isWritable()) return false;
        for (const auto &path : paths) {
            const QFileInfo src(path);
            if (!src.exists() || src.fileName().isEmpty()
                || isRecursiveCopy(path, target)) return false;
        }
        return true;
    };
    tree->receiveFiles = [this](const QStringList &paths, const QString &dir, DragFilesLease lease) {
        QList<LocalCopyJob> jobs;
        for (const auto &src : pruneNestedPaths(paths)) jobs.append({src, QDir(dir).filePath(QFileInfo(src).fileName())});
        return startCopy(CopyKind::Upload, jobs, {}, dir, std::move(lease));
    };
    m_tree->setColumnCount(5);
    i18n::bind(m_tree, [this] {
        m_tree->setHeaderLabels({tr("文件名"), tr("文件大小"), tr("修改日期"),
                             tr("权限"), tr("所有者/组")});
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
    // 本地与远程文件树共用 SFTP 列表字号，保证两个面板的外观一致。
    setFontSize(GlobalState::instance().sftpListFontSize());
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionMode(QTreeWidget::ExtendedSelection);
    // 列宽可拖动、总宽超出面板时出现水平滚动条（与 SFTP 浏览器一致）。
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
    // ".." 条目恒置顶；名称列目录在文件前，其余列全列单调混排（与 SFTP
    // 面板一致，见 fileTreeSortLess 注释）。指示箭头手动维护。
    // 注意：QHeaderView 的 sectionsClickable 默认是 false（内建排序开启时会被
    // 顺手置 true），自己接管排序必须显式打开，否则点击表头不发 sectionClicked。
    m_tree->header()->setSectionsClickable(true);
    m_tree->header()->setSortIndicatorShown(true);
    m_tree->header()->setSortIndicator(m_sortColumn, m_sortOrder);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(0);
    layout->addWidget(pathBar);
    layout->addWidget(m_filterBar);
    layout->addWidget(m_tree, 1);

    connect(m_pathBar, &FileBrowserPathBar::pathRequested, this, &LocalFileBrowserWidget::onPathEdited);
    connect(m_pathBar, &FileBrowserPathBar::upRequested, this, &LocalFileBrowserWidget::goUp);
    connect(m_pathBar, &FileBrowserPathBar::refreshRequested, this, &LocalFileBrowserWidget::refresh);
    connect(m_pathBar, &FileBrowserPathBar::newFolderRequested, this, &LocalFileBrowserWidget::createDirHere);
    connect(m_pathBar, &FileBrowserPathBar::hiddenFilesToggled, this, &LocalFileBrowserWidget::applyFilter);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, &LocalFileBrowserWidget::onItemDoubleClicked);
    connect(m_tree, &QTreeWidget::itemExpanded, this, &LocalFileBrowserWidget::onItemExpanded);
    connect(m_tree->header(), &QHeaderView::sectionClicked,
            this, &LocalFileBrowserWidget::onHeaderSectionClicked);

    // 筛选：按钮弹出/收起检索框，输入即筛，回车定位首个匹配。
    connect(m_filterBtn, &QToolButton::toggled, this, &LocalFileBrowserWidget::setFilterBarVisible);
    connect(m_filterEdit, &QLineEdit::textChanged, this, [this]() { applyFilter(); });
    connect(m_filterEdit, &QLineEdit::returnPressed, this, &LocalFileBrowserWidget::focusFirstFilterMatch);
    // Ctrl+F 唤起检索框。作用域限定在本面板内（WidgetWithChildren），
    // 避免抢占终端自己的 Ctrl+F 搜索。
    auto *findShortcut = new QShortcut(QKeySequence::Find, this);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, m_filterBtn, &QToolButton::toggle);
    // 检索框里的 Esc 走 eventFilter（QLineEdit 自身不消化 Esc）。
    m_filterEdit->installEventFilter(this);
    // 树上的键盘操作（F2 / Delete / 回车 / 退格 / F5），见 eventFilter。
    m_tree->installEventFilter(this);

    // 右键菜单。对应Python: cube-shell.py::treeRight（已连接 + is_local 分支）
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested,
            this, &LocalFileBrowserWidget::showContextMenu);

    setRootPath(QDir::homePath());
}

void LocalFileBrowserWidget::setRootPath(const QString &path)
{
    const QString clean = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (clean.isEmpty() || !QFileInfo(clean).isDir())
        return;
    // 同一路径的重复同步/刷新保留已展开分支；切换到新根目录才重建整棵树。
    const bool preserveTree = clean == m_rootPath;
    if (!preserveTree && !m_filterEdit->text().isEmpty())
        m_filterEdit->clear();
    m_rootPath = clean;
    m_pathBar->setPath(clean);
    populate(preserveTree);
}

void LocalFileBrowserWidget::setFontSize(int pointSize)
{
    setFileTreeFontSize(m_tree, pointSize);
}

// 刷新路径栏左侧的分屏徽章。单分屏时隐藏，完整信息走 tooltip。
void LocalFileBrowserWidget::setPaneIndicator(int paneNumber, int totalPanes,
                                             const QString &tabTitle)
{
    updatePaneBadge(m_paneBadge, paneNumber, totalPanes, tabTitle);
}

// 渲染树根。preserveTree=true 时更新顶层但保留各目录已加载的子孙与展开状态。
void LocalFileBrowserWidget::populate(bool preserveTree)
{
    m_tree->setUpdatesEnabled(false);

    if (!preserveTree) {
        m_tree->clear();
        // ".." 只用于切换整棵树的根目录；树内目录通过展开/收起浏览。
        QDir dir(m_rootPath);
        if (!dir.isRoot()) {
            auto *upItem = new QTreeWidgetItem(m_tree);
            upItem->setText(0, QStringLiteral(".."));
            upItem->setIcon(0, iconForFile(QString(), true));
            upItem->setData(0, kIsDirRole, true);
            upItem->setData(0, kIsUpRole, true);
            upItem->setData(0, kPathRole, QDir::cleanPath(dir.absoluteFilePath(QStringLiteral(".."))));
        }
    }

    populateDirectory(nullptr, m_rootPath);
    sortFileTree(m_tree, m_sortColumn, m_sortOrder);
    applyFilter();
    m_tree->setUpdatesEnabled(true);
}

// 填充某一层直接子项。与 SFTP 相同：刷新复用同名同类型节点，新目录先挂
// 一个占位项以显示展开箭头，真正的子项到首次展开时才读取。
void LocalFileBrowserWidget::populateDirectory(QTreeWidgetItem *parent, const QString &path)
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

    const QFileInfoList entries =
        QDir(path).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QFileInfo &fi : entries) {
        QTreeWidgetItem *item = existing.take(fi.fileName());
        if (item && item->data(0, kIsDirRole).toBool() != fi.isDir()) {
            delete item;
            item = nullptr;
        }
        const bool isNew = !item;
        if (!item)
            item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);

        item->setText(0, fi.fileName());
        item->setText(1, formatFileSize(fi.size()));
        item->setText(2, fi.lastModified().toString(QStringLiteral("yyyy-MM-dd HH:mm")));
        item->setText(3, permissionText(fi));
        item->setText(4, ownerText(fi));
        item->setData(0, kPathRole, fi.absoluteFilePath());
        item->setData(0, kIsDirRole, fi.isDir());
        item->setData(0, kIsHiddenRole, fi.isHidden());
        item->setData(0, kSizeRole, fi.size());
        item->setData(0, kMtimeRole, fi.lastModified().toSecsSinceEpoch());
        item->setIcon(0, iconForFile(fi.fileName(), fi.isDir()));

        if (fi.isDir()) {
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
    for (QTreeWidgetItem *item : std::as_const(existing))
        delete item;
}

void LocalFileBrowserWidget::loadChildren(QTreeWidgetItem *item, bool force)
{
    if (!item || item->data(0, kIsUpRole).toBool()
        || !item->data(0, kIsDirRole).toBool())
        return;
    const int oldState = item->data(0, kChildrenStateRole).toInt();
    if (oldState == ChildrenLoading || (!force && oldState == ChildrenLoaded))
        return;
    item->setData(0, kChildrenStateRole, ChildrenLoading);
    populateDirectory(item, item->data(0, kPathRole).toString());
    item->setData(0, kChildrenStateRole, ChildrenLoaded);
    sortFileTree(m_tree, m_sortColumn, m_sortOrder, item);
    applyFilter();
}

// 文件操作目标：选中目录就是该目录，选中文件就是其父目录，空白回落到树根。
QString LocalFileBrowserWidget::currentDirectoryPath() const
{
    const QTreeWidgetItem *item = m_tree->currentItem();
    if (!item || item->data(0, kIsUpRole).toBool())
        return m_rootPath;
    const QString path = item->data(0, kPathRole).toString();
    if (path.isEmpty())
        return item->parent() ? item->parent()->data(0, kPathRole).toString() : m_rootPath;
    return item->data(0, kIsDirRole).toBool() ? path : QFileInfo(path).absolutePath();
}

void LocalFileBrowserWidget::refreshDirectory(const QString &path)
{
    if (path == m_rootPath) {
        populate(true);
        return;
    }
    QTreeWidgetItemIterator it(m_tree);
    while (*it) {
        QTreeWidgetItem *item = *it;
        if (!item->data(0, kIsUpRole).toBool()
            && item->data(0, kIsDirRole).toBool()
            && item->data(0, kPathRole).toString() == path) {
            loadChildren(item, true);
            return;
        }
        ++it;
    }
}

void LocalFileBrowserWidget::refreshParents(const QStringList &paths)
{
    QStringList parents;
    for (const QString &path : paths) {
        const QString parent = QFileInfo(path).absolutePath();
        if (!parents.contains(parent))
            parents.append(parent);
    }
    for (const QString &parent : std::as_const(parents))
        refreshDirectory(parent);
}

void LocalFileBrowserWidget::goUp()
{
    QDir dir(m_rootPath);
    if (dir.cdUp())
        setRootPath(dir.absolutePath());
}

void LocalFileBrowserWidget::goHome()
{
    setRootPath(QDir::homePath());
}

void LocalFileBrowserWidget::onPathEdited(const QString &path)
{
    if (!path.isEmpty())
        setRootPath(path);
    m_pathBar->setPath(m_rootPath);
}

// 表头点击：同列再点切换升降序，换列从升序开始（文件管理器惯例）。
void LocalFileBrowserWidget::onHeaderSectionClicked(int logical)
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

void LocalFileBrowserWidget::setFilterBarVisible(bool on)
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

void LocalFileBrowserWidget::applyFilter()
{
    applyFileFilter(m_tree, m_filterEdit->text(), m_pathBar->showsHiddenFiles());
}

// 回车定位所有已加载层级中的首个匹配项，展开其祖先并滚动到该节点。
void LocalFileBrowserWidget::focusFirstFilterMatch()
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

bool LocalFileBrowserWidget::eventFilter(QObject *obj, QEvent *event)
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

void LocalFileBrowserWidget::onItemExpanded(QTreeWidgetItem *item)
{
    if (item && item->data(0, kIsDirRole).toBool()
        && item->data(0, kChildrenStateRole).toInt() == ChildrenNotLoaded)
        loadChildren(item);
}

void LocalFileBrowserWidget::onItemDoubleClicked(QTreeWidgetItem *item, int)
{
    if (!item)
        return;
    if (item->data(0, kIsUpRole).toBool()) {
        goUp();
        return;
    }
    if (!item->data(0, kIsDirRole).toBool())
        return;
    const QString path = item->data(0, kPathRole).toString();
    if (!path.isEmpty())
        setRootPath(path);
}

void LocalFileBrowserWidget::refresh()
{
    refreshDirectory(currentDirectoryPath());
}

QString LocalFileBrowserWidget::selectedPath() const
{
    QTreeWidgetItem *item = m_tree->currentItem();
    // ".." 不参与针对选中项的操作（删除/重命名/编辑等）。
    if (!item || item->data(0, kIsUpRole).toBool())
        return QString();
    return item->data(0, kPathRole).toString();
}

QStringList LocalFileBrowserWidget::selectedPaths() const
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

// 右键菜单：与 Python 已连接分支逐字对齐，本机模式额外含
// “新建位于文件夹位置的终端窗口”与“在文件资源管理器中显示”两项。
// 对应Python: cube-shell.py::treeRight elif self.isConnected 分支（is_local）
void LocalFileBrowserWidget::showContextMenu(const QPoint &pos)
{
    // 右键定位当前项，但不能破坏既有多选：setCurrentItem 的单参重载在
    // ExtendedSelection 下等价于 ClearAndSelect，会把批量选中的文件全部取消。
    // 点在已选中项上时用 NoUpdate 只移动 current、保留整个选区（与系统文件
    // 管理器一致）；点在未选中项上才重设选择为该项。
    if (QTreeWidgetItem *item = m_tree->itemAt(pos)) {
        if (item->data(0, kIsPlaceholderRole).toBool())
            return;
        if (item->isSelected())
            m_tree->setCurrentItem(item, 0, QItemSelectionModel::NoUpdate);
        else
            m_tree->setCurrentItem(item);
    }

    QMenu menu(this);
    // macOS 默认隐藏菜单图标，需逐项 setIconVisibleInMenu(true)。
    const auto addItem = [this, &menu](uiicon::Icon iconId, const QString &text,
                                       void (LocalFileBrowserWidget::*slot)(),
                                       uiicon::Role role = uiicon::Role::Muted) {
        QAction *act = menu.addAction(uiicon::icon(iconId, role), text, this, slot);
        act->setIconVisibleInMenu(true);
        return act;
    };
    addItem(uiicon::Icon::Download, tr("下载文件"), &LocalFileBrowserWidget::downloadSelected);
    addItem(uiicon::Icon::Upload, tr("上传文件"), &LocalFileBrowserWidget::uploadFiles);
    addItem(uiicon::Icon::Edit, tr("编辑文本"), &LocalFileBrowserWidget::editSelected);
#ifdef CUBESHELL_WITH_LOCALPTY
    if (QTreeWidgetItem *clicked = m_tree->itemAt(pos);
        clicked && !clicked->data(0, kIsUpRole).toBool()
        && looksLikeScript(clicked->text(0), clicked->data(0, kIsDirRole).toBool())) {
        // 复用 SFTP 面板已有翻译条目，避免为相同菜单文案复制 28 份语言资源。
        addItem(uiicon::Icon::Play,
                QCoreApplication::translate("cubeshell::SftpBrowserWidget", "执行脚本"),
                &LocalFileBrowserWidget::runScriptSelected, uiicon::Role::Success);
    }
#endif
    addItem(uiicon::Icon::FolderPlus, tr("创建文件夹"), &LocalFileBrowserWidget::createDirHere);
    addItem(uiicon::Icon::FilePlus, tr("创建文件"), &LocalFileBrowserWidget::createFileHere);
    addItem(uiicon::Icon::Refresh, tr("刷新"), &LocalFileBrowserWidget::refresh);
    // 本机专属操作。脚本执行送进当前终端，新建终端和文件管理器入口保持原有行为。
#ifdef CUBESHELL_WITH_LOCALPTY
    // 鸿蒙：无本地 shell，「新建位于文件夹位置的终端窗口」入口摘除。
    addItem(uiicon::Icon::ProtocolSsh, tr("新建位于文件夹位置的终端窗口"),
            &LocalFileBrowserWidget::openTerminalHere);
#endif
#ifndef CUBESHELL_PLATFORM_OHOS
    // 鸿蒙沙箱：无系统文件管理器可调起（也无 exec），入口摘除。
    addItem(uiicon::Icon::ExternalLink, tr("在文件资源管理器中显示"),
            &LocalFileBrowserWidget::showInFileManager);
#endif
    addItem(uiicon::Icon::Permissions, tr("权限"), &LocalFileBrowserWidget::showPermissions);
    menu.addSeparator();
    addItem(uiicon::Icon::Trash, tr("删除"), &LocalFileBrowserWidget::removeSelected, uiicon::Role::Danger);
    addItem(uiicon::Icon::Rename, tr("重命名"), &LocalFileBrowserWidget::renameSelected);
    menu.addSeparator();
#ifndef CUBESHELL_PLATFORM_OHOS
    // 解压/新建压缩本机实现走 tar/zip 外部命令；鸿蒙沙箱禁止 exec，入口摘除。
    addItem(uiicon::Icon::Unzip, tr("解压"), &LocalFileBrowserWidget::decompressSelected);
    addItem(uiicon::Icon::Archive, tr("新建压缩"), &LocalFileBrowserWidget::compressSelected);
#endif
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void LocalFileBrowserWidget::reportCopyFailures(CopyKind kind, const QStringList &failed)
{
    if (failed.isEmpty())
        return;
    if (kind == CopyKind::Download) {
        QMessageBox::warning(this, tr("下载文件"),
                             tr("无法下载文件，请确认！") + QLatin1Char('\n')
                                 + summarizeFileNames(failed));
    } else {
        QMessageBox::warning(this, tr("上传文件"),
                             tr("上传失败：%1").arg(failed.join(QStringLiteral(", "))));
    }
}

// 此前"上传 / 下载"复制前直接 QFile::remove(dst)，同名文件被静默覆盖，
// 而且整个循环跑在 UI 线程，大文件会卡住窗口。
bool LocalFileBrowserWidget::startCopy(CopyKind kind, const QList<LocalCopyJob> &requested,
                                       const QStringList &preFailed, const QString &refreshDir,
                                       std::shared_ptr<QTemporaryDir> lease)
{
    const QString title = kind == CopyKind::Download ? tr("下载文件") : tr("上传文件");
    const LocalCopyPlan plan = planLocalCopy(requested);

    bool overwrite = false;
    if (!plan.conflicts.isEmpty()) {
        QMessageBox box(QMessageBox::Question, title,
                        tr("目标位置已有 %1 个同名文件：").arg(plan.conflicts.size()),
                        QMessageBox::NoButton, this);
        box.setInformativeText(summarizeFileNames(plan.conflicts));
        QPushButton *overwriteBtn = box.addButton(tr("覆盖"), QMessageBox::DestructiveRole);
        QPushButton *skipBtn = box.addButton(tr("跳过同名"), QMessageBox::AcceptRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(skipBtn);   // 默认走不丢数据的那条路
        box.exec();
        if (box.clickedButton() == overwriteBtn)
            overwrite = true;
        else if (box.clickedButton() != skipBtn)
            return false;
    }

    const QStringList earlyFailed = preFailed + plan.duplicates;
    if (plan.jobs.isEmpty()) {
        reportCopyFailures(kind, earlyFailed);
        return false;
    }

    // 进度框非模态：复制期间终端和其它面板照常可用。小文件瞬间完成，
    // minimumDuration 之内结束就不会弹出来。
    const int total = plan.jobs.size();
    auto *progress = new QProgressDialog(tr("正在复制…"), tr("取消"), 0, total, this);
    progress->setWindowTitle(title);
    progress->setMinimumDuration(600);
    progress->setAutoClose(false);
    progress->setAutoReset(false);

    // 取消只在文件之间生效（QFile::copy 不可中断），已复制的保留。
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    connect(progress, &QProgressDialog::canceled, this,
            [cancelled]() { cancelled->store(true); });

    auto *watcher = new QFutureWatcher<QStringList>(this);
    connect(watcher, &QFutureWatcherBase::progressValueChanged, progress,
            &QProgressDialog::setValue);
    connect(watcher, &QFutureWatcherBase::progressTextChanged, progress,
            &QProgressDialog::setLabelText);
    connect(watcher, &QFutureWatcherBase::finished, this,
            [this, watcher, progress, kind, earlyFailed, refreshDir]() {
        QStringList failed = earlyFailed;
        if (watcher->future().resultCount() > 0)
            failed += watcher->result();
        watcher->deleteLater();
        progress->reset();   // 停掉延时弹出的定时器，避免完成后才闪出来
        progress->hide();
        progress->deleteLater();
        refreshDirectory(refreshDir);
        reportCopyFailures(kind, failed);
    });

    const std::shared_ptr<std::atomic_bool> abort = m_copyAbort;
    const QList<LocalCopyJob> jobs = plan.jobs;
    watcher->setFuture(QtConcurrent::run(
        [jobs, overwrite, total, cancelled, abort, lease](QPromise<QStringList> &promise) {
            promise.setProgressRange(0, total);
            promise.addResult(runLocalCopy(
                jobs, overwrite,
                [cancelled, abort]() { return cancelled->load() || abort->load(); },
                [&promise, total](int index, const QString &name) {
                    promise.setProgressValueAndText(
                        index, tr("正在复制 %1/%2：%3").arg(index + 1).arg(total).arg(name));
                }));
        }));
    return true;
}

void LocalFileBrowserWidget::copyFilesInto(const QStringList &sources, const QString &targetDir)
{
    QList<LocalCopyJob> jobs;
    for (const QString &src : sources)
        jobs.append({src, targetDir + QLatin1Char('/') + QFileInfo(src).fileName()});
    startCopy(CopyKind::Upload, jobs, {}, targetDir);
}

// 本机“下载”= 把选中文件复制到用户选择的目录。
// 对应Python: downloadFile（本机路径下 download_with_resume 退化为本地拷贝）
void LocalFileBrowserWidget::downloadSelected()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    const QString directory = QFileDialog::getExistingDirectory(
        this, tr("选择保存文件夹"), QString(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (directory.isEmpty())
        return;
    QStringList failed;
    QList<LocalCopyJob> jobs;
    for (const QString &src : paths) {
        const QFileInfo fi(src);
        // Python 本机分支同样不支持文件夹下载（open 目录会失败弹窗）
        if (fi.isDir()) {
            failed.append(fi.fileName());
            continue;
        }
        jobs.append({src, directory + QLatin1Char('/') + fi.fileName()});
    }
    startCopy(CopyKind::Download, jobs, failed, directory);
}

// 本机“上传”= 把选择的文件复制进当前目录。
// 对应Python: uploadFile（LocalSFTPClient 下上传退化为本地拷贝）
void LocalFileBrowserWidget::uploadFiles()
{
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("选择文件"), QString(),
                                                            tr("所有文件 (*)"));
    if (files.isEmpty())
        return;
    copyFilesInto(files, currentDirectoryPath());
}

// 本机文件编辑：直接读本地文件 → TextEditor → 保存回写。
// 对应Python: editFile（is_local 分支 open(local_path)）+ save_file（is_local 分支）
void LocalFileBrowserWidget::editSelected()
{
    const QString path = selectedPath();
    if (path.isEmpty())
        return;
    const QFileInfo fi(path);
    if (fi.isDir()) {
        QMessageBox::warning(this, tr("编辑文本"), tr("文件夹不能被编辑！"));
        return;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, tr("编辑文本"), tr("无法编辑文件，请确认！"));
        return;
    }
    const QByteArray data = f.readAll();
    f.close();

    auto *editor = new TextEditor(nullptr);
    editor->setAttribute(Qt::WA_DeleteOnClose);
    editor->setFileLabel(path);
    editor->setPlainText(QString::fromUtf8(data));
    QPointer<TextEditor> editorGuard(editor);
    connect(editor, &TextEditor::saveRequested, this,
            [this, editorGuard, path](const QString &content) {
                // QSaveFile：写临时文件后原子替换，避免写到一半损坏原文件。
                // 保存结果必须回告编辑器；只有成功后它才会清除未保存标记。
                const QByteArray bytes = content.toUtf8();
                QSaveFile out(path);
                const bool saved = out.open(QIODevice::WriteOnly)
                    && out.write(bytes) == bytes.size() && out.commit();
                if (!saved) {
                    const QString error = out.errorString().isEmpty()
                        ? path : out.errorString();
                    if (editorGuard)
                        editorGuard->notifySaveFailed(error);
                    QMessageBox::warning(this, tr("编辑文本"),
                                         tr("保存失败：%1\n%2").arg(path, error));
                    return;
                }
                if (editorGuard)
                    editorGuard->notifySaveSucceeded(content);
                refreshDirectory(QFileInfo(path).absolutePath());
            });
    editor->show();
}

bool LocalFileBrowserWidget::looksLikeScript(const QString &name, bool isDir)
{
    if (isDir || name.isEmpty())
        return false;
    return localScriptInterpreters().contains(localScriptExtension(name));
}

QString LocalFileBrowserWidget::scriptRunCommand(const QString &path, quint32 perm, bool isSymlink)
{
    const QString extension = localScriptExtension(QFileInfo(path).fileName());
#ifdef Q_OS_WIN
    Q_UNUSED(perm);
    Q_UNUSED(isSymlink);
    const QString quoted = windowsShellQuote(path);
    if (extension == QLatin1String("bat") || extension == QLatin1String("cmd"))
        return QStringLiteral("& %1").arg(quoted);
    if (extension == QLatin1String("ps1")) {
        QString powershell = QStandardPaths::findExecutable(QStringLiteral("pwsh.exe"));
        if (powershell.isEmpty())
            powershell = QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
        if (!powershell.isEmpty())
            return QStringLiteral("%1 -NoProfile -ExecutionPolicy Bypass -File %2")
                .arg(windowsShellQuote(powershell), quoted);
        return QStringLiteral("& %1").arg(quoted);
    }
    if (extension == QLatin1String("py") || extension == QLatin1String("pyw")) {
        const QString launcher = QStandardPaths::findExecutable(QStringLiteral("py.exe"));
        if (!launcher.isEmpty())
            return QStringLiteral("%1 -3 %2").arg(windowsShellQuote(launcher), quoted);
        return windowsInterpreter(QStringLiteral("python")) + QLatin1Char(' ') + quoted;
    }
    const QString interpreter = localScriptInterpreters().value(extension);
    return interpreter.isEmpty() ? QStringLiteral("& %1").arg(quoted)
                                 : windowsInterpreter(interpreter) + QLatin1Char(' ') + quoted;
#else
    const QString quoted = FileUtil::shellQuote(path);
    // 和远程文件树保持一致：POSIX 可执行脚本优先走自身 shebang，符号链接
    // 则补解释器，避免把链接自身的权限位误当成目标权限。
    if (!isSymlink && (perm & 0111) != 0)
        return quoted;
    const QString interpreter = localScriptInterpreters().value(extension);
    return interpreter.isEmpty() ? quoted : interpreter + QLatin1Char(' ') + quoted;
#endif
}

#ifdef CUBESHELL_WITH_LOCALPTY
// 本地脚本执行：命令交给当前本机终端，输出、交互输入和 Ctrl-C 都留在同一终端。
void LocalFileBrowserWidget::runScriptSelected()
{
    QTreeWidgetItem *item = m_tree->currentItem();
    const QString path = selectedPath();
    if (!item || path.isEmpty()
        || !looksLikeScript(item->text(0), item->data(0, kIsDirRole).toBool()))
        return;

    const QFileInfo fi(path);
    const QFile::Permissions permissions = fi.permissions();
    quint32 mode = 0;
    if (permissions & QFile::ExeOwner) mode |= 0100;
    if (permissions & QFile::ExeGroup) mode |= 0010;
    if (permissions & QFile::ExeOther) mode |= 0001;
    emit terminalCommandRequested(scriptRunCommand(path, mode, fi.isSymLink()));
}
#endif

// 对应Python: createDir（本机路径下 LocalSFTPClient.mkdir → os.mkdir）
void LocalFileBrowserWidget::createDirHere()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("创建文件夹"), tr("文件夹名字:"),
                                               QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    const QString targetDir = currentDirectoryPath();
    QDir dir(targetDir);
    if (dir.exists(name.trimmed())) {
        QMessageBox::warning(this, tr("创建文件夹"), tr("文件夹已存在"));
        return;
    }
    if (dir.mkdir(name.trimmed()))
        refreshDirectory(targetDir);
    else
        QMessageBox::warning(this, tr("创建文件夹"), tr("当前文件夹权限不足，请设置权限之后再操作"));
}

// 对应Python: createFile（sftp.file(path,'w') 空写，本机即新建空文件）
void LocalFileBrowserWidget::createFileHere()
{
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("创建文件"), tr("文件名字:"),
                                               QLineEdit::Normal, QString(), &ok);
    if (!ok || name.trimmed().isEmpty())
        return;
    const QString targetDir = currentDirectoryPath();
    QFile f(targetDir + QLatin1Char('/') + name.trimmed());
    if (f.open(QIODevice::WriteOnly)) {   // 与 Python 'w' 一致：存在则清空
        f.close();
        refreshDirectory(targetDir);
    } else {
        QMessageBox::warning(this, tr("创建文件"), tr("当前文件夹权限不足，请设置权限之后再操作"));
    }
}

#ifdef CUBESHELL_WITH_LOCALPTY
// 选中目录则在该目录、选中文件则在其父目录新开本机终端（由外层接线）。
// 对应Python: open_local_terminal_in_selected_folder
// 鸿蒙：无本地 shell，菜单入口已摘除，本槽不编译。
void LocalFileBrowserWidget::openTerminalHere()
{
    emit newTerminalRequested(currentDirectoryPath());
}
#endif // CUBESHELL_WITH_LOCALPTY

#ifndef CUBESHELL_PLATFORM_OHOS
// 跨平台“在文件资源管理器中显示”。对应Python: util.open_file_in_explorer
// 鸿蒙沙箱：无系统文件管理器可调起，本槽不编译。
void LocalFileBrowserWidget::showInFileManager()
{
    const QString path = selectedPath();
    if (path.isEmpty())
        return;
    if (!QFileInfo::exists(path)) {
        QMessageBox::warning(this, tr("错误"), tr("路径不存在: ") + path);
        return;
    }
#if defined(Q_OS_MACOS)
    QProcess::startDetached(QStringLiteral("open"), {QStringLiteral("-R"), path});
#elif defined(Q_OS_WIN)
    QProcess::startDetached(QStringLiteral("explorer"),
                            {QStringLiteral("/select,"), QDir::toNativeSeparators(path)});
#else
    // Linux：依次尝试 nautilus/dolphin 选中定位，否则 xdg-open 打开所在目录
    if (!QStandardPaths::findExecutable(QStringLiteral("nautilus")).isEmpty())
        QProcess::startDetached(QStringLiteral("nautilus"), {QStringLiteral("--select"), path});
    else if (!QStandardPaths::findExecutable(QStringLiteral("dolphin")).isEmpty())
        QProcess::startDetached(QStringLiteral("dolphin"), {QStringLiteral("--select"), path});
    else
        QProcess::startDetached(QStringLiteral("xdg-open"), {QFileInfo(path).absolutePath()});
#endif
}
#endif // !CUBESHELL_PLATFORM_OHOS

// 权限对话框：用户/分组/其他 × R/W/X 九个复选框 → chmod。
// 对应Python: show_auth + Auth.ok_auth（is_local 分支 os.chmod）
void LocalFileBrowserWidget::showPermissions()
{
    const QString path = selectedPath();
    if (path.isEmpty())
        return;
    const QFile::Permissions perm = QFileInfo(path).permissions();
    // 预勾选状态按 rwxrwxrwx 顺序（高位在前），与 Python 从权限列解析一致
    const QFile::Permissions bits[9] = {
        QFile::ReadOwner, QFile::WriteOwner, QFile::ExeOwner,
        QFile::ReadGroup, QFile::WriteGroup, QFile::ExeGroup,
        QFile::ReadOther, QFile::WriteOther, QFile::ExeOther,
    };

    QDialog dlg(this);
    dlg.setWindowTitle(tr("权限设置"));
    auto *grid = new QGridLayout;
    const QStringList rows = {tr("用户"), tr("分组"), tr("其他")};
    const QStringList cols = {QStringLiteral("R"), QStringLiteral("W"), QStringLiteral("X")};
    QVector<QCheckBox *> boxes;
    for (int r = 0; r < 3; ++r) {
        grid->addWidget(new QLabel(rows[r], &dlg), r, 0);
        for (int c = 0; c < 3; ++c) {
            auto *box = new QCheckBox(cols[c], &dlg);
            box->setChecked(perm & bits[r * 3 + c]);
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

    QFile::Permissions next;
    for (int i = 0; i < 9; ++i)
        if (boxes[i]->isChecked())
            next |= bits[i];
    if (QFile::setPermissions(path, next))
        refreshParents({path});
    else
        QMessageBox::warning(this, tr("权限设置"), tr("设置权限失败：%1").arg(path));
}

// 删除：优先移到回收站（可恢复）；回收站不可用（网络盘、部分平台）时
// 再单独确认一次才永久删除。确认框列出文件名。
void LocalFileBrowserWidget::removeSelected()
{
    // 目录和它里面的文件同时被选中时只处理目录：目录进回收站后子项已不存在，
    // 逐个处理会把它们误报成"无法移到回收站"。
    const QStringList paths = pruneNestedPaths(selectedPaths());
    if (paths.isEmpty())
        return;
    QStringList names;
    for (const QString &p : paths)
        names << QFileInfo(p).fileName();
    {
        QMessageBox box(QMessageBox::Question, tr("确认删除"),
                        tr("将 %1 个项目移到回收站？").arg(paths.size()),
                        QMessageBox::Yes | QMessageBox::Cancel, this);
        box.setInformativeText(summarizeFileNames(names));
        box.setDefaultButton(QMessageBox::Cancel);
        if (box.exec() != QMessageBox::Yes)
            return;
    }
    QStringList untrashed;
    for (const QString &p : paths) {
        if (!QFile::moveToTrash(p))
            untrashed.append(p);
    }
    QStringList failed;
    if (!untrashed.isEmpty()) {
        QStringList untrashedNames;
        for (const QString &p : untrashed)
            untrashedNames << QFileInfo(p).fileName();
        QMessageBox box(QMessageBox::Warning, tr("确认删除"),
                        tr("%1 个项目无法移到回收站，是否永久删除？此操作无法恢复。")
                            .arg(untrashed.size()),
                        QMessageBox::NoButton, this);
        box.setInformativeText(summarizeFileNames(untrashedNames));
        QPushButton *deleteBtn = box.addButton(tr("永久删除"), QMessageBox::DestructiveRole);
        box.setDefaultButton(box.addButton(QMessageBox::Cancel));
        box.exec();
        if (box.clickedButton() == deleteBtn) {
            for (const QString &p : untrashed) {
                const QFileInfo fi(p);
                const bool ok = (fi.isDir() && !fi.isSymLink())
                    ? QDir(p).removeRecursively() : QFile::remove(p);
                if (!ok)
                    failed.append(fi.fileName());
            }
        }
    }
    refreshParents(paths);
    if (!failed.isEmpty())
        QMessageBox::warning(this, tr("删除"),
                             tr("删除失败：%1").arg(failed.join(QStringLiteral(", "))));
}

// 重命名：逐项弹框。对应Python: rename（is_local 分支 os.rename）
void LocalFileBrowserWidget::renameSelected()
{
    const QStringList paths = selectedPaths();
    for (const QString &p : paths) {
        const QString oldName = QFileInfo(p).fileName();
        bool ok = false;
        const QString newName = QInputDialog::getText(this, tr("重命名"),
                                                      tr("请输入新的文件名") + QStringLiteral("："),
                                                      QLineEdit::Normal, oldName, &ok);
        if (!ok || newName.trimmed().isEmpty() || newName == oldName)
            continue;
        const QString dst = QFileInfo(p).absolutePath() + QLatin1Char('/') + newName.trimmed();
        if (!QFile::rename(p, dst))
            QMessageBox::warning(this, tr("重命名"), tr("重命名失败：%1").arg(oldName));
    }
    refreshParents(paths);
}

#ifndef CUBESHELL_PLATFORM_OHOS
// 本机解压：按后缀调用系统 unzip/tar（后台线程，避免大包卡 UI）。
// 对应Python: unzip → DecompressThread（is_local 分支 zipfile/tarfile）
// 鸿蒙沙箱：禁止 exec，本槽与 compressSelected 一并摘除（菜单入口已隐藏）。
void LocalFileBrowserWidget::decompressSelected()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;

    const QString targetDir = currentDirectoryPath();
    QList<QPair<QString, QStringList>> cmds;   // program + args
    for (const QString &p : paths) {
        if (p.endsWith(QLatin1String(".zip")))
            cmds.append({QStringLiteral("unzip"), {QStringLiteral("-o"), p, QStringLiteral("-d"), targetDir}});
        else if (p.endsWith(QLatin1String(".tar.gz")) || p.endsWith(QLatin1String(".tgz")))
            cmds.append({QStringLiteral("tar"), {QStringLiteral("-xzf"), p, QStringLiteral("-C"), targetDir}});
        else if (p.endsWith(QLatin1String(".tar")))
            cmds.append({QStringLiteral("tar"), {QStringLiteral("-xf"), p, QStringLiteral("-C"), targetDir}});
        else {
            QMessageBox::warning(this, tr("解压"),
                                 tr("不支持的压缩格式：%1").arg(QFileInfo(p).fileName()));
            return;
        }
    }

    QThread *worker = QThread::create([this, cmds, targetDir]() {
        QString errMsg;
        for (const auto &c : cmds) {
            QProcess proc;
            proc.start(c.first, c.second);
            if (!proc.waitForFinished(120000) || proc.exitCode() != 0) {
                errMsg = QString::fromUtf8(proc.readAllStandardError());
                if (errMsg.isEmpty())
                    errMsg = tr("命令执行失败：%1").arg(c.first);
                break;
            }
        }
        QMetaObject::invokeMethod(this, [this, errMsg, targetDir]() {
            if (errMsg.isEmpty())
                refreshDirectory(targetDir);
            else
                QMessageBox::warning(this, tr("解压失败"), errMsg);
        }, Qt::QueuedConnection);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

// 本机压缩：在当前目录下 tar/zip 选中项（后台线程）。
// 对应Python: zip → CompressDialog + CompressThread（is_local 分支 tarfile/zipfile）
void LocalFileBrowserWidget::compressSelected()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;

    // 默认文件名：首个选中项去前导点去后缀。对应Python: zip 里的 base_name
    QString base = QFileInfo(paths.first()).fileName();
    while (base.startsWith(QLatin1Char('.')))
        base.remove(0, 1);
    const int dot = base.indexOf(QLatin1Char('.'));
    if (dot > 0)
        base = base.left(dot);

    CompressDialog dlg(this, base);
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (dlg.archiveName().trimmed().isEmpty()) {
        QMessageBox::warning(this, tr("错误"), tr("文件名不能为空"));
        return;
    }

    // 相对当前目录的文件名列表（与 Python 保持一致，归档内不带绝对路径）
    QStringList relNames;
    for (const QString &p : paths)
        relNames.append(QFileInfo(p).fileName());

    QString program;
    QStringList args;
    if (dlg.format() == QLatin1String(".zip")) {
        program = QStringLiteral("zip");
        args << QStringLiteral("-r") << dlg.fileName() << relNames;
    } else {
        program = QStringLiteral("tar");
        args << QStringLiteral("-czf") << dlg.fileName() << relNames;
    }

    const QString workDir = currentDirectoryPath();
    QThread *worker = QThread::create([this, program, args, workDir]() {
        QProcess proc;
        proc.setWorkingDirectory(workDir);
        proc.start(program, args);
        QString errMsg;
        if (!proc.waitForFinished(120000) || proc.exitCode() != 0) {
            errMsg = QString::fromUtf8(proc.readAllStandardError());
            if (errMsg.isEmpty())
                errMsg = tr("命令执行失败：%1").arg(program);
        }
        QMetaObject::invokeMethod(this, [this, errMsg, workDir]() {
            if (errMsg.isEmpty())
                refreshDirectory(workDir);
            else
                QMessageBox::warning(this, tr("压缩失败"), errMsg);
        }, Qt::QueuedConnection);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}
#endif // !CUBESHELL_PLATFORM_OHOS

} // namespace cubeshell
