#pragma once

// file_browser_common.h — 本地/远程文件树面板共用的条目角色、筛选与排序逻辑。
//
// 本地与 SFTP 树均为五列多层级懒加载视图；两者共用同一套
// 条目角色、筛选和按兄弟节点排序的逻辑。树根首行可能是 ".." 返回上级条目。
// 排序与筛选都是纯内存操作：只处理已经加载的节点，不触发额外网络往返。
//
// 可测性约定与本工程一致：比较/匹配抽成纯函数（fileMatchesFilter /
// fileTreeSortLess），QTreeWidget 只是它们的一层薄壳（sortFileTree /
// applyFileFilter），真值表钉在 tests/file_browser_test.cpp。

#include <Qt>
#include <QtGlobal>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

class QIcon;
class QPalette;
class QTreeWidget;
class QTreeWidgetItem;

namespace cubeshell {

// ---- 条目角色布局（两棵树共用同一套，便于共用函数直接读） -----------------
constexpr int kPathRole = Qt::UserRole;        // 完整路径（远端/本地）
constexpr int kIsDirRole = Qt::UserRole + 1;   // bool
constexpr int kModeRole = Qt::UserRole + 2;    // 权限位 quint32（仅 SFTP 树用）
constexpr int kIsUpRole = Qt::UserRole + 3;    // ".." 返回上级条目
constexpr int kSymlinkTargetRole = Qt::UserRole + 4; // 符号链接目标（仅 SFTP 树用）
constexpr int kSizeRole = Qt::UserRole + 5;    // 裸字节数 qint64（排序用，显示文本是格式化串）
constexpr int kMtimeRole = Qt::UserRole + 6;   // 裸修改时间 qint64 秒级 epoch（同上）
constexpr int kIsPlaceholderRole = Qt::UserRole + 7; // 未加载目录的占位子项
constexpr int kIsHiddenRole = Qt::UserRole + 8; // 本地隐藏属性 / 远端点文件
constexpr int kChildrenStateRole = Qt::UserRole + 20; // 本地/SFTP 目录加载状态

enum ChildrenState { ChildrenNotLoaded = 0, ChildrenLoading, ChildrenLoaded };

// ---- 筛选 ---------------------------------------------------------------
// 文件名子串匹配（忽略大小写）；空 needle 恒真。抽成纯函数便于单测。
bool fileMatchesFilter(const QString &name, const QString &needle);

// 递归处理所有已加载节点：不匹配项隐藏；目录自身不匹配但后代匹配时保留
// 该目录，避免把命中项的祖先藏掉。占位项与 ".." 不参与匹配计数。
// 返回名称自身匹配的条目数（不含仅为命中项保留的祖先目录）。
// showHidden=false excludes the entire hidden subtree, even when a child matches.
int applyFileFilter(QTreeWidget *tree, const QString &needle, bool showHidden = true);

// ---- 排序 ---------------------------------------------------------------
// 排序所需的条目裸值快照（显示文本已格式化，不能直接比）。
struct FileSortKey {
    QString name;       // 文件名（不含路径）
    bool isDir = false;
    qint64 size = 0;    // 字节
    qint64 mtime = 0;   // 秒级 epoch
    QString perm;       // 权限串（"drwxr-xr-x"）
    QString owner;      // 所有者/组
};

// 树条目排序比较（less 语义，可直接喂 std::sort）：
//  - column: 0 名称（忽略前导点、忽略大小写，沿用原 ls 风格；此列目录恒在
//    文件前，升降序都保持）/ 1 大小 / 2 修改日期 / 3 权限 / 4 所有者；
//  - 非名称列全局混排（目录不提前），保证列值整列单调——目录分组会在
//    目录/文件分界处造成"顺序倒退"，用户看到的就是"排序是乱的"；
//  - 列值平局时以名称排序裁决，保证结果稳定；
//  - 不处理 ".." 条目：由 sortFileTree 先摘出、恒置顶（升降序都不动）。
bool fileTreeSortLess(int column, Qt::SortOrder order,
                      const FileSortKey &a, const FileSortKey &b);

// 递归对每组兄弟条目按 column/order 重排：顶层 ".." 条目恒置顶，其余按
// fileTreeSortLess 排序后原序插回（不销毁 item，选中态/展开态/隐藏态都保留）。
// root 非空时仅重排 root 的子树，避免摘除/插回祖先或兄弟节点导致持久索引失效。
void sortFileTree(QTreeWidget *tree, int column, Qt::SortOrder order,
                  QTreeWidgetItem *root = nullptr);

// ---- 列表字号 -------------------------------------------------------------
// 设置文件目录树的字号，不逐个修改 item：已有节点与后续懒加载节点都会继承
// 树控件字体。桌面平台使用磅值；OHOS 使用像素值并显式考虑屏幕密度，规避
// 平台插件 setPointSize 不随 devicePixelRatio 缩放的问题。非法字号直接忽略。
void setFileTreeFontSize(QTreeWidget *tree, int pointSize);

// ---- 本地文件复制 / 删除的规划与执行 ---------------------------------------
// 本机面板的"上传 / 下载"都是本地复制。此前复制前直接 QFile::remove(目标)，
// 同名文件被静默覆盖；这里拆成"规划（纯函数，可单测）→ 询问 → 执行"三步，
// 询问放在面板里，规划与执行不碰任何控件。

// 一对 (源, 目标) 绝对路径。
struct LocalCopyJob {
    QString src;
    QString dst;
};

struct LocalCopyPlan {
    QList<LocalCopyJob> jobs;   // 真正要执行的复制
    QStringList conflicts;      // jobs 中目标已存在的文件名：需要问一次"覆盖 / 跳过"
    QStringList duplicates;     // 同一批里目标路径撞车的源文件名（后到者），无法同时落地
};

// 规划一批复制：
//  - 源与目标是同一个文件（往所在目录"上传"它自己）直接丢弃，既不复制也不算冲突
//    ——否则"覆盖"会先删目标，也就是删掉源；
//  - 同一批里两个源落到同一个目标时只保留先到的，后到的记入 duplicates。
bool isRecursiveCopy(const QString &source, const QString &targetDirectory);
LocalCopyPlan planLocalCopy(const QList<LocalCopyJob> &requested);

// 按计划逐个复制，返回失败的源文件名。
//  - overwrite=false：目标已存在的跳过（不算失败）；
//  - overwrite=true：先复制到同卷的独占临时目录，再原子替换目标；复制或提交
//    失败不会破坏原有的同名文件，也不清理其它任务的文件；
//  - shouldCancel 在每个文件开始前问一次，返回 true 即停（已复制的保留）；
//  - progress(index, fileName) 在每个文件开始前回调。
// 不碰任何控件，可在工作线程调用。
QStringList runLocalCopy(const QList<LocalCopyJob> &jobs, bool overwrite,
                         const std::function<bool()> &shouldCancel = {},
                         const std::function<void(int, const QString &)> &progress = {});

// 删除前剔除"祖先目录也在列表里"的路径（以及重复项）：同时选中目录和它里面的
// 文件时，目录进回收站后子项已不存在，逐个处理会把它们误报成"无法移到回收站"。
QStringList pruneNestedPaths(const QStringList &paths);

// 确认框里列文件名：最多列 maxShown 个，其余折成"…等共 N 项"，避免对话框撑出屏幕。
QString summarizeFileNames(const QStringList &names, int maxShown = 8);

// ---- 筛选按钮图标 ---------------------------------------------------------
// 手绘放大镜（QPainter），随调色板着色，深浅色主题下都可见；
// 资源包里本没有搜索图标，免得为一个 16px 图标新增二进制资源。
QIcon fileFilterIcon(const QPalette &pal);

} // namespace cubeshell
