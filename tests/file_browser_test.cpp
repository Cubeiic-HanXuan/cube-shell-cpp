// 文件树筛选/排序共用逻辑（file_browser_common.h）的单测：纯函数，无显示环境。
//
// 钉住两条用户可感知的行为：
//  1) 筛选：子串、忽略大小写，空筛选词恒真——写错一处用户就会"找不到明明
//     存在的文件"。
//  2) 排序：目录恒在文件前（升降序都保持）、数值列（大小/日期）按裸值比而
//     非格式化文本、列值平局以名称裁决、降序只翻转列比较不翻转目录分组。
//     其中"降序保持目录在前"是最容易写反的一条（直接对 less 取反就会把
//     目录甩到文件后面，还顺带破坏严格弱序）。

#include <QApplication>
#include <QContextMenuEvent>
#include <QDebug>
#include <QDrag>
#include <QDragMoveEvent>
#include <QTimer>
#include <QMimeData>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QTabBar>
#include <QThread>
#include "browser_file_tree.h"
#include "terminal_tab_widget.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QProgressDialog>
#include <QSpinBox>
#include <QString>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include "file_browser_common.h"
#include "file_icons.h"
#include "dialogs/SettingsDialog.h"
#include "local_file_browser_widget.h"
#include "sftp_browser_widget.h"
#include "util/ThemeManager.h"

#include <QAbstractItemDelegate>
#include <QImage>
#include <QPainter>
#include <QStyleOptionViewItem>

