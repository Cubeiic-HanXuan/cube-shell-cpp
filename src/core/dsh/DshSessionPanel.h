#pragma once

// DshSessionPanel.h — DeepSeek Harness 会话管理 Tab。
//
// 以原始 session-* 名称恢复。内置 headless 用 --session-id，已安装的 tui 用 --resume。

#include <QFuture>
#include <QVector>
#include <QWidget>

#include "dsh/DshManager.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedLayout;
class QTableWidget;

namespace cubeshell {

class DshSessionPanel : public QWidget {
    Q_OBJECT
public:
    explicit DshSessionPanel(DshManager *manager, QWidget *parent = nullptr);
    ~DshSessionPanel() override;

signals:
    // 请求在 workingDir 下的本机终端运行命令（恢复会话）。由 DshPanel 转发到主窗口。
    void openCliRequested(const QString &command, const QString &workingDir);

public slots:
    void refresh();

private slots:
    void onSelectionChanged();
    void onResumeClicked();
    void onDeleteClicked();
    void filterSessions();

private:
    void buildUi();
    // 选中行对应的会话；无选中返回 nullptr。
    const DshManager::SessionInfo *selectedSession() const;
    // 标题列文本：无标题时按 轮次 给出「空会话 / 未命名 / 无元信息」。
    static QString displayTitle(const DshManager::SessionInfo &s);
    // 完整 id → 展示用短名（去 session- 前缀取前 8 位）。仅用于显示。
    static QString shortId(const QString &id);
    static QString prettySize(qint64 bytes);

    QList<DshManager::SessionInfo> m_sessions;

    QStackedLayout *m_results = nullptr;
    QLabel *m_empty = nullptr;
    QTableWidget *m_table = nullptr;
    QLabel *m_summaryLabel = nullptr;
    QComboBox *m_profileCombo = nullptr;
    QLineEdit *m_filter = nullptr;
    QLineEdit *m_task = nullptr;
    QPushButton *m_copyBtn = nullptr;
    bool m_installed = false;
    bool m_canRun = false;
    QPushButton *m_resumeBtn = nullptr;
    QPushButton *m_deleteBtn = nullptr;
    QPushButton *m_refreshBtn = nullptr;
    quint64 m_refreshGen = 0;
    QVector<QFuture<void>> m_futures;
};

} // namespace cubeshell
