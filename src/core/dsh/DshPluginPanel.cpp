// DshPluginPanel.cpp — 插件管理 Tab。见 DshPluginPanel.h 的说明。

#include "widgets/LiveUiText.h"
#include "dsh/DshPluginPanel.h"

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrent>

#include "util/DesignTokens.h"

namespace cubeshell {

DshPluginPanel::DshPluginPanel(DshManager *manager, QWidget *parent)
    : QWidget(parent)
    , m_manager(manager)
{
    buildUi();
    connect(m_manager, &DshManager::pluginLog, this, &DshPluginPanel::onPluginLog);
    connect(m_manager, &DshManager::pluginOpFinished,
            this, &DshPluginPanel::onPluginOpFinished);
}

DshPluginPanel::~DshPluginPanel()
{
    for (QFuture<void> &f : m_futures)
        f.waitForFinished();
}

void DshPluginPanel::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(theme::spacing::md, theme::spacing::md,
                             theme::spacing::md, theme::spacing::md);
    root->setSpacing(8);

    // --- 顶部：profile 选择 + bundles 摘要 ---
    auto *topRow = new QHBoxLayout();
    topRow->addWidget(i18n::text(new QLabel(this), [] { return tr("Profile:"); }));
    m_profileCombo = new QComboBox(this);
    m_profileCombo->setMinimumWidth(160);
    topRow->addWidget(m_profileCombo);
    topRow->addSpacing(16);
    m_bundlesLabel = new QLabel(this);
    m_bundlesLabel->setWordWrap(true);
    m_bundlesLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    topRow->addWidget(m_bundlesLabel, 1);
    m_refreshBtn = i18n::text(new QPushButton(this), [] { return tr("刷新"); });
    topRow->addWidget(m_refreshBtn);
    root->addLayout(topRow);

    connect(m_profileCombo, &QComboBox::currentIndexChanged,
            this, &DshPluginPanel::onProfileChanged);
    connect(m_refreshBtn, &QPushButton::clicked, this, &DshPluginPanel::refresh);

    // --- 已装插件表 ---
    m_table = new QTableWidget(this);
    m_table->setColumnCount(2);
    i18n::bind(m_table, [this] {
        m_table->setHorizontalHeaderLabels({tr("插件包"), tr("版本")});
    });
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->setVisible(false);
    root->addWidget(m_table, 1);

    connect(m_table, &QTableWidget::itemSelectionChanged,
            this, &DshPluginPanel::onSelectionChanged);

    // --- 安装 / 卸载 ---
    auto *opBox = new QGroupBox(this);
    i18n::bind(opBox, [opBox] { opBox->setTitle(tr("安装 / 卸载")); });
    auto *opLay = new QHBoxLayout(opBox);
    m_packageEdit = new QLineEdit(this);
    i18n::bind(m_packageEdit, [this] {
        m_packageEdit->setPlaceholderText(tr("npm 包名，例如 deepseek-harness-tui / dsh-mcp-adapter"));
    });
    opLay->addWidget(m_packageEdit, 1);
    m_installBtn = i18n::text(new QPushButton(this), [] { return tr("安装插件"); });
    theme::setVariant(m_installBtn, theme::Variant::Primary);
    m_removeBtn = i18n::text(new QPushButton(this), [] { return tr("卸载所选"); });
    theme::setVariant(m_removeBtn, theme::Variant::Danger);
    opLay->addWidget(m_installBtn);
    opLay->addWidget(m_removeBtn);
    root->addWidget(opBox);

    connect(m_installBtn, &QPushButton::clicked, this, &DshPluginPanel::onInstallClicked);
    connect(m_removeBtn, &QPushButton::clicked, this, &DshPluginPanel::onRemoveClicked);

    // --- 操作日志 ---
    auto *logBox = new QGroupBox(this);
    i18n::bind(logBox, [logBox] { logBox->setTitle(tr("操作日志")); });
    auto *logLay = new QVBoxLayout(logBox);
    m_logView = new QPlainTextEdit(this);
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(2000);
    m_logView->setMaximumHeight(160);
    logLay->addWidget(m_logView);
    root->addWidget(logBox);

    m_removeBtn->setEnabled(false);
}

QString DshPluginPanel::currentProfile() const
{
    return m_profileCombo->currentText();
}

