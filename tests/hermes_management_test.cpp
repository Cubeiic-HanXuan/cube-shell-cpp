// Offscreen integration test. Isolate both CLI and data from the user's Hermes installation.
#include "hermes/HermesBackend.h"
#include "hermes/HermesPanel.h"
#include "ssh/CommandExecutor.h"
#include "util/ThemeManager.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QScrollArea>
#include <QStandardPaths>
#include <QScrollBar>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTextBrowser>
#include <QThread>
#include <QTimeEdit>
#include <QTimer>
#include <QToolButton>
#include <QTranslator>

using namespace cubeshell;
#define CHECK(condition) do { if (!(condition)) { qCritical() << __LINE__ << #condition; return 1; } } while (false)

static bool writeFile(const QString &path, const QByteArray &data)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}

static bool idle(HermesPanel &panel)
{
    QElapsedTimer timer;
    timer.start();
    do {
        QCoreApplication::processEvents();
        QThread::msleep(5);
        QCoreApplication::processEvents();
        if (!panel.backend()->busy()) return true;
    } while (timer.elapsed() < 4500);
    return false;
}

static void answerNextDialog(QMessageBox::StandardButton answer)
{
    QTimer::singleShot(0, [answer] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            box->button(answer)->click();
    });
}

static void preview(HermesPanel &panel, const QString &name)
{
    const auto dir = qEnvironmentVariable("HERMES_TEST_PREVIEW");
    if (dir.isEmpty()) return;
    QDir().mkpath(dir);
    qInfo() << name << panel.size() << panel.minimumSizeHint();
    panel.grab().save(dir + '/' + name + ".png");
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTimer watchdog;
    QObject::connect(&watchdog, &QTimer::timeout, [] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            QTimer::singleShot(500, box, [box] {
                if (box->isVisible())
                    qFatal("Unexpected modal dialog: %s", qPrintable(box->text()));
            });
        }
    });
    watchdog.start(3000);
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Light);
    const QString rows = QString::fromUtf8(
        " Profile          Model                        Gateway      Alias        Distribution\n"
        "  default         local-model                  running      —            —\n"
        " ◆项目助手 (dev)   model pro                    stopped      dev          base@1\n"
        "  research        research-large               running      analyst      —\n"
        "  architect       reasoning-01                 stopped      architect    —\n"
        "  retired         —                            delete incomplete\n"
        "⚠ shared credential warning for default\n"
        "No profiles found.\n");
    const auto profiles = HermesAgentWidget::parseProfileList(rows);
    CHECK(profiles.size() == 4);
    CHECK(profiles[1].value("name") == "dev" && profiles[1].value("active").toBool());
    CHECK(profiles[1].value("model") == "model pro" && profiles[1].value("distribution") == "base@1");
    CHECK(HermesAgentWidget::parseProfileList("◆default a running — —").first().value("active").toBool());
    CHECK(HermesBackend::profileDirectory("/root", "default") == "/root");
    CHECK(HermesBackend::profileDirectory("/root", "dev") == "/root/profiles/dev");
    CHECK(!HermesTaskModel::validateCronExpression("*/0 * * * *"));
    CHECK(HermesTaskModel::validateCronExpression("0 9 * * 1-5"));
    CHECK(HermesTaskModel::validateCronExpression("every 2h"));
    CHECK(HermesTaskModel::validateCronExpression("30m"));
    CHECK(!HermesTaskModel::validateCronExpression("every 0m"));
    CHECK(HermesTaskModel::normalizedSchedule("@hourly") == "0 * * * *");
    CHECK(HermesCronJob::fromJson({{"profile_source", "default"}}, "dev").profileSource == "dev");
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const auto root = tmp.path();
    const auto dev = root + "/profiles/dev";
    qputenv("HERMES_HOME", root.toUtf8());
    CHECK(writeFile(root + "/config.yaml", "model:\n  default: base\n"));
    CHECK(writeFile(dev + "/config.yaml", "model:\n  default: model pro\n  provider: local\nagent:\n  max_turns: 40\n"));
    CHECK(writeFile(dev + "/.env", "EXAMPLE_KEY=example-only\nEXAMPLE_URL=localhost\n"));
    CHECK(writeFile(dev + "/memories/USER.md", "dev user"));
    CHECK(writeFile(dev + "/skills/tools/one/SKILL.md", "---\nname: Build\ndescription: Compile the project\n---\nFirst"));
    CHECK(writeFile(dev + "/skills/tools/two/SKILL.md", "---\nname: Review\ntags: [quality]\n---\nSecond"));
    CHECK(writeFile(dev + "/cron/jobs.json", R"({"jobs":[{"id":"a","name":"Daily summary","schedule":{"expr":"0 9 * * *"},"state":"active","prompt":"summarize"},{"id":"b","name":"Weekly review","schedule":"0 9 * * 1","enabled":false,"prompt":"review"}]})"));
    CHECK(writeFile(dev + "/cron/output/b/run.md", "week 5"));
    CHECK(writeFile(root + "/cron/jobs.json", R"([{"id":"a","name":"Inventory","state":"active","schedule":"0 18 * * *"}])"));
    CHECK(writeFile(root + "/cron/output/a/run.md", "default output only"));
    CHECK(writeFile(root + "/profiles/default/cron/output/a/run.md", "wrong nested default"));
    HermesPanel panel;
    panel.resize(930, 610);
    panel.show();
    auto *tabs = panel.findChild<QTabWidget *>("hermesTabs");
    auto *compact = panel.findChild<QComboBox *>("hermesNavigation");
    CHECK(tabs && tabs->count() == 7 && compact && compact->count() == 7);
    auto *scope = panel.findChild<QComboBox *>("hermesProfileScope");
    auto *log = panel.findChild<QToolButton *>("hermesLogToggle");
    CHECK(log && !log->isChecked());
    CHECK(scope && !scope->isVisible());
