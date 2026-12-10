// P0 UI 现代化改造离屏回归测试：
//  1. WindowChrome 随 ThemeManager::applyTheme 同步深浅色与画布底色；
//  2. UiIcons 单色线性矢量图标随主题实时变色 + 左侧 Activity Bar 置顶 AI 助手联动；
//  3. Launchpad 首页（最近连接 ID 隐私持久化、改名/删除同步、搜索过滤、键帽提示）；
//  4. StatusBoxItem 去彩虹化语义预警（<75 Normal / ≥75 Warning / ≥90 Danger）与可点击交互。

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDebug>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QGridLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QToolBar>

#include "config/GlobalState.h"
#include "device_list_widget.h"
#include "main_window.h"
#include "platform/WindowChrome.h"
#include "ssh/RemoteMonitor.h"
#include "status_box_item.h"
#include "terminal_tab_widget.h"
#include "util/DesignTokens.h"
#include "util/ThemeManager.h"
#include "util/UiIcons.h"

using namespace cubeshell;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { qWarning() << "FAIL:" << #cond << "line" << __LINE__; ++failures; } } while (0)

namespace cubeshell {
struct LaunchpadP0TestAccess {
    static DeviceConfigStore &store(MainWindow &w) { return w.m_store; }
    static void refreshDevices(MainWindow &w) { w.refreshDeviceList(); }
    static void recordRecent(MainWindow &w, const QString &id) { w.recordRecentDevice(id); }
    static QStringList recentIds(MainWindow &w) { return w.m_recentDeviceIds; }
    static QWidget *home(MainWindow &w) { return w.m_homePage; }
    static QGridLayout *recentGrid(MainWindow &w) { return w.m_recentGrid; }
    static QGridLayout *hints(MainWindow &w) { return w.m_homeHintLayout; }
    static QDockWidget *aiDock(MainWindow &w) { return w.m_aiDock; }
    static QAction *aiAction(MainWindow &w) { return w.m_aiToolbarAction; }
    static StatusBoxItem *cpu(MainWindow &w) { return w.m_statusCpu; }
    static StatusBoxItem *mem(MainWindow &w) { return w.m_statusMem; }
    static StatusBoxItem *disk(MainWindow &w) { return w.m_statusDisk; }
    static StatusBoxItem *host(MainWindow &w) { return w.m_statusHostname; }
    static void applyStats(MainWindow &w, const RemoteStats &s) { w.updateStatusStats(s); }
    static void resetStats(MainWindow &w) { w.resetStatusItems(); }
    static TerminalTabWidget *firstPane(MainWindow &w) { return w.m_panes.first(); }
    static void split(MainWindow &w, QTabWidget *pane, int index) { w.splitTab(pane, index, Qt::Horizontal); }
    static void merge(MainWindow &w) { w.mergeAllPanes(); }
    static QTabWidget *paneOf(MainWindow &w, QWidget *page) { return w.paneOf(page); }
};
} // namespace cubeshell

using Access = LaunchpadP0TestAccess;

static QColor sampleInkColor(const QPixmap &pm)
{
    const QImage img = pm.toImage();
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (c.alpha() > 200)
                return QColor(c.red(), c.green(), c.blue());
        }
    }
    return QColor();
}

static DeviceEntry makeDev(const QString &id, const QString &name, const QString &host,
                           const QString &proto = QStringLiteral("ssh"))
{
    DeviceEntry d;
    d.id = id;
    d.name = name;
    d.protocol = proto;
    d.username = QStringLiteral("ubuntu");
    d.host = host;
    d.port = proto == QLatin1String("rdp") ? 3389 : 22;
    if (proto == QLatin1String("serial")) {
        d.portName = QStringLiteral("/dev/cu.usbserial-1410");
        d.baudRate = 115200;
    }
    return d;
}

