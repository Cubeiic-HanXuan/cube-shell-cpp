#include "codex/CodexClient.h"
#include "codex/CodexPanel.h"
#include "codex/CodexSessionHistory.h"
#include "claude_code/SessionDetailPanel.h"
#include "claude_code/SessionTimelineView.h"
#include "util/ThemeManager.h"
#include "main_window.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QThread>
#include <QThreadPool>
#include <QToolButton>
#include <QTranslator>
#include <cstdio>

using namespace cubeshell;

static int failures = 0;
#define CHECK(x) do { if (!(x)) { qWarning() << __LINE__ << #x; ++failures; } } while (0)

template<class Predicate>
static bool waitFor(Predicate ready)
{
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 5000) {
        QApplication::processEvents();
        QThread::msleep(5);
    }
    return ready();
}

// 客户端在探测时按值保存环境变量，测试中通过隔离目录切换服务端场景。
static QString historyModePath()
{
    return QDir(qEnvironmentVariable("CODEX_HOME")).filePath("history-mode");
}

static void setHistoryMode(const QByteArray &mode)
{
    QFile file(historyModePath());
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(file.write(mode) == mode.size());
}

static QJsonObject historyPage(bool second, bool next)
{
    const auto question = next ? "继续检查" : second ? "第二个会话" : "检查构建错误";
    QJsonArray items{QJsonObject{{"type", "userMessage"}, {"content", QJsonArray{
        QJsonObject{{"type", "text"}, {"text", question}},
        QJsonObject{{"type", "image"}, {"url", "PRIVATE"}}}}}};
    if (!next && !second) {
        items.append(QJsonObject{{"type", "reasoning"}, {"summary", QJsonArray{"检查构建日志", "定位报错"}},
                                 {"content", QJsonArray{"PRIVATE"}}, {"encrypted_content", "PRIVATE"}});
        items.append(QJsonObject{{"type", "agentMessage"}, {"text", "开始复现。"}, {"phase", "commentary"}});
        items.append(QJsonObject{{"type", "commandExecution"}, {"id", "cmd"}, {"command", "cmake --build build"},
                                 {"cwd", "/work"}, {"exitCode", 1}, {"durationMs", 280},
                                 {"aggregatedOutput", "missing header"}, {"status", "failed"}});
        items.append(QJsonObject{{"type", "fileChange"}, {"id", "patch"}, {"status", "completed"},
            {"changes", QJsonArray{
                QJsonObject{{"path", "a.cpp"}, {"kind", QJsonObject{{"type", "update"}}}, {"diff", "-old\n+new"}},
                QJsonObject{{"path", "b.h"}, {"kind", QJsonObject{{"type", "add"}}}, {"diff", "+header"}}}}});
        items.append(QJsonObject{{"type", "mcpToolCall"}, {"id", "lookup"}, {"server", "docs"}, {"tool", "search"},
            {"status", "completed"}, {"arguments", QJsonObject{{"query", "CMake"}}},
            {"result", QJsonObject{{"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", "found"}}}},
                                   {"_meta", "PRIVATE"}}}});
    }
    if (next) {
        items.append(QJsonObject{{"type", "reasoning"}, {"summary", QJsonArray{}}, {"content", QJsonArray{"PRIVATE"}}});
        items.append(QJsonObject{{"type", "dynamicToolCall"}, {"id", "validate"}, {"tool", "validate"},
            {"status", "completed"}, {"success", true}, {"contentItems", QJsonArray{
                QJsonObject{{"type", "inputText"}, {"text", QString("OK\n").repeated(30) + "LAST-OUTPUT"}},
                QJsonObject{{"type", "inputImage"}, {"imageUrl", "PRIVATE"}}}}});
        items.append(QJsonObject{{"type", "commandExecution"}, {"id", "pending"}, {"status", "inProgress"},
                                 {"command", "ctest"}, {"aggregatedOutput", "running"}});
        items.append(QJsonObject{{"type", "agentMessage"}, {"phase", "commentary"}, {"text", "正在验证…"}});
    } else {
        items.append(QJsonObject{{"type", "agentMessage"}, {"text", "已补充头文件。"}, {"phase", "final_answer"}});
    }
    const QJsonObject turn{{"id", next ? "turn2" : "turn1"}, {"items", items}, {"itemsView", "full"},
                           {"startedAt", 1780000000}, {"status", next ? "inProgress" : "completed"}};
    return {{"data", QJsonArray{turn}}, {"nextCursor", next || second ? QJsonValue::Null : QJsonValue("opaque/+1")}};
}

