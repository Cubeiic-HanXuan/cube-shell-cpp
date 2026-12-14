#pragma once

#include "browser_file_tree.h"
#include "util/UiMessage.h"

// SftpBrowserWidget.h — remote file browser panel (SFTP).
//
// A lazy-loading tree of the remote file system backed by SftpClient over an
// already-open SshClient. The path bar identifies the tree's root directory;
// clicking a folder icon or disclosure chevron expands/collapses its children
// inline while leaving other loaded branches visible, and double-clicking a
// folder navigates directly into it. Navigation actions are also available in
// the path bar. Listing runs on worker threads so the UI stays responsive
// (SftpClient serializes libssh2 internally).

#include <QHash>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include <QVector>
#include <QWidget>

#include <atomic>
#include <memory>

#include "ssh/SftpClient.h"

class QThread;
class QTreeWidget;
class QTreeWidgetItem;
class QLineEdit;
class QToolButton;
class QLabel;
class QResizeEvent;
class QTemporaryDir;

namespace cubeshell {

class SshClient;
class SftpUploaderCore;
class SftpTransferPanel;
class FileBrowserPathBar;

class SftpBrowserWidget : public QWidget {
    Q_OBJECT
public:
    explicit SftpBrowserWidget(QWidget *parent = nullptr);
    ~SftpBrowserWidget() override;

    // Attach to a connected client and load the current directory. On first
    // connection, resolve the SFTP login directory before listing anything.
    // SSH 重连换对象时，先停旧任务并销毁旧 SFTP/上传组件，再绑定新连接。
    // 以 shared_ptr 持有，保证应用关闭时 SshClient（及其底层 LIBSSH2_SESSION）
    // 比子对象 SftpClient 活得久——否则 terminal 先析构会 libssh2_session_free，
    // SftpClient::close() 再用悬空的 m_sftp 调 libssh2_sftp_shutdown → UAF 崩溃。
    void setClient(std::shared_ptr<SshClient> client);

    // 切换整棵树的根目录（follow_folder 联动 / 显式指定初始目录）。
    // 客户端尚未挂接时仅记录路径，setClient 时再加载；展开子目录不改变它。
    // 对应Python: cube-shell.py::_on_cwd_changed → refreshDirs
    void setCurrentPath(const QString &path);
    QString currentPath() const { return m_cwd; }

    // 设置文件目录树字号。已有节点与后续懒加载节点均自动继承，无需重建树。
    void setFontSize(int pointSize);

    // 标记该会话是经跳板机（JumpServer/koko）代理建立的。
    // 代理端的 SFTP 子系统是一套与资产无关的虚拟命名空间：token 会话下根目录
    // 为空、资产上的任何绝对路径都打不开。有了这个标记才能在面板上给出准确
    // 说明，而不是把 libssh2 的原始报错糊给用户。
    // 对应Python: cube-shell.py 的 ssh_conn.is_jumpserver_proxy 标记
    void setBastionProxied(bool on) { m_bastionProxied = on; }

    // 「代理端不提供文件浏览」的判定。抽成静态纯函数便于单测。
    // 命中条件：经代理 + 连根目录都列不出东西 ⇒ 这条通道没有文件系统可给。
    // 只在 path 为根时判定：非根路径列不出来可能只是权限或路径不存在，
    // 不足以推断整条通道不可用。
    static bool sftpLooksUnavailable(bool bastionProxied, const QString &path, int entryCount);

    // 批量下载的选中项拆分：把 (远端路径, 是否目录) 列表分成文件/目录两组
    // （目录不支持下载，由调用方收集后统一提示，不阻塞文件下载）。
    // 抽成静态纯函数便于单测。对应Python: downloadFile 对 is_dir 的过滤
    static void partitionDownloadSelection(const QList<QPair<QString, bool>> &selected,
                                           QStringList &files, QStringList &dirs);
    // 批量下载的目标本地路径：保存目录 + 远端文件名。抽成静态纯函数便于单测。
    static QString downloadTargetPath(const QString &dir, const QString &remotePath);

