#include "codex/CodexSessionPanel.h"

#include "codex/CodexClient.h"
#include "codex/CodexSessionHistory.h"
#include "claude_code/SessionDetailPanel.h"
#include "claude_code/SessionTimelineView.h"
#include "util/DesignTokens.h"
#include "util/UiIcons.h"
#include "widgets/FlowLayout.h"
#include "widgets/LiveUiText.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QEvent>
#include <QHeaderView>
#include <QJsonArray>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QResizeEvent>
#include <QSet>
#include <QShortcut>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTextDocument>
#include <QVBoxLayout>

namespace cubeshell {
namespace {
constexpr int ModelRole = Qt::UserRole + 1;
}

CodexSessionPanel::CodexSessionPanel(const CodexClient *client, QWidget *parent)
    : QWidget(parent), m_client(client)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_stack = new QStackedWidget(this);
    layout->addWidget(m_stack);
    m_list = new QWidget(m_stack);
    m_stack->addWidget(m_list);
    m_detail = new SessionDetailPanel(m_stack);
    m_stack->addWidget(m_detail);
    auto *root = new QVBoxLayout(m_list);
    auto *top = new QHBoxLayout;
    m_filter = new QLineEdit(this);
    m_filter->setObjectName("codexSessionSearch");
    m_filter->setClearButtonEnabled(true);
    m_filter->addAction(uiicon::icon(uiicon::Icon::Search), QLineEdit::LeadingPosition);
    i18n::bind(m_filter, [this] { m_filter->setPlaceholderText(tr("搜索已加载的会话")); });
    top->addWidget(m_filter, 1);
    m_archived = i18n::text(new QCheckBox(this), [] { return tr("已归档"); });
    m_refresh = i18n::text(new QPushButton(this), [] { return tr("刷新"); });
    m_refresh->setIcon(uiicon::icon(uiicon::Icon::Refresh));
    top->addWidget(m_archived);
    top->addWidget(m_refresh);
    root->addLayout(top);

    m_table = new QTableWidget(0, 4, this);
    m_table->setObjectName("codexSessions");
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    m_table->setItemDelegate(new SessionListDelegate(m_table));
    // 标题列由委托绘制两行文本，使用固定行高避免 ResizeToContents 在布局/字体变化
    // 期间短暂采用单行高度，导致文字从当前行上下溢出到相邻行。
    m_table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    updateTableMetrics();
    m_table->setShowGrid(false);
    m_table->setMouseTracking(true);
    m_table->setTextElideMode(Qt::ElideMiddle);
    m_table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_table->setWordWrap(false);
    auto *header = m_table->horizontalHeader();
    header->setSectionResizeMode(0, QHeaderView::Stretch);
    header->setSectionResizeMode(1, QHeaderView::Stretch);
    header->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    header->resizeSection(3, 150);
    header->setMinimumSectionSize(70);
    root->addWidget(m_table, 1);
    m_summary = new QLabel(this);
    m_summary->setTextFormat(Qt::PlainText);
    m_summary->setWordWrap(true);
    root->addWidget(m_summary);

    auto *actions = new FlowLayout;
    m_view = i18n::text(new QPushButton(m_list), [] { return tr("查看详情"); });
    m_view->setObjectName("codexViewSession");
    theme::setVariant(m_view, theme::Variant::Primary);
    m_resume = i18n::text(new QPushButton(this), [] { return tr("在终端恢复"); });
    m_resume->setObjectName("codexResume");
    m_fork = new QPushButton("codex fork", this);
    m_copy = i18n::text(new QPushButton(this), [] { return tr("复制会话 ID"); });
    m_archive = new QPushButton(this);
    m_archive->setObjectName("codexArchive");
    m_more = i18n::text(new QPushButton(this), [] { return tr("加载更多"); });
    m_more->setObjectName("codexMore");
    for (auto *button : {m_view, m_resume, m_fork, m_copy, m_archive, m_more}) actions->addWidget(button);
    root->addLayout(actions);