using namespace cubeshell;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { qWarning() << "FAIL:" << #cond << "line" << __LINE__; ++failures; } } while (0)

static FileSortKey key(const QString &name, bool isDir, qint64 size = 0,
                       qint64 mtime = 0, const QString &perm = QString(),
                       const QString &owner = QString())
{
    FileSortKey k;
    k.name = name;
    k.isDir = isDir;
    k.size = size;
    k.mtime = mtime;
    k.perm = perm;
    k.owner = owner;
    return k;
}

static void testMatchesFilter()
{
    // 空筛选词恒真（收起检索框时列表必须完整还原）。
    CHECK(fileMatchesFilter(QStringLiteral("a.log"), QString()));
    CHECK(fileMatchesFilter(QStringLiteral(".hidden"), QString()));

    // 子串匹配，忽略大小写。
    CHECK(fileMatchesFilter(QStringLiteral("nginx.conf"), QStringLiteral("conf")));
    CHECK(fileMatchesFilter(QStringLiteral("README.md"), QStringLiteral("readme")));
    CHECK(fileMatchesFilter(QStringLiteral("App.log"), QStringLiteral("app")));

    // 非子串不中；只命中部分字符也不中（必须是连续子串）。
    CHECK(!fileMatchesFilter(QStringLiteral("a.log"), QStringLiteral("logg")));
    CHECK(!fileMatchesFilter(QStringLiteral("ab.txt"), QStringLiteral("ac")));
}

static void testNameSortColumn()
{
    using S = Qt::SortOrder;
    // 忽略大小写。
    CHECK(fileTreeSortLess(0, S::AscendingOrder,
                           key(QStringLiteral("abc"), false), key(QStringLiteral("Def"), false)));
    CHECK(!fileTreeSortLess(0, S::AscendingOrder,
                            key(QStringLiteral("Def"), false), key(QStringLiteral("abc"), false)));
    // 隐藏文件前导点不参与排序：".env" 按 "env" 排。
    CHECK(fileTreeSortLess(0, S::AscendingOrder,
                           key(QStringLiteral(".env"), false), key(QStringLiteral("zeta"), false)));
    // 降序翻转。
    CHECK(fileTreeSortLess(0, S::DescendingOrder,
                           key(QStringLiteral("Def"), false), key(QStringLiteral("abc"), false)));
    // 相等元素 comp(a,a) 必须为 false（严格弱序，std::sort 的 UB 防线）。
    CHECK(!fileTreeSortLess(0, S::AscendingOrder,
                            key(QStringLiteral("a"), false), key(QStringLiteral("a"), false)));
    CHECK(!fileTreeSortLess(0, S::DescendingOrder,
                            key(QStringLiteral("a"), false), key(QStringLiteral("a"), false)));
}

// 目录分组只适用于名称列：升降序都保持目录在前。
static void testDirsFirstOnNameColumn()
{
    using S = Qt::SortOrder;
    const FileSortKey dir = key(QStringLiteral("zdir"), true);
    const FileSortKey file = key(QStringLiteral("afile"), false);
    CHECK(fileTreeSortLess(0, S::AscendingOrder, dir, file));
    CHECK(!fileTreeSortLess(0, S::AscendingOrder, file, dir));
    CHECK(fileTreeSortLess(0, S::DescendingOrder, dir, file));
    CHECK(!fileTreeSortLess(0, S::DescendingOrder, file, dir));
}

// 非名称列全列单调混排：目录不提前，只按列值比。钉住这条是因为此前
// "目录恒在前"让日期列在目录/文件分界处倒退，用户看到的就是"排序是乱的"。
static void testNonNameColumnsAreGloballyMonotonic()
{
    using S = Qt::SortOrder;
    // 目录的 mtime 更新，升序时也排在新文件之后（不按目录身份提前）。
    const FileSortKey newerDir = key(QStringLiteral("zdir"), true, 0, 3000);
    const FileSortKey olderFile = key(QStringLiteral("afile"), false, 0, 1000);
    CHECK(fileTreeSortLess(2, S::AscendingOrder, olderFile, newerDir));
    CHECK(fileTreeSortLess(2, S::DescendingOrder, newerDir, olderFile));
    // 大小列同理：小文件排在大目录之前。
    const FileSortKey bigDir = key(QStringLiteral("zdir"), true, 4096);
    const FileSortKey tinyFile = key(QStringLiteral("afile"), false, 10);
    CHECK(fileTreeSortLess(1, S::AscendingOrder, tinyFile, bigDir));
}

static void testNumericColumns()
{
    using S = Qt::SortOrder;
    // 大小按裸字节数比：1 GB > 4 MB（格式化文本直接比字符串会比错）。
    const FileSortKey small = key(QStringLiteral("small"), false, 4 * 1024 * 1024);
    const FileSortKey big = key(QStringLiteral("big"), false, 1024LL * 1024 * 1024);
    CHECK(fileTreeSortLess(1, S::AscendingOrder, small, big));
    CHECK(fileTreeSortLess(1, S::DescendingOrder, big, small));

    // 日期按裸 epoch 秒比。
    const FileSortKey older = key(QStringLiteral("older"), false, 0, 1000);
    const FileSortKey newer = key(QStringLiteral("newer"), false, 0, 2000);
    CHECK(fileTreeSortLess(2, S::AscendingOrder, older, newer));
    CHECK(fileTreeSortLess(2, S::DescendingOrder, newer, older));

    // 大小平局以名称裁决（结果稳定，不依赖插入顺序）。
    const FileSortKey a = key(QStringLiteral("a"), false, 100);
    const FileSortKey b = key(QStringLiteral("b"), false, 100);
    CHECK(fileTreeSortLess(1, S::AscendingOrder, a, b));
    CHECK(!fileTreeSortLess(1, S::AscendingOrder, b, a));
}

static void testTextColumns()
{
    using S = Qt::SortOrder;
    const FileSortKey x = key(QStringLiteral("x"), false, 0, 0,
                              QStringLiteral("-rw-r--r--"), QStringLiteral("alice"));
    const FileSortKey y = key(QStringLiteral("y"), false, 0, 0,
                              QStringLiteral("-rwxr-xr-x"), QStringLiteral("bob"));
    CHECK(fileTreeSortLess(3, S::AscendingOrder, x, y));
    CHECK(fileTreeSortLess(4, S::AscendingOrder, x, y));
    CHECK(fileTreeSortLess(4, S::DescendingOrder, y, x));
}

// 端到端：模拟 populate 的条目创建（含裸值 role），验证 sortFileTree 对
// 大小/日期列的真实重排——钉住"role 没存上 → 按这两列排了等于没排"这类
// 隐蔽回归（全部 0 值平局后退化为名称序，用户看到的就是"点了没反应"）。
static void testSortFileTreeEndToEnd()
{
    QTreeWidget tree;
    tree.setColumnCount(5);
    const auto add = [&tree](const QString &name, bool isDir, qint64 size, qint64 mtime) {
        auto *item = new QTreeWidgetItem(&tree);
        item->setText(0, name);
        item->setData(0, kIsDirRole, isDir);
        item->setData(0, kSizeRole, size);
        item->setData(0, kMtimeRole, mtime);
        return item;
    };
    add(QStringLiteral(".."), true, 0, 0)->setData(0, kIsUpRole, true);
    add(QStringLiteral("big.bin"), false, 1 << 30, 100);
    add(QStringLiteral("mid.bin"), false, 1 << 20, 300);
    add(QStringLiteral("small.bin"), false, 100, 200);
    // 一个目录混在里面：大小/日期列应全列单调混排（不提前），名称列才提前。
    add(QStringLiteral("zdir"), true, 50, 250);

    // 大小升序：".." 置顶，其后 zdir(50) → small(100) → mid → big，全列单调
    sortFileTree(&tree, 1, Qt::AscendingOrder);
    CHECK(tree.topLevelItem(0)->text(0) == QStringLiteral(".."));
    CHECK(tree.topLevelItem(1)->text(0) == QStringLiteral("zdir"));
    CHECK(tree.topLevelItem(2)->text(0) == QStringLiteral("small.bin"));
    CHECK(tree.topLevelItem(3)->text(0) == QStringLiteral("mid.bin"));
    CHECK(tree.topLevelItem(4)->text(0) == QStringLiteral("big.bin"));

    // 大小降序：".." 仍置顶，big 排最前
    sortFileTree(&tree, 1, Qt::DescendingOrder);
    CHECK(tree.topLevelItem(0)->text(0) == QStringLiteral(".."));
    CHECK(tree.topLevelItem(1)->text(0) == QStringLiteral("big.bin"));
    CHECK(tree.topLevelItem(4)->text(0) == QStringLiteral("zdir"));

    // 日期升序：100(big) → 200(small) → 250(zdir) → 300(mid)，目录不提前
    sortFileTree(&tree, 2, Qt::AscendingOrder);
    CHECK(tree.topLevelItem(0)->text(0) == QStringLiteral(".."));
    CHECK(tree.topLevelItem(1)->text(0) == QStringLiteral("big.bin"));
    CHECK(tree.topLevelItem(2)->text(0) == QStringLiteral("small.bin"));
    CHECK(tree.topLevelItem(3)->text(0) == QStringLiteral("zdir"));
    CHECK(tree.topLevelItem(4)->text(0) == QStringLiteral("mid.bin"));

    // 日期降序
    sortFileTree(&tree, 2, Qt::DescendingOrder);
    CHECK(tree.topLevelItem(1)->text(0) == QStringLiteral("mid.bin"));
    CHECK(tree.topLevelItem(4)->text(0) == QStringLiteral("big.bin"));

    // 名称升序：目录提前（zdir 排在所有文件之前）
    sortFileTree(&tree, 0, Qt::AscendingOrder);
    CHECK(tree.topLevelItem(1)->text(0) == QStringLiteral("zdir"));
    CHECK(tree.topLevelItem(2)->text(0) == QStringLiteral("big.bin"));
}

// 端到端：applyFileFilter 隐藏不匹配项，".." 在有筛选词时隐藏，清空后还原。
static void testApplyFileFilterEndToEnd()
{
    QTreeWidget tree;
    tree.setColumnCount(5);
    const auto add = [&tree](const QString &name, bool isUp = false) {
        auto *item = new QTreeWidgetItem(&tree);
        item->setText(0, name);
        item->setData(0, kIsUpRole, isUp);
        return item;
    };
    add(QStringLiteral(".."), true);
    add(QStringLiteral("nginx.conf"));
    add(QStringLiteral("app.log"));
    add(QStringLiteral("readme.md"));

    int visible = applyFileFilter(&tree, QStringLiteral("log"));
    CHECK(visible == 1);
    CHECK(tree.topLevelItem(0)->isHidden());               // ".." 随筛选隐藏
    CHECK(tree.topLevelItem(1)->isHidden());               // nginx.conf
    CHECK(!tree.topLevelItem(2)->isHidden());              // app.log
    CHECK(tree.topLevelItem(3)->isHidden());               // readme.md

    visible = applyFileFilter(&tree, QString());
    CHECK(visible == 3);
    for (int i = 0; i < tree.topLevelItemCount(); ++i)
        CHECK(!tree.topLevelItem(i)->isHidden());
}

// 多层级 SFTP 树：排序只在兄弟节点之间进行；筛选命中深层文件时保留祖先，
// 未加载目录的占位项不参与匹配或计数。
static void testNestedTreeSortAndFilter()
{
    QTreeWidget tree;
    tree.setColumnCount(5);
    auto *folder = new QTreeWidgetItem(&tree);
    folder->setText(0, QStringLiteral("folder"));
    folder->setData(0, kIsDirRole, true);
    const auto addChild = [folder](const QString &name) {
        auto *item = new QTreeWidgetItem(folder);
        item->setText(0, name);
        return item;
    };
    addChild(QStringLiteral("z-last"));
    addChild(QStringLiteral("needle.txt"));
    addChild(QStringLiteral("a-first"));
    auto *placeholder = addChild(QStringLiteral("正在加载…"));
    placeholder->setData(0, kIsPlaceholderRole, true);

    tree.expandItem(folder);
    tree.setCurrentItem(folder->child(1)); // needle.txt
    sortFileTree(&tree, 0, Qt::AscendingOrder);
    CHECK(folder->isExpanded()); // 排序不能把用户已经展开的分支收起
    CHECK(tree.currentItem() && tree.currentItem()->text(0) == QStringLiteral("needle.txt"));
    CHECK(tree.currentItem()->isSelected());
    CHECK(folder->child(0)->text(0) == QStringLiteral("a-first"));
    CHECK(folder->child(1)->text(0) == QStringLiteral("needle.txt"));
    CHECK(folder->child(2)->text(0) == QStringLiteral("z-last"));

    int visible = applyFileFilter(&tree, QStringLiteral("needle"));
    CHECK(visible == 1);
    CHECK(!folder->isHidden()); // 自身不匹配，但它是命中项的祖先
    CHECK(folder->child(0)->isHidden());
    CHECK(!folder->child(1)->isHidden());
    CHECK(folder->child(2)->isHidden());
    CHECK(placeholder->isHidden());

    visible = applyFileFilter(&tree, QString());
    CHECK(visible == 4); // 顶层目录 + 三个真实子项，不含占位项
    CHECK(!folder->isHidden());
    CHECK(!placeholder->isHidden()); // 清空筛选后恢复加载提示
}

// 本地面板端到端：使用临时目录验证 macOS 风格交互——单击文件夹图标展开/收起子级，
// 单击名称仅选中，双击（或回车）直接进入文件夹，不访问网络。
static void testLocalLazyLoadingTree()
{
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const QString root = QDir(tmp.path()).canonicalPath();
    CHECK(QDir().mkpath(root + QStringLiteral("/alpha/sub")));
    QFile deep(root + QStringLiteral("/alpha/sub/deep.txt"));
    CHECK(deep.open(QIODevice::WriteOnly));
    CHECK(deep.write("deep") == 4);
    deep.close();
    QFile top(root + QStringLiteral("/top.txt"));
    CHECK(top.open(QIODevice::WriteOnly));
    top.close();

    LocalFileBrowserWidget browser;
    browser.resize(480, 360);
    browser.setRootPath(root);
    browser.show();
    QApplication::processEvents();
    auto *tree = dynamic_cast<BrowserFileTree *>(browser.findChild<QTreeWidget *>());
    CHECK(tree);
    if (!tree)
        return;
    CHECK(tree->rootIsDecorated());
    CHECK(tree->indentation() > 0);
    const auto topLevel = [tree](const QString &name) -> QTreeWidgetItem * {
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = tree->topLevelItem(i);
            if (item->text(0) == name)
                return item;
        }
        return nullptr;
    };
    const auto directChild = [](QTreeWidgetItem *parent, const QString &name) -> QTreeWidgetItem * {
        for (int i = 0; i < parent->childCount(); ++i) {
            if (parent->child(i)->text(0) == name)
                return parent->child(i);
        }
        return nullptr;
    };
    QWidget *vp = tree->viewport();
    const auto sendMouse = [vp](QEvent::Type type, const QPoint &pos, Qt::MouseButton button,
                                Qt::MouseButtons buttons, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QMouseEvent ev(type, pos, vp->mapToGlobal(pos), button, buttons, mods);
        QApplication::sendEvent(vp, &ev);
    };
    const auto clickAt = [&](const QPoint &pos, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        sendMouse(QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton, mods);
        sendMouse(QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton, mods);
    };
    const auto doubleClickAt = [&](const QPoint &pos) {
        sendMouse(QEvent::MouseButtonPress, pos, Qt::LeftButton, Qt::LeftButton);
        sendMouse(QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
        sendMouse(QEvent::MouseButtonDblClick, pos, Qt::LeftButton, Qt::LeftButton);
        sendMouse(QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
    };

    QTreeWidgetItem *alpha = topLevel(QStringLiteral("alpha"));
    QTreeWidgetItem *topFile = topLevel(QStringLiteral("top.txt"));
    QTreeWidgetItem *upItem = topLevel(QStringLiteral(".."));
    CHECK(alpha && topFile && upItem);
    if (!alpha || !topFile || !upItem)
        return;
    CHECK(alpha->childCount() == 1); // 未加载目录只有占位项
    CHECK(alpha->child(0)->data(0, kIsPlaceholderRole).toBool());

    // 文件与 ".." 行不返回目录图标点击热区。
    CHECK(!tree->folderIconRect(tree->indexFromItem(topFile, 0)).isValid());
    CHECK(!tree->folderIconRect(tree->indexFromItem(upItem, 0)).isValid());

    const QRect alphaIconRect = tree->folderIconRect(tree->indexFromItem(alpha, 0));
    const QRect alphaRowRect = tree->visualItemRect(alpha);
    CHECK(alphaIconRect.isValid());
    const QPoint alphaTextPos(alphaIconRect.right() + 12, alphaRowRect.center().y());

    // 单击目录文字区域只选中，不展开、不切换根目录。
    clickAt(alphaTextPos);
    CHECK(tree->currentItem() == alpha);
    CHECK(!alpha->isExpanded());
    CHECK(browser.rootPath() == root);

    // 修饰键+单击目录图标只用于多选，不展开。
    clickAt(alphaIconRect.center(), Qt::ShiftModifier);
    CHECK(!alpha->isExpanded());

    // 从目录图标起手拖动也不应误触展开。
    QTimer::singleShot(0, tree, &QDrag::cancel);
    sendMouse(QEvent::MouseButtonPress, alphaIconRect.center(), Qt::LeftButton, Qt::LeftButton);
    sendMouse(QEvent::MouseMove, alphaIconRect.center() + QPoint(QApplication::startDragDistance() + 6, 0),
              Qt::NoButton, Qt::LeftButton);
    sendMouse(QEvent::MouseButtonRelease, alphaIconRect.center(), Qt::LeftButton, Qt::NoButton);
    CHECK(!alpha->isExpanded());

    // 单击文件夹图标：原地展开并懒加载子级，不改变树根。
    clickAt(alphaIconRect.center());
    CHECK(browser.rootPath() == root);
    CHECK(alpha->isExpanded());
    QTreeWidgetItem *sub = directChild(alpha, QStringLiteral("sub"));
    CHECK(sub);
    if (!sub)
        return;

    const QRect subIconRect = tree->folderIconRect(tree->indexFromItem(sub, 0));
    CHECK(subIconRect.isValid());
    clickAt(subIconRect.center());
    CHECK(sub->isExpanded());
    CHECK(directChild(sub, QStringLiteral("deep.txt")));
    CHECK(browser.rootPath() == root);

    // 从顶层文件触发根目录刷新，两个已展开层级都必须保留。
    tree->setCurrentItem(topFile);
    CHECK(QMetaObject::invokeMethod(&browser, "refresh", Qt::DirectConnection));
    CHECK(alpha->isExpanded());
    CHECK(sub->isExpanded());
    CHECK(directChild(sub, QStringLiteral("deep.txt")));

    // 再次单击文件夹图标：收起目录；再点一次重新展开且子项不丢。
    clickAt(alphaIconRect.center());
    CHECK(!alpha->isExpanded());
    CHECK(browser.rootPath() == root);
    clickAt(alphaIconRect.center());
    CHECK(alpha->isExpanded());
    CHECK(directChild(sub, QStringLiteral("deep.txt")));

    // 双击展开状态下的嵌套文件夹名称：直接进入该文件夹，路径栏与树根同步更新。
    const QRect subRowRect = tree->visualItemRect(sub);
    const QPoint subTextPos(tree->folderIconRect(tree->indexFromItem(sub, 0)).right() + 12,
                            subRowRect.center().y());
    doubleClickAt(subTextPos);
    CHECK(QDir(browser.rootPath()) == QDir(root + QStringLiteral("/alpha/sub")));
    CHECK(topLevel(QStringLiteral("deep.txt")) != nullptr);

    // 双击 ".." 返回上级目录。
    QTreeWidgetItem *subUp = topLevel(QStringLiteral(".."));
    CHECK(subUp);
    if (subUp)
        doubleClickAt(tree->visualItemRect(subUp).center());
    CHECK(QDir(browser.rootPath()) == QDir(root + QStringLiteral("/alpha")));

    // 双击文件夹图标区域同样直接进入文件夹。
    QTreeWidgetItem *subInAlpha = topLevel(QStringLiteral("sub"));
    CHECK(subInAlpha);
    if (subInAlpha) {
        const QRect iconRect = tree->folderIconRect(tree->indexFromItem(subInAlpha, 0));
        CHECK(iconRect.isValid());
        doubleClickAt(iconRect.center());
    }
    CHECK(QDir(browser.rootPath()) == QDir(root + QStringLiteral("/alpha/sub")));

    // 键盘：退格回上级目录，回车等同双击（直接进入选中文件夹）。
    const auto press = [tree](int key) {
        QKeyEvent ev(QEvent::KeyPress, key, Qt::NoModifier);
        QApplication::sendEvent(tree, &ev);
    };
    press(Qt::Key_Backspace);
    CHECK(QDir(browser.rootPath()) == QDir(root + QStringLiteral("/alpha")));
    press(Qt::Key_Backspace);
    CHECK(QDir(browser.rootPath()) == QDir(root));
    QTreeWidgetItem *alphaAgain = topLevel(QStringLiteral("alpha"));
    CHECK(alphaAgain);
    if (alphaAgain) {
        tree->setCurrentItem(alphaAgain);
        press(Qt::Key_Return);
        CHECK(QDir(browser.rootPath()) == QDir(root + QStringLiteral("/alpha")));
    }
    press(Qt::Key_Backspace);
    CHECK(QDir(browser.rootPath()) == QDir(root));
    press(Qt::Key_Backspace);
    CHECK(QDir(browser.rootPath()) == QDir(QFileInfo(root).absolutePath()));
}

static bool writeFile(const QString &path, const QByteArray &content)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(content) == content.size();
}

static QByteArray readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<unreadable>");
}