    // 拖放上传的目标目录：落在目录条目上进该目录（".." 条目的路径即上级目录，
    // 天然覆盖），其余落点（空白/文件条目）进当前目录。纯数据签名便于单测。
    static QString dropTargetDir(const QString &itemPath, bool itemIsDir,
                                 const QString &cwd);
    // 把拖入的本地路径展开成 (本地文件, 远端路径) 任务对：文件直接映射；
    // 文件夹递归遍历，远端 = 目标目录 + 顶层文件夹名 + 相对路径（远端父目录
    // 由 SftpUploaderCore 上传时自动补建）。抽成静态纯函数便于单测。
    static QList<QPair<QString, QString>> collectUploadTasks(const QString &targetDir,
                                                             const QStringList &localPaths,
                                                             QStringList *emptyDirs = nullptr);

    // 远端条目是否为脚本文件：右键菜单据此决定是否显示「执行脚本」。
    // 判定只看扩展名白名单（见 .cpp 的 scriptInterpreters 表）——这一项点下去
    // 会真的在远端跑起来，不能让它在目录、普通文件、二进制上都冒出来。
    // 抽成静态纯函数便于单测。
    static bool looksLikeScript(const QString &name, bool isDir);
    // 脚本 → 送进远端终端执行的命令行。
    // 置了任一可执行位（且非符号链接）就直接跑绝对路径，由 shebang 决定解释器，
    // 与用户自己敲 ./script 完全一致；否则按扩展名补 bash/python3 等解释器，
    // 免得撞 "Permission denied"。路径经 FileUtil::shellQuote 转义。
    // 抽成静态纯函数便于单测。
    static QString scriptRunCommand(const QString &path, quint32 perm, bool isSymlink);

