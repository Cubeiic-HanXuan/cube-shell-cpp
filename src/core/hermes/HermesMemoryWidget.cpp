// HermesMemoryWidget.cpp — see HermesMemoryWidget.h for the port map.
// 对应Python: core/hermes/memory_widget.py

#include "widgets/LiveUiText.h"
#include "hermes/HermesMemoryWidget.h"
#include "hermes/HermesAgentWidget.h"

#include "util/DesignTokens.h"

#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QSplitter>
#include <QResizeEvent>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <QtDebug>

namespace cubeshell {

namespace {
QString sqlText(QString text)
{
    return text.replace("'", "''");
}

const char *kMemoryFiles[] = {"MEMORY.md", "USER.md", "SOUL.md"};

QString memoryPath(HermesBackend *backend, const QString &filename)
{
    const QString home = backend->profileHome();
    const QString legacy = home + '/' + filename;
    if (filename == "SOUL.md")
        return legacy;
    const QString current = home + "/memories/" + filename;
    return !backend->fileExists(current) && backend->fileExists(legacy) ? legacy : current;
}
} // namespace

// ---------------------------------------------------------------------------
// construction
// ---------------------------------------------------------------------------

HermesMemoryWidget::HermesMemoryWidget(QWidget *parent)
    : QWidget(parent)
{
    buildUi();
}

HermesMemoryWidget::~HermesMemoryWidget()
{
    for (QFuture<void> &f : m_futures)
        f.waitForFinished();
}

// 对应Python: MemoryWidget.set_backend
void HermesMemoryWidget::setBackend(HermesBackend *backend)
{
    m_backend = backend;
}

// 对应Python: MemoryWidget.refresh
void HermesMemoryWidget::refresh()
{
    loadSessions();
    loadMemoryFiles();
}

// ---------------------------------------------------------------------------
// UI
// ---------------------------------------------------------------------------

// 对应Python: MemoryWidget._init_ui
void HermesMemoryWidget::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(theme::spacing::md, theme::spacing::md,
                               theme::spacing::md, theme::spacing::md);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    m_splitter = splitter;
    splitter->setChildrenCollapsible(false);
    layout->addWidget(splitter);

    // ═══ 左侧面板:搜索栏 + 会话列表 + 操作按钮 ═══
    auto *leftPanel = new QWidget(splitter);
    auto *leftLayout = new QVBoxLayout(leftPanel);
    leftLayout->setContentsMargins(0, 0, 4, 0);
    leftLayout->setSpacing(8);

    auto *searchLayout = new QHBoxLayout;
    m_searchInput = new QLineEdit(leftPanel);
    m_searchInput->setObjectName("hermesMemorySearch");
    m_searchInput->setClearButtonEnabled(true);
    i18n::bind(m_searchInput, [this] {
        m_searchInput->setPlaceholderText(tr("搜索对话内容..."));
    });
    connect(m_searchInput, &QLineEdit::returnPressed,
            this, &HermesMemoryWidget::onSearchClicked);
    searchLayout->addWidget(m_searchInput);

    m_searchScopeCombo = new QComboBox(leftPanel);
    m_searchScopeCombo->addItem(QString(), QStringLiteral("all"));
    m_searchScopeCombo->addItem(QString(), QStringLiteral("session"));
    m_searchScopeCombo->addItem(QString(), QStringLiteral("role"));
    m_searchScopeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    i18n::bind(m_searchScopeCombo, [this] {
        m_searchScopeCombo->setItemText(0, tr("全部"));
        m_searchScopeCombo->setItemText(1, tr("按会话"));
        m_searchScopeCombo->setItemText(2, tr("按角色"));
    });
    searchLayout->addWidget(m_searchScopeCombo);

    auto *searchBtn = i18n::text(new QPushButton(leftPanel), [] { return tr("搜索"); });
    connect(searchBtn, &QPushButton::clicked,
            this, &HermesMemoryWidget::onSearchClicked);
    searchLayout->addWidget(searchBtn);
    leftLayout->addLayout(searchLayout);

