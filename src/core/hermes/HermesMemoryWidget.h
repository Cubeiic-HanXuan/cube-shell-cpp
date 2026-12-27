#pragma once

// HermesMemoryWidget.h — Hermes Agent memory browser.
// 对应Python: core/hermes/memory_widget.py（MemoryWidget + MemoryQueryWorker）
//
// 左侧:会话列表 + 全文搜索;右侧:对话详情(HTML 渲染) + Memory 文件编辑。
// All database/file work runs on the global thread pool (QtConcurrent);
// results are posted back to the UI thread via queued QMetaObject::invokeMethod.

#include <QFuture>
#include <QHash>
#include <QVector>
#include <QWidget>

#include "hermes/HermesBackend.h"

#include <functional>

class QComboBox;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;
class QSplitter;
class QTableWidget;
class QTextBrowser;

namespace cubeshell {

class HermesMemoryWidget : public QWidget {
    Q_OBJECT
public:
    explicit HermesMemoryWidget(QWidget *parent = nullptr);
    ~HermesMemoryWidget() override;

    // 对应Python: set_backend(不触发加载)
    void setBackend(HermesBackend *backend);

    bool hasDraft() const;
    void resetScope();
protected:
    void resizeEvent(QResizeEvent *event) override;

public slots:
    // 对应Python: refresh(Tab 激活时调用,加载会话列表 + Memory 文件)
    void refresh();

private slots:
    void onSessionSelected();
    void onSearchClicked();
    void onRefreshClicked();
    void onExportClicked();
    void onDeleteClicked();

private:
    void buildUi();

    // --- background loaders (QtConcurrent) ---
    void loadSessions();
    void loadMemoryFiles();
    void showSessionDetail(const QString &sessionId);
    void searchMessages(const QString &query, const QString &scope, const QString &sessionId);
    void exportSession(const QString &sessionId);
    void deleteSession(const QString &sessionId);
    void saveMemoryFile(const QString &filename, const QString &content);
    void schedule(std::function<void()> job);
    void postError(const QString &message);

    // --- UI-thread result handlers ---
    void onSessionsLoaded(const QList<HermesBackend::SqliteRow> &sessions);
    void onMessagesLoaded(const QList<HermesBackend::SqliteRow> &messages);
    void onSearchResults(const QList<HermesBackend::SqliteRow> &messages);
    void onFilesLoaded(const QHash<QString, QString> &files);
    void onError(const QString &message);
    void rerenderDetail();

    // --- pure helpers ---
    QString selectedSessionId() const;
    QString renderMessagesHtml(const QList<HermesBackend::SqliteRow> &messages) const;
    QString renderSearchResultsHtml(const QList<HermesBackend::SqliteRow> &messages) const;
    static QString roleDisplayLabel(const QString &role);
    static QString formatSessionTime(const QString &startedAt);
    static QString formatMessageTime(const QString &createdAt);
    static QString escapeHtml(const QString &text);

    enum class DetailKind { None, EmptySession, Messages, SearchResults, Error };

    HermesBackend *m_backend = nullptr; // not owned

    // left panel
    QSplitter *m_splitter = nullptr;
    QPushButton *m_export = nullptr;
    QPushButton *m_delete = nullptr;
    int m_detailRequest = 0;
    QLineEdit *m_searchInput = nullptr;
    QComboBox *m_searchScopeCombo = nullptr;
    QTableWidget *m_sessionTable = nullptr;
    // right panel（扁平化：对话详情与 MEMORY.md / USER.md / SOUL.md 平级，消除三层嵌套 Tab）
    QTabWidget *m_rightTab = nullptr;
    QTextBrowser *m_detailBrowser = nullptr;
    QHash<QString, QPlainTextEdit *> m_memoryEditors;

    DetailKind m_detailKind = DetailKind::None;
    QList<HermesBackend::SqliteRow> m_cachedMessages;
    QString m_cachedError;

    QVector<QFuture<void>> m_futures; // joined in destructor
};

} // namespace cubeshell
