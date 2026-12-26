#include "codex/CodexClient.h"

#include "util/LocalCli.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QtConcurrent>

namespace cubeshell {

namespace {

using Reply = CodexClient::Reply;

Reply failure(const QString &message)
{
    return {{}, message};
}

// 只向界面传递可展示的字段。原始配置可能含有 MCP 环境变量、认证头和提供商密钥。
Reply userConfig(const QJsonObject &result)
{
    for (const auto &value : result["layers"].toArray()) {
        const auto layer = value.toObject();
        const auto name = layer["name"].toObject();
        const auto layerType = name["type"].toString();
        const auto profile = name["profile"];
        if (layerType != "user" || (profile.isString() && !profile.toString().isEmpty())) continue;
        const auto version = layer["version"].toString();
        if (version.isEmpty() || !layer["config"].isObject()) break;
        const auto config = layer["config"].toObject();
        QJsonObject settings;
        for (const auto key : {"model", "model_reasoning_effort", "sandbox_mode", "web_search"}) {
            if (config[key].isString()) settings.insert(key, config[key]);
        }
        QJsonObject servers;
        const auto raw = config["mcp_servers"].toObject();
        for (auto it = raw.begin(); it != raw.end(); ++it) {
            const auto server = it.value().toObject();
            servers.insert(it.key(), QJsonObject{{"enabled", server["enabled"].toBool(true)},
                                                 {"type", server.contains("url") ? "HTTP" : "stdio"}});
        }
        return {{{"version", version}, {"settings", settings}, {"servers", servers}}, {}};
    }
    return failure(CodexClient::tr("加载失败"));
}

Reply parseResult(const QString &method, const QJsonObject &result)
{
    if (method == "config/read") return userConfig(result);
    if (method == "account/read") {
        const auto account = result["account"];
        if (!account.isObject()) {
            if ((!account.isNull() && !account.isUndefined()) || !result["requiresOpenaiAuth"].isBool())
                return failure(CodexClient::tr("加载失败"));
            return {{{"account", QJsonValue::Null}, {"requiresOpenaiAuth", result["requiresOpenaiAuth"]}}, {}};
        }
        const auto accountObject = account.toObject();
        const auto type = accountObject["type"].toString();
        if (type.isEmpty()) return failure(CodexClient::tr("加载失败"));
        // 只保留状态页需要的非敏感摘要。不要把邮箱、用户 ID 或认证令牌
        // 透传到界面层，也不要依赖 account/read 的完整返回结构。
        QJsonObject summary{{"type", type}};
        for (const auto key : {"planType", "workspaceName"}) {
            if (accountObject[key].isString() && !accountObject[key].toString().isEmpty())
                summary.insert(key, accountObject[key]);
        }
        return {{{"account", summary},
                 {"requiresOpenaiAuth", result["requiresOpenaiAuth"].toBool(false)}}, {}};
    }
    if ((method == "thread/list" || method == "thread/turns/list" || method == "skills/list" || method == "model/list")
        && !result["data"].isArray())
        return failure(CodexClient::tr("加载失败"));
    if (method == "config/batchWrite" && (result["version"].toString().isEmpty()
        || (result["status"] != "ok" && result["status"] != "okOverridden")))
        return failure(CodexClient::tr("保存失败"));
    return {result, {}};
}

QString normalizedHome(const QString &raw)
{
    const auto value = raw.trimmed();
    if (value.isEmpty()) return QDir::home().filePath(".codex");
    if (value == "~") return QDir::homePath();
    if (value.startsWith("~/") || value.startsWith("~\\"))
        return QDir::cleanPath(QDir::home().filePath(value.mid(2)));
    if (QDir::isAbsolutePath(value)) return QDir(value).absolutePath();
    return QDir::cleanPath(QDir::home().filePath(value));
}

void send(QProcess &process, const QJsonObject &message)
{
    process.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

// Codex stdio 是按行分帧的 JSON-RPC。通知可能穿插在握手和结果之间，
// 且一次 read 可能只有半个 UTF-8 字符。累计字节和总时长都设上限。
Reply exchange(QProcess &process, const QString &method, const QJsonObject &params, int timeoutMs)
{
    const QJsonObject info{{"name", "cube_shell"}, {"version", QCoreApplication::applicationVersion()}};
    send(process, {{"id", 1}, {"method", "initialize"}, {"params", QJsonObject{{"clientInfo", info}}}});
    QDeadlineTimer deadline(timeoutMs);
    int expected = 1;
    qint64 received = 0;
    const auto limit = (method == "thread/turns/list" || method == "thread/read" ? 32 : 8) * 1024 * 1024;
    while (!deadline.hasExpired()) {
        if (received + process.bytesAvailable() > limit)
            return {{}, method + " · " + CodexClient::tr("响应过大"), Reply::ResponseTooLarge};
        if (!process.canReadLine()) {
            if (process.state() == QProcess::NotRunning) break;
            process.waitForReadyRead(int(deadline.remainingTime()));
            continue;
        }
        const QByteArray line = process.readLine();
        received += line.size();
        const auto message = QJsonDocument::fromJson(line).object();
        if (message.isEmpty()) break;
        if (message.contains("method")) {
            // 管理面板不处理反向调用，尤其不能代替用户通过审批。
            if (message.contains("id"))
                send(process, {{"id", message["id"]}, {"error", QJsonObject{
                    {"code", -32601}, {"message", "Method not found"}}}});
            continue;
        }
        if (message["id"].toInt() != expected) continue;
        if (message.contains("error")) {
            const auto error = message["error"].toObject();
            if (error["data"].toObject()["config_write_error_code"] == "configVersionConflict")
                return failure(CodexClient::tr("文件已被外部修改，请重新载入。"));
            // 不转发服务端 message 或 stderr，二者都可能回显配置原文。
            const int code = error["code"].toInt();
            return {{}, QStringLiteral("%1 · %2 (%3)").arg(method, CodexClient::tr("操作失败")).arg(code),
                    expected == 2 && code == -32601 ? Reply::UnsupportedMethod : Reply::Other};
        }
        if (!message["result"].isObject()) break;
        if (expected == 2) return parseResult(method, message["result"].toObject());
        send(process, {{"method", "initialized"}});
        expected = 2;
        send(process, {{"id", expected}, {"method", method}, {"params", params}});
    }
    return failure(method + " · " + (deadline.hasExpired() ? CodexClient::tr("命令执行超时")
                                                           : CodexClient::tr("加载失败")));
}

} // namespace

CodexClient CodexClient::detect()
{
    CodexClient client;
    client.program = localcli::findNodeTool("codex");
    if (client.program.isEmpty()) {
        const QFileInfo binary(QDir::home().filePath(".local/bin/codex"));
        if (binary.isFile() && binary.isExecutable()) client.program = binary.absoluteFilePath();
    }
    client.executable = client.program;
    client.environment = localcli::childEnvironment(client.program);
    client.home = normalizedHome(client.environment.value("CODEX_HOME"));
    // 固定传入规范化后的路径，避免 CODEX_HOME=~/.codex 或相对路径在
    // app-server 的工作目录变化后解析到错误位置。
    client.environment.insert("CODEX_HOME", client.home);
    if (client.program.isEmpty()) return client;
#ifdef Q_OS_WIN
    if (client.program.endsWith(".cmd", Qt::CaseInsensitive)) {
        client.executable = client.program;
        const auto script = QFileInfo(client.program).dir().filePath("node_modules/@openai/codex/bin/codex.js");
        if (QFileInfo(script).isFile()) {
            client.prefix = {script};
            client.program = localcli::findNodeTool("node");
        } else {
            client.program.clear();
        }
        if (client.program.isEmpty()) return client;
    }
#endif
    QProcess process;
    process.setProcessEnvironment(client.environment);
    process.setWorkingDirectory(QDir::homePath());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(client.program, client.prefix + QStringList{"--version"});
    if (process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit
        && process.exitCode() == 0) {
        static const QRegularExpression version(R"(\b\d+\.\d+\.\d+(?:-[\w.-]+)?)");
        client.version = version.match(QString::fromUtf8(process.readAllStandardOutput())).captured();
    } else if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(1000);
    }
    return client;
}

CodexClient::Reply CodexClient::call(const QString &method, const QJsonObject &params,
                                    int timeoutMs) const
{
    if (program.isEmpty()) return failure(tr("加载失败"));
    QProcess process;
    process.setProcessEnvironment(environment);
    // 管理接口始终从个人目录启动。只有显式选择的项目会作为 skills/list 参数传入。
    process.setWorkingDirectory(QDir::homePath());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(program, prefix + QStringList{"app-server", "--stdio"});
    if (!process.waitForStarted(qMin(timeoutMs, 5000))) {
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished(1000);
        }
        return failure(tr("%1 启动失败（可执行文件不存在或无权限）").arg("Codex"));
    }
    const auto reply = exchange(process, method, params, timeoutMs);
    process.closeWriteChannel();
    if (process.state() != QProcess::NotRunning && !process.waitForFinished(500)) {
        process.kill();
        process.waitForFinished(1000);
    }
    return reply;
}