// 本地复制的规划与执行：同名不再静默覆盖，自己复制到自己不会删掉源，
// 同一批里撞车的目标不会悄悄丢一个。
static void testLocalCopyPlanning()
{
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const QString srcDir = tmp.path() + QStringLiteral("/src");
    const QString otherDir = tmp.path() + QStringLiteral("/other");
    const QString dstDir = tmp.path() + QStringLiteral("/dst");
    CHECK(QDir().mkpath(srcDir) && QDir().mkpath(otherDir) && QDir().mkpath(dstDir));
    CHECK(writeFile(srcDir + QStringLiteral("/a.txt"), "new-a"));
    CHECK(writeFile(srcDir + QStringLiteral("/b.txt"), "new-b"));
    CHECK(writeFile(otherDir + QStringLiteral("/b.txt"), "other-b"));
    CHECK(writeFile(dstDir + QStringLiteral("/a.txt"), "old-a"));

    const QList<LocalCopyJob> requested = {
        {srcDir + QStringLiteral("/a.txt"), dstDir + QStringLiteral("/a.txt")},    // 目标已存在
        {srcDir + QStringLiteral("/b.txt"), dstDir + QStringLiteral("/b.txt")},    // 新文件
        {otherDir + QStringLiteral("/b.txt"), dstDir + QStringLiteral("/b.txt")},  // 与上一条撞车
        {dstDir + QStringLiteral("/a.txt"), dstDir + QStringLiteral("/a.txt")},    // 自己复制到自己
    };
    const LocalCopyPlan plan = planLocalCopy(requested);
    CHECK(plan.jobs.size() == 2);
    CHECK(plan.conflicts == QStringList({QStringLiteral("a.txt")}));
    CHECK(plan.duplicates == QStringList({QStringLiteral("b.txt")}));

    // 跳过同名：已有文件原样保留，新文件照常复制，跳过不算失败。
    QStringList seen;
    QStringList failed = runLocalCopy(plan.jobs, /*overwrite=*/false, {},
                                      [&seen](int, const QString &name) { seen << name; });
    CHECK(failed.isEmpty());
    CHECK(seen == QStringList({QStringLiteral("a.txt"), QStringLiteral("b.txt")}));
    CHECK(readFile(dstDir + QStringLiteral("/a.txt")) == "old-a");
    CHECK(readFile(dstDir + QStringLiteral("/b.txt")) == "new-b");

    // 覆盖：目标换成新内容，目录里不留临时文件。
    failed = runLocalCopy(plan.jobs, /*overwrite=*/true);
    CHECK(failed.isEmpty());
    CHECK(readFile(dstDir + QStringLiteral("/a.txt")) == "new-a");
    CHECK(QDir(dstDir).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot).size() == 2);

    // 覆盖失败（源不存在）不能把原有的同名文件弄丢。
    failed = runLocalCopy({{srcDir + QStringLiteral("/missing.txt"), dstDir + QStringLiteral("/a.txt")}},
                          /*overwrite=*/true);
    CHECK(failed == QStringList({QStringLiteral("missing.txt")}));
    CHECK(readFile(dstDir + QStringLiteral("/a.txt")) == "new-a");
    CHECK(QDir(dstDir).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot).size() == 2);

    // 以前 100 个候选临时名都被占用时，会把最后一个原有文件当成自己的删掉。
    QStringList occupied;
    for (int i = 0; i < 100; ++i) {
        const QString name = dstDir + QStringLiteral("/.a.txt.cubeshell-tmp")
            + (i ? QString::number(i) : QString());
        CHECK(writeFile(name, "keep-me"));
        occupied << name;
    }
    CHECK(writeFile(srcDir + QStringLiteral("/a.txt"), "replacement"));
    failed = runLocalCopy({requested.first()}, true);
    CHECK(failed.isEmpty());
    CHECK(readFile(dstDir + QStringLiteral("/a.txt")) == "replacement");
    for (const QString &path : occupied)
        CHECK(readFile(path) == "keep-me");

    // 提交阶段失败（目标是非空目录），不能损坏目标或留下临时副本。
    const QString blocked = dstDir + QStringLiteral("/not-a-file");
    CHECK(QDir().mkdir(blocked));
    CHECK(writeFile(blocked + QStringLiteral("/child"), "keep-child"));
    const auto entries = [&] { return QDir(dstDir).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot); };
    const QStringList before = entries();
    CHECK(runLocalCopy({{requested.first().src, blocked}}, true) == QStringList{QStringLiteral("a.txt")});
    CHECK(entries() == before);
    CHECK(readFile(blocked + QStringLiteral("/child")) == "keep-child");

    // 自己复制到自己：规划阶段就丢弃，源文件必须还在。
    const LocalCopyPlan selfPlan = planLocalCopy(
        {{dstDir + QStringLiteral("/a.txt"), dstDir + QStringLiteral("/./a.txt")}});
    CHECK(selfPlan.jobs.isEmpty() && selfPlan.conflicts.isEmpty());
    CHECK(readFile(dstDir + QStringLiteral("/a.txt")) == "replacement");

    // 取消：在第二个文件开始前停下，已复制的保留。
    const QString cancelDir = tmp.path() + QStringLiteral("/cancel");
    CHECK(QDir().mkpath(cancelDir));
    int asked = 0;
    failed = runLocalCopy({{srcDir + QStringLiteral("/a.txt"), cancelDir + QStringLiteral("/a.txt")},
                           {srcDir + QStringLiteral("/b.txt"), cancelDir + QStringLiteral("/b.txt")}},
                          false, [&asked]() { return ++asked > 1; });
    CHECK(failed.isEmpty());
    CHECK(QFileInfo::exists(cancelDir + QStringLiteral("/a.txt")));
    CHECK(!QFileInfo::exists(cancelDir + QStringLiteral("/b.txt")));
}