void DshPluginPanel::refresh()
{
    // 异步扫盘列举 profile，避免阻塞 GUI 线程；通过代次丢弃过期回调。
    for (int i = m_futures.size() - 1; i >= 0; --i) {
        if (m_futures.at(i).isFinished())
            m_futures.removeAt(i);
    }
    const quint64 gen = ++m_refreshGen;
    const QString keep = currentProfile();
    m_refreshBtn->setEnabled(false);
    QPointer<DshPluginPanel> guard(this);
    m_futures.append(QtConcurrent::run([guard, gen, keep]() {
        const QStringList profiles = DshManager::listProfiles();
        const QString dir = DshManager::profilesDir();
        if (!guard)
            return;
        QMetaObject::invokeMethod(guard, [guard, gen, keep, profiles, dir]() {
            if (!guard || guard->m_refreshGen != gen)
                return;
            guard->m_refreshBtn->setEnabled(!guard->m_manager->isPluginBusy());
            {
                const QSignalBlocker blocker(guard->m_profileCombo);
                guard->m_profileCombo->clear();
                guard->m_profileCombo->addItems(profiles);
                if (!keep.isEmpty()) {
                    const int idx = guard->m_profileCombo->findText(keep);
                    if (idx >= 0)
                        guard->m_profileCombo->setCurrentIndex(idx);
                }
            }
            if (profiles.isEmpty()) {
                guard->m_bundlesLabel->setText(
                    tr("未发现任何 profile（%1）。可先安装插件创建，例如 tui。").arg(dir));
            }
            guard->reloadPlugins();
        }, Qt::QueuedConnection);
    }));
}

void DshPluginPanel::reloadPlugins()
{
    const QString profile = currentProfile();
    m_table->setRowCount(0);
    if (profile.isEmpty()) {
        m_bundlesLabel->clear();
        onSelectionChanged();
        return;
    }

    for (int i = m_futures.size() - 1; i >= 0; --i) {
        if (m_futures.at(i).isFinished())
            m_futures.removeAt(i);
    }
    const quint64 gen = ++m_pluginGen;
    QPointer<DshPluginPanel> guard(this);
    m_futures.append(QtConcurrent::run([guard, gen, profile]() {
        const QStringList bundles = DshManager::profileBundles(profile);
        const QList<DshManager::PluginInfo> plugins = DshManager::listPlugins(profile);
        if (!guard)
            return;
        QMetaObject::invokeMethod(guard, [guard, gen, bundles, plugins]() {
            if (!guard || guard->m_pluginGen != gen)
                return;
            guard->m_bundlesLabel->setText(
                bundles.isEmpty()
                    ? tr("bundles: （无）")
                    : tr("bundles: %1").arg(bundles.join(QStringLiteral(", "))));
            guard->m_table->setRowCount(plugins.size());
            for (int i = 0; i < plugins.size(); ++i) {
                guard->m_table->setItem(i, 0, new QTableWidgetItem(plugins.at(i).name));
                guard->m_table->setItem(i, 1, new QTableWidgetItem(plugins.at(i).version));
            }
            guard->onSelectionChanged();
        }, Qt::QueuedConnection);
    }));
}

void DshPluginPanel::onProfileChanged(int)
{
    reloadPlugins();
}

void DshPluginPanel::onSelectionChanged()
{
    const bool hasSel = !m_table->selectedItems().isEmpty();
    m_removeBtn->setEnabled(hasSel && !m_manager->isPluginBusy());
}

void DshPluginPanel::setBusy(bool busy)
{
    m_installBtn->setEnabled(!busy);
    m_removeBtn->setEnabled(!busy && !m_table->selectedItems().isEmpty());
    m_profileCombo->setEnabled(!busy);
    m_refreshBtn->setEnabled(!busy);
}

void DshPluginPanel::onInstallClicked()
{
    const QString profile = currentProfile();
    const QString pkg = m_packageEdit->text().trimmed();
    if (pkg.isEmpty()) {
        QMessageBox::information(this, tr("安装插件"), tr("请先填写要安装的 npm 包名。"));
        return;
    }
    if (profile.isEmpty()) {
        // 没有任何 profile 时，dsh plugin add 会顺带创建它，这里提示预期行为。
        QMessageBox::information(this, tr("安装插件"),
                                 tr("当前没有可选 profile。请在下拉框中选择，"
                                    "或先用终端执行：%1")
                                     .arg(QStringLiteral("dsh plugin --profile <name> add %1").arg(pkg)));
        return;
    }
    setBusy(true);
    m_manager->addPlugin(profile, pkg);
}

void DshPluginPanel::onRemoveClicked()
{
    const int row = m_table->currentRow();
    if (row < 0 || !m_table->item(row, 0))
        return;
    const QString pkg = m_table->item(row, 0)->text();
    const QString profile = currentProfile();
    const auto btn = QMessageBox::question(
        this, tr("卸载插件"),
        tr("确定从 profile「%1」卸载插件 %2 ?").arg(profile, pkg));
    if (btn != QMessageBox::Yes)
        return;
    setBusy(true);
    m_manager->removePlugin(profile, pkg);
}

void DshPluginPanel::onPluginLog(const QString &line)
{
    appendLog(line);
}

void DshPluginPanel::onPluginOpFinished(bool ok, const QString &message)
{
    appendLog(ok ? tr("✓ %1").arg(message) : tr("✗ %1").arg(message));
    setBusy(false);
    if (ok) {
        m_packageEdit->clear();
        refresh(); // 插件列表/新建的 profile 都可能变了
    }
}

void DshPluginPanel::appendLog(const QString &text)
{
    m_logView->appendPlainText(text);
}

} // namespace cubeshell
