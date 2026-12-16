#include "dsh/DshManager.h"
#include "dsh/DshPanel.h"
#include "dsh/DshPluginPanel.h"
#include "dsh/DshSessionPanel.h"
#include "dsh/DshSettingsPanel.h"
#include "util/ThemeManager.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QTcpServer>
#include <QTcpSocket>

using namespace cubeshell;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { qWarning("%s:%d: %s", __FILE__, __LINE__, #x); ++failures; } } while (0)

static void put(const QString &path, const QByteArray &bytes)
{
    CHECK(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile f(path);
    CHECK(f.open(QIODevice::WriteOnly));
    CHECK(f.write(bytes) == bytes.size());
}

static QByteArray read(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return f.readAll();
}

template<class Predicate> static bool waitFor(Predicate done, int timeout = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < timeout) {
        QApplication::processEvents();
        QThread::msleep(10);
    }
    return done();
}

static void testSessions(const QDir &home)
{
    put(home.filePath("sessions/--old--/session-first/session.jsonl.zstd"), "old");
    put(home.filePath("sessions/--demo-app--/session-second/session.v2.jsonl.zstd"), "earlier");
    put(home.filePath("sessions/--demo-app--/session-second/session.v10.jsonl.zstd"), "latest");
    put(home.filePath("storages/session_projcache.json"), R"({"tables":{"sessions":{
        "session-first":{"identity":{"cwd":"/old"},"rows":{"title":{"val":"Legacy"}}},
        "session-second":{"identity":{"cwd":"/stale"},"rows":{}}
    }}})");
    put(home.filePath("storages/session_projcache/sessions/session-second.json"),
        R"({"version":7,"record":{"identity":{"cwd":"/demo-app"},"rows":{
            "title":{"val":"Current"},"sessionStats":{"val":{"turns":4}}}}})");
    const auto sessions = DshManager::listSessions();
    CHECK(sessions.size() == 2);
    for (const auto &s : sessions) {
        if (s.id == "session-first") {
            CHECK(s.title == "Legacy" && s.turns == -1);
        } else {
            CHECK(s.cwdExact && s.cwd == "/demo-app" && s.title == "Current");
            CHECK(s.turns == 4 && s.sizeBytes == 6);
        }
    }
    put(home.filePath("session-test/keep"), "keep");
    CHECK(!DshManager::deleteSession("..", "session-test"));
    CHECK(read(home.filePath("session-test/keep")) == "keep");
    CHECK(DshManager::deleteSession("--old--", "session-first"));
    CHECK(DshManager::listSessions().size() == 1);
}

static void testConfig(const QDir &home)
{
    qputenv("DSH_HOME", "~/example");
    CHECK(DshManager::dshHome() == QDir::home().filePath("example"));
    qputenv("DSH_HOME", home.path().toUtf8());
    CHECK(!DshConfig::load("..").error.isEmpty());
    CHECK(!DshConfig::load("desktop").error.isEmpty());
    auto web = DshConfig::load("web");
    CHECK(web.path == home.filePath("profiles/web/cordis.patch.yml"));
    CHECK(!web.existed && !QFileInfo::exists(web.path));
    CHECK(DshConfig::load({}).path == home.filePath("cordis.patch.yml"));
    CHECK(!web.save("agent-default-model: {}\n").isEmpty());
    CHECK(!web.save("- id: [").isEmpty());
    CHECK(!web.save("[]\n---\n[]").isEmpty());
    CHECK(!QFileInfo::exists(web.path));
    QString partial = "- insert: []\n- id: agent-default-model\n  config:\n    model: original\n";
    CHECK(DshConfig::inspect(partial).model == "original");
    CHECK(!DshConfig::setModel(partial, "custom", "replacement"));
    CHECK(partial.endsWith("model: original\n"));
    CHECK(DshConfig::inspect("- id: agent-default-model\n  disabled: true").error.isEmpty());
    QString text = "# keep\n[]\n";
    CHECK(DshConfig::setModel(text, "deepseek-official", "deepseek-flash"));
    CHECK(text.startsWith("# keep\n- id: agent-default-model"));
    text += "    reasoningEffort: high # keep\n- insert:\n    - id: plugin\n      disabled: !!js 'true'\n";
    CHECK(DshConfig::inspect(text).error.isEmpty());
    CHECK(DshConfig::setModel(text, "custom", "model: #1"));
    CHECK(text.contains("    reasoningEffort: high # keep\n- insert:"));
    CHECK(text.contains("disabled: !!js 'true'"));
    CHECK(DshConfig::inspect(text).model == "model: #1");
    CHECK(web.save(text).isEmpty());
    CHECK(read(web.path) == text.toUtf8());
    CHECK(!QFileInfo::exists(home.filePath("settings.yaml")));
    put(web.path, "# external\n[]\n");
    CHECK(!web.save("[]\n").isEmpty());
    CHECK(read(web.path) == "# external\n[]\n");
    put(web.path, text.toUtf8());
}