// 同一可执行文件兼作模拟 CLI。校验握手顺序，故意分段写入并插入无关通知。
static int fakeServer()
{
    QFile input;
    input.open(stdin, QIODevice::ReadOnly);
    auto read = [&] { return QJsonDocument::fromJson(input.readLine()).object(); };
    auto reply = [](const QJsonObject &obj) {
        const QByteArray json = QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
        std::fwrite(json.constData(), 1, 3, stdout);
        std::fflush(stdout);
        QThread::msleep(5);
        std::fwrite(json.constData() + 3, 1, json.size() - 3, stdout);
        std::fflush(stdout);
    };
    const auto init = read();
    if (init["method"] != "initialize") return 1;
    reply({{"id", init["id"]}, {"result", QJsonObject{{"codexHome", QDir::homePath()}}}});
    if (read()["method"] != "initialized") return 2;
    const auto request = read();
    const auto method = request["method"].toString();
    const auto params = request["params"].toObject();
    const auto id = request["id"];
    reply({{"method", "configWarning"}});
    QJsonObject result;
    if (method == "timeout") QThread::sleep(5);
    if (method == "broken") return 3;
    if (method == "config/batchWrite") {
        reply({{"id", id}, {"error", QJsonObject{{"message", "PRIVATE"},
            {"data", QJsonObject{{"config_write_error_code", "configVersionConflict"}}}}}});
        return 0;
    }
    if (method == "model/list") {
        const QJsonArray efforts{QJsonObject{{"reasoningEffort", "sample-effort"}}};
        result = {{"data", QJsonArray{QJsonObject{{"model", "local"}, {"supportedReasoningEfforts", efforts}}}}};
    }
    if (method == "account/read") {
        const auto mode = qEnvironmentVariable("CUBE_TEST_ACCOUNT");
        if (mode == "error") {
            reply({{"id", id}, {"error", QJsonObject{{"code", -1}, {"message", "PRIVATE"}}}});
            return 0;
        }
        result = {{"account", QJsonValue::Null}, {"requiresOpenaiAuth", mode != "optional"}};
        if (mode.isEmpty())
            result["account"] = QJsonObject{{"type", "chatgpt"}, {"planType", "plus"}, {"email", "PRIVATE"}};
        if (mode == "key") result["account"] = QJsonObject{{"type", "apiKey"}};
        if (mode == "malformed") result = {};
    }
    if (method == "thread/list") {
        if (!params["currentAccountOnly"].toBool() || !params["archived"].isBool()) return 4;
        const bool next = params.contains("cursor");
        const QJsonObject row{{"id", next ? "019bff00-6772-713a-a367-347c842634f2"
                                         : "019bff00-6772-713a-a367-347c842634f1"},
                              {"name", next ? "Second" : "First"}, {"cwd", QDir::homePath()},
                              {"model", "local"}, {"preview", next ? "第二个会话" : "**检查构建错误**"},
                              {"updatedAt", 1780000000}};
        result = {{"data", QJsonArray{row}}, {"nextCursor", next ? "" : "more"}};
    }
    if (method == "thread/turns/list") {
        const auto thread = params["threadId"].toString();
        const bool next = params.contains("cursor");
        if (!CodexClient::validThreadId(thread) || params["sortDirection"] != "asc" ||
            params["itemsView"] != "full" || params["limit"].toInt() < 1 ||
            (next && params["cursor"] != "opaque/+1")) return 7;
        QFile marker(historyModePath());
        const auto mode = marker.open(QIODevice::ReadOnly) ? marker.readAll() : QByteArray{};
        if (mode == "legacy" || mode == "denied") {
            reply({{"id", id}, {"error", QJsonObject{{"code", mode == "legacy" ? -32601 : -32600},
                                                      {"message", "PRIVATE"}}}});
            return 0;
        }
        if (mode == "slow" && thread.endsWith('1')) QThread::msleep(350);
        result = historyPage(thread.endsWith('2'), next);
        if (mode == "invalid") result["data"] = QJsonArray{QJsonObject{{"items", "PRIVATE"}}};
        if (mode == "empty") result = {{"data", QJsonArray{}}};
        if (mode == "cycle") result["nextCursor"] = "opaque/+1";
    }
    if (method == "thread/read") {
        if (params["includeTurns"] != true) return 8;
        result = {{"thread", QJsonObject{{"id", params["threadId"]}, {"turns", historyPage(true, false)["data"]}}}};
    }
    if (method == "config/read") {
        const QJsonObject server{{"command", "demo"}, {"env", QJsonObject{{"KEY", "PRIVATE"}}}};
        const QJsonObject config{{"model", "local"}, {"mcp_servers", QJsonObject{{"demo", server}}}};
        const QJsonObject user{{"name", QJsonObject{{"type", "user"}}}, {"version", "rev"}, {"config", config}};
        result = {{"layers", QJsonArray{user}}};
    }
    const QDir home(qEnvironmentVariable("CODEX_HOME"));
    const auto state = home.filePath("skill-disabled");
    if (method == "skills/config/write") {
        if (params["path"] != home.filePath("skills/demo/SKILL.md") || params["enabled"] != false)
            return 5;
        QFile marker(state);
        if (!marker.open(QIODevice::WriteOnly)) return 6;
        result = {{"effectiveEnabled", false}};
    }
    if (method == "skills/list") {
        const auto cwd = params["cwds"].toArray().at(0).toString();
        const QJsonArray skills{
            QJsonObject{{"name", "demo"}, {"enabled", !QFileInfo::exists(state)}, {"scope", "user"},
                        {"path", home.filePath("skills/demo/SKILL.md")}},
            QJsonObject{{"name", "bundled"}, {"scope", "system"}, {"path", home.filePath("system/SKILL.md")}},
            QJsonObject{{"name", "plugin"}, {"scope", "user"}, {"path", home.filePath("plugins/cache/demo/SKILL.md")}},
            QJsonObject{{"name", "shared"}, {"scope", "user"}, {"path", home.filePath(".agents/skills/shared/SKILL.md")}},
            QJsonObject{{"name", "other"}, {"scope", "user"}, {"path", home.filePath("skills-old/other/SKILL.md")}},
            QJsonObject{{"name", "repo"}, {"scope", "repo"}, {"path", QDir(cwd).filePath(".agents/skills/repo/SKILL.md")}}
        };
        QJsonArray errors{QJsonObject{{"path", home.filePath(".agents/skills/broken/SKILL.md")},
                                      {"message", "invalid YAML frontmatter"}}};
        if (QFileInfo::exists(state))
            errors.append(QJsonObject{{"path", home.filePath("skills/invalid/SKILL.md")}, {"message", "bad header"}});
        result = {{"data", QJsonArray{QJsonObject{{"cwd", cwd}, {"skills", skills}, {"errors", errors}}}}};
    }
    reply({{"id", id}, {"result", result}});
    return 0;
}

