// DshSessionPanel.cpp — 会话管理 Tab。见 DshSessionPanel.h 的说明。

#include "widgets/LiveUiText.h"
#include "dsh/DshSessionPanel.h"

#include "util/DesignTokens.h"
#include "util/UiIcons.h"

#include <QBrush>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QStackedLayout>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace cubeshell {

DshSessionPanel::DshSessionPanel(DshManager *manager, QWidget *parent)
    : QWidget(parent)
{
    buildUi();
    connect(manager, &DshManager::environmentDetected, this, [this](const DshManager::Environment &env) {
        m_installed = env.dshGlobalInstalled;
        m_canRun = env.canRun();
        onSelectionChanged();
    });
    // 占位标题的前景色是写在表格项上的，不会随 QSS 变；切主题时只重刷颜色，
    // 不走 refresh()（那会重新扫盘）。
    theme::onThemeChanged(this, [this]() {
        const QBrush muted(theme::tokens().muted);
        const int rows = qMin(m_table->rowCount(), int(m_sessions.size()));
        for (int i = 0; i < rows; ++i) {
            QTableWidgetItem *item = m_table->item(i, 1);
            if (item && m_sessions.at(i).title.isEmpty())
                item->setForeground(muted);
        }
    });
}

DshSessionPanel::~DshSessionPanel()
{
    for (QFuture<void> &f : m_futures)
        f.waitForFinished();
}

void DshSessionPanel::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(theme::spacing::md, theme::spacing::md,
                             theme::spacing::md, theme::spacing::md);
    root->setSpacing(8);

    // --- 顶部：摘要 + 刷新 ---
    auto *topRow = new QHBoxLayout();
    m_filter = new QLineEdit(this);
    m_filter->setObjectName("dshSessionSearch");
    m_filter->setClearButtonEnabled(true);
    m_filter->addAction(uiicon::icon(uiicon::Icon::Search), QLineEdit::LeadingPosition);
    i18n::bind(m_filter, [this] { m_filter->setPlaceholderText(tr("搜索会话")); });
    topRow->addWidget(m_filter, 1);
    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setTextFormat(Qt::PlainText);
    m_summaryLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    topRow->addWidget(m_summaryLabel);
    m_refreshBtn = i18n::text(new QPushButton(this), [] { return tr("刷新"); });
    m_refreshBtn->setObjectName("dshRefreshSessions");
    m_refreshBtn->setIcon(uiicon::icon(uiicon::Icon::Refresh));
    m_copyBtn = i18n::text(new QPushButton(this), [] { return tr("复制会话 ID"); });
    topRow->addWidget(m_copyBtn);
    topRow->addWidget(m_refreshBtn);
    root->addLayout(topRow);

    connect(m_refreshBtn, &QPushButton::clicked, this, &DshSessionPanel::refresh);
    connect(m_filter, &QLineEdit::textChanged, this, &DshSessionPanel::filterSessions);
    connect(m_copyBtn, &QPushButton::clicked, this, [this] {
        if (const auto *s = selectedSession()) QApplication::clipboard()->setText(s->id);
    });

    // --- 会话表 ---
    m_table = new QTableWidget(this);
    m_table->setColumnCount(6);
    i18n::bind(m_table, [this] {
        m_table->setHorizontalHeaderLabels({tr("会话 ID"), tr("标题"), tr("工作目录"), tr("轮次"), tr("最后修改"), tr("大小")});
    });
    QHeaderView *hh = m_table->horizontalHeader();
    hh->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    hh->setSectionResizeMode(1, QHeaderView::Stretch);          // 标题
    hh->setSectionResizeMode(2, QHeaderView::Stretch);          // 工作目录
    hh->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    hh->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    hh->setSectionResizeMode(5, QHeaderView::ResizeToContents);
    hh->setMinimumSectionSize(65);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->setVisible(false);
    m_results = new QStackedLayout;
    m_results->addWidget(m_table);
    m_empty = new QLabel(this);
    theme::setTone(m_empty, theme::Tone::Muted);
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setTextFormat(Qt::PlainText);
    m_empty->setWordWrap(true);
    m_empty->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_results->addWidget(m_empty);
    root->addLayout(m_results, 1);

    connect(m_table, &QTableWidget::itemSelectionChanged,
            this, &DshSessionPanel::onSelectionChanged);

    // --- 操作行 ---
    auto *opRow = new QHBoxLayout();
    m_profileCombo = new QComboBox(this);
    m_profileCombo->addItem("headless");
    opRow->addWidget(m_profileCombo);
    m_task = new QLineEdit(this);
    m_task->setObjectName("dshFollowUp");
    m_task->setClearButtonEnabled(true);
    i18n::bind(m_task, [this] { m_task->setPlaceholderText(tr("继续提问")); });
    opRow->addWidget(m_task, 1);
    m_resumeBtn = i18n::text(new QPushButton(this), [] { return tr("在终端恢复"); });
    theme::setVariant(m_resumeBtn, theme::Variant::Primary);
    m_deleteBtn = i18n::text(new QPushButton(this), [] { return tr("删除会话"); });
    m_deleteBtn->setIcon(uiicon::fixedIcon(uiicon::Icon::Trash, theme::tokens().onFill));
    theme::setVariant(m_deleteBtn, theme::Variant::Danger);
    opRow->addWidget(m_resumeBtn);
    opRow->addWidget(m_deleteBtn);
    root->addLayout(opRow);

    connect(m_resumeBtn, &QPushButton::clicked, this, &DshSessionPanel::onResumeClicked);
    connect(m_deleteBtn, &QPushButton::clicked, this, &DshSessionPanel::onDeleteClicked);
    connect(m_task, &QLineEdit::returnPressed, m_resumeBtn, &QPushButton::click);
    connect(m_task, &QLineEdit::textChanged, this, &DshSessionPanel::onSelectionChanged);
    connect(m_profileCombo, &QComboBox::currentTextChanged, this, &DshSessionPanel::onSelectionChanged);
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this] {
        if (m_task->isEnabled()) m_task->setFocus();
        else m_resumeBtn->click();
    });

    i18n::bind(this, [this] { filterSessions(); });
}