static void testCommands()
{
    CHECK(DshManager::supportsNode("v24.22.3"));
    CHECK(!DshManager::supportsNode("v24.13.0"));
    CHECK(!DshManager::supportsNode("v25.23.0"));
    CHECK(DshManager::supportsNode("v26.13.1"));
    CHECK(DshManager::newerVersion("0.3.0-rc.10", "0.3.0-rc.2"));
    CHECK(!DshManager::newerVersion("0.3.0-rc.2", "0.3.0"));
    CHECK(!DshManager::newerVersion("0.3.0", "v0.3.0+abc"));
    CHECK(DshManager::validPackage("@demo/item@1.0.1-rc.1"));
    CHECK(!DshManager::validPackage("--latest"));
    CHECK(!DshManager::validPackage("../file"));
    CHECK(!DshManager::validProfile("Desktop"));
    CHECK(!DshManager::validProfile("node_modules"));
    CHECK(DshManager::availableProfiles().contains("cua-mcp"));
    DshManager::Environment env;
    env.dshGlobalInstalled = true;
    CHECK(env.canRun());
    CHECK(DshManager::cliCommand(true, "tui", {}, "session-one") == "dsh --profile tui --resume session-one");
    CHECK(DshManager::cliCommand(false, "web", {}, "session-one").isEmpty());
    CHECK(DshManager::cliCommand(true, "headless", "one\ntwo").isEmpty());
    CHECK(DshManager::cliCommand(true, "headless", " ").isEmpty());
#ifdef Q_OS_UNIX
    const QString task = QStringLiteral("--demo: 'one' & $HOME; 中文");
    const auto command = DshManager::cliCommand(true, "headless", task, "session-demo");
    CHECK(command.startsWith("dsh --profile headless --session-id session-demo -- "));
    QProcess echo;
    echo.start("/bin/sh", {"-c", "dsh() { printf '%s' \"$6\"; }; " + command});
    CHECK(echo.waitForFinished());
    CHECK(echo.readAllStandardOutput() == task.toUtf8());
    CHECK(DshManager::cliCommand(false, "headless", "hello").startsWith("npx -y @deepseek-ai/dsh@latest "));
#endif
}

class Browser : public QObject {
    Q_OBJECT
public:
    QList<QUrl> urls;
public slots:
    void open(const QUrl &url) { urls.append(url); }
};

#ifdef Q_OS_UNIX
static void fakeTool(const QDir &dir, const QString &name, const QByteArray &script)
{
    const auto path = dir.filePath(name);
    put(path, "#!/bin/sh\n" + script);
    CHECK(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
}

static void prepareTools(const QDir &home)
{
    const QDir bin(home.filePath("bin"));
    fakeTool(bin, "node", "echo v24.22.3");
    fakeTool(bin, "npm", "echo 11.19.1");
    fakeTool(bin, "npx", "exit 5");
    fakeTool(bin, "dsh", R"SH(
case "$1" in
  --version) echo 0.3.0-rc.2; exit 0;;
  plugin) echo "$@" > "$DSH_HOME/last-plugin"; exit 0;;
  web) [ "$6" = --no-open ] || exit 4;;
  *) exit 3;;
esac
echo "$PWD" > "$DSH_HOME/web-cwd"
echo 'dsh web: http://192.0.2.1:3333/?token=wrong'
if [ "$5" != 0 ] && [ "$5" != 38124 ]; then sleep 1; exit 1; fi
port=38123
if [ -e "$DSH_HOME/previous" ]; then port=38124; fi
touch "$DSH_HOME/previous"
printf 'dsh web: http://127.0.0.1:%s/?to' "$port"
sleep 0.05
printf 'ken=fake-login\r\n'
echo 'dsh web: http://127.0.0.1:38125/?token=duplicate'
exec sleep 20
)SH");
    qputenv("PATH", bin.path().toUtf8() + ":/bin:/usr/bin");
}