static void testProtocol()
{
    CodexClient client;
    client.program = QCoreApplication::applicationFilePath();
    client.environment = QProcessEnvironment::systemEnvironment();
    const auto status = client.call("account/read", {});
    CHECK(status.error.isEmpty());
    CHECK(!QJsonDocument(status.result).toJson().contains("PRIVATE"));
    const auto config = client.call("config/read", {{"includeLayers", true}});
    CHECK(config.ok() && !QJsonDocument(config.result).toJson().contains("PRIVATE"));
    CHECK(status.result["account"].toObject()["type"] == "chatgpt");
    CHECK(!client.call("timeout", {}, 250).error.isEmpty());
    CHECK(!client.call("broken", {}).error.isEmpty());
    const auto conflict = client.call("config/batchWrite", {});
    CHECK(!conflict.error.isEmpty() && !conflict.error.contains("PRIVATE"));
    CHECK(CodexClient::validThreadId("019bff00-6772-713a-a367-347c842634f1"));
    CHECK(!CodexClient::validThreadId("--last"));
    CHECK(!CodexClient::validThreadId("019bff00-6772-713a-a367-347c842634f1\n"));
    CHECK(!CodexClient::validServerName("test.enabled"));
    CHECK(CodexClient::validServerName("my-server_1"));
    ClaudeSessionInfo session;
    session.sessionId = "019bff00-6772-713a-a367-347c842634f1";
    setHistoryMode("legacy");
    const auto legacy = codexhistory::readPage(client, session, "local", {}, {});
    CHECK(legacy.snapshot && legacy.nextCursor.isEmpty() && legacy.snapshot->turns().size() == 1);
    setHistoryMode("denied");
    const auto denied = codexhistory::readPage(client, session, {}, {}, {});
    CHECK(!denied.snapshot && denied.error.contains("-32600") && !denied.error.contains("PRIVATE"));
    setHistoryMode("cycle");
    const auto first = codexhistory::readPage(client, session, {}, {}, {});
    const auto repeat = codexhistory::readPage(client, session, {}, first.nextCursor, first.snapshot);
    CHECK(first.snapshot && !repeat.error.isEmpty() && !repeat.snapshot);
    setHistoryMode({});
}

