#include "widgets/LiveUiText.h"
#include "sftp_transfer_panel.h"

#include <QFileInfo>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <utility>

namespace cubeshell {

SftpTransferPanel::SftpTransferPanel(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 2, 0, 0);
    layout->setSpacing(2);
    auto *row = new QHBoxLayout;
    m_bar = new QProgressBar(this);
    m_bar->setRange(0, 100);
    m_bar->setMinimumWidth(0);
    m_bar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    m_bar->installEventFilter(this);
    row->addWidget(m_bar, 1);
    m_details = new QToolButton(this);
    m_details->setObjectName(QStringLiteral("sftpTransferDetailsToggle"));
    m_details->setCheckable(true);
    m_details->setAutoRaise(true);
    m_details->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_details->setArrowType(Qt::RightArrow);
    i18n::bind(m_details, [this] { m_details->setText(tr("传输详情")); });
    row->addWidget(m_details);
    m_cancel = new QToolButton(this);
    i18n::bind(m_cancel, [this] {
        m_cancel->setText(tr("取消"));
        m_cancel->setToolTip(tr("取消本会话的在传及排队任务，已传部分保留"));
    });
    row->addWidget(m_cancel);
    layout->addLayout(row);
    m_summary = new QLabel(this);
    m_summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(m_summary);

    m_drawer = new QWidget(this);
    m_drawer->setObjectName(QStringLiteral("sftpTransferDrawer"));
    auto *body = new QVBoxLayout(m_drawer);
    body->setContentsMargins(0, 4, 0, 2);
    body->setSpacing(4);
    m_list = new QTreeWidget(m_drawer);
    m_list->setObjectName(QStringLiteral("sftpTransferList"));
    i18n::bind(m_list, [this] {
        m_list->setHeaderLabels({tr("文件"), tr("方向"), tr("状态"), tr("已传 / 总量"), tr("错误原因")});
    });
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_list->setMinimumHeight(96);
    m_list->setMaximumHeight(180);
    m_list->header()->setStretchLastSection(false);
    m_list->setColumnWidth(0, 140);
    m_list->setColumnWidth(1, 65);
    m_list->setColumnWidth(2, 85);
    m_list->setColumnWidth(3, 150);
    m_list->setColumnWidth(4, 200);
    m_list->header()->moveSection(2, 1); // File and status stay visible in a narrow sidebar.
    body->addWidget(m_list, 1);
    auto *actions = new QGridLayout;
    m_retrySelected = i18n::text(new QPushButton(m_drawer), [] { return tr("重试选中项"); });
    m_retryAll = i18n::text(new QPushButton(m_drawer), [] { return tr("重试全部失败项"); });
    m_clear = i18n::text(new QPushButton(m_drawer), [] { return tr("清除记录"); });
    actions->addWidget(m_retrySelected, 0, 0);
    actions->addWidget(m_clear, 0, 1);
    actions->addWidget(m_retryAll, 1, 0, 1, 2);
    body->addLayout(actions);
    layout->addWidget(m_drawer);
    m_drawer->hide();
    connect(m_retrySelected, &QPushButton::clicked, this, [this] { retry(true); });
    connect(m_retryAll, &QPushButton::clicked, this, [this] { retry(false); });
    connect(m_clear, &QPushButton::clicked, this, [this] { if (!m_pending) reset(); });
    connect(m_details, &QToolButton::toggled, this, [this](bool expanded) {
        m_details->setArrowType(expanded ? Qt::DownArrow : Qt::RightArrow);
        m_drawer->setVisible(expanded);
        render();
    });
    connect(m_cancel, &QToolButton::clicked, this, [this] {
        if (!m_pending || m_cancelling) return;
        m_cancelling = true;
        m_cancel->setEnabled(false);
        emit cancelRequested();
        render();
    });
    m_timer = new QTimer(this);
    m_timer->setInterval(350); // 多流按块上报，控件绘制与测速按时钟合并。
    connect(m_timer, &QTimer::timeout, this, &SftpTransferPanel::render);
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, [this] {
        bool available = false;
        for (auto *item : m_list->selectedItems()) {
            const int id = m_list->indexOfTopLevelItem(item);
            available |= id >= 0 && id < m_tasks.size() && m_tasks[id].retryable();
        }
        m_retrySelected->setEnabled(available && !m_cancelling);
    });
    i18n::bind(this, [this] {
        for (int i = 0; i < m_tasks.size(); ++i)
            m_dirty.insert(i);
        if (!m_batchIds.isEmpty())
            render();
    });
    hide();
}