static void testChromeAndIcons(QApplication &app)
{
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    CHECK(WindowChrome::isDarkChromeActive());
    CHECK(WindowChrome::activeCanvasColor() == QColor(QStringLiteral("#202124")));

    const QIcon sshIcon = uiicon::icon(uiicon::Icon::ProtocolSsh, uiicon::Role::Muted);
    const QColor darkInk = sampleInkColor(sshIcon.pixmap(QSize(24, 24)));
    CHECK(darkInk.isValid());

    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Light);
    CHECK(!WindowChrome::isDarkChromeActive());
    CHECK(WindowChrome::activeCanvasColor() == QColor(QStringLiteral("#F8F9FA")));

    // 同一份 QIcon 对象在切到浅色主题后应自动重绘为深色笔触，无需重新创建 QIcon。
    const QColor lightInk = sampleInkColor(sshIcon.pixmap(QSize(24, 24)));
    CHECK(lightInk.isValid());
    CHECK(darkInk != lightInk);
    CHECK(darkInk.lightness() > lightInk.lightness());

    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
}

static int maxAlpha(const QImage &image)
{
    int alpha = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            alpha = qMax(alpha, image.pixelColor(x, y).alpha());
    return alpha;
}

static void testBrandIcons(QApplication &app)
{
    using uiicon::Brand;
    const QList<QPair<Brand, QColor>> marks = {
        {Brand::ClaudeCode, QColor("#D97757")},
        {Brand::Anthropic, QColor("#D97757")},
        {Brand::DeepSeek, QColor("#4D6BFE")},
        {Brand::Hermes, {}}, {Brand::Docker, {}}, {Brand::Kubernetes, {}},
        {Brand::Nginx, {}}, {Brand::OpenAI, {}}, {Brand::Gemini, {}},
        {Brand::OpenRouter, {}}, {Brand::Kimi, {}}, {Brand::MiniMax, {}},
        {Brand::ZhipuGlm, {}}, {Brand::Qwen, {}}, {Brand::Doubao, {}},
        {Brand::Spark, {}}, {Brand::Baichuan, {}}, {Brand::Xiaomi, {}},
        {Brand::CubeShell, {}}
    };
    QList<QIcon> icons;
    for (const auto &mark : marks)
        icons.append(uiicon::brandIcon(mark.first));

    // Every embedded mark is a usable vector source, without embedded bitmaps.
    const QDir resources(QStringLiteral(":/brands"));
    CHECK(resources.entryList({QStringLiteral("*.png")}, QDir::Files).isEmpty());
    const QStringList sources = resources.entryList({QStringLiteral("*.svg")}, QDir::Files);
    CHECK(sources.size() == marks.size() + 1); // Hermes has two upstream variants.
    for (const QString &name : sources) {
        QFile file(resources.filePath(name));
        CHECK(file.open(QIODevice::ReadOnly));
        const QByteArray source = file.readAll();
        CHECK(!source.contains("<image"));
        CHECK(!source.contains("data:image"));
        QSvgRenderer renderer(source);
        CHECK(renderer.isValid());
    }

    // Reuse the same QIcons across a theme switch, just like real controls.
    for (auto appearance : {ThemeManager::Appearance::Dark, ThemeManager::Appearance::Light,
                            ThemeManager::Appearance::Dark}) {
        ThemeManager::applyTheme(&app, appearance);
        for (int i = 0; i < icons.size(); ++i) {
            const QIcon &icon = icons.at(i);
            CHECK(!icon.isNull());
            for (int size : {16, 22, 24}) {
                const QImage normal = icon.pixmap(QSize(size, size), 1.0).toImage();
                CHECK(maxAlpha(normal) > 200);
                CHECK(normal == icon.pixmap(QSize(size, size), 1.0, QIcon::Active).toImage());
                CHECK(normal == icon.pixmap(QSize(size, size), 1.0, QIcon::Selected, QIcon::On).toImage());
                CHECK(maxAlpha(icon.pixmap(QSize(size, size), 1.0, QIcon::Disabled).toImage()) <= 102);
                const QPixmap retina = icon.pixmap(QSize(size, size), 2.0);
                CHECK(retina.size() == QSize(size * 2, size * 2));
                CHECK(retina.devicePixelRatio() == 2.0);
                const QPixmap fractional = icon.pixmap(QSize(size, size), 1.5);
                CHECK(fractional.size() == QSize(size, size) * 1.5);
                CHECK(fractional.devicePixelRatio() == 1.5);
                if (marks.at(i).second.isValid()) {
                    const QColor ink = sampleInkColor(icon.pixmap(QSize(64, 64), 1.0));
                    const QColor expected = marks.at(i).second;
                    CHECK(qAbs(ink.red() - expected.red()) <= 2);
                    CHECK(qAbs(ink.green() - expected.green()) <= 2);
                    CHECK(qAbs(ink.blue() - expected.blue()) <= 2);
                }
            }
            // Resolve detail beyond the old 256px export, even after a small render.
            const QPixmap large = icon.pixmap(QSize(384, 384), 2.0);
            CHECK(large.size() == QSize(768, 768));
            CHECK(maxAlpha(large.toImage()) > 200);
            // QIcon::paint must also render at Retina resolution.
            QPixmap painted(48, 48);
            painted.setDevicePixelRatio(2.0);
            painted.fill(Qt::transparent);
            QPainter painter(&painted);
            icon.paint(&painter, QRect(0, 0, 24, 24));
            painter.end();
            CHECK(painted.toImage() == icon.pixmap(QSize(24, 24), 2.0).toImage());
        }
        const QColor hermesInk = sampleInkColor(icons.at(3).pixmap(QSize(64, 64), 1.0));
        CHECK(appearance == ThemeManager::Appearance::Dark ? hermesInk.lightness() > 200
                                                         : hermesInk.lightness() < 50);
        for (Brand brand : {Brand::OpenAI, Brand::OpenRouter}) {
            const QColor ink = sampleInkColor(uiicon::brandIcon(brand).pixmap(QSize(64, 64), 1.0));
            CHECK(appearance == ThemeManager::Appearance::Dark ? ink.lightness() > 200
                                                             : ink.lightness() < 50);
        }
        CHECK(uiicon::providerIcon(" DEEPSEEK ").pixmap(24, 24).toImage()
              == icons.at(2).pixmap(24, 24).toImage());
        CHECK(uiicon::providerIcon("custom").pixmap(24, 24).toImage()
              != icons.at(2).pixmap(24, 24).toImage());

        const QString shotDir = qEnvironmentVariable("CUBESHELL_P0_SHOT_DIR");
        if (!shotDir.isEmpty()) {
            QDir().mkpath(shotDir);
            QImage sheet(icons.size() * 64, 64, QImage::Format_ARGB32_Premultiplied);
            sheet.fill(theme::tokens().canvas);
            QPainter painter(&sheet);
            for (int i = 0; i < icons.size(); ++i)
                icons.at(i).paint(&painter, QRect(i * 64 + 16, 16, 32, 32));
            painter.end();
            sheet.save(QDir(shotDir).filePath(appearance == ThemeManager::Appearance::Dark
                                             ? "brands_dark.png" : "brands_light.png"));
        }
    }
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
}