#ifdef Q_OS_UNIX
    const auto cli = root + "/hermes";
    CHECK(writeFile(root + "/profiles.txt", rows.toUtf8()));
    CHECK(writeFile(cli, R"SH(#!/bin/sh
printf '%s\n' "$*" >> "$HERMES_HOME/commands"
case "$*" in
  'profile list') cat "$HERMES_HOME/profiles.txt" ;;
  '--version') printf 'Hermes Agent v1.1.1\nInstall directory: /example\nPython: 3.11\n' ;;
  '-p dev status') printf 'Gateway Service\n  Status: stopped\nAPI Server: running\n' ;;
  '-p dev config set platforms.slack.enabled true')
    printf '\nplatforms:\n  slack:\n    enabled: true\n' >> "$HERMES_HOME/profiles/dev/config.yaml" ;;
  '-p dev config set platforms.slack.enabled false') echo "config write failed" >&2; exit 1 ;;
  '-p dev send --to slack Test from CubeShell') echo "missing target" >&2; exit 1 ;;
  *'cron create'*'fail-me'*) echo 'invalid schedule' >&2; exit 1 ;;
  *'skills uninstall'*) read -r answer; test "$answer" = y || exit 1 ;;
  *) echo ok ;;
esac
)SH"));
    CHECK(QFile::setPermissions(cli, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    qputenv("PATH", root.toUtf8() + ":/usr/bin:/bin");
    CHECK(panel.backend()->cliPath() == cli);
    if (!QStandardPaths::findExecutable("sqlite3").isEmpty()) {
        const auto db = dev + "/state.db";
        const auto messages = panel.backend()->readSqlite(db,
            "CREATE TABLE sessions(id TEXT, title TEXT, started_at INTEGER, source TEXT, model TEXT, input_tokens INTEGER, output_tokens INTEGER);"
            "CREATE TABLE messages(id INTEGER, session_id TEXT, timestamp INTEGER, role TEXT, content TEXT);"
            "INSERT INTO sessions VALUES ('s1','notes',1,'cli','base',3,4);"
            "INSERT INTO messages VALUES (1,'s1',1,'user','first | line' || char(10) || 'second line');"
            "SELECT content FROM messages;");
        CHECK(messages.size() == 1 && messages.first().columns.value("content") == "first | line\nsecond line");
    }
    {
        HermesPanel fast;
        fast.refresh();
        fast.findChild<QTabWidget *>("hermesTabs")->setCurrentIndex(2);
        CHECK(idle(fast) && fast.backend()->profile() == "dev");
        CHECK(fast.findChild<QPlainTextEdit *>("hermesYaml")->toPlainText().contains("model pro"));
    }
    panel.refresh();
    CHECK(idle(panel));
    auto *agent = panel.findChild<HermesAgentWidget *>();
    auto *list = panel.findChild<QListWidget *>("hermesProfiles");
    auto *search = panel.findChild<QLineEdit *>("hermesProfileSearch");
    auto *open = panel.findChild<QPushButton *>("hermesOpenTerminal");
    auto *more = panel.findChild<QToolButton *>("hermesProfileMore");
    CHECK(agent && list && list->count() == 4 && search && more && open);
    CHECK(agent->currentProfileName() == "dev");
#ifdef CUBESHELL_WITH_LOCALPTY
    CHECK(open->isEnabled());
#endif
    CHECK(more->menu()->actions().first()->isEnabled());
    CHECK(!more->menu()->actions().last()->isEnabled());
    auto *detail = agent->findChild<QWidget *>("hermesProfileDetail");
    auto *scroll = agent->findChild<QScrollArea *>();
    auto *start = agent->findChild<QPushButton *>("hermesStartGateway");
    auto *stop = agent->findChild<QPushButton *>("hermesStopGateway");
    auto *setDefault = agent->findChild<QPushButton *>("hermesSetDefault");
    auto *hint = agent->findChild<QLabel *>("hermesAgentStateHint");
    CHECK(detail && scroll && start && stop && setDefault && hint);
    const auto bottom = [agent](QWidget *widget) {
        return widget->mapTo(agent, widget->rect().bottomLeft()).y();
    };
    // 详情与列表底边对齐，属性行保持自然高度，剩余空间集中在卡片底部。
    const auto compactDetail = [&](QPushButton *gateway) {
        if (!gateway->isVisible() || qAbs(bottom(detail) - bottom(list)) > 1)
            return false;
        for (auto *label : detail->findChildren<QLabel *>()) {
            if (label->height() > 48)
                return false;
        }
        return true;
    };
    CHECK(idle(panel) && compactDetail(start) && !stop->isVisible() && !setDefault->isVisible());
    preview(panel, "agents");
    panel.resize(1280, 840);
    CHECK(idle(panel) && compactDetail(start));
    preview(panel, "agents-large");
    panel.resize(930, 610);
    QString launched;
    QObject::connect(&panel, &HermesPanel::openTerminalRequested, [&](const QString &id){ launched = id; });
    search->setText("analyst");
    CHECK(list->count() == 1 && agent->currentProfileName() == "research");
    CHECK(idle(panel) && compactDetail(stop) && !start->isVisible() && setDefault->isVisible());
    preview(panel, "agents-running");
    search->setText("missing");
    CHECK(list->count() == 0 && !open->isEnabled());
    CHECK(!detail->isVisible() && hint->isVisible());
    search->setText("MODEL PRO");
    CHECK(list->count() == 1);
    emit search->returnPressed();
#ifdef CUBESHELL_WITH_LOCALPTY
    CHECK(launched == "dev");
#else
    CHECK(launched.isEmpty());
#endif
    search->clear();
    panel.resize(480, 590);
    CHECK(idle(panel));
    CHECK(compact->isVisible() && !tabs->tabBar()->isVisible());
    CHECK(panel.width() == 480);
    CHECK(scroll->horizontalScrollBar()->maximum() == 0);
    CHECK(detail->mapTo(agent, QPoint()).y() > bottom(list));
    CHECK(!start->visibleRegion().isEmpty());
    preview(panel, "narrow");
    auto *editConfig = panel.findChild<QPushButton *>("hermesEditConfig");
    CHECK(editConfig && editConfig->isEnabled());
    editConfig->click();
    CHECK(idle(panel) && tabs->currentIndex() == 2 && scope->currentText() == "dev");
    panel.resize(930, 610);
    tabs->setCurrentIndex(1);
    CHECK(idle(panel));
    CHECK(scope->isVisible() && scope->currentText() == "dev");
    CHECK(!log->isChecked());
    preview(panel, "status");
    tabs->setCurrentIndex(2);
    CHECK(idle(panel));
    auto *config = panel.findChild<HermesConfigWidget *>();
    auto *filter = config->findChild<QLineEdit *>("hermesEnvFilter");
    auto *env = config->findChild<QTableWidget *>();
    CHECK(filter && env && env->rowCount() == 2);
    filter->setText("url");
    CHECK(env->rowCount() == 1 && env->item(0, 0)->text() == "EXAMPLE_URL");
    filter->clear();
    preview(panel, "config");
    auto *raw = config->findChild<QPlainTextEdit *>("hermesYaml");
    auto *rawEnv = config->findChild<QPlainTextEdit *>("hermesEnv");
    CHECK(raw && rawEnv && !config->hasDraft());
    raw->insertPlainText("# draft\n");
    CHECK(config->hasDraft());
    rawEnv->appendPlainText("OTHER=one");
    CHECK(QMetaObject::invokeMethod(config, "onSaveRawEnv"));
    CHECK(idle(panel) && raw->document()->isModified() && !rawEnv->document()->isModified());
    CHECK(panel.backend()->readFile(dev + "/.env").contains("OTHER=one"));
    CHECK(!panel.backend()->readFile(dev + "/config.yaml").contains("# draft"));
    answerNextDialog(QMessageBox::No);
    scope->setCurrentText("default");
    CHECK(scope->currentText() == "dev" && raw->document()->isModified());
    answerNextDialog(QMessageBox::No);
    CHECK(!panel.confirmClose());
    tabs->setCurrentIndex(3);
    CHECK(idle(panel));
    auto *memory = panel.findChild<HermesMemoryWidget *>();
    auto *files = memory->findChild<QTabWidget *>();
    CHECK(files && files->count() == 4);
    if (QFile::exists(dev + "/state.db")) {
        auto *sessions = memory->findChild<QTableWidget *>();
        CHECK(sessions && sessions->rowCount() == 1);
        sessions->selectRow(0);
        CHECK(idle(panel));
        auto *browser = memory->findChild<QTextBrowser *>();
        CHECK(browser && browser->toPlainText().contains("first | line"));
        CHECK(browser->toPlainText().contains("second line"));
    }
    auto *user = files->widget(2)->findChild<QPlainTextEdit *>();
    CHECK(user && user->toPlainText() == "dev user");
    user->appendPlainText("draft");
    tabs->setCurrentIndex(2);
    CHECK(idle(panel) && raw->toPlainText().contains("# draft"));
    tabs->setCurrentIndex(3);
    CHECK(idle(panel) && user->toPlainText().contains("draft"));
    files->setCurrentIndex(2);
    preview(panel, "memory");
    tabs->setCurrentIndex(4);
    CHECK(idle(panel));
    auto *jobs = panel.findChild<QTableWidget *>("hermesJobs");
    auto *jobSearch = panel.findChild<QLineEdit *>("hermesJobSearch");
    auto *pause = panel.findChild<QPushButton *>("hermesPauseJob");
    auto *toggle = panel.findChild<QPushButton *>("hermesJobToggle");
    auto *form = panel.findChild<QWidget *>("hermesJobForm");
    auto *details = panel.findChild<QTextEdit *>("hermesJobDetail");
    CHECK(jobs && jobs->rowCount() == 3 && pause && !pause->isEnabled());
    CHECK(jobSearch && form && !form->isVisible() && toggle && details);
    auto *all = panel.findChild<QCheckBox *>("hermesAllProfiles");
    auto *json = panel.findChild<QToolButton *>("hermesJobJson");
    CHECK(all && !all->isChecked() && jobs->isRowHidden(2) && json);
    CHECK(jobs->item(0, 1)->text() == "每天 09:00" && jobs->item(0, 1)->toolTip() == "0 9 * * *");
    jobs->selectRow(0);
    CHECK(idle(panel) && details->toPlainText().contains("暂无执行日志"));
    CHECK(!details->toPlainText().contains("default output only"));
    all->click();
    CHECK(!jobs->isRowHidden(2));
    jobs->selectRow(2);
    CHECK(idle(panel) && details->toPlainText().contains("default output only"));
    CHECK(!details->toPlainText().contains("wrong nested default"));
    all->click();
    CHECK(!pause->isEnabled() && details->toPlainText().isEmpty());
    jobs->selectRow(0);
    jobs->selectRow(1);
    CHECK(idle(panel) && pause->isEnabled() && pause->text() == "恢复任务");
    CHECK(details->toPlainText().contains("week 5") && !details->toPlainText().contains("Daily summary"));
    json->click();
    CHECK(details->toPlainText().contains("\"enabled\": false"));
    json->click();
    CHECK(details->toPlainText().contains("week 5"));
    pause->click();
    CHECK(!pause->isEnabled() && idle(panel) && pause->isEnabled());
    preview(panel, "jobs");
    jobSearch->setText("inventory");
    CHECK(!pause->isEnabled() && details->toPlainText().isEmpty());
    jobSearch->clear();
    toggle->click();
    CHECK(form->isVisible());
    auto *schedule = form->findChild<QComboBox *>("hermesSchedule");
    CHECK(schedule && schedule->isEditable() && schedule->count() >= 4);
    auto *prompt = form->findChild<QPlainTextEdit *>();
    auto *submit = form->findChild<QPushButton *>("hermesSubmitJob");
    auto *time = form->findChild<QTimeEdit *>("hermesJobTime");
    CHECK(prompt && submit && time && !submit->isEnabled());
    CHECK(schedule->currentText() == "每天" && time->time() == QTime(9, 0));
    prompt->setPlainText("fail-me");
    schedule->setEditText("*/0 * * * *");
    CHECK(!submit->isEnabled() && !time->isVisible());
    schedule->setCurrentIndex(1);
    time->setTime(QTime(8, 15));
    CHECK(submit->isEnabled() && time->isVisible());
    submit->click();
    CHECK(!submit->isEnabled() && !toggle->isEnabled());
    CHECK(idle(panel) && form->isEnabled() && form->isVisible() && log->isChecked());
    CHECK(prompt->toPlainText() == "fail-me");
    log->click();
    prompt->setPlainText("summarize");
    preview(panel, "job-form");
    panel.resize(480, 590);
    CHECK(idle(panel) && panel.width() == 480 && time->isVisible());
    CHECK(jobs->horizontalScrollBar()->maximum() == 0);
    CHECK(!submit->visibleRegion().isEmpty() && !prompt->visibleRegion().isEmpty());
    preview(panel, "job-form-narrow");
    QTranslator english;
    CHECK(english.load(":/i18n/app/app_en_US.qm") && app.installTranslator(&english));
    CHECK(idle(panel));
    CHECK(schedule->currentText() == "Mon–Fri" && time->time() == QTime(8, 15));
    CHECK(prompt->toPlainText() == "summarize" && toggle->text() == HermesStatusWidget::tr("取消"));
    CHECK(compact->currentText() == tabs->tabText(4) && tabs->tabText(4) != "定时任务");
    preview(panel, "job-form-en");
    app.removeTranslator(&english);
    CHECK(idle(panel) && schedule->currentText() == "周一至周五");
    panel.resize(930, 610);
    submit->click();
    CHECK(idle(panel) && !form->isVisible());
    toggle->click();
    schedule->setEditText("every 2h");
    prompt->setPlainText("interval");
    CHECK(app.installTranslator(&english) && idle(panel) && schedule->currentText() == "every 2h");
    app.removeTranslator(&english);
    CHECK(idle(panel) && schedule->currentText() == "every 2h");
    CHECK(!time->isVisible() && submit->isEnabled());
    submit->click();
    CHECK(idle(panel) && !form->isVisible());
    panel.taskModel()->createJob("0 9 * * *", "go", "daily", "one, two", "slack");
    CHECK(idle(panel));
    tabs->setCurrentIndex(5);
    CHECK(idle(panel));
    auto *skillSearch = panel.findChild<QLineEdit *>("hermesSkillSearch");
    auto *skills = panel.findChild<QListWidget *>("hermesSkillList");
    auto *remove = panel.findChild<QPushButton *>("hermesRemoveSkill");
    auto *content = panel.findChild<QTextEdit *>("hermesSkillContent");
    CHECK(skillSearch && skills && skills->count() == 2 && content && remove);
    skillSearch->setText("quality");
    CHECK(skills->currentItem()->text() == "Review" && content->toPlainText().contains("Second"));
    skillSearch->setText("missing");
    CHECK(!remove->isEnabled() && content->toPlainText().isEmpty());
    skillSearch->clear();
    preview(panel, "skills");
    CHECK(panel.backend()->execSkillUninstall("one").ok);
    tabs->setCurrentIndex(6);
    CHECK(idle(panel) && !log->isChecked());
    auto *platform = panel.findChild<QLineEdit *>("hermesPlatformSearch");
    const auto cards = panel.findChildren<QFrame *>("hermesGatewayCard");
    CHECK(platform && cards.size() == 8);
    preview(panel, "gateway");
    platform->setText("slack");
    for (auto *card : cards)
        CHECK(card->isVisible() == (card->accessibleName() == "Slack"));
    platform->clear();
    auto *enabled = panel.findChild<QCheckBox *>("hermesEnable_slack");
    auto *configure = panel.findChild<QPushButton *>("hermesConfigure_slack");
    auto *token = panel.findChild<QLineEdit *>("slack_bot_token");
    auto *save = panel.findChild<QPushButton *>("hermesSave_slack");
    auto *test = panel.findChild<QPushButton *>("hermesTest_slack");
    CHECK(enabled && configure && token && save && test && !enabled->isChecked());
    enabled->click();
    CHECK(!enabled->isEnabled() && idle(panel) && enabled->isChecked());
    panel.refresh();
    CHECK(idle(panel) && enabled->isChecked() && !log->isChecked());
    enabled->click();
    CHECK(idle(panel) && enabled->isChecked() && log->isChecked());
    log->click();
    configure->click();
    CHECK(token->isVisible() && token->echoMode() == QLineEdit::Password);
    token->insert("example-only");
    panel.refresh();
    CHECK(idle(panel) && token->text() == "example-only" && token->isModified());
    save->click();
    CHECK(idle(panel) && !token->isModified() && token->text() == "example-only");
    CHECK(panel.backend()->readFile(dev + "/.env").contains("SLACK_BOT_TOKEN=example-only"));
    CHECK(!QFile::exists(root + "/.env"));
    test->click();
    CHECK(idle(panel) && log->isChecked());
    auto *logTextView = panel.findChild<QWidget *>("hermesLogDrawer")->findChild<QTextEdit *>();
    CHECK(logTextView->toPlainText().contains("missing target"));
    CHECK(!logTextView->toPlainText().contains("example-only"));
    log->click();
    configure->click();
    QFile commands(root + "/commands");
    CHECK(commands.open(QIODevice::ReadOnly));
    const auto logText = commands.readAll();
    CHECK(logText.contains("-p dev cron resume b"));
    CHECK(logText.contains("-p dev cron create 15 8 * * 1-5 summarize"));
    CHECK(logText.contains("-p dev cron create every 2h interval"));
    CHECK(logText.contains("-p dev config set platforms.slack.enabled true"));
    CHECK(logText.contains("-p dev cron create 0 9 * * * go --name daily --skill one --skill two --deliver slack"));
    CHECK(logText.contains("-p dev skills uninstall one"));
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    panel.resize(480, 590);
    for (int i = 0; i < tabs->count(); ++i) {
        tabs->setCurrentIndex(i);
        CHECK(idle(panel));
        CHECK(panel.width() == 480);
        preview(panel, QString("compact-%1").arg(i));
    }
    panel.resize(930, 610);
    tabs->setCurrentIndex(0);
    CHECK(idle(panel));
    CHECK(compactDetail(start));
    preview(panel, "agents-dark");
    CHECK(!compact->isVisible() && tabs->tabBar()->isVisible());
    tabs->setCurrentIndex(2);
    CHECK(idle(panel));
    answerNextDialog(QMessageBox::Yes);
    scope->setCurrentText("default");
    CHECK(idle(panel) && panel.backend()->profile() == "default" && !config->hasDraft());
    CHECK(raw->toPlainText().contains("base") && !raw->toPlainText().contains("model pro"));
    CHECK(rawEnv->toPlainText().isEmpty() && !memory->hasDraft() && token->text().isEmpty());
    CHECK(panel.confirmClose());
    auto *mode = panel.findChild<QComboBox *>("hermesConnection");
    CHECK(mode && !panel.backend()->isRemote());
    tabs->setCurrentIndex(0);
    CHECK(idle(panel));
    auto *one = new CommandExecutor(static_cast<SshClient *>(nullptr), &panel);
    auto *two = new CommandExecutor(static_cast<SshClient *>(nullptr), &panel);
    panel.setAvailableConnections({"one", "two"}, {one, two});
    mode->setCurrentIndex(1);
    CHECK(idle(panel) && panel.backend()->isRemote() && list->count() == 0);
    panel.setAvailableConnections({"two", "one"}, {two, one});
    CHECK(mode->currentIndex() == 2 && mode->currentData().value<CommandExecutor *>() == one);
    panel.setAvailableConnections({}, {});
    CHECK(panel.backend()->isRemote() && mode->currentData().value<CommandExecutor *>() == one);
    mode->setCurrentIndex(0);
    CHECK(idle(panel) && !panel.backend()->isRemote() && list->count() == 4);
#endif
    qInfo("hermes_management_test: all checks passed");
    return 0;
}
