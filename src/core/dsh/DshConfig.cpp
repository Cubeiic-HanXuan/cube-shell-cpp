#include "dsh/DshConfig.h"
#include "dsh/DshManager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <yaml-cpp/yaml.h>

namespace cubeshell {

DshConfig DshConfig::load(const QString &profile)
{
    DshConfig result;
    result.profile = profile;
    const QDir dir(profile.isEmpty() ? DshManager::dshHome()
                                     : QDir(DshManager::profilesDir()).filePath(profile));
    result.path = dir.filePath("cordis.patch.yml");
    QFile file(result.path);
    result.existed = file.exists();
    if ((!profile.isEmpty() && !DshManager::validProfile(profile)) || QFileInfo(file).isSymLink()
        || (result.existed && !file.open(QIODevice::ReadOnly))) {
        result.error = QCoreApplication::translate("DshManager", "无法读取 %1").arg(result.path);
    } else if (result.existed) {
        result.bytes = file.readAll();
        if (file.error() != QFile::NoError) result.error = file.errorString();
    }
    return result;
}

DshConfig::Summary DshConfig::inspect(const QString &text)
{
    Summary summary;
    const auto invalid = [] {
        return QCoreApplication::translate("DshConfig", "补丁必须是 YAML 对象列表。");
    };
    try {
        const auto docs = YAML::LoadAll(text.toUtf8().toStdString());
        if (docs.size() != 1 || !docs.front().IsSequence()) {
            summary.error = invalid();
            return summary;
        }
        for (const auto &entry : docs.front()) {
            if (!entry.IsMap()) {
                summary.error = invalid();
                return summary;
            }
            const auto id = entry["id"];
            // On a const yaml-cpp map, testing the type of a missing key throws.
            if (!id || !id.IsScalar()) continue; // insert patches need not target an id
            const auto key = QString::fromStdString(id.Scalar());
            summary.entries << key;
            if (key != "agent-default-model") continue;
            summary.modelLine = id.Mark().line;
            const auto config = entry["config"];
            if (!config || !config.IsMap()) continue;
            const auto value = [&config](const char *name) {
                const auto node = config[name];
                return node && node.IsScalar() ? QString::fromStdString(node.Scalar()) : QString();
            };
            summary.provider = value("provider");
            summary.model = value("model");
            summary.effort = value("reasoningEffort");
        }
    } catch (const YAML::Exception &e) {
        summary.error = QCoreApplication::translate("DshConfig", "YAML 格式错误：%1").arg(QString::fromUtf8(e.what()));
    }
    return summary;
}

bool DshConfig::setModel(QString &text, const QString &provider, const QString &model)
{
    if (provider.trimmed().isEmpty() || model.trimmed().isEmpty()) return false;
    const auto before = inspect(text);
    if (!before.error.isEmpty()) return false;
    // JSON strings are also YAML double-quoted scalars. Only patch plain block
    // entries; never reserialize the rest of the document (comments, !!js, etc.).
    const auto quote = [](const QString &value) {
        const auto json = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
        return QString::fromUtf8(json.mid(1, json.size() - 2));
    };
    QStringList lines = text.split('\n');
    if (before.modelLine < 0) {
        const auto patch = QStringLiteral("- id: agent-default-model\n  config:\n    provider: %1\n    model: %2")
                               .arg(quote(provider), quote(model));
        int start = 0;
        while (start < lines.size() && (lines[start].trimmed().isEmpty()
               || lines[start].trimmed().startsWith('#') || lines[start].trimmed() == "---")) ++start;
        if (start == lines.size()) return false;
        if (lines[start].trimmed() == "[]") lines[start] = patch;
        else if (lines[start].startsWith("- ")) lines.insert(start, patch);
        else return false;
    } else {
        if (before.entries.count("agent-default-model") != 1) return false;
        const auto root = YAML::Load(text.toUtf8().toStdString());
        for (const auto &entry : root) {
            const auto id = entry["id"];
            if (!id || !id.IsScalar() || id.Mark().line != before.modelLine) continue;
            const auto config = entry["config"];
            if (!config || !config.IsMap() || config.Style() != YAML::EmitterStyle::Block) return false;
            for (const char *key : {"provider", "model"}) {
                const auto node = config[key];
                if (!node || !node.IsScalar() || node.Mark().line < before.modelLine || node.Mark().line >= lines.size()) return false;
                QString &line = lines[node.Mark().line];
                const QRegularExpression pattern(QStringLiteral(R"re(^( +%1: +)(?:[\w./:@+-]+|'(?:[^']|'')*'|"(?:[^"\\]|\\.)*")(\s*(?:#.*)?)$)re")
                                                     .arg(QLatin1String(key)));
                const auto match = pattern.match(line);
                if (!match.hasMatch()) return false;
                line = match.captured(1) + quote(QLatin1String(key) == "provider" ? provider : model) + match.captured(2);
            }
        }
    }
    const QString candidate = lines.join('\n');
    const auto after = inspect(candidate);
    if (!after.error.isEmpty() || after.model != model || after.provider != provider) return false;
    text = candidate;
    return true;
}

QString DshConfig::save(const QString &text)
{
    if (!error.isEmpty()) return error;
    const auto validation = inspect(text);
    if (!validation.error.isEmpty()) return validation.error;
    const auto disk = load(profile);
    if (!disk.error.isEmpty()) return disk.error;
    if (disk.path != path || disk.bytes != bytes || disk.existed != existed)
        return QCoreApplication::translate("DshConfig", "文件已被外部修改，请重新载入。");
    QByteArray updated = text.toUtf8();
    if (bytes.contains("\r\n") && !updated.contains("\r\n")) updated.replace("\n", "\r\n");
    QSaveFile file(path);
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !file.open(QIODevice::WriteOnly)
        || file.write(updated) != updated.size() || !file.commit())
        return QCoreApplication::translate("DshManager", "无法写入 %1").arg(path);
    existed = true;
    bytes = updated;
    return {};
}

} // namespace cubeshell