    m_sessionTable = new QTableWidget(leftPanel);
    m_sessionTable->setColumnCount(6);
    i18n::bind(m_sessionTable, [this] {
        m_sessionTable->setHorizontalHeaderLabels({QStringLiteral("ID"), tr("标题"), tr("时间"), tr("来源"),
         tr("模型"), tr("Token数")});
    });
    m_sessionTable->horizontalHeader()->setSectionResizeMode(
        1, QHeaderView::Stretch);
    m_sessionTable->horizontalHeader()->setMinimumSectionSize(100);
    m_sessionTable->setColumnWidth(2, 145);
    m_sessionTable->setShowGrid(false);
    m_sessionTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_sessionTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_sessionTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_sessionTable->setAlternatingRowColors(true);
    m_sessionTable->verticalHeader()->setVisible(false);
    // 隐藏 ID 列(仅内部引用)
    m_sessionTable->setColumnHidden(0, true);
    connect(m_sessionTable, &QTableWidget::itemSelectionChanged,
            this, &HermesMemoryWidget::onSessionSelected);
    leftLayout->addWidget(m_sessionTable);

    auto *btnLayout = new QHBoxLayout;
    auto *refreshBtn = i18n::text(new QPushButton(leftPanel), [] { return tr("刷新"); });
    connect(refreshBtn, &QPushButton::clicked,
            this, &HermesMemoryWidget::onRefreshClicked);
    btnLayout->addWidget(refreshBtn);

    auto *exportBtn = m_export = i18n::text(new QPushButton(leftPanel), [] { return tr("导出"); });
    connect(exportBtn, &QPushButton::clicked,
            this, &HermesMemoryWidget::onExportClicked);
    btnLayout->addWidget(exportBtn);

    auto *deleteBtn = m_delete = i18n::text(new QPushButton(leftPanel), [] { return tr("删除"); });
    theme::setVariant(deleteBtn, theme::Variant::Danger);
    connect(deleteBtn, &QPushButton::clicked,
            this, &HermesMemoryWidget::onDeleteClicked);
    btnLayout->addWidget(deleteBtn);

    m_delete->setEnabled(false);
    m_export->setEnabled(false);
    btnLayout->addStretch();
    leftLayout->addLayout(btnLayout);

    splitter->addWidget(leftPanel);

    // ═══ 右侧面板（扁平单层 Tab：对话详情 | MEMORY.md | USER.md | SOUL.md） ═══
    m_rightTab = new QTabWidget(splitter);
    m_rightTab->setObjectName(QStringLiteral("hermesMemoryRightTab"));

    m_detailBrowser = new QTextBrowser(m_rightTab);
    m_detailBrowser->setOpenExternalLinks(false);
    i18n::bind(m_detailBrowser, [this] {
        m_detailBrowser->setPlaceholderText(tr("选择左侧会话查看详情..."));
        rerenderDetail();
    });
    i18n::addTab(m_rightTab, m_detailBrowser, [] { return tr("对话详情"); });

    for (const char *name : kMemoryFiles) {
        const QString filename = QString::fromLatin1(name);
        auto *editorWidget = new QWidget(m_rightTab);
        auto *editorLayout = new QVBoxLayout(editorWidget);
        editorLayout->setContentsMargins(theme::spacing::sm, theme::spacing::sm,
                                         theme::spacing::sm, theme::spacing::sm);

        auto *editor = new QPlainTextEdit(editorWidget);
        i18n::bind(editor, [editor, filename] {
            editor->setPlaceholderText(tr("文件内容: %1").arg(filename));
        });
        editorLayout->addWidget(editor);

        auto *saveBtn = i18n::text(new QPushButton(editorWidget), [] { return tr("保存"); });
        theme::setVariant(saveBtn, theme::Variant::Primary);
        connect(saveBtn, &QPushButton::clicked, this,
                [this, filename, editor]() {
                    saveMemoryFile(filename, editor->toPlainText());
                });
        auto *saveLayout = new QHBoxLayout;
        saveLayout->addStretch();
        saveLayout->addWidget(saveBtn);
        editorLayout->addLayout(saveLayout);

        auto *shortcut = new QShortcut(QKeySequence::Save, editorWidget);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, saveBtn, &QPushButton::click);
        connect(editor->document(), &QTextDocument::modificationChanged, saveBtn, &QPushButton::setEnabled);
        saveBtn->setEnabled(false);
        m_memoryEditors.insert(filename, editor);
        m_rightTab->addTab(editorWidget, filename);
    }

    splitter->addWidget(m_rightTab);

    // 左 40% / 右 60%
    splitter->setSizes({370, 470});

    theme::onThemeChanged(this, [this]() { rerenderDetail(); });
}

void HermesMemoryWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    const auto orientation = width() < 715 ? Qt::Vertical : Qt::Horizontal;
    if (m_splitter->orientation() != orientation) {
        m_splitter->setOrientation(orientation);
        m_splitter->setSizes(orientation == Qt::Vertical ? QList<int>{190, 270} : QList<int>{370, 470});
    }
}