// 本地文件树「执行脚本」的扩展名边界与跨平台命令拼装。
static void testLocalScriptCommands()
{
    using W = LocalFileBrowserWidget;

    CHECK(W::looksLikeScript(QStringLiteral("deploy.sh"), false));
    CHECK(W::looksLikeScript(QStringLiteral("open.command"), false));
    CHECK(W::looksLikeScript(QStringLiteral("backup.py"), false));
    CHECK(W::looksLikeScript(QStringLiteral("release.v2.js"), false));
    CHECK(!W::looksLikeScript(QStringLiteral("scripts.sh"), true));
    CHECK(!W::looksLikeScript(QStringLiteral(".sh"), false));
    CHECK(!W::looksLikeScript(QStringLiteral("program"), false));
    CHECK(!W::looksLikeScript(QStringLiteral("notes.txt"), false));

#ifdef Q_OS_WIN
    CHECK(W::looksLikeScript(QStringLiteral("build.bat"), false));
    CHECK(W::looksLikeScript(QStringLiteral("deploy.cmd"), false));
    CHECK(W::looksLikeScript(QStringLiteral("install.ps1"), false));
    const QString bat = W::scriptRunCommand(QStringLiteral("C:/work/my script.bat"), 0, false);
    CHECK(bat == QStringLiteral("& \"C:/work/my script.bat\""));
    const QString py = W::scriptRunCommand(QStringLiteral("C:/work/a.py"), 0, false);
    CHECK(py.endsWith(QStringLiteral(" \"C:/work/a.py\""))
          && (py.startsWith(QStringLiteral("python")) || py.contains(QStringLiteral("py.exe"))));
#else
    CHECK(!W::looksLikeScript(QStringLiteral("build.bat"), false));
    CHECK(W::scriptRunCommand(QStringLiteral("/tmp/my script.sh"), 0755, false)
          == QStringLiteral("'/tmp/my script.sh'"));
    CHECK(W::scriptRunCommand(QStringLiteral("/tmp/my script.sh"), 0644, false)
          == QStringLiteral("sh '/tmp/my script.sh'"));
    CHECK(W::scriptRunCommand(QStringLiteral("/tmp/a.py"), 0644, false)
          == QStringLiteral("python3 /tmp/a.py"));
    CHECK(W::scriptRunCommand(QStringLiteral("/tmp/link.sh"), 0777, true)
          == QStringLiteral("sh /tmp/link.sh"));
#endif
}