    connect(m_refresh, &QPushButton::clicked, this, &CodexSessionPanel::refresh);
    connect(m_archived, &QCheckBox::toggled, this, &CodexSessionPanel::refresh);
    connect(m_filter, &QLineEdit::textChanged, this, &CodexSessionPanel::filterRows);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &CodexSessionPanel::updateActions);
    connect(m_table, &QTableWidget::cellDoubleClicked, this, &CodexSessionPanel::showDetail);
    connect(m_view, &QPushButton::clicked, this, [this] { showDetail(m_table->currentRow()); });
    for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto *view = new QShortcut(QKeySequence(key), m_table);
        view->setContext(Qt::WidgetShortcut);
        connect(view, &QShortcut::activated, m_view, &QPushButton::click);
    }
    auto *find = new QShortcut(QKeySequence::Find, this);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find, &QShortcut::activated, this, [this] {
        if (m_stack->currentWidget() == m_detail) m_detail->focusSearch();
        else { m_filter->setFocus(); m_filter->selectAll(); }
    });
    auto *resume = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
    resume->setContext(Qt::WidgetWithChildrenShortcut);
    connect(resume, &QShortcut::activated, this, [this] { openSession(false); });
    connect(m_detail, &SessionDetailPanel::backRequested, this, &CodexSessionPanel::showList);
    connect(m_detail, &SessionDetailPanel::navigateRequested, this, [this](int delta) {
        showDetail(adjacentRow(delta));
    });
    connect(m_detail, &SessionDetailPanel::refreshRequested, this, [this] { showDetail(m_table->currentRow()); });
    connect(m_detail, &SessionDetailPanel::resumeRequested, this, [this](const ClaudeSessionInfo &session) {
        if (session.sessionId == selectedId()) openSession(false);
    });
    connect(m_resume, &QPushButton::clicked, this, [this] { openSession(false); });
    connect(m_fork, &QPushButton::clicked, this, [this] { openSession(true); });
    connect(m_copy, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(selectedId());
    });
    connect(m_more, &QPushButton::clicked, this, [this] { loadPage(m_cursor); });
    connect(m_archive, &QPushButton::clicked, this, &CodexSessionPanel::toggleArchive);
    i18n::bind(this, [this] {
        m_table->setHorizontalHeaderLabels({tr("标题"), tr("工作目录"), tr("最后修改"), tr("会话 ID")});
        filterRows();
    });
}

void CodexSessionPanel::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::ApplicationFontChange
        || event->type() == QEvent::StyleChange)
        updateTableMetrics();
}

void CodexSessionPanel::updateTableMetrics()
{
    if (!m_table) return;
    const int height = SessionListDelegate::rowHeight(m_table->font());
    m_table->verticalHeader()->setDefaultSectionSize(height);
    for (int row = 0; row < m_table->rowCount(); ++row)
        m_table->setRowHeight(row, height);
}

void CodexSessionPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // 窄窗口为标题和摘要保留空间，隐藏列仍可搜索，ID 始终可以复制。
    m_table->setColumnHidden(3, width() < 900);
    m_table->setColumnHidden(1, width() < 640);
}

void CodexSessionPanel::showList()
{
    m_stack->setCurrentWidget(m_list);
    m_detail->reset();
    m_table->setFocus();
}

int CodexSessionPanel::adjacentRow(int delta) const
{
    if (delta != -1 && delta != 1) return -1;
    for (int row = m_table->currentRow() + delta; row >= 0 && row < m_table->rowCount(); row += delta)
        if (!m_table->isRowHidden(row) && CodexClient::validThreadId(m_table->item(row, 3)->text())) return row;
    return -1;
}

void CodexSessionPanel::showDetail(int row)
{
    if (m_busy || row < 0 || row >= m_table->rowCount() || m_table->isRowHidden(row)) return;
    const auto *title = m_table->item(row, 0);
    const auto session = title->data(Qt::UserRole).value<ClaudeSessionInfo>();
    if (!CodexClient::validThreadId(session.sessionId)) return;
    const auto model = title->data(ModelRole).toString();
    m_table->selectRow(row);
    m_detail->setNavigationEnabled(adjacentRow(-1) >= 0, adjacentRow(1) >= 0);
    m_stack->setCurrentWidget(m_detail);
    m_detail->openSession(session, [client = *m_client, session, model](const QString &cursor,
                                                                       const ClaudeSessionSnapshot &previous) {
        return codexhistory::readPage(client, session, model, cursor, previous);
    }, !m_archived->isChecked());
    m_detail->timeline()->setFocus();
}

void CodexSessionPanel::reset()
{
    ++m_generation;
    m_busy = false;
    showList();
    m_table->setRowCount(0);
    m_cursor.clear();
    m_error.clear();
    filterRows();
}

void CodexSessionPanel::refresh()
{
    if (m_busy || m_stack->currentWidget() == m_detail) return;
    m_cursor.clear();
    m_table->setRowCount(0);
    loadPage({});
}

