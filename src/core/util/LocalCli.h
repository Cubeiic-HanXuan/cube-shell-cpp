#pragma once

#include <QProcessEnvironment>
#include <QString>

namespace cubeshell::localcli {

// 图形应用可能缺少登录 shell 中的 PATH。首次探测可能加载 nvm，应在工作线程调用。
QString findNodeTool(const QString &name);
QProcessEnvironment childEnvironment(const QString &toolPath);

} // namespace cubeshell::localcli