void CodexClient::request(QObject *context, const QString &method, const QJsonObject &params,
                          Callback finished) const
{
    auto *watcher = new QFutureWatcher<Reply>(context);
    QObject::connect(watcher, &QFutureWatcherBase::finished, context,
                     [watcher, finished = std::move(finished)] {
        watcher->deleteLater();
        finished(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run([client = *this, method, params] {
        return client.call(method, params);
    }));
}

void CodexClient::writeConfig(QObject *context, const QString &version, const QJsonObject &changes,
                              Callback finished) const
{
    if (version.isEmpty() || changes.isEmpty()) {
        finished(failure(tr("保存失败")));
        return;
    }
    QJsonArray edits;
    for (auto it = changes.begin(); it != changes.end(); ++it)
        edits.append(QJsonObject{{"keyPath", it.key()}, {"value", it.value()}, {"mergeStrategy", "replace"}});
    request(context, "config/batchWrite", {{"expectedVersion", version}, {"edits", edits}},
            std::move(finished));
}

bool CodexClient::validThreadId(const QString &id)
{
    static const QRegularExpression uuid(
        R"(\A[0-9a-fA-F]{8}-(?:[0-9a-fA-F]{4}-){3}[0-9a-fA-F]{12}\z)");
    return uuid.match(id).hasMatch();
}

bool CodexClient::validServerName(const QString &name)
{
    // 名称是 config/batchWrite 的单个键段，点号会被解释成下一级路径。
    static const QRegularExpression segment(R"(\A[A-Za-z0-9_-]+\z)");
    return segment.match(name).hasMatch();
}

} // namespace cubeshell