void CodexSessionPanel::loadPage(const QString &cursor)
{
    if (m_busy) return;
    m_busy = true;
    m_error.clear();
    filterRows();
    // 使用当前账号可见的顶层会话。不同模型提供商的本机历史共用一个列表。
    QJsonObject params{{"limit", 50}, {"sortKey", "updated_at"}, {"modelProviders", QJsonArray{}},
                       {"currentAccountOnly", true},
                       {"sourceKinds", QJsonArray{"cli", "vscode", "appServer", "exec"}},
                       {"archived", m_archived->isChecked()}};
    if (!cursor.isEmpty()) params.insert("cursor", cursor);
    m_client->request(this, "thread/list", params, [this, generation = m_generation](const auto &reply) {
        if (generation != m_generation) return;
        m_busy = false;
        m_error = reply.error;
        if (reply.ok()) {
            // 游标由服务端定义，翻页期间会话可能被其他客户端更新，按 ID 去重。
            m_cursor = reply.result["nextCursor"].toString();
            QSet<QString> known;
            for (int row = 0; row < m_table->rowCount(); ++row)
                known.insert(m_table->item(row, 3)->text());
            for (const auto &value : reply.result["data"].toArray()) {
                const auto thread = value.toObject();
                const auto id = thread["id"].toString();
                if (id.isEmpty() || known.contains(id)) continue;
                known.insert(id);
                const auto preview = thread["preview"].toString().simplified();
                const auto name = thread["name"].toString().trimmed();
                const auto updated = thread["updatedAt"].isDouble()
                    ? QDateTime::fromSecsSinceEpoch(thread["updatedAt"].toInteger()) : QDateTime();
                ClaudeSessionInfo session;
                session.sessionId = id;
                session.cwd = thread["cwd"].toString();
                session.firstMessage = preview;
                session.name = name.isEmpty() ? sessionui::messagePreview(preview.left(600)) : name;
                if (session.name.isEmpty()) session.name = id;
                session.startedAtMs = QDateTime::fromSecsSinceEpoch(thread["createdAt"].toInteger()).toMSecsSinceEpoch();
                session.updatedAtMs = updated.isValid() ? updated.toMSecsSinceEpoch() : 0;
                const auto model = thread["model"].toString();
                const auto summary = name.isEmpty() || preview == name ? QString() : sessionui::messagePreview(preview.left(600));
                const QStringList cells{session.name, session.cwd, updated.toString("yyyy-MM-dd HH:mm"), id};
                const int row = m_table->rowCount();
                m_table->insertRow(row);
                for (int col = 0; col < cells.size(); ++col) {
                    auto *item = new QTableWidgetItem(cells[col]);
                    item->setToolTip(Qt::convertFromPlainText(col == 0 && !preview.isEmpty()
                                                            ? preview : cells[col]));
                    m_table->setItem(row, col, item);
                }
                auto *title = m_table->item(row, 0);
                title->setData(Qt::UserRole, QVariant::fromValue(session));
                title->setData(ModelRole, model);
                title->setData(SessionListDelegate::DetailRole,
                               !summary.isEmpty() ? summary : !model.isEmpty() ? model : session.cwd);
            }
            updateTableMetrics();
        }
        filterRows();
    });
}

void CodexSessionPanel::filterRows()
{
    const auto query = m_filter->text().trimmed();
    int count = 0;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const auto *title = m_table->item(row, 0);
        const bool match = ClaudeSessionData::matches(title->data(Qt::UserRole).value<ClaudeSessionInfo>(), query);
        if (!match && m_table->currentRow() == row) m_table->clearSelection();
        m_table->setRowHidden(row, !match);
        if (match) ++count;
    }
    theme::setTone(m_summary, m_error.isEmpty() ? theme::Tone::Muted : theme::Tone::Warning);
    if (m_busy) m_summary->setText(tr("正在加载…"));
    else if (!m_error.isEmpty()) m_summary->setText(m_error);
    else if (!count && !query.isEmpty()) m_summary->setText(tr("没有匹配的会话，请调整搜索条件。"));
    else m_summary->setText(tr("%1 个会话").arg(count));
    updateActions();
}

QString CodexSessionPanel::selectedId() const
{
    const int row = m_table->currentRow();
    if (row < 0 || m_table->isRowHidden(row) || !m_table->item(row, 3)
        || !m_table->item(row, 0)->isSelected()) return {};
    return m_table->item(row, 3)->text();
}

void CodexSessionPanel::updateActions()
{
    const auto id = selectedId();
    const bool valid = !m_busy && CodexClient::validThreadId(id);
    const bool archived = m_archived->isChecked();
    m_view->setEnabled(valid);
    m_resume->setEnabled(valid && !archived);
    m_fork->setEnabled(valid && !archived);
    m_archive->setText(archived ? tr("取消归档") : tr("归档"));
    m_archive->setEnabled(valid);
    m_copy->setEnabled(!id.isEmpty());
    m_refresh->setEnabled(!m_busy);
    m_archived->setEnabled(!m_busy);
    m_more->setEnabled(!m_busy && !m_cursor.isEmpty());
}

void CodexSessionPanel::openSession(bool fork)
{
    const auto id = selectedId();
    if (m_busy || m_archived->isChecked() || !CodexClient::validThreadId(id)) return;
    emit openRequested({fork ? "fork" : "resume", id}, m_table->item(m_table->currentRow(), 1)->text());
}

void CodexSessionPanel::toggleArchive()
{
    const auto id = selectedId();
    if (m_busy || !CodexClient::validThreadId(id)) return;
    const bool archived = m_archived->isChecked();
    if (!archived && QMessageBox::question(this, tr("归档"), tr("归档此会话及其子会话？"),
                                           QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
                         != QMessageBox::Yes) return;
    m_busy = true;
    filterRows();
    m_client->request(this, archived ? "thread/unarchive" : "thread/archive", {{"threadId", id}},
                      [this, generation = m_generation](const auto &reply) {
        if (generation != m_generation) return;
        m_busy = false;
        m_error = reply.error;
        if (reply.ok()) refresh();
        else filterRows();
    });
}

} // namespace cubeshell