// 可选的真机集成测试。main 已将 HOME 和 CODEX_HOME 重定向到临时目录。
static void testInstalled(const QTemporaryDir &temp)
{
    const auto client = CodexClient::detect();
    CHECK(!client.version.isEmpty());
    CHECK(client.home == temp.path());
    if (client.home != temp.path() || client.program.isEmpty()) return;
    qInfo() << "Codex CLI" << client.version;
    // 用隔离目录中的旧格式合成日志验证真实 CLI 到界面快照的转换，不启动模型或执行补丁。
    ClaudeSessionInfo session;
    session.sessionId = "019bff00-6772-713a-a367-347c842634f1";
    const auto folder = temp.filePath("sessions/2026/12/21");
    CHECK(QDir().mkpath(folder));
    QFile history(folder + "/rollout-2026-12-21T16-03-01-" + session.sessionId + ".jsonl");
    CHECK(history.open(QIODevice::WriteOnly));
    const QString time = "2026-12-21T16:03:01.000Z";
    auto record = [&](const QString &type, const QJsonObject &payload) {
        history.write(QJsonDocument(QJsonObject{{"timestamp", time}, {"type", type}, {"payload", payload}})
                          .toJson(QJsonDocument::Compact) + '\n');
    };
    record("session_meta", {{"id", session.sessionId}, {"cwd", temp.path()}, {"timestamp", time},
        {"originator", "codex_cli_rs"}, {"source", "cli"}, {"cli_version", client.version}, {"model_provider", "openai"}});
    const QString turnId = "019bff00-6772-713a-a367-347c842634f2";
    record("event_msg", {{"type", "task_started"}, {"turn_id", turnId}, {"started_at", 1797868981}});
    record("event_msg", {{"type", "user_message"}, {"message", "sample question"}, {"images", QJsonArray{}},
                         {"local_images", QJsonArray{}}, {"text_elements", QJsonArray{}}});
    record("event_msg", {{"type", "agent_reasoning"}, {"text", "sample summary"}});
    const QJsonObject change{{"type", "add"}, {"content", "sample patch"}};
    record("event_msg", {{"type", "patch_apply_end"}, {"call_id", "patch"}, {"turn_id", turnId},
                         {"stdout", "ok"}, {"stderr", ""}, {"success", true}, {"status", "completed"},
                         {"changes", QJsonObject{{"sample.txt", change}}}});
    record("event_msg", {{"type", "agent_message"}, {"message", "sample reply"}, {"phase", "final_answer"}});
    record("event_msg", {{"type", "task_complete"}, {"turn_id", turnId}, {"last_agent_message", "sample reply"}});
    history.close();
    const auto page = codexhistory::readPage(client, session, {}, {}, {});
    CHECK(page.error.isEmpty() && page.snapshot && page.snapshot->entries().size() == 4);
    if (page.snapshot && page.snapshot->entries().size() == 4) {
        const auto &entries = page.snapshot->entries();
        CHECK(entries[0].text == "sample question" && entries[1].text == "sample summary");
        CHECK(entries[2].isChange() && entries[2].searchText().contains("sample patch"));
        CHECK(entries[3].text == "sample reply");
    }
    CHECK(!QFileInfo::exists(temp.filePath("sample.txt")));
    QFile config(temp.filePath("config.toml"));
    CHECK(config.open(QIODevice::WriteOnly));
    config.write("# preserve\nmodel = \"example\"\n[mcp_servers.demo]\ncommand = \"dummy\"\nenabled = false\n");
    config.close();
    const auto original = client.call("config/read", {{"includeLayers", true}});
    CHECK(original.ok() && original.result["settings"].toObject()["model"] == "example");
    const auto version = original.result["version"].toString();
    CHECK(!version.isEmpty());
    if (version.isEmpty()) return;
    QObject context;
    bool written = false;
    const QJsonObject server{{"url", "https://example.org/mcp"}, {"enabled", false}};
    client.writeConfig(&context, version, {{"model", "updated"}, {"mcp_servers.remote", server}},
                       [&](const auto &reply) {
        CHECK(reply.ok());
        written = true;
    });
    CHECK(waitFor([&] { return written; }));
    CHECK(config.open(QIODevice::ReadOnly));
    const auto after = config.readAll();
    CHECK(after.contains("# preserve") && after.contains("updated") && after.contains("dummy"));
    config.close();
    bool conflict = false;
    client.writeConfig(&context, version, {{"model", "stale"}}, [&](const auto &reply) {
        CHECK(!reply.ok());
        conflict = true;
    });
    CHECK(waitFor([&] { return conflict; }));
    const auto updated = client.call("config/read", {{"includeLayers", true}});
    const auto servers = updated.result["servers"].toObject();
    CHECK(servers["remote"].toObject()["type"] == "HTTP");
    CHECK(!QJsonDocument(updated.result).toJson().contains("example.org"));
    CHECK(updated.result["settings"].toObject()["model"] == "updated");
    CHECK(client.call("thread/list", {{"limit", 50}, {"currentAccountOnly", true}, {"modelProviders", QJsonArray{}},
                     {"sourceKinds", QJsonArray{"cli", "vscode", "appServer", "exec"}},
                     {"sortKey", "updated_at"}, {"archived", false}}).ok());
    CHECK(client.call("account/read", {{"refreshToken", false}}).ok());
    CHECK(client.call("model/list", {{"limit", 100}}).ok());
    const auto project = temp.filePath("project");
    const auto skillDir = project + "/.agents/skills/demo";
    CHECK(QDir().mkpath(skillDir));
    QFile skill(skillDir + "/SKILL.md");
    CHECK(skill.open(QIODevice::WriteOnly));
    skill.write("---\nname: demo\ndescription: Local test\n---\nDemo\n");
    skill.close();
    const auto skillPath = QFileInfo(skill).canonicalFilePath();
    const auto toggle = client.call("skills/config/write", {{"path", skillPath}, {"enabled", false}});
    CHECK(toggle.ok() && toggle.result["effectiveEnabled"] == false);
    const auto list = client.call("skills/list", {{"cwds", QJsonArray{project}}, {"forceReload", true}});
    CHECK(list.ok() && !list.result["data"].toArray().isEmpty());
}

static void snapshot(QWidget &widget, const QString &name)
{
    const auto path = qEnvironmentVariable("CUBESHELL_UI_SCREENSHOTS");
    if (path.isEmpty()) return;
    QDir().mkpath(path);
    QApplication::processEvents();
    CHECK(widget.grab().save(path + "/" + name + ".png"));
}