#ifdef CUBESHELL_WITH_LOCALPTY
// 右键动作最终必须发出命令信号，而不是在文件浏览器线程里另起一个无终端进程。
static void testLocalScriptSignal()
{
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const QString path = QDir(tmp.path()).filePath(QStringLiteral("run.sh"));
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(file.write("echo local\n") > 0);
    file.close();

    LocalFileBrowserWidget browser;
    browser.setRootPath(tmp.path());
    auto *tree = browser.findChild<QTreeWidget *>();
    CHECK(tree);
    if (!tree)
        return;
    QTreeWidgetItem *script = nullptr;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        if (tree->topLevelItem(i)->text(0) == QStringLiteral("run.sh")) {
            script = tree->topLevelItem(i);
            break;
        }
    }
    CHECK(script);
    if (!script)
        return;

    tree->setCurrentItem(script);
    QString received;
    int count = 0;
    QObject::connect(&browser, &LocalFileBrowserWidget::terminalCommandRequested,
                     [&received, &count](const QString &command) {
        received = command;
        ++count;
    });
    CHECK(QMetaObject::invokeMethod(&browser, "runScriptSelected", Qt::DirectConnection));
    CHECK(count == 1);
    CHECK(received == LocalFileBrowserWidget::scriptRunCommand(path, 0644, false));
}
#endif

