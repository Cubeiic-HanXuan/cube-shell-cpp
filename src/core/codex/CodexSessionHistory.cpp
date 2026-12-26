#include "codex/CodexSessionHistory.h"
#include "codex/CodexClient.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>

namespace cubeshell::codexhistory {
namespace {

using Entry = ClaudeSessionEntry;

QString jsonText(const QJsonValue &value)
{
    if (value.isString()) return value.toString();
    if (value.isNull() || value.isUndefined()) return {};
    if (value.isObject() || value.isArray()) {
        const auto doc = value.isObject() ? QJsonDocument(value.toObject()) : QJsonDocument(value.toArray());
        return QString::fromUtf8(doc.toJson(QJsonDocument::Indented)).trimmed();
    }
    return value.toVariant().toString();
}

// 仅提取协议中的文本和附件标记，避免加载图片、音频、加密内容或 MCP 内部元数据。
QString contentText(const QJsonValue &value)
{
    if (value.isString()) return value.toString();
    QStringList parts;
    for (const auto &block : value.toArray()) {
        const auto obj = block.toObject();
        const auto type = obj["type"].toString();
        if (type == "text" || type == "inputText" || type == "input_text")
            parts.append(obj["text"].toString());
        else if (type == "image" || type == "localImage" || type == "inputImage" || type == "input_image")
            parts.append(QCoreApplication::translate("ClaudeSessionData", "[图片附件]"));
        else if (type == "mention" || type == "skill")
            parts.append((type == "skill" ? "$" : "@") + obj["name"].toString());
        else if (!type.isEmpty() && type != "encrypted_content")
            parts.append(QCoreApplication::translate("ClaudeSessionData", "[%1 内容块]").arg(type));
    }
    return parts.join('\n');
}

QString qualifiedName(const QJsonObject &item, const QString &name)
{
    const auto scope = item["namespace"].toString();
    return scope.isEmpty() ? name : scope + "." + name;
}

bool readTool(const QJsonObject &item, const QString &type, Entry &entry)
{
    entry.kind = Entry::Tool;
    entry.toolKind = Entry::Other;
    entry.toolId = item["id"].toString();
    entry.toolName = type;
    entry.durationMs = item["durationMs"].toInteger(-1);
    entry.resultTimestampMs = item["completedAtMs"].toInteger();
    const auto status = item["status"].toString();
    entry.toolStatus = status;
    entry.failed = status == "failed" || status == "declined" || status == "interrupted";
    entry.hasResult = status == "completed";
    if (type == "commandExecution") {
        entry.toolKind = Entry::Command;
        entry.toolName = QStringLiteral("Shell");
        entry.input = {{"command", item["command"]}, {"cwd", item["cwd"]}};
        entry.result = item["aggregatedOutput"].toString();
        if (item["exitCode"].isDouble()) {
            entry.exitCode = item["exitCode"].toInt();
            entry.failed |= *entry.exitCode != 0;
            entry.hasResult = true;
        }
    } else if (type == "fileChange") {
        entry.toolKind = Entry::Patch;
        entry.toolName = QStringLiteral("apply_patch");
        QJsonArray changes;
        QStringList paths;
        for (const auto &value : item["changes"].toArray()) {
            const auto change = value.toObject();
            paths.append(change["path"].toString());
            changes.append(QJsonObject{{"path", change["path"]}, {"kind", change["kind"]}, {"diff", change["diff"]}});
        }
        entry.text = paths.join(", ");
        entry.input = {{"changes", changes}};
    } else if (type == "mcpToolCall" || type == "dynamicToolCall") {
        const auto tool = item["tool"].toString();
        const auto arguments = item["arguments"];
        if (arguments.isObject()) entry.input = arguments.toObject();
        else if (!arguments.isUndefined()) entry.input = {{"arguments", arguments}};
        entry.text = entry.input.value("query").toString();
        if (type == "mcpToolCall") {
            entry.toolName = "MCP · " + item["server"].toString() + "/" + tool;
            const auto result = item["result"].toObject();
            entry.result = contentText(result["content"]);
            const auto structured = jsonText(result["structuredContent"]);
            if (!structured.isEmpty() && structured != entry.result)
                entry.result += (entry.result.isEmpty() ? "" : "\n") + structured;
            const auto error = item["error"].toObject()["message"].toString();
            if (!error.isEmpty()) entry.result += (entry.result.isEmpty() ? "" : "\n") + error;
            entry.failed |= item["error"].isObject() || result["isError"].toBool();
            entry.hasResult |= item["result"].isObject();
        } else {
            entry.toolName = qualifiedName(item, tool);
            entry.result = contentText(item["contentItems"]);
            entry.failed |= item["success"] == false;
            entry.hasResult |= item["success"].isBool();
        }
    } else if (type == "functionCallOutput") {
        entry.toolName = qualifiedName(item, item["name"].toString());
        entry.result = contentText(item["output"]);
        entry.hasResult = true;
    } else if (type == "webSearch") {
        entry.input = {{"query", item["query"]}, {"action", item["action"]}};
        entry.text = item["query"].toString();
        entry.result = jsonText(item["results"]);
        entry.hasResult |= item["results"].isArray();
    } else if (type == "collabAgentToolCall") {
        entry.toolName = item["tool"].toString();
        entry.input = {{"prompt", item["prompt"]}, {"receiverThreadIds", item["receiverThreadIds"]},
                       {"model", item["model"]}, {"reasoningEffort", item["reasoningEffort"]}};
        entry.result = jsonText(item["agentsStates"]);
    } else if (type == "imageView") {
        entry.input = {{"path", item["path"]}};
    } else if (type == "imageGeneration") {
        entry.input = {{"prompt", item["revisedPrompt"]}};
        entry.result = item["savedPath"].toString();
        entry.failed |= item["failure"].isObject();
    } else if (type == "sleep") {
        entry.toolName = QStringLiteral("clock.sleep");
        entry.input = {{"durationMs", item["durationMs"]}};
    } else return false;

    entry.hasResult |= entry.failed;
    if (entry.toolName.isEmpty()) entry.toolName = type;
    return true;
}

QList<Entry> readTurn(const QJsonObject &turn)
{
    const auto start = QDateTime::fromSecsSinceEpoch(turn["startedAt"].toInteger()).toMSecsSinceEpoch();
    const auto end = QDateTime::fromSecsSinceEpoch(turn["completedAt"].toInteger()).toMSecsSinceEpoch();
    QList<Entry> entries;
    for (const auto &value : turn["items"].toArray()) {
        const auto item = value.toObject();
        const auto type = item["type"].toString();
        Entry entry;
        entry.timestampMs = item["startedAtMs"].toInteger();
        if (type == "userMessage") {
            entry.kind = Entry::User;
            entry.text = contentText(item["content"]);
            if (!entry.timestampMs) entry.timestampMs = start;
        } else if (type == "agentMessage") {
            entry.kind = Entry::Assistant;
            entry.text = item["text"].toString();
            entry.progress = item["phase"] == "commentary" || item["phase"] == "partial_answer";
            if (!entry.timestampMs && !entry.progress) entry.timestampMs = end;
        } else if (type == "reasoning") {
            entry.kind = Entry::Thinking;
            // 只显示公开摘要。不要从 content、密文或其他内部字段推断思考。
            QStringList parts;
            for (const auto &part : item["summary"].toArray())
                if (part.isString()) parts.append(part.toString());
            entry.text = parts.join("\n\n").trimmed();
            if (entry.text.isEmpty())
                entry.text = QCoreApplication::translate("ClaudeSessionData", "思考内容不可见");
        } else if (type == "plan") {
            entry.text = item["text"].toString();
        } else if (type == "contextCompaction") {
            entry.text = QCoreApplication::translate("ClaudeSessionData", "上下文压缩边界");
        } else if (type == "enteredReviewMode" || type == "exitedReviewMode") {
            entry.text = item["review"].toString();
        } else if (type == "subAgentActivity") {
            entry.text = item["kind"].toString() + " · " + item["agentPath"].toString();
        } else if (!readTool(item, type, entry)) continue;
        if (entry.kind == Entry::Tool || !entry.text.trimmed().isEmpty())
            entries.append(std::move(entry));
    }
    if (turn["status"] == "failed" || turn["status"] == "interrupted") {
        Entry entry;
        entry.timestampMs = end;
        entry.text = turn["status"] == "failed" ? CodexClient::tr("操作失败") : CodexClient::tr("已中断");
        const auto message = turn["error"].toObject()["message"].toString();
        if (!message.isEmpty()) entry.text += "\n" + message;
        entries.append(std::move(entry));
    }
    return entries;
}
} // namespace

SessionHistoryPage readPage(const CodexClient &client, const ClaudeSessionInfo &session,
                            const QString &model, const QString &cursor,
                            const ClaudeSessionSnapshot &previous)
{
    const SessionHistoryPage invalid{{}, {}, CodexClient::tr("加载失败")};
    if (!CodexClient::validThreadId(session.sessionId) ||
        (!cursor.isEmpty() && (!previous || previous->summary().sessionId != session.sessionId))) return invalid;
    QJsonObject params{{"threadId", session.sessionId}, {"sortDirection", "asc"}, {"itemsView", "full"}};
    if (!cursor.isEmpty()) params.insert("cursor", cursor);
    CodexClient::Reply reply;
    // 一轮可含大量输出。超过传输上限时只缩小当前页，不跳过任何轮次。
    for (int limit = 16; limit > 0; limit /= 2) {
        params["limit"] = limit;
        reply = client.call("thread/turns/list", params);
        if (reply.failure != CodexClient::Reply::ResponseTooLarge) break;
    }
    QJsonArray turns;
    QString next;
    if (cursor.isEmpty() && reply.failure == CodexClient::Reply::UnsupportedMethod) {
        // 旧 CLI 没有轮次分页方法。仅在明确不支持时尝试只读的完整历史。
        reply = client.call("thread/read", {{"threadId", session.sessionId}, {"includeTurns", true}});
        if (!reply.ok()) return {{}, {}, reply.error};
        const auto thread = reply.result["thread"].toObject();
        if (thread["id"] != session.sessionId || !thread["turns"].isArray()) return invalid;
        turns = thread["turns"].toArray();
    } else {
        if (!reply.ok()) return {{}, {}, reply.error};
        const auto continuation = reply.result["nextCursor"];
        if (!continuation.isUndefined() && !continuation.isNull() && !continuation.isString()) return invalid;
        next = continuation.toString();
        if (!next.isEmpty() && next == cursor) return invalid;
        turns = reply.result["data"].toArray();
    }
    auto data = cursor.isEmpty() ? std::make_shared<ClaudeSessionData>(session, QStringLiteral("Codex"), model)
                                 : std::make_shared<ClaudeSessionData>(*previous);
    for (const auto &value : turns) {
        const auto turn = value.toObject();
        if (!turn["items"].isArray() || (turn.contains("itemsView") && turn["itemsView"] != "full")) return invalid;
        data->appendTurn(turn["id"].toString(), readTurn(turn));
    }
    return {data, next, {}};
}
} // namespace cubeshell::codexhistory