static void testToolbarLaunchpadAndStatusBar()
{
    MainWindow window;
    window.resize(1370, 780);
    window.show();
    QApplication::processEvents();

    // 1) Activity Bar 置顶显性 AI 助手按钮，且与右侧 QDockWidget 双向同步。
    QToolBar *leftBar = window.findChild<QToolBar *>(QStringLiteral("leftIconToolbar"));
    QAction *aiAct = Access::aiAction(window);
    QDockWidget *aiDock = Access::aiDock(window);
    CHECK(leftBar != nullptr);
    CHECK(aiAct != nullptr && aiAct->isCheckable());
    CHECK(leftBar && !leftBar->actions().isEmpty() && leftBar->actions().first() == aiAct);
    CHECK(aiDock && !aiDock->isVisible() && !aiAct->isChecked());

    // Product marks stay intact when moving a tab into and out of a split pane.
    auto *productPage = new QWidget;
    auto *firstPane = Access::firstPane(window);
    const QIcon productIcon = uiicon::brandIcon(uiicon::Brand::DeepSeek);
    const QImage expectedIcon = productIcon.pixmap(24, 24).toImage();
    const int productIndex = firstPane->addTab(productPage, productIcon, "Product test");
    Access::split(window, firstPane, productIndex);
    QTabWidget *splitPane = Access::paneOf(window, productPage);
    CHECK(splitPane && splitPane != firstPane);
    CHECK(splitPane->tabIcon(splitPane->indexOf(productPage)).pixmap(24, 24).toImage() == expectedIcon);
    Access::merge(window);
    CHECK(firstPane->tabIcon(firstPane->indexOf(productPage)).pixmap(24, 24).toImage() == expectedIcon);
    firstPane->removeTab(firstPane->indexOf(productPage));
    delete productPage;
    firstPane->setCurrentIndex(0);

    aiAct->trigger();
    QApplication::processEvents();
    CHECK(aiDock->isVisible() && aiAct->isChecked());

    aiDock->setVisible(false);
    QApplication::processEvents();
    CHECK(!aiDock->isVisible() && !aiAct->isChecked());

    // 2) Launchpad 初始态、最近连接隐私持久化、搜索过滤与键帽快捷键提示。
    QWidget *home = Access::home(window);
    auto *search = home->findChild<QLineEdit *>(QStringLiteral("dashboardSearch"));
    auto *emptyBox = home->findChild<QWidget *>(QStringLiteral("dashboardEmpty"));
    CHECK(search != nullptr);
    CHECK(emptyBox != nullptr && !emptyBox->isHidden());
    CHECK(Access::hints(window) && Access::hints(window)->count() >= 5);

    auto &store = Access::store(window);
    store.addDevice(makeDev(QStringLiteral("id-1"), QStringLiteral("prod-api-01"), QStringLiteral("10.20.1.11")));
    store.addDevice(makeDev(QStringLiteral("id-2"), QStringLiteral("win-bastion"), QStringLiteral("10.20.1.50"), QStringLiteral("rdp")));
    store.addDevice(makeDev(QStringLiteral("id-3"), QStringLiteral("edge-uart"), QString(), QStringLiteral("serial")));
    Access::refreshDevices(window);

    Access::recordRecent(window, QStringLiteral("id-1"));
    Access::recordRecent(window, QStringLiteral("id-2"));
    CHECK(Access::recentIds(window) == (QStringList{QStringLiteral("id-2"), QStringLiteral("id-1")}));
    CHECK(emptyBox->isHidden());

    auto cards = home->findChildren<QPushButton *>(QStringLiteral("recentConnectionButton"));
    CHECK(cards.size() == 2);

    // 确认 QSettings 仅保存设备 ID，绝不泄露 IP 或用户名。
    const QStringList savedIds = QSettings().value(QStringLiteral("dashboard/recent_device_ids")).toStringList();
    CHECK(savedIds == Access::recentIds(window));
    for (const QString &s : savedIds) {
        CHECK(!s.contains(QStringLiteral("10.20.")));
        CHECK(!s.contains(QStringLiteral("ubuntu")));
    }

    // 搜索还可命中尚未进最近连接但存在于设备库中的条目（edge-uart）。
    search->setText(QStringLiteral("uart"));
    cards = home->findChildren<QPushButton *>(QStringLiteral("recentConnectionButton"));
    CHECK(cards.size() == 1);
    search->setText(QStringLiteral("non-existent-host-xyz"));
    CHECK(home->findChildren<QPushButton *>(QStringLiteral("recentConnectionButton")).isEmpty());
    CHECK(!emptyBox->isHidden());
    search->clear();
    CHECK(home->findChildren<QPushButton *>(QStringLiteral("recentConnectionButton")).size() == 2);

    // 3) 状态栏去彩虹化与负载阈值语义变色（<75 Normal / 75–90 Warning / ≥90 Danger）。
    CHECK(Access::cpu(window)->isClickable());
    CHECK(Access::mem(window)->isClickable());
    CHECK(!Access::host(window)->isClickable());

    RemoteStats stats;
    stats.cpuValid = true;
    stats.cpu.totalUsage = 32.4;
    stats.memory.usagePercent = 81.5;
    stats.diskTotalUsage = 94.0;
    stats.networkValid = true;
    stats.txSpeed = 128 * 1024;
    stats.rxSpeed = 2.4 * 1024 * 1024;
    stats.uptimeText = QStringLiteral("42d 6h");
    Access::applyStats(window, stats);

    CHECK(Access::cpu(window)->alertLevel() == StatusBoxItem::AlertLevel::Normal);
    CHECK(Access::mem(window)->alertLevel() == StatusBoxItem::AlertLevel::Warning);
    CHECK(Access::disk(window)->alertLevel() == StatusBoxItem::AlertLevel::Danger);

    // 可选导出暗/亮双主题实机级渲染图供视觉核验。
    const QString shotDir = qEnvironmentVariable("CUBESHELL_P0_SHOT_DIR");
    if (!shotDir.isEmpty()) {
        Access::recordRecent(window, QStringLiteral("id-3"));
        Access::recordRecent(window, QStringLiteral("id-2"));
        Access::recordRecent(window, QStringLiteral("id-1"));
        QDir().mkpath(shotDir);

        ThemeManager::applyTheme(qApp, ThemeManager::Appearance::Dark);
        QApplication::processEvents();
        window.grab().save(QDir(shotDir).filePath(QStringLiteral("p0_dark.png")));

        ThemeManager::applyTheme(qApp, ThemeManager::Appearance::Light);
        QApplication::processEvents();
        window.grab().save(QDir(shotDir).filePath(QStringLiteral("p0_light.png")));

        ThemeManager::applyTheme(qApp, ThemeManager::Appearance::Dark);
        QApplication::processEvents();
    }

    Access::resetStats(window);
    CHECK(Access::mem(window)->alertLevel() == StatusBoxItem::AlertLevel::Normal);
    CHECK(Access::mem(window)->isHidden());
}