// 无标题时按轮次区分三种情况，避免把「没缓存」误显示成「空会话」。
QString DshSessionPanel::displayTitle(const DshManager::SessionInfo &s)
{
    if (!s.title.isEmpty())
        return s.title;
    if (s.turns < 0)
        return tr("(无元信息)");
    if (s.turns == 0)
        return tr("(空会话)");
    return tr("(未命名)");
}

// 列表里只显示 uuid 前 8 位；完整 id（含 session- 前缀）放 tooltip。
QString DshSessionPanel::shortId(const QString &id)
{
    QString s = id;
    if (s.startsWith(QStringLiteral("session-")))
        s.remove(0, int(qstrlen("session-")));
    return s.left(8);
}

QString DshSessionPanel::prettySize(qint64 bytes)
{
    if (bytes <= 0)
        return QStringLiteral("-");
    return QLocale().formattedDataSize(bytes);
}

void DshSessionPanel::refresh()
{
    for (int i = m_futures.size() - 1; i >= 0; --i) {
        if (m_futures.at(i).isFinished())
            m_futures.removeAt(i);
    }
    const quint64 gen = ++m_refreshGen;
    m_refreshBtn->setEnabled(false);
    if (m_sessions.isEmpty()) m_empty->setText(tr("正在加载…"));
    QPointer<DshSessionPanel> guard(this);
    m_futures.append(QtConcurrent::run([guard, gen]() {
        const bool hasTui = DshManager::hasTui();
        const QList<DshManager::SessionInfo> sessions = DshManager::listSessions();
        const QString dir = DshManager::sessionsDir();
        if (!guard)
            return;
        QMetaObject::invokeMethod(guard, [guard, gen, hasTui, sessions, dir]() {
            if (!guard || guard->m_refreshGen != gen)
                return;
            guard->m_refreshBtn->setEnabled(true);
            {
                const QSignalBlocker blocker(guard->m_profileCombo);
                const QString keep = guard->m_profileCombo->currentText();
                guard->m_profileCombo->clear();
                guard->m_profileCombo->addItem("headless");
                if (hasTui) guard->m_profileCombo->addItem("tui");
                guard->m_profileCombo->setCurrentText(keep);
            }
            const auto *selected = guard->selectedSession();
            const QString id = selected ? selected->id : QString();
            const QString workspace = selected ? selected->workspace : QString();
            guard->m_table->clearSelection();
            guard->m_sessions = sessions;
            const QBrush mutedBrush(theme::tokens().muted);
            guard->m_table->setRowCount(guard->m_sessions.size());
            int restoreRow = -1;
            for (int i = 0; i < guard->m_sessions.size(); ++i) {
                const DshManager::SessionInfo &s = guard->m_sessions.at(i);

                auto *idItem = new QTableWidgetItem(shortId(s.id));
                idItem->setToolTip(s.id);
                guard->m_table->setItem(i, 0, idItem);

                auto *titleItem = new QTableWidgetItem(displayTitle(s));
                if (s.title.isEmpty())
                    titleItem->setForeground(mutedBrush);
                else
                    titleItem->setToolTip(s.title);
                guard->m_table->setItem(i, 1, titleItem);

                auto *cwdItem = new QTableWidgetItem(
                    s.cwdExact ? s.cwd : tr("%1 (近似)").arg(s.cwd));
                cwdItem->setToolTip(
                    s.cwdExact ? tr("会话目录：%1").arg(s.workspace)
                               : tr("storages 缓存中无此会话，路径由目录名 %1 反解，可能不准")
                                     .arg(s.workspace));
                guard->m_table->setItem(i, 2, cwdItem);

                guard->m_table->setItem(i, 3, new QTableWidgetItem(
                    s.turns < 0 ? QStringLiteral("-") : QString::number(s.turns)));
                guard->m_table->setItem(i, 4, new QTableWidgetItem(
                    s.modified.toString(QStringLiteral("yyyy-MM-dd HH:mm"))));
                guard->m_table->setItem(i, 5, new QTableWidgetItem(prettySize(s.sizeBytes)));
                if (s.id == id && s.workspace == workspace) restoreRow = i;
            }
            guard->m_summaryLabel->setToolTip(dir);
            guard->filterSessions();
            if (restoreRow >= 0 && !guard->m_table->isRowHidden(restoreRow))
                guard->m_table->selectRow(restoreRow);
        }, Qt::QueuedConnection);
    }));
}