void SftpTransferPanel::reset()
{
    m_timer->stop();
    m_details->setChecked(false);
    m_list->clear();
    m_tasks.clear();
    m_batchIds.clear();
    m_dirty.clear();
    m_pending = m_batch = 0;
    m_cancelling = false;
    hide();
}

int SftpTransferPanel::add(Kind kind, const QString &local, const QString &remote, qint64 size,
                           bool temporaryExport, std::shared_ptr<QTemporaryDir> sourceLease)
{
    const int id = m_tasks.size();
    m_tasks.append(Task{kind, local, remote, size, 0, Queued, {}, 0, temporaryExport, std::move(sourceLease)});
    enlist(id);
    return id;
}

void SftpTransferPanel::enlist(int id)
{
    Task &t = m_tasks[id];
    if (!m_pending) {
        if (!m_batch || t.batch != m_batch) {
            ++m_batch;
            m_batchIds.clear();
        }
        m_wireBytes = 0;
        m_clock.start();
        m_samples.clear();
        m_samples.enqueue({0, 0});
        m_timer->start();
    }
    if (t.batch != m_batch) {
        m_batchIds.append(id);
        t.batch = m_batch;
    }
    ++m_pending;
    m_dirty.insert(id);
    show();
}

bool SftpTransferPanel::requeue(int id)
{
    if (id < 0 || id >= m_tasks.size() || !m_tasks[id].retryable() || m_cancelling)
        return false;
    auto &t = m_tasks[id];
    t.state = Queued;
    t.done = 0;
    t.error.clear();
    enlist(id);
    return true;
}

void SftpTransferPanel::started(int id, qint64 offset, qint64 size)
{
    auto &t = m_tasks[id];
    if (t.state != Queued && t.state != Running) return;
    t.state = Running;
    t.total = size;
    t.done = qBound<qint64>(0, offset, qMax<qint64>(0, size));
    m_dirty.insert(id);
}

void SftpTransferPanel::progress(int id, qint64 done, qint64 size)
{
    auto &t = m_tasks[id];
    if (t.state != Running) return;
    t.total = size;
    // 多流信号可能乱序。断点基线由 started 单独设置，不计入本轮网速。
    const qint64 next = qMax(t.done, qMin(done, size));
    m_wireBytes += next - t.done;
    t.done = next;
    m_dirty.insert(id);
}

void SftpTransferPanel::finish(int id, State state, const QString &error)
{
    auto &t = m_tasks[id];
    if (t.state != Running && t.state != Queued) return;
    t.state = state;
    if (state == Succeeded) t.done = qMax<qint64>(0, t.total);
    t.error = error;
    m_dirty.insert(id);
    if (state == Succeeded) t.sourceLease.reset();
    if (--m_pending == 0) m_cancelling = false;
    emit taskFinished(id);
}

void SftpTransferPanel::retry(bool selectedOnly)
{
    if (m_cancelling) return;
    QList<int> ids;
    if (selectedOnly) {
        for (auto *item : m_list->selectedItems()) {
            const int id = m_list->indexOfTopLevelItem(item);
            if (m_tasks[id].retryable()) ids.append(id);
        }
    } else {
        for (int i = 0; i < m_tasks.size(); ++i)
            if (m_tasks[i].state == Failed && m_tasks[i].retryable()) ids.append(i);
    }
    if (!ids.isEmpty()) emit retryRequested(ids);
}

void SftpTransferPanel::updateProgressFormat()
{
    if (m_progressFormat.isEmpty()) return;
    QString widest = m_progressFormat;
    widest.replace(QStringLiteral("%p%"), QStringLiteral("100%"));
    m_bar->setFormat(m_bar->fontMetrics().horizontalAdvance(widest) + 12 <= m_bar->width()
                         ? m_progressFormat : QStringLiteral("%p%"));
}

bool SftpTransferPanel::eventFilter(QObject *object, QEvent *event)
{
    if (object == m_bar && (event->type() == QEvent::Resize || event->type() == QEvent::FontChange))
        updateProgressFormat();
    return QWidget::eventFilter(object, event);
}

