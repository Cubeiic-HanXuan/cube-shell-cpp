// 首页 Dashboard（最近连接）与标签拖出分屏的离屏回归测试。
// 不发网络请求、不碰用户配置：设备表/QSettings 都指向临时目录。
#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTabBar>
#include <QTemporaryDir>
#include <QWidget>

#include "config/GlobalState.h"
#include "main_window.h"
#include "terminal_tab_widget.h"

using namespace cubeshell;
static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { qWarning() << "FAIL:" << #cond << "line" << __LINE__; ++failures; } } while (0)

namespace cubeshell {
struct DashboardTabDragTestAccess {
    static DeviceConfigStore &store(MainWindow &w) { return w.m_store; }
    static QWidget *home(MainWindow &w) { return w.m_homePage; }
    static QStringList recentKeys(MainWindow &w) { return w.m_recentDeviceIds; }
    static void record(MainWindow &w, const QString &key) { w.recordRecentDevice(key); }
    static void refresh(MainWindow &w) { w.refreshDashboard(); }
    static QList<TerminalTabWidget *> panes(MainWindow &w) { return w.m_panes; }
};
}
using Access = DashboardTabDragTestAccess;

static DeviceEntry makeDevice(const QString &name, const QString &id)
{
    DeviceEntry d;
    d.id = id;
    d.name = name;
    d.username = QStringLiteral("root");
    d.host = QStringLiteral("10.0.0.42");
    d.port = 22;
    return d;
}

static QList<QPushButton *> recentButtons(QWidget *home)
{
    return home->findChildren<QPushButton *>(QStringLiteral("recentConnectionButton"));
}

static void testDashboard()
{
    MainWindow window;
    QWidget *home = Access::home(window);
    CHECK(home != nullptr);
    CHECK(home->findChild<QLineEdit *>(QStringLiteral("dashboardSearch")) != nullptr);
    CHECK(recentButtons(home).isEmpty());       // 初始空状态
    CHECK(home->findChild<QWidget *>(QStringLiteral("dashboardEmpty")) != nullptr);

    auto &store = Access::store(window);
    store.addDevice(makeDevice(QStringLiteral("web"), QStringLiteral("id-web")));
    store.addDevice(makeDevice(QStringLiteral("db"), QStringLiteral("id-db")));
    Access::refresh(window);

    Access::record(window, QStringLiteral("id-web"));
    Access::record(window, QStringLiteral("id-db"));
    CHECK(Access::recentKeys(window) ==
          (QStringList{QStringLiteral("id-db"), QStringLiteral("id-web")}));
    auto buttons = recentButtons(home);
    CHECK(buttons.size() == 2);
    const auto *nameLabel = buttons.at(0)->findChild<QLabel *>(QStringLiteral("recentName"));
    CHECK(nameLabel != nullptr);
    CHECK(nameLabel && nameLabel->text() == QStringLiteral("db"));
    CHECK(buttons.at(0)->toolTip().contains(QStringLiteral("root@10.0.0.42:22")));

    // 最新连接排到最前，重复连接不产生重复卡片。
    Access::record(window, QStringLiteral("id-web"));
    CHECK(Access::recentKeys(window).first() == QStringLiteral("id-web"));
    CHECK(recentButtons(home).size() == 2);

    // 只存 id 到 QSettings，不存主机/凭据。
    const QStringList persisted =
        QSettings().value(QStringLiteral("dashboard/recent_device_ids")).toStringList();
    CHECK(persisted == Access::recentKeys(window));
    for (const QString &key : persisted)
        CHECK(!key.contains(QStringLiteral("10.0.0.42")));

    // 改名（id 不变）→ 卡片跟着更新；删除 → 卡片立刻消失。
    const DeviceEntry renamed = makeDevice(QStringLiteral("web-prod"), QStringLiteral("id-web"));
    store.removeDevice(QStringLiteral("web"));
    store.addDevice(renamed);
    Access::refresh(window);
    bool nameUpdated = false;
    for (QPushButton *button : recentButtons(home)) {
        if (button->toolTip().contains(QStringLiteral("web-prod")))
            nameUpdated = true;
    }
    CHECK(nameUpdated);
    store.removeDevice(QStringLiteral("db"));
    Access::refresh(window);
    CHECK(recentButtons(home).size() == 1);
    CHECK(recentButtons(home).first()->toolTip().contains(QStringLiteral("web-prod")));

    // 搜索框筛选。
    auto *search = home->findChild<QLineEdit *>(QStringLiteral("dashboardSearch"));
    CHECK(search != nullptr);
    search->setText(QStringLiteral("nomatch"));
    CHECK(recentButtons(home).isEmpty());
    search->clear();
    CHECK(recentButtons(home).size() == 1);

    // 上限 8 条。
    for (int i = 0; i < 12; ++i)
        store.addDevice(makeDevice(QStringLiteral("d%1").arg(i),
                                   QStringLiteral("id-d%1").arg(i)));
    for (int i = 0; i < 12; ++i)
        Access::record(window, QStringLiteral("id-d%1").arg(i));
    CHECK(Access::recentKeys(window).size() == 8);
    CHECK(recentButtons(home).size() == 8);
}

// 给 bar 发一次「按下 → 拖出标签栏 → 松开」，模拟用户拖出标签。
static void dragOut(QTabBar *bar, int tabIndex, int xDelta, int yDelta)
{
    const QPoint local = bar->tabRect(tabIndex).center();
    const QPoint global = bar->mapToGlobal(local);
    QMouseEvent press(QEvent::MouseButtonPress, local, global,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(bar, &press);

    const QPoint movedLocal = local + QPoint(xDelta, yDelta);
    const QPoint movedGlobal = global + QPoint(xDelta, yDelta);
    QMouseEvent move(QEvent::MouseMove, movedLocal, movedGlobal,
                     Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(bar, &move);

    QMouseEvent release(QEvent::MouseButtonRelease, movedLocal, movedGlobal,
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(bar, &release);
}

static void testDragSignal()
{
    TerminalTabWidget tabs;
    auto *page1 = new QWidget(&tabs);
    auto *page2 = new QWidget(&tabs);
    tabs.addTab(page1, QStringLiteral("one"));
    tabs.addTab(page2, QStringLiteral("two"));
    tabs.setMovable(true);
    tabs.show();
    QApplication::processEvents();

    int emitted = 0;
    QWidget *lastPage = nullptr;
    Qt::Orientation lastOrientation = Qt::Vertical;
    QObject::connect(&tabs, &TerminalTabWidget::tabDetachRequested, &tabs,
                     [&](TerminalTabWidget *, QWidget *page, const QPoint &,
                         Qt::Orientation orientation) {
        ++emitted;
        lastPage = page;
        lastOrientation = orientation;
    });

    // 位移太小 → 不应触发（否则点一下标签就分屏了）。
    dragOut(tabs.tabBar(), 0, 3, 0);
    CHECK(emitted == 0);

    // 横向拖出 → 左右分屏，带的是被拖的那个标签。
    QPoint p = tabs.tabBar()->tabRect(1).center();
    QPoint g = tabs.tabBar()->mapToGlobal(p);
    QMouseEvent press(QEvent::MouseButtonPress, p, g,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tabs.tabBar(), &press);
    QMouseEvent move(QEvent::MouseMove, p + QPoint(160, 5), g + QPoint(160, 5),
                     Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(tabs.tabBar(), &move);
    QMouseEvent release(QEvent::MouseButtonRelease, p + QPoint(160, 5), g + QPoint(160, 5),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(tabs.tabBar(), &release);
    CHECK(emitted == 1);
    CHECK(lastPage == page2);
    CHECK(lastOrientation == Qt::Horizontal);

    // 纵向拖出 → 上下分屏。
    dragOut(tabs.tabBar(), 1, 5, 160);
    CHECK(emitted == 2);
    CHECK(lastOrientation == Qt::Vertical);
    CHECK(tabs.tabBar()->tabAt(tabs.tabBar()->rect().center()) >= 0); // 手势后仍可正常点标签
}

static void testDragIntoSplit()
{
    MainWindow window;
    window.show();
    QApplication::processEvents();
    auto panes = Access::panes(window);
    CHECK(panes.size() == 1);
    TerminalTabWidget *first = panes.first();
    auto *page = new QWidget(first);
    first->addTab(page, QStringLiteral("session"));
    first->setCurrentWidget(page);
    QApplication::processEvents();

    // 横向拖出会话标签 → 新建第二个 pane，页面搬过去。
    dragOut(first->tabBar(), 1, 160, 4);
    QApplication::processEvents();
    panes = Access::panes(window);
    CHECK(panes.size() == 2);
    TerminalTabWidget *newPane = panes.size() == 2 ? panes.last() : nullptr;
    if (newPane) {
        CHECK(newPane->indexOf(page) >= 0);
        CHECK(first->indexOf(page) < 0);
    }

    // 首页标签拖出不应产生新分屏。
    dragOut(first->tabBar(), 0, 160, 4);
    QApplication::processEvents();
    CHECK(Access::panes(window).size() == 2);
}

// 可选的视觉检查：CUBESHELL_DASHBOARD_SHOT=/path/to/out.png 时导出首页截图。
static void dumpDashboardScreenshot(const QString &path)
{
    if (qEnvironmentVariableIsSet("CUBESHELL_DASHBOARD_LIGHT"))
        GlobalState::instance().setAppearance(QStringLiteral("light"));
    MainWindow window;
    auto &store = Access::store(window);
    store.addDevice(makeDevice(QStringLiteral("生产服务器"), QStringLiteral("id-prod")));
    store.addDevice(makeDevice(QStringLiteral("测试机"), QStringLiteral("id-test")));
    DeviceEntry serial = makeDevice(QStringLiteral("串口调试板"), QStringLiteral("id-serial"));
    serial.protocol = QStringLiteral("serial");
    serial.portName = QStringLiteral("/dev/ttyUSB0");
    serial.baudRate = 115200;
    store.addDevice(serial);
    Access::record(window, QStringLiteral("id-prod"));
    Access::record(window, QStringLiteral("id-test"));
    Access::record(window, QStringLiteral("id-serial"));
    QWidget *home = Access::home(window);
    home->resize(1040, 700);
    home->show();
    QApplication::processEvents();
    home->grab().save(path);
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir home;
    qputenv("HOME", home.path().toUtf8());
    qputenv("XDG_CONFIG_HOME", home.filePath("config").toUtf8());
    qputenv("XDG_DATA_HOME", home.filePath("data").toUtf8());
    QDir::setCurrent(home.path());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, home.path());

    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("cube-shell"));
    QCoreApplication::setOrganizationName(QStringLiteral("CubeShell"));

    if (qEnvironmentVariableIsSet("CUBESHELL_DASHBOARD_SHOT")) {
        dumpDashboardScreenshot(QString::fromLocal8Bit(qgetenv("CUBESHELL_DASHBOARD_SHOT")));
        return 0;
    }

    testDashboard();
    testDragSignal();
    testDragIntoSplit();

    qInfo() << "dashboard_tab_drag_test:" << failures << "failure(s)";
    return failures ? 1 : 0;
}
