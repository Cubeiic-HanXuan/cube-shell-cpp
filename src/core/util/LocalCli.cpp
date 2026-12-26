#include "util/LocalCli.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace cubeshell::localcli {

// 局部静态变量保证并发检测时只初始化一次，不更改应用自身的环境。
static QString loginShellPath()
{
    static const QString cached = []() -> QString {
#ifndef Q_OS_WIN
        const QString shell = qEnvironmentVariable("SHELL", QStringLiteral("/bin/bash"));
        QProcess proc;
        proc.start(shell, {QStringLiteral("-ilc"), QStringLiteral("printf %s \"$PATH\"")});
        if (proc.waitForFinished(5000))
            return QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
        proc.kill();
        proc.waitForFinished(1000);
#endif
        return QString();
    }();
    return cached;
}

// 依次查 进程 PATH -> 登录 shell PATH -> 常见版本管理器目录（nvm/fnm/n 取最新）。
QString findNodeTool(const QString &name)
{
#ifdef Q_OS_WIN
    const QString exe = name + QStringLiteral(".exe");
    const QString cmd = name + QStringLiteral(".cmd"); // npm/npx 在 Windows 是 .cmd
#else
    const QString exe = name;
#endif

    // 1. 当前进程 PATH
    QString found = QStandardPaths::findExecutable(exe);
#ifdef Q_OS_WIN
    if (found.isEmpty())
        found = QStandardPaths::findExecutable(cmd);
#endif
    if (!found.isEmpty())
        return found;

    // 2. 登录 shell PATH
    const QString loginPath = loginShellPath();
    if (!loginPath.isEmpty()) {
        const QStringList dirs =
            loginPath.split(QDir::listSeparator(), Qt::SkipEmptyParts);
        found = QStandardPaths::findExecutable(exe, dirs);
#ifdef Q_OS_WIN
        if (found.isEmpty())
            found = QStandardPaths::findExecutable(cmd, dirs);
#endif
        if (!found.isEmpty())
            return found;
    }

    // 3. 常见安装目录 + 版本管理器路径（逆序取最新版本）
    const QString home = QDir::homePath();
    QStringList candidates = {
        QStringLiteral("/usr/local/bin/") + exe,
        QStringLiteral("/opt/homebrew/bin/") + exe,
        QStringLiteral("/usr/bin/") + exe,
        home + QStringLiteral("/.volta/bin/") + exe,
    };
    const QList<QPair<QString, QString>> globRoots = {
        {home + QStringLiteral("/.nvm/versions/node"), QStringLiteral("/bin/") + exe},
        {home + QStringLiteral("/.fnm/node-versions"), QStringLiteral("/installation/bin/") + exe},
        {QStringLiteral("/usr/local/n/versions/node"), QStringLiteral("/bin/") + exe},
    };
    for (const auto &root : globRoots) {
        QDir dir(root.first);
        const QStringList versions = dir.entryList(
            QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed);
        for (const QString &v : versions)
            candidates.append(root.first + QLatin1Char('/') + v + root.second);
    }
    for (const QString &path : candidates) {
        const QFileInfo fi(path);
        if (fi.isFile() && fi.isExecutable())
            return QDir::cleanPath(path);
    }
    return QString();
}

QProcessEnvironment childEnvironment(const QString &toolPath)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QString pathKey =
#ifdef Q_OS_WIN
        QStringLiteral("Path"); // Windows 环境变量名大小写不敏感，但约定为 Path
#else
        QStringLiteral("PATH");
#endif

    // 子进程 PATH = 工具自身 bin 目录 + 本进程 PATH + 登录 shell PATH（去重保序）。
    QStringList dirs;
    const auto appendDirs = [&dirs](const QString &pathList) {
        const QStringList parts =
            pathList.split(QDir::listSeparator(), Qt::SkipEmptyParts);
        for (const QString &d : parts) {
            if (!dirs.contains(d))
                dirs.append(d);
        }
    };
    if (!toolPath.isEmpty())
        appendDirs(QFileInfo(toolPath).absolutePath());
    appendDirs(env.value(pathKey));
    appendDirs(loginShellPath());
    env.insert(pathKey, dirs.join(QDir::listSeparator()));
    return env;
}

} // namespace cubeshell::localcli