bool HermesMemoryWidget::hasDraft() const
{
    for (auto *editor : m_memoryEditors)
        if (editor->document()->isModified())
            return true;
    return false;
}

void HermesMemoryWidget::resetScope()
{
    ++m_detailRequest;
    m_sessionTable->setRowCount(0);
    m_searchInput->clear();
    m_detailKind = DetailKind::None;
    m_detailBrowser->clear();
    m_cachedMessages.clear();
    for (auto *editor : m_memoryEditors)
        editor->setPlainText({});
    m_rightTab->setCurrentIndex(0);
}

// ---------------------------------------------------------------------------
// background loaders
// ---------------------------------------------------------------------------

void HermesMemoryWidget::schedule(std::function<void()> job)
{
    for (int i = m_futures.size() - 1; i >= 0; --i) {
        if (m_futures.at(i).isFinished())
            m_futures.removeAt(i);
    }
    m_futures.append(m_backend->run(std::move(job)));
}

void HermesMemoryWidget::postError(const QString &message)
{
    QMetaObject::invokeMethod(this, [this, message]() { onError(message); },
                              Qt::QueuedConnection);
}

// 对应Python: MemoryQueryWorker._load_sessions
void HermesMemoryWidget::loadSessions()
{
    if (!m_backend)
        return;
    HermesBackend *backend = m_backend;
    schedule([this, backend]() {
        const QString dbPath =
            backend->profileHome() + QStringLiteral("/state.db");
        if (!backend->fileExists(dbPath)) {
            QMetaObject::invokeMethod(this, [this] { onSessionsLoaded({}); }, Qt::QueuedConnection);
            return;
        }
        const QString sql = QStringLiteral(
            "SELECT s.id, "
            "COALESCE(NULLIF(s.title, ''), "
            "(SELECT substr(m.content, 1, 60) FROM messages m "
            "WHERE m.session_id = s.id AND m.role = 'user' AND m.content IS NOT NULL "
            "ORDER BY m.timestamp ASC LIMIT 1), s.id) as title, "
            "s.started_at, s.source, s.model, "
            "(COALESCE(s.input_tokens,0) + COALESCE(s.output_tokens,0)) as token_count "
            "FROM sessions s ORDER BY s.started_at DESC LIMIT 100");
        const QList<HermesBackend::SqliteRow> rows =
            backend->readSqlite(dbPath, sql);
        QMetaObject::invokeMethod(
            this, [this, rows]() { onSessionsLoaded(rows); },
            Qt::QueuedConnection);
    });
}

// 对应Python: MemoryQueryWorker._load_memory_files
void HermesMemoryWidget::loadMemoryFiles()
{
    if (!m_backend)
        return;
    HermesBackend *backend = m_backend;
    schedule([this, backend]() {
        QHash<QString, QString> files;
        for (const char *name : kMemoryFiles) {
            const QString filename = QString::fromLatin1(name);
            const QString path = memoryPath(backend, filename);
            files.insert(filename, backend->fileExists(path)
                                       ? backend->readFile(path)
                                       : QString());
        }
        QMetaObject::invokeMethod(
            this, [this, files]() { onFilesLoaded(files); },
            Qt::QueuedConnection);
    });
}

// 对应Python: MemoryQueryWorker._load_messages
void HermesMemoryWidget::showSessionDetail(const QString &sessionId)
{
    if (!m_backend || sessionId.isEmpty())
        return;
    HermesBackend *backend = m_backend;
    const int request = ++m_detailRequest;
    schedule([this, request, backend, sessionId]() {
        const QString dbPath =
            backend->profileHome() + QStringLiteral("/state.db");
        if (!backend->fileExists(dbPath)) {
            postError(tr("数据库未找到: state.db 不存在"));
            return;
        }
        const QString sql = QStringLiteral(
            "SELECT timestamp as created_at, role, content FROM messages "
            "WHERE session_id = '%1' ORDER BY timestamp ASC").arg(sqlText(sessionId));
        const QList<HermesBackend::SqliteRow> rows =
            backend->readSqlite(dbPath, sql);
        QMetaObject::invokeMethod(
            this, [this, request, rows]() { if (m_detailRequest == request) onMessagesLoaded(rows); },
            Qt::QueuedConnection);
    });
}