    // 在路径栏左侧显示/隐藏分屏序号徽章（多分屏时避免混淆 SFTP 目录归属）。
    // paneNumber: 当前分屏序号（1-based）；totalPanes: 总分屏数（≤1 时隐藏徽章）；
    // tabTitle: 用于 tooltip 的标签名，展示完整的“分屏 N · 标签名”。
    void setPaneIndicator(int paneNumber, int totalPanes, const QString &tabTitle);

signals:
    // 「执行脚本」：命令行交给本面板所属会话的终端执行（接线见 SshSessionTab）。
    // 刻意不自己跑 CommandExecutor：命令与输出留在终端里才看得见、Ctrl-C 停得下。
    void terminalCommandRequested(const QString &command);

protected:
    // 宽度变化后按新宽度重新截断状态栏文本。
    void resizeEvent(QResizeEvent *event) override;
    // File tree and filter keyboard shortcuts.
    bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
    void onItemDoubleClicked(QTreeWidgetItem *item, int column);
    void onItemExpanded(QTreeWidgetItem *item);
    void goUp();
    void refresh();
    void mkdir();
    void removeSelected();
    void uploadFiles();
    void downloadSelected();
    void onPathEdited(const QString &path);
    // 表头点击排序：同列切换升降序，换列重置为升序。
    void onHeaderSectionClicked(int logical);
    // 筛选栏显隐（路径栏右侧筛选按钮 toggled）。打开即聚焦，关闭即清空还原。
    void setFilterBarVisible(bool on);
    // 按 m_filterEdit 当前文本重筛整棵树（textChanged 驱动）。
    void applyFilter();
    // 检索框回车：选中并滚动到第一个可见匹配项。
    void focusFirstFilterMatch();
    // 右键菜单。对应Python: cube-shell.py::treeRight（已连接分支）
    void showContextMenu(const QPoint &pos);
    void renameSelected();
    void editSelected();
    void compressSelected();
    // 对应Python: cube-shell.py::createFile
    void createFileHere();
    // 权限（chmod）对话框。对应Python: cube-shell.py::show_auth + Auth.ok_auth
    void showPermissions();
    // 对应Python: cube-shell.py::unzip（DecompressThread）
    void decompressSelected();
    // 「执行脚本」：把 scriptRunCommand 拼出的命令行发到本会话终端执行。
    void runScriptSelected();

private:
    // 目录加载的触发来源，决定失败时怎么表现。
    //  UserRequested — 用户主动导航（路径栏/刷新/上一级）：失败必须报错，
    //                  否则用户不知道自己点的地方去不了。
    //  CwdSync       — 终端 OSC 7 上报 cwd 的联动：这是我们替用户猜的，猜错了
    //                  不能弹错误。终端 cwd 与 SFTP 通道可能压根不是同一个
    //                  命名空间（跳板机代理、chroot 过的 sftp 子系统都会这样）。
    //  Initial       — setClient 加载登录目录或恢复重连前的位置。未知初始路径
    //                  先由 SFTP 解析，失败只提示；已有路径保留兼容性回退。
    enum class LoadReason { UserRequested, CwdSync, Initial };
    // 加载并替换整棵树的根目录。preserveTree=true 用于根目录刷新：按文件名
    // 更新顶层条目，已加载的子孙分支和展开状态不丢。
    void loadPath(const QString &path, LoadReason reason = LoadReason::UserRequested,
                  bool preserveTree = false);
    // 展开节点时的懒加载；force=true 强制重新列目录（刷新）。回调按路径重新
    // 查找节点并核对请求序号，节点被删除/整树换根后旧结果不会落到新节点上。
    void loadChildren(QTreeWidgetItem *item, bool force = false);
    QTreeWidgetItem *findDirectoryItem(const QString &path) const;
    QString currentDirectoryPath() const;
    // 清空列表并显示「代理端不提供 SFTP 文件浏览」的说明行 + 状态栏文案。
    // 对应Python: cube-shell.py::_on_file_tree_unavailable（清空树 + 提示）
    void showUnavailableNotice();
    static void setUnavailableText(QTreeWidgetItem *item);
    // 写操作闸门：处于不可用态时给出统一说明并返回 true（调用方应直接 return），
    // 免得用户点上传/新建各撞一次 libssh2 原始错误。
    bool blockedByUnavailable(const QString &title);
    // 登记并启动自建 worker 线程（finished→deleteLater，QPointer 随删除自动置空），
    // 供析构函数统一 quit()+wait()，避免后台线程访问已删除的 m_sftp 等子对象。
    // 经此启动的线程析构时会被有限等待，超时将泄漏其引用对象，
    // 避免用于不可中断的超长任务。
    void startWorker(QThread *worker);
    // 重连与析构共用：使旧回调失效、停线程，并在旧 SSH 仍存活时释放组件。
    void releaseClient();
    void populate(const QString &path, const SftpFileInfoList &entries,
                  bool preserveTree = false);
    // parent=nullptr 表示顶层；只重建这一层的直接子项，目录节点已有的
    // 已加载子树原样保留。新目录先放一个占位子项，让 Qt 显示展开箭头。
    void populateDirectory(QTreeWidgetItem *parent, const QString &path,
                           const SftpFileInfoList &entries);
    // 写底部状态栏：按 label 当前宽度做省略号截断，完整文本放 tooltip，
    // 避免长错误信息把面板撑宽。所有状态输出统一走这里，不要直接 setText。
    void setStatusText(i18n::Message message);
    QString selectedRemotePath() const;
    // 全部选中项的远端路径（已剔除 ".." 条目），供删除等批量操作使用。
    QStringList selectedRemotePaths() const;
    static QString joinPath(const QString &dir, const QString &name);

    std::shared_ptr<SshClient> m_client; // shared：保证比 m_sftp 后析构（见 setClient）
    SftpClient *m_sftp = nullptr;    // child
    SftpUploaderCore *m_uploader = nullptr; // child，分片上传

