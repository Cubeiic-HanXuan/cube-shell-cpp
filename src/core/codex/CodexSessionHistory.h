#pragma once

#include "claude_code/ClaudeSessionData.h"

namespace cubeshell {
struct CodexClient;

// 只访问列表选中的线程。阻塞读取和快照转换均由详情页在工作线程运行。
namespace codexhistory {
SessionHistoryPage readPage(const CodexClient &client, const ClaudeSessionInfo &session,
                            const QString &model, const QString &cursor,
                            const ClaudeSessionSnapshot &previous);
}
} // namespace cubeshell