static void testSessionHistory(CodexPanel &panel, CodexLaunch &launch)
{
    auto *table = panel.findChild<QTableWidget *>("codexSessions");
    auto *view = panel.findChild<QPushButton *>("codexViewSession");
    auto *filter = panel.findChild<QLineEdit *>("codexSessionSearch");
    CHECK(view);
    if (!view) return;
    panel.resize(1080, 840);
    launch = {};
    filter->setText("First 构建");
    CHECK(!table->isRowHidden(0) && table->isRowHidden(1));
    CHECK(table->item(0, 0)->data(SessionListDelegate::DetailRole) == "检查构建错误");
    table->selectRow(0);
    view->click();
    auto *detail = panel.findChild<SessionDetailPanel *>();
    CHECK(detail && detail->isVisible());
    if (!detail) return;
    auto *timeline = detail->timeline();
    auto *back = detail->findChild<QToolButton *>("sessionBack");
    auto *status = detail->findChild<QLabel *>("sessionStatus");
    auto *resume = detail->findChild<QPushButton *>("sessionResume");
    auto *directory = detail->findChild<QListWidget *>("sessionDirectory");
    CHECK(waitFor([&] { return !detail->data().turns().isEmpty(); }));
    CHECK(launch.program.isEmpty() && resume->isEnabled());
    CHECK(directory->count() > 0 && directory->isVisible());
    CHECK(detail->data().assistantName() == "Codex" && detail->data().models().contains("local"));
    auto clickStep = [&](const QString &name) {
        auto *button = timeline->findChild<QToolButton *>(name);
        CHECK(button && button->isVisible());
        if (button) button->click();
        QApplication::processEvents();
    };
    clickStep("sessionStepToggle_1");
    bool summaryVisible = false;
    for (auto *browser : timeline->findChildren<QTextBrowser *>())
        summaryVisible |= browser->isVisible() && browser->toPlainText().contains("定位报错");
    CHECK(summaryVisible);
    clickStep("sessionStepToggle_3");
    clickStep("sessionParameters_3");
    CHECK(timeline->viewState().parameters.contains(3));
    snapshot(panel, "codex-session-detail");
    QTranslator translator;
    CHECK(translator.load(":/i18n/app/app_en_US.qm"));
    qApp->installTranslator(&translator);
    QApplication::processEvents();
    CHECK(detail->findChild<QToolButton *>("sessionFilter_1")->text() == SessionDetailPanel::tr("对话"));
    CHECK(view->text() == "View details" && timeline->viewState().parameters.contains(3));
    CHECK(!detail->data().turns().isEmpty());
    qApp->removeTranslator(&translator);
    QApplication::processEvents();
    detail->findChild<QToolButton *>("sessionFilter_2")->click();
    CHECK(timeline->filter() == SessionTimelineView::Changes && timeline->logicalRowCount() == 3);
    CHECK(timeline->findChild<QToolButton *>("sessionCodeCopy_4:diff:1"));
    ThemeManager::applyTheme(qApp, ThemeManager::Appearance::Dark);
    snapshot(panel, "codex-session-changes-dark");
    ThemeManager::applyTheme(qApp, ThemeManager::Appearance::Light);
    detail->findChild<QToolButton *>("sessionFailures")->click();
    CHECK(timeline->filter() == SessionTimelineView::Failures && timeline->logicalRowCount() == 3);
    detail->focusSearch();
    auto *search = detail->findChild<QLineEdit *>("sessionDetailSearch");
    search->setText("LAST-OUTPUT");
    emit search->returnPressed();
    CHECK(waitFor([&] { return timeline->viewState().highlightedEntry == 9; }));
    CHECK(timeline->filter() == SessionTimelineView::All && directory->count() == 2);
    CHECK(detail->data().toolCount() == 5 && detail->data().failureCount() == 1);
    for (const auto &entry : detail->data().entries()) CHECK(!entry.searchText().contains("PRIVATE"));
    if (timeline->turns().size() == 2 && detail->data().entries().size() == 12) {
        const auto &entries = detail->data().entries();
        CHECK(entries[0].text.contains("检查构建错误"));
        CHECK(entries[0].timestampMs == 1780000000000LL);
        CHECK(entries[1].kind == ClaudeSessionEntry::Thinking && entries[1].text.contains("定位报错"));
        CHECK(entries[3].failed && entries[3].input["command"] == "cmake --build build");
        CHECK(entries[3].result.contains("missing header"));
        CHECK(entries[4].isChange() && entries[4].searchText().contains("+header"));
        CHECK(entries[5].input["query"] == "CMake" && entries[5].result.contains("found"));
        CHECK(entries[8].kind == ClaudeSessionEntry::Thinking && !entries[8].text.isEmpty());
        CHECK(entries[9].input.isEmpty());
        CHECK(!entries[10].hasResult && !entries[10].failed);
        CHECK(timeline->turns()[0].commands == 1 && timeline->turns()[0].changedFiles == 2);
        CHECK(timeline->turns()[0].firstReply == 6 && timeline->turns()[1].firstReply == -1);
    } else CHECK(false);
    clickStep("sessionCodeCopy_9:output");
    CHECK(QApplication::clipboard()->text().contains("LAST-OUTPUT"));
    panel.resize(620, 570);
    QApplication::processEvents();
    CHECK(!directory->isVisible());
    snapshot(panel, "codex-session-compact");
    resume->click();
    CHECK(launch.arguments == QStringList({"resume", table->item(0, 3)->text()}));
    back->click();
    CHECK(table->isVisible() && filter->text() == "First 构建" && table->currentRow() == 0);
    CHECK(table->isColumnHidden(3) && table->isColumnHidden(1));
    filter->clear();
    launch = {};
    setHistoryMode("slow");
    emit table->cellDoubleClicked(0, 0);
    CHECK(detail->isVisible());
    emit detail->navigateRequested(1);
    CHECK(waitFor([&] { return detail->data().summary().firstMessage.contains("第二个会话"); }));
    QThreadPool::globalInstance()->waitForDone();
    QApplication::processEvents();
    CHECK(detail->data().turns().size() == 1 && table->currentRow() == 1 && launch.program.isEmpty());
    back->click();
    setHistoryMode("invalid");
    table->setFocus();
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(table, &enter);
    CHECK(detail->isVisible());
    CHECK(waitFor([&] { return status->text().contains(CodexClient::tr("加载失败")); }));
    CHECK(detail->data().entries().isEmpty() && !status->text().contains("PRIVATE"));
    setHistoryMode({});
    detail->findChild<QPushButton *>("sessionLoadMore")->click();
    CHECK(waitFor([&] { return detail->data().turns().size() == 1; }));
    back->click();
    panel.resize(740, 460);
}