// 删除前剔除祖先已在列表里的路径：目录进回收站后子项已不存在。
static void testPruneNestedPaths()
{
    const QStringList pruned = pruneNestedPaths({
        QStringLiteral("/tmp/x/dir/file.txt"),
        QStringLiteral("/tmp/x/dir"),
        QStringLiteral("/tmp/x/dir.txt"),          // 只是名字前缀相同，不是子项
        QStringLiteral("/tmp/x/dir/sub/deep.txt"),
        QStringLiteral("/tmp/x/other"),
        QStringLiteral("/tmp/x/other/"),           // 重复项
    });
    CHECK(pruned == QStringList({QStringLiteral("/tmp/x/dir"), QStringLiteral("/tmp/x/dir.txt"),
                                 QStringLiteral("/tmp/x/other")}));
    CHECK(pruneNestedPaths({}).isEmpty());

    CHECK(summarizeFileNames({QStringLiteral("a"), QStringLiteral("b")}) == QStringLiteral("a\nb"));
    const QString folded = summarizeFileNames(
        {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")}, 2);
    CHECK(folded.startsWith(QStringLiteral("a\nb\n")) && folded.contains(QLatin1Char('3')));
}

static QTreeWidgetItem *topLevelByName(QTreeWidget *tree, const QString &name)
{
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        if (tree->topLevelItem(i)->text(0) == name)
            return tree->topLevelItem(i);
    }
    return nullptr;
}

// 面板级：复制走后台线程，完成后刷新目录，新文件出现在树里。
static void testLocalCopyIntoRefreshesTree()
{
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const QString root = QDir(tmp.path()).canonicalPath();
    const QString srcDir = root + QStringLiteral("/src");
    const QString dstDir = root + QStringLiteral("/dst");
    CHECK(QDir().mkpath(srcDir) && QDir().mkpath(dstDir));
    CHECK(writeFile(srcDir + QStringLiteral("/payload.bin"), QByteArray(64 * 1024, 'x')));

    LocalFileBrowserWidget browser;
    browser.resize(480, 360);
    browser.setRootPath(dstDir);
    auto *tree = browser.findChild<QTreeWidget *>();
    CHECK(tree);
    if (!tree)
        return;
    CHECK(!topLevelByName(tree, QStringLiteral("payload.bin")));

    browser.copyFilesInto({srcDir + QStringLiteral("/payload.bin")}, dstDir);
    QElapsedTimer timer;
    timer.start();
    while (!topLevelByName(tree, QStringLiteral("payload.bin"))
           && timer.elapsed() < 5000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    CHECK(topLevelByName(tree, QStringLiteral("payload.bin")));
    CHECK(QFileInfo(dstDir + QStringLiteral("/payload.bin")).size() == 64 * 1024);
    // 进度框只是延时弹出的提示，完成后不能留在界面上。
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    CHECK(browser.findChildren<QProgressDialog *>().isEmpty());
}

static QMessageBox *copyPrompt(QWidget &owner)
{
    for (auto *box : owner.findChildren<QMessageBox *>())
        if (box->isVisible()) return box;
    return nullptr;
}

static void testFileDragButtons()
{
    BrowserFileTree tree(nullptr);
    tree.setContextMenuPolicy(Qt::CustomContextMenu);
    auto *item = new QTreeWidgetItem(&tree, {"file.txt"});
    const QString path = QStringLiteral("/source/file.txt");
    item->setData(0, kPathRole, path);
    tree.setCurrentItem(item);
    tree.show();
    QApplication::processEvents();

    int downloads = 0;
    tree.downloadSelection = [&](const QList<RemoteDragFile> &, DragFilesReady) { ++downloads; };
    QWidget *view = tree.viewport();
    const QPoint start = tree.visualItemRect(item).center();
    const QPoint end = start + QPoint(QApplication::startDragDistance() + 5, 0);
    const auto send = [&](QEvent::Type type, QPoint pos, Qt::MouseButton changed,
                          Qt::MouseButtons held, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QMouseEvent event(type, pos, view->mapToGlobal(pos), changed, held, mods);
        QApplication::sendEvent(view, &event);
    };
    const auto moveAndRelease = [&](Qt::MouseButton held) {
        QTimer::singleShot(0, &tree, &QDrag::cancel);
        send(QEvent::MouseMove, start + QPoint(1, 0), Qt::NoButton, held);
        send(QEvent::MouseMove, end, Qt::NoButton, held);
        send(QEvent::MouseButtonRelease, end, held, Qt::NoButton);
    };
    send(QEvent::MouseButtonPress, start, Qt::RightButton, Qt::RightButton);
    moveAndRelease(Qt::RightButton);
    CHECK(!tree.findChild<QDrag *>() && downloads == 0);
    // The initiating press determines the gesture even if later motion reports LeftButton.
    send(QEvent::MouseButtonPress, start, Qt::RightButton, Qt::RightButton);
    moveAndRelease(Qt::LeftButton);
    CHECK(!tree.findChild<QDrag *>() && downloads == 0);

    int menus = 0;
    QObject::connect(&tree, &QWidget::customContextMenuRequested, [&](const QPoint &pos) {
        CHECK(tree.itemAt(pos) == item);
        ++menus;
    });
    // A platform can request the context menu during a primary press (e.g. a long press).
    send(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    QContextMenuEvent menu(QContextMenuEvent::Mouse, start, view->mapToGlobal(start));
    QApplication::sendEvent(view, &menu);
    CHECK(menus == 1);
    moveAndRelease(Qt::LeftButton);
    CHECK(!tree.findChild<QDrag *>() && downloads == 0);
#ifdef Q_OS_MACOS
    // Ctrl-click also opens the context menu if the backend delivers a primary-button press.
    send(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::MetaModifier);
    moveAndRelease(Qt::LeftButton);
    CHECK(!tree.findChild<QDrag *>() && downloads == 0);
#endif
    send(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
    QTimer::singleShot(0, &tree, &QDrag::cancel);
    send(QEvent::MouseMove, start + QPoint(1, 0), Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
    auto *drag = tree.findChild<QDrag *>();
    CHECK(drag && !drag->mimeData()->hasUrls() && downloads == 0);
    send(QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);

    // External sources can release the button before Qt delivers the drop.
    tree.rootDirectory = [] { return QStringLiteral("/destination"); };
    int copies = 0;
    tree.receiveFiles = [&](const QStringList &, const QString &, DragFilesLease) { ++copies; return true; };
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    const auto enter = [&](Qt::MouseButton button) {
        QDragEnterEvent event(start, Qt::CopyAction, &mime, button, Qt::NoModifier);
        QApplication::sendEvent(view, &event);
        return event.isAccepted();
    };
    const auto drop = [&](Qt::MouseButton button) {
        QDropEvent event(start, Qt::CopyAction, &mime, button, Qt::NoModifier);
        QApplication::sendEvent(view, &event);
        return event.isAccepted();
    };
    CHECK(!enter(Qt::RightButton));
    CHECK(tree.highlightedDirectory().isEmpty());
    CHECK(!drop(Qt::NoButton));
    CHECK(enter(Qt::LeftButton));
    QDragMoveEvent mixed(start, Qt::CopyAction, &mime, Qt::LeftButton | Qt::RightButton, Qt::NoModifier);
    QApplication::sendEvent(view, &mixed);
    CHECK(!mixed.isAccepted() && tree.highlightedDirectory().isEmpty());
    CHECK(!drop(Qt::NoButton));
    CHECK(enter(Qt::LeftButton));
    CHECK(!drop(Qt::RightButton));
    CHECK(copies == 0 && !copyPrompt(tree));
    for (const auto key : {Qt::Key_Return, Qt::Key_Escape}) {
        CHECK(enter(Qt::LeftButton) && drop(Qt::NoButton));
        auto *box = copyPrompt(tree);
        CHECK(box && copies == 0);
        if (!box) return;
        CHECK(box->defaultButton() == box->button(QMessageBox::Cancel));
        CHECK(box->escapeButton() == box->button(QMessageBox::Cancel));
        QKeyEvent dismiss(QEvent::KeyPress, key, Qt::NoModifier);
        QApplication::sendEvent(box, &dismiss);
        QElapsedTimer timer;
        timer.start();
        while (copyPrompt(tree) && timer.elapsed() < 1000) { // Qt animates the Escape button.
            QApplication::processEvents();
            QThread::msleep(1);
        }
        CHECK(!copyPrompt(tree));
        CHECK(copies == 0);
    }
}

// Exercise the viewport event route (not just a path helper): the indicated folder
// must also be where a multi-file Copy lands, even with a different row selected.
static void testBrowserFileDrops()
{
    QTemporaryDir tmp;
    const QString base = QDir(tmp.path()).canonicalPath();
    const QString root = base + "/panel", folder = root + "/nested";
    CHECK(QDir().mkpath(folder) && QDir().mkpath(base + "/inputs/source/empty"));
    CHECK(writeFile(folder + "/hover-me", "existing"));
    CHECK(writeFile(base + "/inputs/source/.hidden", "nested content"));
    CHECK(writeFile(base + "/inputs/a b.txt", "hello"));
    LocalFileBrowserWidget panel;
    panel.resize(500, 350);
    panel.setRootPath(root);
    panel.show();
    QApplication::processEvents();
    auto *tree = dynamic_cast<BrowserFileTree *>(panel.findChild<QTreeWidget *>());
    CHECK(tree && tree->dragEnabled() && tree->viewport()->acceptDrops());
    if (!tree) return;
    auto *nested = topLevelByName(tree, "nested");
    nested->setExpanded(true);
    tree->setCurrentItem(topLevelByName(tree, ".."));
    QWidget *vp = tree->viewport();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(base + "/inputs/source"), QUrl::fromLocalFile(base + "/inputs/a b.txt")});
    const auto actions = Qt::CopyAction | Qt::MoveAction;
    const QPoint folderPos = tree->visualItemRect(nested).center();
    const QPoint childPos = tree->visualItemRect(nested->child(0)).center();
    QDragEnterEvent enter(folderPos, actions, &mime, Qt::LeftButton, Qt::ShiftModifier);
    QApplication::sendEvent(vp, &enter);
    CHECK(enter.isAccepted() && tree->highlightedDirectory() == folder);
    const auto hover = [&](const QPoint &pos, const QString &expected) {
        QDragMoveEvent move(pos, actions, &mime, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(vp, &move);
        CHECK(move.isAccepted() && move.dropAction() == Qt::CopyAction);
        CHECK(tree->highlightedDirectory() == expected);
    };
    hover(vp->rect().bottomLeft() + QPoint(5,-3), root);
    hover(tree->visualItemRect(tree->currentItem()).center(), base); // ".."
    hover(childPos, folder);
    QDragLeaveEvent leave;
    QApplication::sendEvent(vp, &leave);
    CHECK(tree->highlightedDirectory().isEmpty());
    const auto dropFiles = [&] {
        QApplication::sendEvent(vp, &enter);
        QDropEvent drop(childPos, actions, &mime, Qt::LeftButton, Qt::ShiftModifier);
        QApplication::sendEvent(vp, &drop);
        CHECK(drop.isAccepted() && drop.dropAction() == Qt::CopyAction && tree->highlightedDirectory().isEmpty());
        return copyPrompt(panel);
    };
    auto *box = dropFiles();
    CHECK(box);
    if (!box) return;
    CHECK(box->textFormat() == Qt::PlainText && box->text().contains(folder) && box->text().contains('2'));
    CHECK(box->informativeText().split('\n') == (QStringList{"source", "a b.txt"}));
    CHECK(!QFileInfo::exists(folder + "/source") && !QFileInfo::exists(folder + "/a b.txt"));
    box->close();
    QApplication::processEvents();
    CHECK(!copyPrompt(panel) && !QFileInfo::exists(folder + "/source") && !QFileInfo::exists(folder + "/a b.txt"));
    box = dropFiles();
    CHECK(box);
    if (!box) return;
    for (auto *button : box->buttons()) {
        if (box->buttonRole(button) == QMessageBox::AcceptRole) {
            button->click();
            break;
        }
    }
    QElapsedTimer timer;
    timer.start();
    while (!QFileInfo::exists(folder + "/a b.txt") && timer.elapsed() < 5000)
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    CHECK(readFile(folder + "/a b.txt") == "hello" && readFile(base + "/inputs/a b.txt") == "hello");
    CHECK(readFile(folder + "/source/.hidden") == "nested content" && QDir(folder + "/source/empty").exists());
    CHECK(!QFileInfo::exists(root + "/a b.txt"));
    CHECK(!tree->canReceive({root}, folder));
    // Dropping a file back in its own directory must still explain the result on release.
    mime.setUrls({QUrl::fromLocalFile(folder + "/hover-me")});
    QDragEnterEvent sameEnter(folderPos, actions, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(vp, &sameEnter);
    QDropEvent sameDrop(folderPos, actions, &mime, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(vp, &sameDrop);
    box = copyPrompt(panel);
    CHECK(sameDrop.isAccepted() && box && box->text().contains(folder) && box->text().contains("保留在原位"));
    if (!box) return;
    CHECK(box->defaultButton() == box->button(QMessageBox::Cancel) && box->informativeText() == "hover-me");
    const auto originals = QDir(folder).entryList(QDir::AllEntries | QDir::Hidden);
    box->button(QMessageBox::Ok)->click();
    CHECK(readFile(folder + "/hover-me") == "existing" && QDir(folder).entryList(QDir::AllEntries | QDir::Hidden) == originals);
    mime.setUrls({QUrl("https://example.invalid/a")});
    QDragEnterEvent invalid(childPos, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(vp, &invalid);
    CHECK(!invalid.isAccepted() && tree->highlightedDirectory().isEmpty());
}

static void testFileDragTabHover()
{
    TerminalTabWidget tabs;
    tabs.addTab(new QWidget, "one");
    QWidget *two = new QWidget;
    tabs.addTab(two, "two");
    tabs.show();
    QApplication::processEvents();
    QWidget *hovered = nullptr;
    QObject::connect(&tabs, &TerminalTabWidget::fileDragHovered, [&](QWidget *page) { hovered = page; });
    BrowserFileTree remote(nullptr);
    remote.downloadSelection = [](const QList<RemoteDragFile> &, DragFilesReady) { CHECK(false); };
    auto *item = new QTreeWidgetItem(&remote, {"file"});
    item->setData(0, kPathRole, "/remote/file");
    remote.setCurrentItem(item);
    auto files = remote.selectionMimeData();
    const QPoint pos = tabs.tabBar()->tabRect(1).center();
    QDragEnterEvent right(pos, Qt::CopyAction, files.get(), Qt::RightButton, Qt::NoModifier);
    QApplication::sendEvent(tabs.tabBar(), &right);
    CHECK(!right.isAccepted());
    QDragEnterEvent enter(pos, Qt::CopyAction, files.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tabs.tabBar(), &enter);
    QElapsedTimer timer;
    timer.start();
    while (!hovered && timer.elapsed() < 1500) {
        QApplication::processEvents();
        QThread::msleep(2);
    }
    CHECK(hovered == two);
    QDropEvent drop(pos, Qt::CopyAction, files.get(), Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tabs.tabBar(), &drop);
    CHECK(!drop.isAccepted()); // a tab navigates, never silently consumes a file
}

// 本地与远程面板使用同一个字号入口；无效值不能破坏当前字体。
static void testFileTreeFontSize()
{
    LocalFileBrowserWidget local;
    SftpBrowserWidget remote;
    local.setFontSize(19);
    remote.setFontSize(19);
    auto *localTree = local.findChild<QTreeWidget *>();
    auto *remoteTree = remote.findChild<QTreeWidget *>();
    CHECK(localTree && remoteTree);
    if (!localTree || !remoteTree)
        return;
#ifdef CUBESHELL_PLATFORM_OHOS
    CHECK(localTree->font().pixelSize() > 0);
    CHECK(remoteTree->font().pixelSize() > 0);
#else
    CHECK(localTree->font().pointSize() == 19);
    CHECK(remoteTree->font().pointSize() == 19);
#endif
    local.setFontSize(0);
    remote.setFontSize(-1);
#ifndef CUBESHELL_PLATFORM_OHOS
    CHECK(localTree->font().pointSize() == 19);
    CHECK(remoteTree->font().pointSize() == 19);
#endif
}

// 通用设置页确实包含独立的 SFTP 列表字号控件；只构造和读取，不落盘。
static void testSftpFontSettingControl()
{
    SettingsDialog dialog;
    auto *size = dialog.findChild<QSpinBox *>(QStringLiteral("sftpListFontSize"));
    CHECK(size);
    if (size) {
        CHECK(size->minimum() == 8);
        CHECK(size->maximum() == 40);
    }
}

// 本机连接与远程 SFTP 左侧文件树：选中背景与鼠标悬停背景一致（非蓝色），
// 且选中时 SVG 文件图标保持原色、不被 Qt 默认 Selected 模式染蓝，切主题后字号保留。
static void testFileTreeSelectionMatchesHover(QApplication &app)
{
    LocalFileBrowserWidget local;
    SftpBrowserWidget remote;
    local.setFontSize(17);
    remote.setFontSize(17);
    auto *localTree = dynamic_cast<BrowserFileTree *>(local.findChild<QTreeWidget *>());
    auto *remoteTree = dynamic_cast<BrowserFileTree *>(remote.findChild<QTreeWidget *>());
    CHECK(localTree && remoteTree);
    if (!localTree || !remoteTree)
        return;

    auto renderRow = [](BrowserFileTree *tree, const QModelIndex &index,
                        QStyle::State state, const QColor &baseBg) -> QImage {
        const QSize sz(240, 28);
        QImage img(sz, QImage::Format_ARGB32_Premultiplied);
        img.fill(baseBg);
        QPainter p(&img);
        QStyleOptionViewItem opt;
        opt.initFrom(tree);
        opt.widget = tree;
        opt.rect = QRect(QPoint(0, 0), sz);
        opt.state = QStyle::State_Enabled | state;
        opt.decorationSize = QSize(16, 16);
        opt.decorationPosition = QStyleOptionViewItem::Left;
        opt.decorationAlignment = Qt::AlignLeft | Qt::AlignVCenter;
        opt.displayAlignment = Qt::AlignLeft | Qt::AlignVCenter;
        opt.showDecorationSelected = true;
        tree->itemDelegateForIndex(index)->paint(&p, opt, index);
        return img;
    };

    for (const auto mode : {ThemeManager::Appearance::Dark, ThemeManager::Appearance::Light}) {
        ThemeManager::applyTheme(&app, mode);
        const QColor baseBg = (mode == ThemeManager::Appearance::Dark)
            ? QColor(32, 33, 36) : QColor(248, 249, 250);

        for (BrowserFileTree *tree : {localTree, remoteTree}) {
            tree->setEnabled(true);
            tree->clear();
            auto *item = new QTreeWidgetItem(tree);
            item->setText(0, QStringLiteral("app.js"));
            item->setIcon(0, iconForFile(QStringLiteral("app.js"), false));
            tree->ensurePolished();
            const QModelIndex idx = tree->model()->index(0, 0);

            const QImage normalImg = renderRow(tree, idx, QStyle::State_Active, baseBg);
            const QImage hoverImg = renderRow(tree, idx, QStyle::State_Active | QStyle::State_MouseOver, baseBg);
            const QImage selectedActiveImg = renderRow(tree, idx, QStyle::State_Active | QStyle::State_Selected, baseBg);
            const QImage selectedInactiveImg = renderRow(tree, idx, QStyle::State_Selected, baseBg);
            const QImage selectedHoverImg = renderRow(tree, idx, QStyle::State_Active | QStyle::State_Selected | QStyle::State_MouseOver, baseBg);

            // 右侧空白区域背景像素：悬停、选中(激活)、选中(非激活)、选中+悬停完全一致，且区别于普通背景。
            const QPoint bgPt(220, 14);
            const QColor normalBg = normalImg.pixelColor(bgPt);
            const QColor hoverBg = hoverImg.pixelColor(bgPt);
            const QColor selActiveBg = selectedActiveImg.pixelColor(bgPt);
            const QColor selInactiveBg = selectedInactiveImg.pixelColor(bgPt);
            const QColor selHoverBg = selectedHoverImg.pixelColor(bgPt);

            CHECK(hoverBg != normalBg);
            CHECK(selActiveBg == hoverBg);
            CHECK(selInactiveBg == hoverBg);
            CHECK(selHoverBg == hoverBg);
            // 中性灰：蓝色通道不应远高于红色通道（排除蓝色高亮）。
            CHECK(qAbs(selActiveBg.blue() - selActiveBg.red()) <= 8);

            // 图标区域逐像素比对：选中态与悬停态完全一致，证明 SVG 图标没有被染蓝。
            const QRect iconArea(0, 0, 24, 28);
            CHECK(selectedActiveImg.copy(iconArea) == hoverImg.copy(iconArea));
            CHECK(selectedInactiveImg.copy(iconArea) == hoverImg.copy(iconArea));
        }

#ifndef CUBESHELL_PLATFORM_OHOS
        CHECK(localTree->font().pointSize() == 17);
        CHECK(remoteTree->font().pointSize() == 17);
#endif
    }
}

// 深浅 qdarktheme 主题下：本机与远程文件树的文件夹图标热区均准确落在行内，
// 单击图标触发展开/收起，单击文字仅选中不展开。
static void testFolderIconClickWithThemes(QApplication &app)
{
    for (const auto mode : {ThemeManager::Appearance::Dark, ThemeManager::Appearance::Light}) {
        ThemeManager::applyTheme(&app, mode);
        SftpBrowserWidget remote;
        remote.resize(480, 320);
        auto *tree = dynamic_cast<BrowserFileTree *>(remote.findChild<QTreeWidget *>());
        CHECK(tree);
        if (!tree)
            return;
        tree->setEnabled(true);
        auto *dir = new QTreeWidgetItem(tree);
        dir->setText(0, QStringLiteral("projects"));
        dir->setIcon(0, iconForFile(QStringLiteral("projects"), true));
        dir->setData(0, kIsDirRole, true);
        dir->setData(0, kPathRole, QStringLiteral("/projects"));
        dir->setData(0, kChildrenStateRole, ChildrenLoaded);
        auto *child = new QTreeWidgetItem(dir);
        child->setText(0, QStringLiteral("readme.md"));
        remote.show();
        QApplication::processEvents();

        const QModelIndex idx = tree->indexFromItem(dir, 0);
        const QRect rowRect = tree->visualItemRect(dir);
        const QRect iconRect = tree->folderIconRect(idx);
        CHECK(rowRect.isValid() && iconRect.isValid());
        CHECK(rowRect.contains(iconRect));

        QWidget *vp = tree->viewport();
        const auto clickAt = [vp](const QPoint &pos) {
            QMouseEvent press(QEvent::MouseButtonPress, pos, vp->mapToGlobal(pos),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, pos, vp->mapToGlobal(pos),
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(vp, &press);
            QApplication::sendEvent(vp, &release);
        };

        const QPoint textPos(iconRect.right() + 12, rowRect.center().y());
        clickAt(textPos);
        CHECK(!dir->isExpanded());

        clickAt(iconRect.center());
        CHECK(dir->isExpanded());

        clickAt(iconRect.center());
        CHECK(!dir->isExpanded());
    }
}

int main(int argc, char *argv[])
{
    // sortFileTree/applyFileFilter 要建 QTreeWidget，需要 QApplication；
    // offscreen 平台保证无头 CI 可跑（与其他 widget 相关单测同款）。
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    testMatchesFilter();
    testNameSortColumn();
    testDirsFirstOnNameColumn();
    testNonNameColumnsAreGloballyMonotonic();
    testNumericColumns();
    testTextColumns();
    testSortFileTreeEndToEnd();
    testApplyFileFilterEndToEnd();
    testNestedTreeSortAndFilter();
    testLocalLazyLoadingTree();
    testLocalCopyPlanning();
    testLocalScriptCommands();
#ifdef CUBESHELL_WITH_LOCALPTY
    testLocalScriptSignal();
#endif
    testPruneNestedPaths();
    testFileDragButtons();
    testBrowserFileDrops();
    testFileDragTabHover();
    testLocalCopyIntoRefreshesTree();
    testFileTreeFontSize();
    testSftpFontSettingControl();
    testFileTreeSelectionMatchesHover(app);
    testFolderIconClickWithThemes(app);
    if (failures) {
        qWarning() << failures << "check(s) failed";
        return 1;
    }
    qInfo() << "file_browser_test: all checks passed";
    return 0;
}
