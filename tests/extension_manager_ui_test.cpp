#include "main_window.h"
#include "LanguageManager.h"
#include "terminal_tab_widget.h"
#include "qtermwidget.h"
#include "widgets/ManagerPage.h"
#include "dialogs/DockerSoftDialog.h"
#include "dialogs/DockerManagerDialog.h"
#include "dialogs/NginxManagerDialog.h"
#include "dialogs/KubeManagerDialog.h"
#include "dialogs/ProcessManagerDialog.h"
#include "editors/DockerComposeEditor.h"
#include "docker/ComposeYaml.h"
#include "nginx/NginxManager.h"
#include "kube/KubeManager.h"
#include "util/ThemeManager.h"
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QTabBar>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QTranslator>

namespace cubeshell {
static int failures = 0;
#define CHECK(expr) do { if (!(expr)) { qWarning() << "FAIL" << __LINE__ << #expr; ++failures; } } while (0)
static void events() { for (int i = 0; i < 8; ++i) qApp->processEvents(); }
static bool until(std::function<bool()> predicate) {
    QElapsedTimer timer; timer.start();
    while (!predicate() && timer.elapsed() < 3000) qApp->processEvents(QEventLoop::AllEvents, 10);
    return predicate();
}
static void snapshot(QWidget &widget, const QString &name) {
    const auto path = qEnvironmentVariable("CUBESHELL_UI_SCREENSHOTS");
    if (!path.isEmpty()) { QDir().mkpath(path); widget.grab().save(path + '/' + name + ".png"); }
}
static void catalog(QApplication &app, const QString &temp) {
    DockerManager manager;
    manager.setComposeDir(temp + "/compose");
    DockerSoftDialog dialog(&manager);
    QList<CommonServiceInfo> services = {{"redis", "Cache database", true}, {"nginx", "Web gateway", false}, {"kafka", "Message queue", false}, {"postgresql", "SQL database", false}, {"grafana", "Metrics", true}, {"minio", "Object storage", false}};
    emit manager.commonContainersReady(services, true);
    dialog.show(); events();
    auto *search = dialog.findChild<QLineEdit *>("catalogSearch");
    auto *category = dialog.findChild<QComboBox *>("catalogCategory");
    auto cards = dialog.findChildren<QFrame *>("serviceCard");
    CHECK(cards.size() == services.size());
    auto visible = [&] { int n = 0; for (auto *c : cards) n += !c->isHidden(); return n; };
    search->setText("REDIS"); events(); CHECK(visible() == 1);
    category->setCurrentIndex(2); events(); CHECK(visible() == 0);
    search->clear(); events(); CHECK(visible() == 1);
    category->setCurrentIndex(0); events();
    for (auto theme : {ThemeManager::Appearance::Light, ThemeManager::Appearance::Dark}) {
        ThemeManager::applyTheme(&app, theme);
        for (int width : {960, 520, 300}) {
            dialog.resize(width, 640); events();
            for (auto *card : cards) {
                CHECK(card->width() >= 200 && card->width() <= 240);
                CHECK(card->geometry().right() < card->parentWidget()->width());
                CHECK(card->findChild<QPushButton *>("serviceAction")->isEnabled());
            }
            auto *scroll = dialog.findChild<QScrollArea *>();
            CHECK(scroll->horizontalScrollBar()->maximum() == 0);
            CHECK(scroll->verticalScrollBarPolicy() == Qt::ScrollBarAsNeeded);
            snapshot(dialog, QStringLiteral("catalog-%1-%2").arg(theme == ThemeManager::Appearance::Dark ? "dark" : "light").arg(width));
        }
    }
    auto enlarged = app.font(); enlarged.setPointSize(19); dialog.setFont(enlarged); events();
    snapshot(dialog, "catalog-large-font");
    // Translate the already-created controls in every shipped locale.
    QTranslator translator;
    for (const auto &language : LanguageManager::supportedLanguages()) {
        CHECK(translator.load(QStringLiteral(":/i18n/app/app_%1.qm").arg(language.code)));
        app.installTranslator(&translator); events();
        CHECK(search->placeholderText() == DockerSoftDialog::tr("搜索服务…"));
        CHECK(category->itemText(1) == DockerSoftDialog::tr("数据库"));
        CHECK(cards[0]->findChild<QPushButton *>("serviceAction")->text() == DockerSoftDialog::tr("配置"));
        app.removeTranslator(&translator); events();
    }
    dialog.setLayoutDirection(Qt::RightToLeft); dialog.resize(520,640); events();
    CHECK(cards[0]->x() > cards[1]->x());
    dialog.setLayoutDirection(Qt::LeftToRight);
    // Real card action loads/stages the selected service, preserving existing data.
    cards[1]->findChild<QPushButton *>("serviceAction")->click();
    auto *editor = dialog.findChild<DockerComposeEditor *>(); CHECK(editor);
    CHECK(until([&] { auto *tree = editor->findChild<QTreeWidget *>(); return tree && tree->currentItem() && tree->currentItem()->text(0) == "nginx"; }));
    QFile saved(manager.composeFilePath());
    CHECK(saved.open(QIODevice::ReadOnly));
    CHECK(!ComposeYaml::parseCompose(QString::fromUtf8(saved.readAll())).value("services").toMap().contains("nginx"));
    editor->close(); events();
    emit manager.commonContainersReady({}, false); events();
    CHECK(dialog.findChild<QLabel *>("catalogMessage")->isVisible());
}
static void lists(QApplication &app, const QString &temp) {
    DockerManager manager;
    DockerManagerDialog docker(&manager);
    docker.show();
    DockerContainerRow redis; redis.id="one"; redis.name="redis"; redis.image="redis:7"; redis.state="running";
    DockerContainerRow nginx; nginx.id="two"; nginx.name="nginx"; nginx.image="nginx:stable"; nginx.state="exited";
    emit manager.groupedContainersUpdated({{"production", {redis, nginx}}}); events();
    auto *tree = docker.findChild<QTreeWidget *>("treeWidgetDocker");
    auto *search = docker.findChild<QLineEdit *>("managerSearch");
    CHECK(tree->alternatingRowColors());
    tree->setCurrentItem(tree->topLevelItem(0)->child(1));
    search->setText("redis:7"); events();
    CHECK(!tree->topLevelItem(0)->child(0)->isHidden());
    CHECK(tree->topLevelItem(0)->child(1)->isHidden());
    CHECK(!tree->currentItem());
    emit manager.groupedContainersUpdated({{"production", {redis, nginx}}}); events();
    CHECK(tree->topLevelItem(0)->child(1)->isHidden());
    search->setText("production"); events(); CHECK(!tree->topLevelItem(0)->child(1)->isHidden());
    search->clear(); events(); snapshot(docker, "docker");

    NginxManager backend;
    backend.setNginxBin("/nonexistent/nginx-ui-test");
    backend.setConfDir(temp + "/nginx");
    NginxManagerDialog dialog(&backend);
    // Drain constructor's harmless unavailable-binary checks before fixtures.
    QElapsedTimer settle; settle.start(); while (settle.elapsed() < 250) app.processEvents();
    nginx::SiteView a; a.fileName="api.conf"; a.filePath="/nginx/api.conf"; a.serverNames={"api.example.test"}; a.enabled=true; a.parseOk=true; a.listenPorts={443};
    nginx::SiteView b=a; b.fileName="docs.conf"; b.serverNames={"docs.example.test"}; b.enabled=false;
    emit backend.sitesUpdated({a,b}); emit backend.serviceStatusReady(true,"fixture");
    dialog.resize(580,560); dialog.show(); events();
    auto *sites=dialog.findChild<QTreeWidget *>("treeWidgetNginx");
    auto *query=dialog.findChild<QLineEdit *>("managerSearch");
    query->setText("api.example"); events();
    CHECK(!sites->topLevelItem(0)->isHidden()); CHECK(sites->topLevelItem(1)->isHidden());
    CHECK(dialog.findChild<QPushButton *>("newSite")->property("variant").toString() == "primary");
    CHECK(dialog.findChild<QToolButton *>("nginxSettings")->menu());
    CHECK(dialog.findChild<QLabel *>("nginxServiceStatus")->text().contains("●"));
    query->clear(); events(); snapshot(dialog, "nginx-narrow");
}
struct ExtensionManagerUiTestAccess {
    static void exercise(MainWindow &window) {
        auto *pane=window.m_panes.first();
        auto *source=new QTermWidget(0,pane);
        pane->setCurrentIndex(pane->addTab(source,"source"));
        window.showDockerManager(); events();
        auto *dialog=window.m_dockerManagerDialog;
        auto *page=window.m_managerPages.value(dialog);
        CHECK(page && pane->currentWidget()==page && page->source()==source);
        CHECK(pane->tabBar()->tabButton(pane->indexOf(page), QTabBar::RightSide));
        auto *query=dialog->findChild<QLineEdit *>("managerSearch"); query->setText("keep");
        pane->setCurrentWidget(source); events();
        window.showDockerManager(); events();
        CHECK(page->source()==source && query->text()=="keep" && pane->count()==3);
        // Actual terminal input is delivered only to the pinned source, even
        // with a different terminal active. Neither terminal starts a shell.
        source->startTerminalTeletype();
        auto *other = new QTermWidget(0, pane);
        other->startTerminalTeletype();
        QByteArray sourceInput, otherInput;
        QObject::connect(source, &QTermWidget::sendData, source, [&](const char *data, int size) { sourceInput.append(data, size); });
        QObject::connect(other, &QTermWidget::sendData, other, [&](const char *data, int size) { otherInput.append(data, size); });
        pane->setCurrentIndex(pane->addTab(other, "other"));
        window.sendManagerCommand(dialog, "fixture\n", false);
        CHECK(sourceInput.contains("fixture") && otherInput.isEmpty());
        window.closeTabIn(pane, pane->indexOf(other));
        pane->setCurrentWidget(page);
        auto *toggle=page->findChild<QToolButton *>("managerPresentation"); toggle->click(); events();
        CHECK(page->isWindow() && page->isDetached() && !window.paneOf(page));
        toggle->click(); events(); CHECK(!page->isWindow() && window.paneOf(page));
        window.splitTab(pane,pane->indexOf(page),Qt::Horizontal); events();
        CHECK(window.paneOf(page)!=pane && window.m_panes.size()==2);
        CHECK(page->source()==source && query->text()=="keep");
        snapshot(window, "manager-split");
        toggle->click(); events(); CHECK(window.m_panes.size()==1);
        page->close(); events(); CHECK(!page->isVisible());
        window.showDockerManager(); events(); CHECK(page->isVisible() && page->isDetached());
        toggle->click(); events();
        CHECK(window.paneOf(page));
        if (!window.paneOf(page)) {
            qWarning() << "Dock failed" << page->isDetached() << page->isWindow() << page->isVisible() << toggle->isEnabled() << page->parentWidget();
            return;
        }
        auto *closeButton = window.paneOf(page)->tabBar()->tabButton(window.paneOf(page)->indexOf(page), QTabBar::RightSide);
        CHECK(closeButton);
        if (closeButton)
            CHECK(QMetaObject::invokeMethod(closeButton, "clicked", Qt::DirectConnection));
        events();
        CHECK(!page->isVisible());
        window.showDockerManager(); events(); CHECK(window.m_managerPages.value(dialog)==page);
        // Source close disables the still-open manager immediately and clears weak refs.
        window.closeTabIn(pane,pane->indexOf(source));
        CHECK(!dialog->isEnabled());
        QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete); events(); CHECK(!page->source());
        // QDialog Close/Escape must remove the tab, rather than leave a blank host.
        dialog->reject(); events(); CHECK(!window.paneOf(page));
        window.showProcessManager(); events();
        CHECK(qobject_cast<ManagerPage *>(window.activeTabWidget()->currentWidget()));
        window.showKubeManager(); events();
        CHECK(window.m_managerPages.contains(window.m_kubeManagerDialog));
        window.showNginxManager(); events();
        CHECK(window.m_managerPages.contains(window.m_nginxManagerDialog));
        snapshot(window,"manager-tabs");
    }
};
}
int main(int argc,char **argv) {
    QTemporaryDir temp; if(!temp.isValid()) return 1;
    qputenv("HOME",temp.path().toUtf8()); qputenv("XDG_CONFIG_HOME",temp.filePath("config").toUtf8()); qputenv("XDG_DATA_HOME",temp.filePath("data").toUtf8());
    qputenv("QT_QPA_PLATFORM","offscreen");
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
    QStandardPaths::setTestModeEnabled(true); QDir::setCurrent(temp.path());
    QApplication app(argc,argv); app.setOrganizationName("CubeShellTests"); app.setApplicationName("extension_manager_ui_test");
    cubeshell::catalog(app,temp.path()); cubeshell::lists(app,temp.path());
    cubeshell::MainWindow window; window.show(); cubeshell::events(); cubeshell::ExtensionManagerUiTestAccess::exercise(window);
    return cubeshell::failures ? 1 : 0;
}