static void testPanel(QApplication &app, const QTemporaryDir &temp)
{
#ifdef Q_OS_WIN
    const auto tool = temp.filePath("codex.exe");
    CHECK(QFile::copy(QCoreApplication::applicationFilePath(), tool));
#else
    const auto tool = temp.filePath("codex");
    CHECK(QFile::link(QCoreApplication::applicationFilePath(), tool));
#endif
    qputenv("PATH", (temp.path() + QDir::listSeparator() + qEnvironmentVariable("PATH")).toUtf8());
    if (!QFileInfo(tool).isExecutable()) return;
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Light);
    CodexPanel panel;
    panel.resize(740, 460);
    panel.show();
    auto *tabs = panel.findChild<QTabWidget *>("codexTabs");
    auto *account = panel.findChild<QLabel *>("codexAccount");
    CHECK(tabs && tabs->count() == 5);
    auto *refresh = panel.findChild<QPushButton *>("codexRefresh");
    CHECK(waitFor([&] { return refresh->isEnabled(); }));
    CHECK(account->text().contains("ChatGPT") && account->text().contains("plus"));
    CHECK(!account->text().contains("PRIVATE"));
    auto *form = tabs->widget(0)->findChild<QFormLayout *>();
    CHECK(form && form->rowCount() == 3);
    if (!form) return;
    // 仅检查 text() 发现不了 macOS 原生表单把值列压到零宽的问题。
    for (int width : {480, 740}) {
        panel.resize(width, 460);
        QApplication::processEvents();
        for (int row = 0; row < 3; ++row) {
            auto *field = qobject_cast<QLabel *>(form->itemAt(row, QFormLayout::FieldRole)->widget());
            CHECK(field && field->isVisible() && field->visibleRegion().boundingRect().width() > 160);
            CHECK(field && field->height() >= field->fontMetrics().height());
            if (row == 1) CHECK(field && field->text() == QDir::toNativeSeparators(tool));
            if (row == 2) CHECK(field && field->text() == QDir::toNativeSeparators(temp.path()));
        }
    }
    snapshot(panel, "codex-status");
    auto checkAccount = [&](const char *mode, const QString &expected) {
        qputenv("CUBE_TEST_ACCOUNT", mode);
        refresh->click();
        CHECK(waitFor([&] { return refresh->isEnabled(); }));
        CHECK(account->text().contains(expected));
        CHECK(!account->toolTip().contains("PRIVATE"));
    };
    checkAccount("key", "API key");
    checkAccount("signed-out", CodexPanel::tr("未登录"));
    checkAccount("optional", CodexPanel::tr("无需 OpenAI 认证"));
    checkAccount("error", CodexClient::tr("加载失败"));
    CHECK(account->toolTip().contains("codex doctor"));
    checkAccount("malformed", CodexClient::tr("加载失败"));
    checkAccount("", "ChatGPT");
    qunsetenv("CUBE_TEST_ACCOUNT");

    CodexLaunch launch;
    QObject::connect(&panel, &CodexPanel::openTerminalRequested, &panel,
                     [&](const CodexLaunch &value) { launch = value; });
    const auto project = temp.filePath("example & test");
    CHECK(QDir().mkpath(project));
    auto *dir = panel.findChild<QLineEdit *>("codexProject");
    dir->setText(project);
    panel.findChild<QPushButton *>("codexStart")->click();
    CHECK(launch.directory == project && launch.arguments.isEmpty() && launch.displayCommand == "codex");

    tabs->setCurrentIndex(1);
    auto *sessions = panel.findChild<QTableWidget *>("codexSessions");
    auto *resume = panel.findChild<QPushButton *>("codexResume");
    auto *more = panel.findChild<QPushButton *>("codexMore");
    CHECK(waitFor([&] { return sessions->rowCount() == 1 && more->isEnabled(); }));
    CHECK(sessions->rowHeight(0) == SessionListDelegate::rowHeight(sessions->font()));
    CHECK(!resume->isEnabled());
    more->click();
    CHECK(waitFor([&] { return sessions->rowCount() == 2; }));
    CHECK(sessions->rowHeight(0) == SessionListDelegate::rowHeight(sessions->font())
          && sessions->rowHeight(1) == sessions->rowHeight(0));
    const auto originalPanelFont = panel.font();
    auto largerPanelFont = originalPanelFont;
    if (largerPanelFont.pixelSize() > 0)
        largerPanelFont.setPixelSize(qRound(largerPanelFont.pixelSize() * 1.5));
    else
        largerPanelFont.setPointSizeF(largerPanelFont.pointSizeF() * 1.5);
    panel.setFont(largerPanelFont);
    QApplication::processEvents();
    CHECK(sessions->rowHeight(0) == SessionListDelegate::rowHeight(sessions->font())
          && sessions->rowHeight(1) == sessions->rowHeight(0));
    panel.setFont(originalPanelFont);
    QApplication::processEvents();
    CHECK(!more->isEnabled());
    sessions->selectRow(1);
    CHECK(resume->isEnabled());
    resume->click();
    CHECK(launch.arguments == QStringList({"resume", "019bff00-6772-713a-a367-347c842634f2"}));
    CHECK(launch.directory == QDir::homePath());
    auto *search = panel.findChild<QLineEdit *>("codexSessionSearch");
    search->setText("First");
    CHECK(sessions->isRowHidden(1) && !resume->isEnabled());
    search->clear();
    snapshot(panel, "codex-sessions");
    testSessionHistory(panel, launch);
    auto *archived = tabs->widget(1)->findChild<QCheckBox *>();
    archived->click();
    CHECK(waitFor([&] { return archived->isEnabled() && sessions->rowCount() == 1; }));
    sessions->selectRow(0);
    CHECK(!resume->isEnabled());
    if (auto *view = panel.findChild<QPushButton *>("codexViewSession")) {
        setHistoryMode("empty");
        view->click();
        auto *detail = panel.findChild<SessionDetailPanel *>();
        CHECK(waitFor([&] { return detail->isVisible() && !detail->findChild<QPushButton *>("sessionLoadMore")->isVisible(); }));
        CHECK(detail->data().entries().isEmpty() && !detail->findChild<QPushButton *>("sessionResume")->isEnabled());
        detail->findChild<QToolButton *>("sessionBack")->click();
        setHistoryMode({});
    }
    panel.findChild<QPushButton *>("codexArchive")->click();
    CHECK(waitFor([&] { return archived->isEnabled(); }));

    tabs->setCurrentIndex(2);
    auto *model = panel.findChild<QComboBox *>("codex_model");
    auto *save = panel.findChild<QPushButton *>("codexSave");
    CHECK(waitFor([&] { return model->currentText() == "local"; }));
    CHECK(!save->isEnabled());
    auto *effort = panel.findChild<QComboBox *>("codex_model_reasoning_effort");
    CHECK(waitFor([&] { return effort->findData("sample-effort") > 0; }));
    model->setEditText("custom-id");
    CHECK(save->isEnabled());
    save->click();
    CHECK(waitFor([&] { return save->isEnabled(); }));
    const auto status = panel.findChild<QLabel *>("codexSettingsStatus")->text();
    CHECK(!status.contains("PRIVATE") && status.contains(CodexClient::tr("文件已被外部修改，请重新载入。")));
    QTranslator translator;
    CHECK(translator.load(":/i18n/app/app_en_US.qm"));
    app.installTranslator(&translator);
    QApplication::processEvents();
    CHECK(model->currentText() == "custom-id" && save->isEnabled());
    CHECK(tabs->tabText(2) == "Settings");
    snapshot(panel, "codex-settings");
    app.removeTranslator(&translator);

    tabs->setCurrentIndex(3);
    auto *mcp = panel.findChild<QTableWidget *>("codexMcp");
    CHECK(waitFor([&] { return mcp->rowCount() == 1; }));
    if (mcp->rowCount()) {
        CHECK(mcp->item(0, 0)->text() == "demo" && mcp->item(0, 1)->text() == "stdio");
        auto *toggle = panel.findChild<QPushButton *>("codexToggleMcp");
        CHECK(!toggle->isEnabled());
        mcp->selectRow(0);
        CHECK(toggle->isEnabled());
        toggle->click();
        CHECK(waitFor([&] { return toggle->isEnabled(); }));
    }
    snapshot(panel, "codex-mcp");
    tabs->setCurrentIndex(4);
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    auto *skills = panel.findChild<QTableWidget *>("codexSkills");
    auto *skillDetails = panel.findChild<QLabel *>("codexSkillsDetails");
    auto *onlyCodex = panel.findChild<QCheckBox *>("codexOnlySkills");
    CHECK(waitFor([&] { return skills->rowCount() > 0; }));
    CHECK(onlyCodex && onlyCodex->isChecked());
    if (!onlyCodex) return;
    CHECK(skills->rowCount() == 3 && skills->item(1, 0)->text() == "bundled"
          && skills->item(2, 0)->text() == "plugin");
    CHECK(!skillDetails->text().contains(".agents") && skillDetails->toolTip().isEmpty());
    CHECK(!skillDetails->text().contains("部分技能加载失败"));
    auto *toggle = panel.findChild<QPushButton *>("codexToggleSkill");
    auto *skillSearch = tabs->widget(4)->findChild<QLineEdit *>();
    skillSearch->setText("shared");
    CHECK(skills->isRowHidden(0));
    onlyCodex->click();
    CHECK(skills->rowCount() == 6);
    CHECK(skills->isRowHidden(0) && !skills->isRowHidden(3));
    CHECK(skillDetails->text().contains(QDir::toNativeSeparators("broken/SKILL.md")));
    CHECK(skillDetails->toolTip().contains("invalid YAML"));
    skills->selectRow(3);
    CHECK(toggle->isEnabled());
    onlyCodex->click();
    CHECK(skills->rowCount() == 3 && !toggle->isEnabled());
    CHECK(skills->isRowHidden(0));
    CHECK(!skillDetails->text().contains(".agents") && skillDetails->toolTip().isEmpty());
    skillSearch->clear();
    skills->selectRow(0);
    CHECK(toggle->isEnabled());
    snapshot(panel, "codex-skills");
    toggle->click();
    CHECK(waitFor([&] {
        return skills->rowCount() == 3 && skills->item(0, 2)
            && !skills->item(0, 2)->data(Qt::UserRole).toBool();
    }));
    CHECK(skillDetails->text().contains("部分技能加载失败") && skillDetails->text().contains("bad header"));
    CHECK(!skillDetails->toolTip().contains(".agents"));
    for (auto *label : panel.findChildren<QLabel *>()) CHECK(!label->text().contains("PRIVATE"));
    tabs->setCurrentIndex(2);
    CHECK(model->currentText() == "custom-id");
    model->setEditText("local");
    CHECK(!save->isEnabled() && panel.confirmClose());

    MainWindow window;
    window.show();
    int entries = 0;
    for (auto *action : window.findChildren<QAction *>()) {
        if (action->text() != "Codex") continue;
        action->trigger();
        ++entries;
    }
    CHECK(entries == 2 && window.findChildren<CodexPanel *>().size() == 1);