static void testRecentCardSpacingOnStartup()
{
    const QStringList ids{QStringLiteral("ssh-1"), QStringLiteral("ssh-2"), QStringLiteral("ssh-3")};
    DeviceConfigStore store;
    for (const QString &id : ids)
        store.addDevice(makeDev(id, id, QStringLiteral("192.0.2.1")));
    CHECK(store.saveJson(GlobalState::configFilePath(QStringLiteral("devices.json"))));
    QSettings().setValue(QStringLiteral("dashboard/recent_device_ids"), ids);

    MainWindow window;
    window.show();
    QApplication::processEvents();

    auto *grid = Access::recentGrid(window);
    auto *upper = grid->itemAtPosition(0, 0);
    auto *lower = grid->itemAtPosition(1, 0);
    CHECK(upper && lower && upper->widget() && lower->widget());
    if (upper && lower && upper->widget() && lower->widget()) {
        const int gap = lower->widget()->y() - upper->widget()->geometry().bottom() - 1;
        CHECK(gap >= 10);
    }
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
#ifdef Q_OS_MACOS
    // 离屏平台默认使用 Fusion；原生按钮的布局边距只在 macOS 样式下生效。
    if (!qEnvironmentVariableIsSet("QT_STYLE_OVERRIDE"))
        qputenv("QT_STYLE_OVERRIDE", QByteArrayLiteral("macOS"));
#endif
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return 1;
    const QString testRoot = tmp.path();
    const QDir testDir(testRoot);
    // MainWindow also probes cwd/../conf/config.dat during development.
    // Keep screenshots and tests independent of any workspace device inventory.
    QDir().mkpath(testDir.filePath(QStringLiteral("work")));
    if (!QDir::setCurrent(testDir.filePath(QStringLiteral("work"))))
        return 1;
    qputenv("HOME", testRoot.toUtf8());
    qputenv("CFFIXED_USER_HOME", testRoot.toUtf8());
    qputenv("XDG_CONFIG_HOME", testDir.filePath(QStringLiteral("config")).toUtf8());
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, testRoot);

    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("CubeShellTests"));
    app.setApplicationName(QStringLiteral("p0_ui_modernization_test"));
    // macOS resolves Application Support through CoreFoundation, independently
    // of HOME. Refuse to construct MainWindow if that test isolation failed.
#ifdef Q_OS_MACOS
    if (!QDir(GlobalState::configDir()).canonicalPath().startsWith(testDir.canonicalPath() + QLatin1Char('/'))) {
        qWarning() << "Test configuration directory is not isolated";
        return 1;
    }
#endif

    testChromeAndIcons(app);
    testBrandIcons(app);
    testToolbarLaunchpadAndStatusBar();
    testRecentCardSpacingOnStartup();

    if (failures == 0)
        qDebug() << "p0_ui_modernization_test: all checks passed";
    else
        qWarning() << "p0_ui_modernization_test:" << failures << "failure(s)";
    return failures == 0 ? 0 : 1;
}
