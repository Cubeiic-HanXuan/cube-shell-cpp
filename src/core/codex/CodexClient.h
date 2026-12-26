#pragma once

#include <QCoreApplication>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <functional>

namespace cubeshell {

// 一次探测的快照。工作线程按值持有，不依赖面板寿命，也不修改进程全局 PATH。
struct CodexClient {
    Q_DECLARE_TR_FUNCTIONS(CodexClient)
public:
    struct Reply {
        QJsonObject result;
        QString error;
        enum Failure { Other, UnsupportedMethod, ResponseTooLarge } failure = Other;
        bool ok() const { return error.isEmpty(); }
    };

    QString program;
    // 用户可见的 Codex 启动器路径。Windows 上 program 可能被替换成 node，
    // 这里只保留原始的 codex.cmd，避免状态页把运行时解释器显示成安装路径。
    QString executable;
    QStringList prefix; // Windows npm 安装的 .cmd 入口由 node.exe 直接执行 JS
    QString version;
    QString home;
    QProcessEnvironment environment;

    // 阻塞接口仅供后台任务与隔离测试使用。一个请求拥有一个 stdio 子进程。
    static CodexClient detect();
    Reply call(const QString &method, const QJsonObject &params, int timeoutMs = 15000) const;

    // 回调随 context 销毁自动断开。页面不跨线程传递控件或 QProcess 指针。
    using Callback = std::function<void(const Reply &)>;
    void request(QObject *context, const QString &method, const QJsonObject &params,
                 Callback finished) const;
    void writeConfig(QObject *context, const QString &version, const QJsonObject &changes,
                     Callback finished) const;

    static bool validThreadId(const QString &id);
    static bool validServerName(const QString &name);
};

} // namespace cubeshell