static void capture(DshPanel &panel, const QString &name)
{
    const auto dir = qEnvironmentVariable("DSH_TEST_CAPTURE");
    if (dir.isEmpty()) return;
    QApplication::processEvents();
    CHECK(panel.grab().save(QDir(dir).filePath(name + ".png")));
}

static void answer(QMessageBox::StandardButton choice)
{
    QTimer::singleShot(0, [choice] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        CHECK(box && box->button(choice));
        if (!box) return;
        if (box->button(choice)) box->button(choice)->click();
        else box->reject();
    });
}

static void testPanel(const QDir &home, Browser &browser)
{
    prepareTools(home);
    put(home.filePath("profiles/web/package.json"), R"({"dependencies":{"@demo/item":"^1.2.0"},
        "dsh":{"profile":{"bundles":["@deepseek-ai/dsh-base","@deepseek-ai/dsh-web-app"]}}})");
    put(home.filePath("profiles/web/node_modules/@demo/item/package.json"), R"({"version":"1.3.1"})");
    DshPanel panel;
    panel.resize(740, 550);
    panel.show();
    auto *manager = panel.findChild<DshManager *>();
    auto *tabs = panel.findChild<QTabWidget *>();
    auto *start = panel.findChild<QPushButton *>("dshWebAction");
    auto *project = panel.findChild<QLineEdit *>("dshProject");
    auto *task = panel.findChild<QLineEdit *>("dshTask");
    CHECK(waitFor([&] { return start->isEnabled(); }));
    const QString cwd = home.filePath("demo with spaces");
    CHECK(QDir().mkpath(cwd));
    project->setText(cwd);
    CHECK(panel.findChild<QSpinBox *>("dshPort")->value() == 0);
    panel.findChild<QCheckBox *>("dshAutoOpen")->setChecked(true);
    start->click();
    CHECK(waitFor([&] { return manager->status() == DshManager::Status::Running; }));
    CHECK(manager->webUrl() == "http://127.0.0.1:38123");
    CHECK(browser.urls.size() == 1 && browser.urls.first().query() == "token=fake-login");
    CHECK(!read(manager->logPath()).contains("token="));
    CHECK(!read(manager->logPath()).contains("fake-login"));
    CHECK(QFileInfo(QString::fromUtf8(read(home.filePath("web-cwd")).trimmed())) == QFileInfo(cwd));
    start->click();
    CHECK(browser.urls.size() == 2);
    capture(panel, "status");
    auto *restart = panel.findChild<QPushButton *>("dshRestart");
    auto *host = panel.findChild<QLineEdit *>("dshHost");
    host->setText("0.0.0.0");
    restart->click();
    CHECK(manager->status() == DshManager::Status::Running && manager->webUrl().endsWith(":38123"));
    host->setText("localhost");
    project->setText(home.filePath("not a directory"));
    restart->click();
    CHECK(manager->status() == DshManager::Status::Running && manager->webUrl().endsWith(":38123"));
    project->setText(cwd);
    panel.findChild<QSpinBox *>("dshPort")->setValue(38124);
    restart->click();
    CHECK(waitFor([&] { return manager->webUrl().endsWith(":38124"); }));
    CHECK(manager->port() == 38124);
    CHECK(browser.urls.size() == 3 && browser.urls.last().port() == 38124);
    panel.findChild<QCheckBox *>("dshAutoOpen")->setChecked(false);
    panel.findChild<QSpinBox *>("dshPort")->setValue(0);
    restart->click();
    CHECK(waitFor([&] { return manager->status() == DshManager::Status::Running; }));
    CHECK(browser.urls.size() == 3);
    manager->stop(200);
    CHECK(waitFor([&] { return manager->status() == DshManager::Status::Stopped; }));
    CHECK(manager->webUrl().isEmpty());
    manager->setListen("0.0.0.0", 3080);
    CHECK(!manager->start());
    QTcpServer occupied;
    CHECK(occupied.listen(QHostAddress::LocalHost));
    manager->setListen("127.0.0.1", occupied.serverPort());
    CHECK(manager->start());
    CHECK(waitFor([&] { return manager->status() == DshManager::Status::Failed; }));
    CHECK(browser.urls.size() == 3 && manager->webUrl().isEmpty());

    QString cmd, dir;
    QObject::connect(&panel, &DshPanel::openCliRequested, &panel, [&](QString c, QString d) { cmd = c; dir = d; });
    task->setText("hello there");
    task->returnPressed();
    CHECK(cmd.contains("headless") && dir == cwd);
    auto *plugins = panel.findChild<DshPluginPanel *>();
    tabs->setCurrentWidget(plugins);
    auto *packages = plugins->findChild<QTableWidget *>();
    CHECK(waitFor([&] { return packages->rowCount() == 1; }));
    if (packages->rowCount()) CHECK(packages->item(0, 1)->text() == "1.3.1");
    packages->selectRow(0);
    capture(panel, "plugins");
    plugins->findChild<QPushButton *>("dshUpdatePlugin")->click();
    CHECK(waitFor([&] { return !manager->isPluginBusy(); }));
    CHECK(read(home.filePath("last-plugin")).trimmed() == "plugin --profile web update @demo/item");
    CHECK(waitFor([&] { return packages->rowCount() && packages->selectedItems().isEmpty(); }));
    packages->selectRow(0);
    answer(QMessageBox::Yes);
    plugins->findChild<QPushButton *>("dshRemovePlugin")->click();
    CHECK(waitFor([&] { return !manager->isPluginBusy(); }));
    CHECK(read(home.filePath("last-plugin")).trimmed() == "plugin --profile web remove @demo/item");
    put(home.filePath("profiles/tui/package.json"), R"({"dsh":{"profile":{"bundles":["@deepseek-ai/dsh-base"]}}})");
    CHECK(!DshManager::hasTui());
    tabs->setCurrentIndex(0);
    panel.findChild<QComboBox *>("dshCliMode")->setCurrentIndex(1);
    panel.findChild<QPushButton *>("dshRunCli")->click();
    CHECK(tabs->currentWidget() == plugins);
    CHECK(plugins->findChild<QLineEdit *>("dshPackage")->text() == "deepseek-harness-tui");
    plugins->findChild<QLineEdit *>("dshPackage")->returnPressed();
    CHECK(waitFor([&] { return !manager->isPluginBusy(); }));
    CHECK(read(home.filePath("last-plugin")).trimmed() == "plugin --profile tui add deepseek-harness-tui");

    put(home.filePath("profiles/tui/package.json"), R"({"dsh":{"profile":{"bundles":["deepseek-harness-tui"]}}})");
    CHECK(DshManager::hasTui());
    const auto record = home.filePath("storages/session_projcache/sessions/session-second.json");
    auto projection = QJsonDocument::fromJson(read(record)).object();
    auto current = projection.value("record").toObject();
    current.insert("identity", QJsonObject{{"cwd", cwd}});
    projection.insert("record", current);
    put(record, QJsonDocument(projection).toJson());
    auto *sessions = panel.findChild<DshSessionPanel *>();
    tabs->setCurrentWidget(sessions);
    auto *table = sessions->findChild<QTableWidget *>();
    CHECK(waitFor([&] { return table->rowCount() == 1; }));
    auto *filter = sessions->findChild<QLineEdit *>("dshSessionSearch");
    table->selectRow(0);
    auto *followUp = sessions->findChild<QLineEdit *>("dshFollowUp");
    followUp->setText("Continue");
    capture(panel, "sessions");
    followUp->returnPressed();
    CHECK(cmd == "dsh --profile headless --session-id session-second -- Continue" && dir == cwd);
    sessions->refresh();
    CHECK(waitFor([&] { return sessions->findChild<QPushButton *>("dshRefreshSessions")->isEnabled(); }));
    CHECK(!table->selectedItems().isEmpty());
    filter->setText("not present");
    CHECK(table->isRowHidden(0) && table->selectedItems().isEmpty());
    filter->setText("CURRENT");
    CHECK(!table->isRowHidden(0));

    auto *settings = panel.findChild<DshSettingsPanel *>();
    tabs->setCurrentWidget(settings);
    auto *editor = settings->findChild<QPlainTextEdit *>();
    CHECK(waitFor([&] { return editor->isEnabled(); }));
    auto *profile = settings->findChild<QComboBox *>("dshConfigProfile");
    CHECK(profile->currentData() == "web");
    CHECK(editor->toPlainText().contains("model: #1"));
    editor->appendPlainText("# draft");
    CHECK(settings->hasChanges());
    tabs->setCurrentIndex(0);
    tabs->setCurrentWidget(settings);
    CHECK(editor->isEnabled() && settings->hasChanges() && editor->toPlainText().contains("# draft"));
    capture(panel, "settings");
    settings->findChild<QPushButton *>("dshSavePatch")->click();
    CHECK(!settings->hasChanges());
    CHECK(read(home.filePath("profiles/web/cordis.patch.yml")).contains("# draft"));
    profile->setCurrentIndex(profile->findData(QStringLiteral("")));
    CHECK(waitFor([&] { return editor->isEnabled(); }));
    CHECK(editor->toPlainText().trimmed() == "[]");
    QTimer::singleShot(0, [] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        CHECK(dialog);
        if (!dialog) return;
        auto *model = dialog->findChild<QComboBox *>("dshModelId");
        CHECK(model && model->findText("deepseek-v4-pro") >= 0);
        if (model) model->setCurrentText("deepseek-v4-pro");
        dialog->accept();
    });
    settings->findChild<QPushButton *>("dshEditModel")->click();
    CHECK(DshConfig::inspect(editor->toPlainText()).model == "deepseek-v4-pro");
    editor->appendPlainText("# global");
    answer(QMessageBox::Cancel);
    profile->setCurrentIndex(profile->findData("web"));
    CHECK(profile->currentData().toString().isEmpty() && settings->hasChanges());
    tabs->setCurrentIndex(0);
    answer(QMessageBox::Save);
    CHECK(panel.confirmClose());
    CHECK(read(home.filePath("cordis.patch.yml")).contains("# global"));
    CHECK(!read(home.filePath("profiles/web/cordis.patch.yml")).contains("# global"));
    editor->appendPlainText("[invalid");
    answer(QMessageBox::Save);
    CHECK(!panel.confirmClose() && tabs->currentWidget() == settings && settings->hasChanges());
    CHECK(!read(home.filePath("cordis.patch.yml")).contains("invalid"));
    ThemeManager::applyTheme(qApp, ThemeManager::Appearance::Dark);
    panel.resize(520, 540);
    tabs->setCurrentIndex(0);
    capture(panel, "narrow");
}
#endif