void SftpTransferPanel::render()
{
    if (m_tasks.isEmpty()) return;
    qint64 done = 0, total = 0, remaining = 0;
    int success = 0, failed = 0, cancelled = 0;
    bool unknown = false;
    for (int id : m_batchIds) {
        const auto &t = m_tasks[id];
        total += qMax<qint64>(0, t.total);
        done += t.done;
        success += t.state == Succeeded;
        failed += t.state == Failed;
        cancelled += t.state == Cancelled;
        if (t.state == Running || t.state == Queued) {
            unknown |= t.kind == Scan || t.total < 0;
            remaining += qMax<qint64>(0, t.total - t.done);
        }
    }
    const auto bytes = [](qint64 n) { return QLocale().formattedDataSize(n, 1); };
    const int percent = total ? int(100.0 * done / total) : (success == m_batchIds.size() ? 100 : 0);
    m_bar->setRange(0, unknown ? 0 : 100);
    m_bar->setValue(percent);
    m_progressFormat = tr("%p% · %1/%2 项完成").arg(success).arg(m_batchIds.size());
    updateProgressFormat();
    QString progressText = m_progressFormat;
    progressText.replace(QStringLiteral("%p%"), QString::number(percent) + QLatin1Char('%'));
    m_bar->setToolTip(progressText + QLatin1Char('\n') + tr("已传 %1 / %2").arg(bytes(done), bytes(total)));
    const qint64 now = m_clock.elapsed();
    if (now > m_samples.back().first) m_samples.enqueue({now, m_wireBytes});
    while (m_samples.size() > 1 && m_samples[1].first <= now - 4000) m_samples.dequeue();
    const auto first = m_samples.front();
    const qint64 rate = now > first.first ? qint64(1000.0 * (m_wireBytes - first.second) / (now - first.first)) : 0;
    QString eta = QStringLiteral("—");
    if (rate && remaining > 0 && !unknown) {
        const qint64 sec = qint64(std::ceil(double(remaining) / rate));
        eta = sec < 60 ? tr("%1 秒").arg(sec) : tr("%1 分 %2 秒").arg(sec / 60).arg(sec % 60);
    }
    m_summary->setText(m_cancelling ? tr("正在取消…") : m_pending
        ? tr("速度 %1/s · 剩余 %2").arg(bytes(rate), eta)
        : tr("完成 %1 · 失败 %2 · 已取消 %3").arg(success).arg(failed).arg(cancelled));
    m_summary->setToolTip(m_summary->text());
    m_cancel->setVisible(m_pending > 0);
    m_cancel->setEnabled(!m_cancelling);
    m_clear->setEnabled(!m_pending);
    if (m_details->isChecked()) {
        const QStringList kinds{tr("上传"), tr("下载"), tr("扫描目录"), tr("创建文件夹")};
        const QStringList states{tr("排队中"), tr("进行中"), tr("已完成"), tr("失败"), tr("已取消")};
        while (m_list->topLevelItemCount() < m_tasks.size()) {
            int id = m_list->topLevelItemCount();
            const auto &t = m_tasks[id];
            auto *item = new QTreeWidgetItem(m_list, {QFileInfo(t.remote).fileName(), kinds[t.kind]});
            item->setToolTip(0, tr("本地：%1\n远端：%2").arg(t.local, t.remote));
        }
        for (int id : std::as_const(m_dirty)) {
            const auto &t = m_tasks[id];
            auto *item = m_list->topLevelItem(id);
            item->setText(1, kinds[t.kind]);
            item->setText(2, states[t.state]);
            QString amount = tr("%1 / %2").arg(bytes(t.done), t.total < 0 ? QStringLiteral("—") : bytes(t.total));
            if (t.total > 0)
                amount += QStringLiteral(" (%1%)").arg(int(100.0 * t.done / t.total));
            item->setText(3, t.kind == Scan ? QStringLiteral("—") : amount);
            item->setToolTip(3, item->text(3));
            item->setText(4, t.error);
            item->setToolTip(4, t.error);
            item->setToolTip(0, tr("本地：%1\n远端：%2").arg(t.local, t.remote)
                + QLatin1Char('\n') + states[t.state] + QStringLiteral(" · ") + amount
                + (t.error.isEmpty() ? QString() : QLatin1Char('\n') + t.error));
        }
        m_dirty.clear();
        bool selected = false;
        for (auto *item : m_list->selectedItems()) selected |= m_tasks[m_list->indexOfTopLevelItem(item)].retryable();
        m_retrySelected->setEnabled(!m_cancelling && selected);
        m_retryAll->setEnabled(!m_cancelling && std::any_of(m_tasks.cbegin(), m_tasks.cend(), [](const Task &t) { return t.state == Failed && t.retryable(); }));
    }
    if (!m_pending) m_timer->stop();
}

} // namespace cubeshell