void DshSessionPanel::filterSessions()
{
    const QString query = m_filter->text().trimmed();
    int visible = 0;
    for (int i = 0; i < m_sessions.size(); ++i) {
        const auto &s = m_sessions.at(i);
        const bool show = query.isEmpty() || s.title.contains(query, Qt::CaseInsensitive)
            || s.id.contains(query, Qt::CaseInsensitive) || s.cwd.contains(query, Qt::CaseInsensitive);
        m_table->setRowHidden(i, !show);
        if (show) ++visible;
    }
    if (m_table->currentRow() >= 0 && m_table->isRowHidden(m_table->currentRow())) m_table->clearSelection();
    m_summaryLabel->setText(QStringLiteral("%1 / %2").arg(visible).arg(m_sessions.size()));
    m_results->setCurrentIndex(visible ? 0 : 1);
    if (!visible) {
        m_empty->setText(m_sessions.isEmpty() ? tr("暂无会话（%1）").arg(DshManager::sessionsDir())
                                              : tr("没有匹配的会话，请调整搜索条件。"));
    }
    onSelectionChanged();
}

const DshManager::SessionInfo *DshSessionPanel::selectedSession() const
{
    const int row = m_table->currentRow();
    if (row < 0 || row >= m_sessions.size() || m_table->isRowHidden(row) || m_table->selectedItems().isEmpty())
        return nullptr;
    return &m_sessions.at(row);
}

void DshSessionPanel::onSelectionChanged()
{
    const bool has = (selectedSession() != nullptr);
    const bool tui = m_profileCombo->currentText() == "tui";
    m_task->setEnabled(!tui);
    m_copyBtn->setEnabled(has);
    m_resumeBtn->setEnabled(has && m_canRun && (tui || !m_task->text().trimmed().isEmpty()));
    m_deleteBtn->setEnabled(has);
}

void DshSessionPanel::onResumeClicked()
{
    const DshManager::SessionInfo *s = selectedSession();
    if (!s)
        return;
    const QString command = DshManager::cliCommand(m_installed, m_profileCombo->currentText(),
                                                    m_task->text(), s->id);
    if (command.isEmpty()) return;
    QString cwd = s->cwdExact && QFileInfo(s->cwd).isDir() ? s->cwd : QString();
    // 空会话恢复出来是空白界面，先说清楚，免得当成恢复失败。
    if (s->turns == 0) {
        const auto btn = QMessageBox::question(
            this, tr("恢复会话"),
            tr("这条会话没有任何对话内容（0 轮），恢复后是一个空白界面。仍要继续?"));
        if (btn != QMessageBox::Yes)
            return;
    }
    if (cwd.isEmpty()) cwd = QFileDialog::getExistingDirectory(this, tr("工作目录"), QDir::homePath());
    if (!cwd.isEmpty()) emit openCliRequested(command, cwd);
}

void DshSessionPanel::onDeleteClicked()
{
    const DshManager::SessionInfo *s = selectedSession();
    if (!s)
        return;
    const QString id = s->id;
    const QString ws = s->workspace;
    const auto btn = QMessageBox::question(
        this, tr("删除会话"),
        tr("确定删除会话 %1 ?\n标题：%2\n工作目录：%3\n此操作不可恢复。")
            .arg(shortId(id), displayTitle(*s), s->cwd), QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (btn != QMessageBox::Yes)
        return;

    QString error;
    if (!DshManager::deleteSession(ws, id, &error)) {
        QMessageBox::warning(this, tr("删除会话"), error);
        return;
    }
    refresh();
}

} // namespace cubeshell