// 对应Python: MemoryQueryWorker._search_messages(FTS 优先,LIKE 回退)
void HermesMemoryWidget::searchMessages(const QString &query, const QString &scope, const QString &sessionId)
{
    if (!m_backend || query.isEmpty())
        return;
    HermesBackend *backend = m_backend;
    const int request = ++m_detailRequest;
    schedule([this, request, backend, query, scope, sessionId]() {
        const QString dbPath =
            backend->profileHome() + QStringLiteral("/state.db");
        if (!backend->fileExists(dbPath)) {
            postError(tr("数据库未找到: state.db 不存在"));
            return;
        }
        QString safeQuery = query;
        safeQuery.replace(QLatin1Char('\''), QLatin1String("''"));
        QString safeSid = sessionId;
        safeSid.replace(QLatin1Char('\''), QLatin1String("''"));

        QList<HermesBackend::SqliteRow> rows;
        if (scope == QLatin1String("role")) {
            const QString sqlRole = QStringLiteral(
                "SELECT m.timestamp as created_at, m.role, m.content, s.title, "
                "s.id as session_id "
                "FROM messages m JOIN sessions s ON m.session_id = s.id "
                "WHERE LOWER(m.role) LIKE LOWER('%") + safeQuery + QStringLiteral("%') "
                "ORDER BY m.timestamp DESC LIMIT 50");
            rows = backend->readSqlite(dbPath, sqlRole);
        } else if (scope == QLatin1String("session")) {
            const QString whereClause = !safeSid.isEmpty()
                ? QStringLiteral("WHERE m.session_id = '%1' AND m.content LIKE '%%2%'")
                      .arg(safeSid, safeQuery)
                : QStringLiteral("WHERE s.title LIKE '%%1%' OR m.content LIKE '%%1%'")
                      .arg(safeQuery);
            const QString sqlSession = QStringLiteral(
                "SELECT m.timestamp as created_at, m.role, m.content, s.title, "
                "s.id as session_id "
                "FROM messages m JOIN sessions s ON m.session_id = s.id %1 "
                "ORDER BY m.timestamp DESC LIMIT 50").arg(whereClause);
            rows = backend->readSqlite(dbPath, sqlSession);
        } else {
            const QString sqlFts = QStringLiteral(
                "SELECT m.timestamp as created_at, m.role, m.content, s.title, "
                "s.id as session_id "
                "FROM messages m JOIN sessions s ON m.session_id = s.id "
                "WHERE m.id IN (SELECT rowid FROM messages_fts WHERE content MATCH '%1') "
                "ORDER BY m.timestamp DESC LIMIT 50").arg(safeQuery);
            rows = backend->readSqlite(dbPath, sqlFts);
            if (rows.isEmpty()) {
                const QString sqlLike = QStringLiteral(
                    "SELECT m.timestamp as created_at, m.role, m.content, s.title, "
                    "s.id as session_id "
                    "FROM messages m JOIN sessions s ON m.session_id = s.id "
                    "WHERE m.content LIKE '%") + safeQuery + QStringLiteral("%' "
                    "ORDER BY m.timestamp DESC LIMIT 50");
                rows = backend->readSqlite(dbPath, sqlLike);
            }
        }
        QMetaObject::invokeMethod(
            this, [this, request, rows]() { if (m_detailRequest == request) onSearchResults(rows); },
            Qt::QueuedConnection);
    });
}

// 对应Python: MemoryWidget._export_session
void HermesMemoryWidget::exportSession(const QString &sessionId)
{
    if (!m_backend || sessionId.isEmpty())
        return;
    HermesBackend *backend = m_backend;
    schedule([this, backend, sessionId]() {
        const QString home = backend->profileHome();
        const QString dbPath = home + QStringLiteral("/state.db");

        const QList<HermesBackend::SqliteRow> sessionInfo = backend->readSqlite(
            dbPath, QStringLiteral("SELECT * FROM sessions WHERE id = '%1'")
                        .arg(sqlText(sessionId)));
        const QList<HermesBackend::SqliteRow> messages = backend->readSqlite(
            dbPath, QStringLiteral(
                "SELECT timestamp as created_at, role, content FROM messages "
                "WHERE session_id = '%1' ORDER BY timestamp ASC").arg(sqlText(sessionId)));

        QJsonObject sessionObj;
        if (!sessionInfo.isEmpty()) {
            const auto &cols = sessionInfo.first().columns;
            for (auto it = cols.constBegin(); it != cols.constEnd(); ++it)
                sessionObj.insert(it.key(), it.value());
        }
        QJsonArray msgArray;
        for (const HermesBackend::SqliteRow &row : messages) {
            QJsonObject obj;
            for (auto it = row.columns.constBegin();
                 it != row.columns.constEnd(); ++it)
                obj.insert(it.key(), it.value());
            msgArray.append(obj);
        }
        QJsonObject exportData;
        exportData.insert(QStringLiteral("session"), sessionObj);
        exportData.insert(QStringLiteral("messages"), msgArray);

        const QString exportPath = home + QStringLiteral("/exports/session_")
            + sessionId + QStringLiteral(".json");
        const bool ok = backend->writeFile(
            exportPath, QString::fromUtf8(
                QJsonDocument(exportData).toJson(QJsonDocument::Indented)));

        QMetaObject::invokeMethod(this, [this, ok, exportPath]() {
            if (ok)
                QMessageBox::information(this, tr("导出成功"),
                                         tr("会话已导出到:\n%1").arg(exportPath));
            else
                QMessageBox::warning(this, tr("导出失败"),
                                     tr("写入文件失败:\n%1").arg(exportPath));
        }, Qt::QueuedConnection);
    });
}