static void testRealWeb(const QDir &home)
{
    if (DshManager::findNodeTool("dsh").isEmpty()) { CHECK(false); return; }
    DshManager manager;
    QString patch = "[]\n";
    CHECK(DshConfig::setModel(patch, "deepseek-official", "deepseek-flash"));
    CHECK(DshConfig::load("web").save(patch).isEmpty());
    manager.setListen("127.0.0.1", 0);
    manager.setWorkingDirectory(home.path());
    CHECK(manager.start());
    CHECK(waitFor([&] { return manager.status() == DshManager::Status::Running; }, 15000));
    CHECK(!read(manager.logPath()).contains("token="));
    CHECK(read(home.filePath("profiles/web/cordis.patch.yml")) == patch.toUtf8());
    const QUrl url(manager.webUrl());
    CHECK(url.port() > 0 && url.query().isEmpty());
    QTcpSocket socket;
    socket.connectToHost(url.host(), url.port());
    CHECK(socket.waitForConnected(2000));
    socket.abort();
    manager.stop();
    CHECK(waitFor([&] { return manager.status() == DshManager::Status::Stopped; }, 6000));
}

int main(int argc, char **argv)
{
    QTemporaryDir tmp;
    if (!tmp.isValid()) return 2;
    const QDir home(tmp.path());
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("HOME", tmp.path().toUtf8());
    qputenv("DSH_HOME", tmp.path().toUtf8());
    qputenv("APPDATA", tmp.path().toUtf8());
    qputenv("SHELL", "/bin/sh");
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("CubeShellTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    if (qEnvironmentVariableIsSet("DSH_TEST_REAL")) {
        testRealWeb(home);
        return failures ? 1 : 0;
    }
    testCommands();
    testSessions(home);
    testConfig(home);
#ifdef Q_OS_UNIX
    Browser browser;
    QDesktopServices::setUrlHandler("http", &browser, "open");
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Light);
    testPanel(home, browser);
    QDesktopServices::unsetUrlHandler("http");
#endif
    return failures ? 1 : 0;
}

#include "dsh_management_test.moc"