#ifdef CUBESHELL_WITH_LOCALPTY
    // 真实 PTY 运行模拟程序，检查含空格、变量名和 shell 元字符的项目路径。
    auto *managed = window.findChild<CodexPanel *>();
    if (!managed) return;
    auto *start = managed->findChild<QPushButton *>("codexStart");
    CHECK(waitFor([&] { return start->isVisible() && start->isEnabled(); }));
    const auto literal = temp.filePath("project & $HOME");
    CHECK(QDir().mkpath(literal));
    managed->findChild<QLineEdit *>("codexProject")->setText(literal);
    start->click();
    CHECK(waitFor([&] { return QFileInfo::exists(QDir(literal).filePath("codex-started")); }));
#endif
    // 关闭时仍有探测在途，后台任务不能再回调已经析构的控件。
    if (auto *page = window.findChild<CodexPanel *>())
        page->findChild<QPushButton *>("codexRefresh")->click();
}

int main(int argc, char **argv)
{
    if (argc > 1 && QByteArray(argv[1]) == "app-server") return fakeServer();
    if (argc > 1 && QByteArray(argv[1]) == "--version") {
        std::puts("codex-cli 0.180.0");
        return 0;
    }
    if (qEnvironmentVariableIsSet("CUBE_TEST_CODEX_CHILD")) {
        QFile marker("codex-started");
        return marker.open(QIODevice::WriteOnly) ? 0 : 1;
    }
    QTemporaryDir temp(QDir::tempPath() + "/cube codex XXXXXX");
    if (!temp.isValid()) return 2;
    qputenv("QT_QPA_PLATFORM", "offscreen");
#ifdef Q_OS_MACOS
    if (!qEnvironmentVariableIsSet("QT_STYLE_OVERRIDE")) qputenv("QT_STYLE_OVERRIDE", "macOS");
#endif
    qputenv("HOME", temp.path().toUtf8());
    qputenv("CFFIXED_USER_HOME", temp.path().toUtf8());
    qputenv("XDG_CONFIG_HOME", temp.filePath("config").toUtf8());
    qputenv("XDG_DATA_HOME", temp.filePath("data").toUtf8());
    qputenv("USERPROFILE", temp.path().toUtf8());
    qputenv("CODEX_HOME", temp.path().toUtf8());
    qputenv("SHELL", "/bin/sh");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("CubeShellTests");
    if (qEnvironmentVariableIsSet("CODEX_TEST_REAL")) {
        testInstalled(temp);
    } else {
        qputenv("CUBE_TEST_CODEX_CHILD", "1");
        testProtocol();
        testPanel(app, temp);
    }
    QThreadPool::globalInstance()->waitForDone();
    QApplication::processEvents();
    return failures ? 1 : 0;
}