// 对应Python: MemoryWidget._delete_session + MemoryQueryWorker._delete_session
void HermesMemoryWidget::deleteSession(const QString &sessionId)
{
    if (!m_backend || sessionId.isEmpty())
        return;
    const auto reply = QMessageBox::question(
        this, tr("确认删除"),
        tr("确定要删除选中的会话吗？此操作不可恢复。"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (reply != QMessageBox::Yes)
        return;

    HermesBackend *backend = m_backend;
    schedule([this, backend, sessionId]() {
        const QString dbPath =
            backend->profileHome() + QStringLiteral("/state.db");
        if (!backend->fileExists(dbPath)) {
            postError(tr("数据库未找到: state.db 不存在"));
            return;
        }
        backend->readSqlite(dbPath, QStringLiteral(
            "BEGIN; DELETE FROM messages WHERE session_id = '%1'; "
            "DELETE FROM sessions WHERE id = '%1'; COMMIT;").arg(sqlText(sessionId)));
        QMetaObject::invokeMethod(this, [this]() { loadSessions(); },
                                  Qt::QueuedConnection);
    });
}

// 对应Python: MemoryWidget._save_memory_file
void HermesMemoryWidget::saveMemoryFile(const QString &filename,
                                        const QString &content)
{
    if (!m_backend)
        return;
    HermesBackend *backend = m_backend;
    schedule([this, backend, filename, content]() {
        const QString path = memoryPath(backend, filename);
        const bool ok = backend->writeFile(path, content);
        QMetaObject::invokeMethod(this, [this, ok, filename, content]() {
            auto *editor = m_memoryEditors.value(filename);
            if (ok && editor && content == editor->toPlainText())
                editor->document()->setModified(false);
            if (ok)
                QMessageBox::information(this, tr("保存成功"),
                                         tr("%1 已保存").arg(filename));
            else
                QMessageBox::warning(this, tr("保存失败"),
                                     tr("保存 %1 失败").arg(filename));
        }, Qt::QueuedConnection);
    });
}

// ---------------------------------------------------------------------------
// UI-thread result handlers
// ---------------------------------------------------------------------------

// 对应Python: MemoryWidget._on_sessions_loaded
void HermesMemoryWidget::onSessionsLoaded(
    const QList<HermesBackend::SqliteRow> &sessions)
{
    const auto selected = selectedSessionId();
    m_detailBrowser->setPlaceholderText(sessions.isEmpty() ? tr("暂无会话") : tr("选择左侧会话查看详情..."));
    m_sessionTable->setRowCount(0);
    int previousRow = -1;
    for (const HermesBackend::SqliteRow &row : sessions) {
        const int idx = m_sessionTable->rowCount();
        if (selected == row.columns.value("id"))
            previousRow = idx;
        m_sessionTable->insertRow(idx);
        m_sessionTable->setItem(idx, 0, new QTableWidgetItem(
            row.columns.value(QStringLiteral("id"))));
        m_sessionTable->setItem(idx, 1, new QTableWidgetItem(
            row.columns.value(QStringLiteral("title"))));
        m_sessionTable->setItem(idx, 2, new QTableWidgetItem(
            formatSessionTime(row.columns.value(QStringLiteral("started_at")))));
        m_sessionTable->setItem(idx, 3, new QTableWidgetItem(
            row.columns.value(QStringLiteral("source"))));
        m_sessionTable->setItem(idx, 4, new QTableWidgetItem(
            row.columns.value(QStringLiteral("model"))));
        m_sessionTable->setItem(idx, 5, new QTableWidgetItem(
            row.columns.value(QStringLiteral("token_count"),
                              QStringLiteral("0"))));
        for (int col = 1; col < m_sessionTable->columnCount(); ++col)
            m_sessionTable->item(idx, col)->setToolTip(m_sessionTable->item(idx, col)->text());
    }
    if (previousRow >= 0) {
        const QSignalBlocker block(m_sessionTable);
        m_sessionTable->selectRow(previousRow);
        m_delete->setEnabled(true);
        m_export->setEnabled(true);
    } else if (!selected.isEmpty()) {
        ++m_detailRequest;
        m_detailKind = DetailKind::None;
        m_cachedMessages.clear();
        m_detailBrowser->clear();
    }
}

// 对应Python: MemoryWidget._on_messages_loaded
void HermesMemoryWidget::onMessagesLoaded(
    const QList<HermesBackend::SqliteRow> &messages)
{
    m_cachedMessages = messages;
    m_detailKind = messages.isEmpty() ? DetailKind::EmptySession : DetailKind::Messages;
    rerenderDetail();
}

void HermesMemoryWidget::onSearchResults(
    const QList<HermesBackend::SqliteRow> &messages)
{
    m_cachedMessages = messages;
    m_detailKind = DetailKind::SearchResults;
    rerenderDetail();
}

void HermesMemoryWidget::onFilesLoaded(const QHash<QString, QString> &files)
{
    for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
        QPlainTextEdit *editor = m_memoryEditors.value(it.key());
        if (editor && !editor->document()->isModified())
            editor->setPlainText(it.value());
    }
}

void HermesMemoryWidget::onError(const QString &message)
{
    qWarning() << "HermesMemoryWidget error:" << message;
    m_cachedError = message;
    m_detailKind = DetailKind::Error;
    rerenderDetail();
}

void HermesMemoryWidget::rerenderDetail()
{
    if (!m_detailBrowser)
        return;
    switch (m_detailKind) {
    case DetailKind::None:
        return;
    case DetailKind::EmptySession:
        m_detailBrowser->setHtml(
            QStringLiteral("<p style=\"color: %1;\">%2</p>")
                .arg(theme::css(theme::tokens().muted), tr("该会话暂无消息记录")));
        break;
    case DetailKind::Messages:
        m_detailBrowser->setHtml(renderMessagesHtml(m_cachedMessages));
        break;
    case DetailKind::SearchResults:
        m_detailBrowser->setHtml(renderSearchResultsHtml(m_cachedMessages));
        break;
    case DetailKind::Error:
        m_detailBrowser->setHtml(
            QStringLiteral("<p style=\"color: %1; font-weight: bold;\">%2</p>")
                .arg(theme::css(theme::tokens().danger), escapeHtml(m_cachedError)));
        break;
    }
}

QString HermesMemoryWidget::roleDisplayLabel(const QString &role)
{
    if (role == QLatin1String("user"))
        return tr("用户");
    if (role == QLatin1String("assistant"))
        return tr("助手");
    if (role == QLatin1String("tool"))
        return tr("工具");
    if (role == QLatin1String("system"))
        return tr("系统");
    return escapeHtml(role);
}

QString HermesMemoryWidget::renderSearchResultsHtml(
    const QList<HermesBackend::SqliteRow> &messages) const
{
    const theme::Tokens t = theme::tokens();
    const QString blockBg = theme::css(t.code);
    const QString mutedColor = theme::css(t.muted);

    QStringList htmlParts;
    htmlParts << QStringLiteral("<h3>%1 (%2 %3)</h3>")
                     .arg(tr("搜索结果"))
                     .arg(messages.size())
                     .arg(tr("条"));
    for (const HermesBackend::SqliteRow &row : messages) {
        const QString timeStr =
            formatMessageTime(row.columns.value(QStringLiteral("created_at")));
        const QString role = row.columns.value(QStringLiteral("role"));
        const QString sessionTitle = row.columns.value(QStringLiteral("title"));
        const QString sessionId =
            row.columns.value(QStringLiteral("session_id"));
        QString contentEscaped =
            escapeHtml(row.columns.value(QStringLiteral("content")));
        contentEscaped.replace(QLatin1Char('\n'), QLatin1String("<br>"));

        QString color;
        if (role == QLatin1String("user"))
            color = theme::css(t.info);
        else if (role == QLatin1String("assistant"))
            color = theme::css(t.success);
        else
            color = mutedColor;

        htmlParts << QStringLiteral(
            "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"8\" "
            "style=\"margin-bottom: 10px; background-color: %6; border-left: 3px solid %1;\">"
            "<tr><td>"
            "<div style=\"color: %7; font-size: 11px; margin-bottom: 2px;\">%2</div>"
            "<div style=\"color: %1; font-weight: bold;\">[%3] %4</div>"
            "<div style=\"white-space: pre-wrap;\">%5</div>"
            "</td></tr></table>")
            .arg(color,
                 tr("会话: %1 (ID: %2)")
                     .arg(escapeHtml(sessionTitle), escapeHtml(sessionId)),
                 timeStr, roleDisplayLabel(role), contentEscaped, blockBg, mutedColor);
    }
    return htmlParts.join(QString());
}

// ---------------------------------------------------------------------------
// UI events
// ---------------------------------------------------------------------------

QString HermesMemoryWidget::selectedSessionId() const
{
    const QModelIndexList rows =
        m_sessionTable->selectionModel()->selectedRows();
    if (rows.isEmpty())
        return QString();
    const QTableWidgetItem *item = m_sessionTable->item(rows.first().row(), 0);
    return item ? item->text() : QString();
}

// 对应Python: MemoryWidget._on_session_selected
void HermesMemoryWidget::onSessionSelected()
{
    const QString sessionId = selectedSessionId();
    m_delete->setEnabled(!sessionId.isEmpty());
    m_export->setEnabled(!sessionId.isEmpty());
    if (!sessionId.isEmpty()) {
        m_rightTab->setCurrentIndex(0);
        m_detailKind = DetailKind::None;
        m_detailBrowser->setPlainText(HermesAgentWidget::tr("加载中..."));
        showSessionDetail(sessionId);
    }
}

// 对应Python: MemoryWidget._on_search_clicked
void HermesMemoryWidget::onSearchClicked()
{
    const QString query = m_searchInput->text().trimmed();
    if (!query.isEmpty()) {
        const QString scope = m_searchScopeCombo->currentData().toString();
        m_rightTab->setCurrentIndex(0);
        searchMessages(query, scope, selectedSessionId());
    }
}

// 对应Python: MemoryWidget._on_refresh_clicked
void HermesMemoryWidget::onRefreshClicked()
{
    loadSessions();
    loadMemoryFiles();
}

// 对应Python: MemoryWidget._on_export_clicked
void HermesMemoryWidget::onExportClicked()
{
    const QString sessionId = selectedSessionId();
    if (sessionId.isEmpty()) {
        QMessageBox::information(this, tr("提示"), tr("请先选择一个会话"));
        return;
    }
    exportSession(sessionId);
}

// 对应Python: MemoryWidget._on_delete_clicked
void HermesMemoryWidget::onDeleteClicked()
{
    const QString sessionId = selectedSessionId();
    if (sessionId.isEmpty()) {
        QMessageBox::information(this, tr("提示"), tr("请先选择一个会话"));
        return;
    }
    deleteSession(sessionId);
}

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------

// started_at 可能为 Unix 时间戳,转为 "yyyy-MM-dd HH:mm"
QString HermesMemoryWidget::formatSessionTime(const QString &startedAt)
{
    bool ok = false;
    const double secs = startedAt.toDouble(&ok);
    if (ok && secs > 0)
        return QDateTime::fromSecsSinceEpoch(qint64(secs))
            .toString(QStringLiteral("yyyy-MM-dd HH:mm"));
    return startedAt;
}

// message created_at 时间戳转为 "HH:mm:ss"
QString HermesMemoryWidget::formatMessageTime(const QString &createdAt)
{
    bool ok = false;
    const double secs = createdAt.toDouble(&ok);
    if (ok && secs > 0)
        return QDateTime::fromSecsSinceEpoch(qint64(secs))
            .toString(QStringLiteral("HH:mm:ss"));
    return createdAt;
}

QString HermesMemoryWidget::escapeHtml(const QString &text)
{
    QString escaped = text;
    escaped.replace(QLatin1Char('&'), QLatin1String("&amp;"))
           .replace(QLatin1Char('<'), QLatin1String("&lt;"))
           .replace(QLatin1Char('>'), QLatin1String("&gt;"));
    return escaped;
}

QString HermesMemoryWidget::renderMessagesHtml(
    const QList<HermesBackend::SqliteRow> &messages) const
{
    // 仅使用 QTextBrowser 支持的 HTML/CSS 子集；切主题通过 theme::onThemeChanged 实时重绘。
    const theme::Tokens t = theme::tokens();
    const auto tint = [&t](const QColor &roleColor) {
        return theme::css(theme::mix(t.surface, roleColor, .12));
    };
    const QString userColor = theme::css(t.info);
    const QString assistantColor = theme::css(t.success);
    const QString mutedColor = theme::css(t.muted);
    const QString textColor = theme::css(t.text);
    const QString dimColor = theme::css(theme::mix(t.text, t.muted, .5));
    const QString neutralBg = theme::css(t.raised);
    const QColor purple = theme::hue(theme::Hue::Purple);
    const QString systemColor = theme::css(theme::mix(purple, t.text, .35));

    QString style = QStringLiteral(
        "<style>"
        ".msg-block { margin-bottom: 12px; padding: 10px 12px; color: %1; }"
        ".msg-header { font-weight: bold; margin-bottom: 6px; }"
        ".msg-content { white-space: pre-wrap; }"
        ".tool-hint { color: %2; font-style: italic; margin-top: 4px; }"
        "</style>")
        .arg(textColor, mutedColor);

    QStringList htmlParts;
    htmlParts << style;

    for (const HermesBackend::SqliteRow &row : messages) {
        const QString timeStr =
            formatMessageTime(row.columns.value(QStringLiteral("created_at")));
        const QString role = row.columns.value(QStringLiteral("role"));
        const QString content = row.columns.value(QStringLiteral("content"));
        const QString contentEscaped = escapeHtml(content);

        if (role == QLatin1String("user")
            || role == QLatin1String("assistant")) {
            const bool isUser = role == QLatin1String("user");
            const QString bg = tint(isUser ? t.info : t.success);
            const QString headerColor = isUser ? userColor : assistantColor;
            QString displayContent = contentEscaped;
            displayContent.replace(QLatin1Char('\n'), QLatin1String("<br>"));
            htmlParts << QStringLiteral(
                "<div class=\"msg-block\" style=\"background-color: %1; border-left: 4px solid %2;\">"
                "<div class=\"msg-header\" style=\"color: %2;\">"
                "%3 <span style=\"font-weight:normal;color:%6;\">%4</span></div>"
                "<div class=\"msg-content\">%5</div>"
                "</div>")
                .arg(bg, headerColor, roleDisplayLabel(role), timeStr,
                     displayContent, mutedColor);
        } else if (role == QLatin1String("tool")) {
            QString truncated;
            QString hint;
            if (content.size() > 500) {
                truncated = contentEscaped.left(500) + QStringLiteral("...");
                hint = QStringLiteral("<div class=\"tool-hint\">%1</div>")
                           .arg(tr("（共 %1 字符，已截断显示）").arg(content.size()));
            } else {
                truncated = contentEscaped;
            }
            truncated.replace(QLatin1Char('\n'), QLatin1String("<br>"));
            htmlParts << QStringLiteral(
                "<div class=\"msg-block\" style=\"background-color: %1; border-left: 4px solid %2; "
                "font-family: monospace; color: %2;\">"
                "<div class=\"msg-header\" style=\"color: %2;\">"
                "%3 <span style=\"font-weight:normal;\">%4</span></div>"
                "<div class=\"msg-content\">%5</div>"
                "%6"
                "</div>")
                .arg(neutralBg, mutedColor, roleDisplayLabel(role), timeStr,
                     truncated, hint);
        } else if (role == QLatin1String("system")) {
            QString displayContent = content.size() > 300
                ? contentEscaped.left(300) + QStringLiteral("...")
                : contentEscaped;
            displayContent.replace(QLatin1Char('\n'), QLatin1String("<br>"));
            htmlParts << QStringLiteral(
                "<div class=\"msg-block\" style=\"background-color: %1; border-left: 4px solid %2;\">"
                "<div class=\"msg-header\" style=\"color: %3;\">"
                "%4 <span style=\"font-weight:normal;color:%5;\">%6</span></div>"
                "<div class=\"msg-content\" style=\"color:%7;\">%8</div>"
                "</div>")
                .arg(tint(purple), theme::css(purple), systemColor,
                     roleDisplayLabel(role), mutedColor, timeStr, dimColor,
                     displayContent);
        } else {
            QString displayContent = contentEscaped.left(300);
            displayContent.replace(QLatin1Char('\n'), QLatin1String("<br>"));
            htmlParts << QStringLiteral(
                "<div class=\"msg-block\" style=\"background-color:%4;border-left:4px solid %5;\">"
                "<div class=\"msg-header\" style=\"color: %5;\">"
                "%1 <span style=\"font-weight:normal;color:%5;\">%2</span></div>"
                "<div class=\"msg-content\" style=\"color:%6;\">%3</div>"
                "</div>")
                .arg(escapeHtml(role), timeStr, displayContent, neutralBg,
                     mutedColor, dimColor);
        }
    }
    return htmlParts.join(QString());
}

} // namespace cubeshell
