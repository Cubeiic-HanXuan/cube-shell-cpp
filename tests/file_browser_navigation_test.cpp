// Offscreen interaction coverage; all file operations stay in a temporary directory.
#include "file_browser_path_bar.h"
#include "file_browser_common.h"
#include "local_file_browser_widget.h"
#include "util/ThemeManager.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace cubeshell;
#define CHECK(x) do { if (!(x)) { qCritical() << "FAIL line" << __LINE__ << #x; return false; } } while (0)

static void press(QWidget *widget, int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QKeyEvent event(QEvent::KeyPress, key, modifiers);
    QApplication::sendEvent(widget, &event);
    QCoreApplication::processEvents();
}

static QToolButton *crumb(FileBrowserPathBar &bar, const QString &path)
{
    for (auto *button : bar.findChildren<QToolButton *>(QStringLiteral("fileBrowserBreadcrumb")))
        if (button->property("path").toString() == path && !button->isHidden()) return button;
    return nullptr;
}

static bool testPathEditing()
{
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    FileBrowserPathBar bar(FileBrowserPathBar::PathKind::Remote, &host);
    QLineEdit other(&host);
    layout->addWidget(&bar);
    layout->addWidget(&other);
    host.resize(720, 120);
    const QString path = QStringLiteral("/srv/项目 with space/a&b");
    bar.setPath(path);
    QStringList requests;
    QObject::connect(&bar, &FileBrowserPathBar::pathRequested, &host,
                     [&](const QString &p) { requests.append(p); });
    host.show();
    host.activateWindow();
    QCoreApplication::processEvents();
    CHECK(!bar.editor()->isVisible());
    CHECK(crumb(bar, QStringLiteral("/srv")));
    crumb(bar, QStringLiteral("/srv"))->click();
    CHECK(requests == QStringList{QStringLiteral("/srv")});
    CHECK(crumb(bar, path));
    CHECK(QKeySequence::mnemonic(crumb(bar, path)->text()).isEmpty());
    crumb(bar, path)->click();
    CHECK(bar.editor()->isVisible() && bar.editor()->selectedText() == path);
    bar.editor()->setText(QStringLiteral("/discarded"));
    press(bar.editor(), Qt::Key_Escape);
    CHECK(!bar.editor()->isVisible() && bar.editor()->text() == path);
    CHECK(requests.size() == 1);

    auto *breadcrumbs = bar.findChild<QWidget *>(QStringLiteral("fileBrowserBreadcrumbs"));
    QMouseEvent click(QEvent::MouseButtonRelease, QPointF(breadcrumbs->width() - 4, 10),
                      QPointF(0, 0), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(breadcrumbs, &click);
    CHECK(bar.editor()->isVisible());
    bar.editor()->setText(QStringLiteral("/new path/文件"));
    press(bar.editor(), Qt::Key_Return);
    CHECK(requests.last() == QStringLiteral("/new path/文件"));
    CHECK(!bar.editor()->isVisible() && bar.editor()->text() == path);
    bar.setPath(requests.last()); // A successful listing commits the destination.
    CHECK(crumb(bar, requests.last()));

    bar.startEditing();
    bar.editor()->setText(QStringLiteral("/unsubmitted"));
    other.setFocus();
    QCoreApplication::processEvents();
    CHECK(!bar.editor()->isVisible() && bar.editor()->text() == requests.last());
    press(&other, Qt::Key_L, Qt::ControlModifier);
    CHECK(bar.editor()->isVisible());
    press(bar.editor(), Qt::Key_Escape);

    bar.setPath(QStringLiteral("/one/two/three/four/very-long-current-directory"));
    host.resize(280, 120);
    QCoreApplication::processEvents();
    auto *overflow = bar.findChild<QToolButton *>(QStringLiteral("fileBrowserAncestors"));
    CHECK(host.width() == 280 && overflow && overflow->isVisible());
    CHECK(!overflow->menu()->actions().isEmpty());
    CHECK(overflow->menu()->actions().first()->text() == QStringLiteral("/"));
    overflow->menu()->actions().first()->trigger();
    CHECK(requests.last() == QStringLiteral("/"));
    CHECK(crumb(bar, QStringLiteral("/one/two/three/four/very-long-current-directory")));

    bar.setPath(QStringLiteral("/"));
    CHECK(!bar.findChild<QToolButton *>(QStringLiteral("fileBrowserUp"))->isEnabled());
    CHECK(crumb(bar, QStringLiteral("/")));
    bar.setPath(QString());
    CHECK(!bar.findChild<QToolButton *>(QStringLiteral("fileBrowserUp"))->isEnabled());
    CHECK(bar.editor()->text().isEmpty());
    return true;
}

static bool testRootKinds()
{
    FileBrowserPathBar local(FileBrowserPathBar::PathKind::Local);
    local.resize(700, 32);
    local.show();
    for (const QString root : {QStringLiteral("C:/"), QStringLiteral("//server/share")}) {
        local.setPath(root);
        QCoreApplication::processEvents();
        CHECK(crumb(local, root));
        CHECK(!local.findChild<QToolButton *>(QStringLiteral("fileBrowserUp"))->isEnabled());
        local.setPath(root + (root.endsWith(QLatin1Char('/')) ? QString() : QStringLiteral("/")) + QStringLiteral("nested"));
        CHECK(crumb(local, root));
        CHECK(local.findChild<QToolButton *>(QStringLiteral("fileBrowserUp"))->isEnabled());
    }
    FileBrowserPathBar remote(FileBrowserPathBar::PathKind::Remote);
    remote.resize(700, 32);
    remote.show();
    remote.setPath(QStringLiteral("/srv/name\\with-backslash"));
    QCoreApplication::processEvents();
    CHECK(crumb(remote, QStringLiteral("/srv/name\\with-backslash")));
    return true;
}

static QTreeWidgetItem *entry(QTreeWidget *tree, const QString &name)
{
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        if (tree->topLevelItem(i)->text(0) == name) return tree->topLevelItem(i);
    return nullptr;
}

static bool testLocalActions()
{
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    CHECK(QDir(tmp.path()).mkpath(QStringLiteral("nested/.config")));
    for (const QString name : {QStringLiteral("nested/visible.txt"), QStringLiteral("nested/.secret"),
                               QStringLiteral("nested/.config/visible.txt")}) {
        QFile file(tmp.filePath(name));
        CHECK(file.open(QIODevice::WriteOnly));
    }
    LocalFileBrowserWidget browser;
    browser.resize(300, 600);
    browser.setRootPath(tmp.filePath(QStringLiteral("nested")));
    browser.show();
    browser.activateWindow();
    QCoreApplication::processEvents();
    auto *bar = browser.findChild<FileBrowserPathBar *>();
    auto *tree = browser.findChild<QTreeWidget *>();
    CHECK(bar && tree && browser.width() == 300);
    auto *hidden = bar->findChild<QToolButton *>(QStringLiteral("fileBrowserHiddenFiles"));
    auto *refresh = bar->findChild<QToolButton *>(QStringLiteral("fileBrowserRefresh"));
    auto *up = bar->findChild<QToolButton *>(QStringLiteral("fileBrowserUp"));
    auto *newFolder = bar->findChild<QToolButton *>(QStringLiteral("fileBrowserNewFolder"));
    CHECK(hidden && refresh && up && newFolder && !hidden->isChecked());
    auto *config = entry(tree, QStringLiteral(".config"));
    CHECK(config && config->isHidden() && entry(tree, QStringLiteral(".secret"))->isHidden());
    hidden->click();
    CHECK(hidden->isChecked() && !config->isHidden() && !entry(tree, QStringLiteral(".secret"))->isHidden());
    config->setExpanded(true);
    CHECK(config->childCount() == 1 && config->child(0)->text(0) == QStringLiteral("visible.txt"));
    tree->setCurrentItem(config->child(0));
    hidden->click();
    CHECK(config->isHidden() && config->child(0)->isHidden());
    CHECK(tree->selectedItems().isEmpty());
    CHECK(entry(tree, QStringLiteral(".secret"))->isHidden());
    refresh->click();
    CHECK(entry(tree, QStringLiteral(".secret"))->isHidden());
    CHECK(config->isExpanded() && config->childCount() == 1);

    // The shortcut performs the existing folder operation in the current directory.
    QTimer::singleShot(0, &browser, [&browser] {
        auto *dialog = browser.findChild<QInputDialog *>();
        if (dialog) { dialog->setTextValue(QStringLiteral("created")); dialog->accept(); }
    });
    newFolder->click();
    CHECK(QFileInfo(tmp.filePath(QStringLiteral("nested/created"))).isDir());
    CHECK(entry(tree, QStringLiteral("created")));
    up->click();
    CHECK(browser.rootPath() == tmp.path());
    CHECK(!hidden->isChecked());

    bar->startEditing();
    bar->editor()->setText(tmp.filePath(QStringLiteral("missing")));
    press(bar->editor(), Qt::Key_Return);
    CHECK(browser.rootPath() == tmp.path() && bar->editor()->text() == tmp.path());
    bar->startEditing();
    bar->editor()->setText(tmp.filePath(QStringLiteral("nested")));
    press(bar->editor(), Qt::Key_Return);
    CHECK(browser.rootPath() == tmp.filePath(QStringLiteral("nested")));
    CHECK(entry(tree, QStringLiteral(".secret"))->isHidden());
    hidden->click();
    CHECK(!entry(tree, QStringLiteral(".secret"))->isHidden());
    return true;
}

static bool testNarrowLayoutAndThemeIcon(QApplication &app)
{
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    // 复现 qdarktheme/dark.qss 里全局 QToolButton 规则（单测未打包 qdarktheme.qrc 时同样能测到）
    app.setStyleSheet(app.styleSheet() + QStringLiteral(
        "\nQToolButton { padding: 5px; spacing: 2px; border-radius: 2px; }"
        "\nQToolButton::menu-indicator { height: 18px; width: 18px; top: 6px; left: 3px; }"));
    LocalFileBrowserWidget browser;
    browser.setRootPath(QStringLiteral("/"));
    auto *bar = browser.findChild<FileBrowserPathBar *>();
    CHECK(bar);
    bar->setPath(QStringLiteral("/opt/console"));
    browser.resize(420, 120);
    browser.show();
    QCoreApplication::processEvents();

    auto *crumbs = bar->findChild<QWidget *>(QStringLiteral("fileBrowserBreadcrumbs"));
    auto *overflow = bar->findChild<QToolButton *>(QStringLiteral("fileBrowserAncestors"));
    auto *newFolder = bar->findChild<QToolButton *>(QStringLiteral("fileBrowserNewFolder"));
    CHECK(crumbs && overflow && newFolder);
    CHECK(!overflow->isVisible());
    const int normalHeight = crumbs->height();

    const QString previewDir = qEnvironmentVariable("CUBESHELL_PATHBAR_PREVIEW_DIR");
    if (!previewDir.isEmpty()) {
        QDir().mkpath(previewDir);
        browser.grab(QRect(0, 0, browser.width(), 72)).save(previewDir + QStringLiteral("/dark-wide.png"));
    }

    // 缩到面板最小宽度：折叠按钮可见，但路径框高度不能被 menu-indicator 撑高，
    // 当前目录段仍可见且文字非空，所有子控件都在路径框内部不溢出。
    const int minW = browser.minimumSizeHint().width();
    browser.resize(minW, 120);
    QCoreApplication::processEvents();
    CHECK(overflow->isVisible());
    CHECK(!overflow->menu()->actions().isEmpty());
    CHECK(crumbs->height() <= normalHeight + 1);
    auto *current = crumb(*bar, QStringLiteral("/opt/console"));
    CHECK(current && !current->text().isEmpty());
    CHECK(crumbs->rect().contains(overflow->geometry()));
    CHECK(crumbs->rect().contains(current->geometry()));

    if (!previewDir.isEmpty())
        browser.grab(QRect(0, 0, browser.width(), 72)).save(previewDir + QStringLiteral("/dark-min.png"));

    // 新建文件夹图标应随深浅主题自适应换色（而非静态系统彩色位图）。
    const QImage darkIcon = newFolder->icon().pixmap(QSize(16, 16)).toImage();
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Light);
    QCoreApplication::processEvents();
    const QImage lightIcon = newFolder->icon().pixmap(QSize(16, 16)).toImage();
    CHECK(!darkIcon.isNull() && !lightIcon.isNull() && darkIcon != lightIcon);

    if (!previewDir.isEmpty()) {
        browser.grab(QRect(0, 0, browser.width(), 72)).save(previewDir + QStringLiteral("/light-min.png"));
        browser.resize(420, 120);
        QCoreApplication::processEvents();
        browser.grab(QRect(0, 0, browser.width(), 72)).save(previewDir + QStringLiteral("/light-wide.png"));
    }
    return true;
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    if (!testPathEditing() || !testRootKinds() || !testLocalActions()
        || !testNarrowLayoutAndThemeIcon(app)) return 1;
    qInfo() << "File browser navigation checks passed";
    return 0;
}