    SftpTransferPanel *m_transfers = nullptr;
    QHash<QString, int> m_activeUploads;  // 远端目标 → 任务行；亦是续传元数据的 fileId
    QSet<QString> m_uploadedDirectories;
    void refreshUploadedDirectories();
    QQueue<int> m_downloadQueue;         // 文件下载和目录扫描共用一条串行队列
    int m_currentDownload = -1;
    std::shared_ptr<std::atomic<bool>> m_scanCancel;
    struct DownloadTask { QString remote, local; qint64 size; QString scanError; };
    friend struct SftpTransferFeedbackTest;
    struct DragBatch;
    void enqueueDownload(const QString &remote, const QString &local, qint64 size, bool directory = false,
                         const std::shared_ptr<DragBatch> &batch = {});
    void dispatchNextDownload();
    void scanDirectory(int id);
    static void collectDownloadRecursive(SftpClient *sftp, const QString &remoteDir,
                                         const QString &localDir, QList<DownloadTask> &out,
                                         const std::atomic<bool> &cancel);
    struct DragBatch {
        DragFilesLease storage;
        QStringList local;
        DragFilesReady deliver;
        int pending = 0;
        bool failed = false;
    };
    QHash<int, std::shared_ptr<DragBatch>> m_dragDownloads;
    void stageSelection(const QList<RemoteDragFile> &files, DragFilesReady deliver);
    void dragTaskFinished(int id);
    bool receiveDrop(const QStringList &paths, const QString &target, std::shared_ptr<QTemporaryDir> lease);
    void enqueueUpload(const QString &local, const QString &remote, std::shared_ptr<QTemporaryDir> lease = {});
    void submitUpload(int id);
    void retryTransfers(const QList<int> &ids);
    void cancelTransfers();

    FileBrowserPathBar *m_pathBar = nullptr;
    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_paneBadge = nullptr;     // 路径栏左侧的分屏序号圆角徽章
    QToolButton *m_filterBtn = nullptr; // 路径栏右侧的筛选开关（弹出/收起检索框）
    QWidget *m_filterBar = nullptr;    // 检索框所在行（默认隐藏）
    QLineEdit *m_filterEdit = nullptr;
    QTreeWidget *m_tree = nullptr;
    QLabel *m_status = nullptr;
    // 状态栏完整文本（未截断），resize 后据此重新截断。
    i18n::Message m_statusMessage;
    void refreshStatusText();

    // 空表示尚未确定初始目录，不能把未知路径当成服务器根目录展示。
    QString m_cwd;
    // 表头排序状态（跨目录保持；默认按文件名升序，与原 ls 风格预排序一致）。
    int m_sortColumn = 0;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
    // 该会话经跳板机代理（见 setBastionProxied）。
    bool m_bastionProxied = false;
    // 已判定「代理端不提供文件浏览」，列表里现在是说明行而非目录内容。
    bool m_homeLookupFailed = false;
    bool m_sftpUnavailable = false;
    // 根目录加载请求序号：回调仅接受最新请求的结果，防止乱序返回的
    // 陈旧目录数据覆盖新目录（快速连续切换根目录时）。
    quint64 m_loadSeq = 0;
    // 各目录节点共用全局递增的请求序号，但互不取消：用户可同时展开多个目录。
    quint64 m_dirLoadSeq = 0;
    // 仍可能在运行的自建 worker 线程登记表（元素被 deleteLater 后自动置空）。
    QVector<QPointer<QThread>> m_workers;
    // 当前连接的关停标志：重连/析构时置位，新连接另建一份。worker 和排队
    // 回调按值捕获，既能取消旧 I/O，也能阻止旧结果覆盖新连接的 UI。
    // shared_ptr 保证超时逃逸的线程仍可安全读取。
    std::shared_ptr<std::atomic<bool>> m_shuttingDown =
        std::make_shared<std::atomic<bool>>(false);
};

} // namespace cubeshell
