// DshPluginPanel.cpp — 插件管理 Tab。见 DshPluginPanel.h 的说明。

#include "widgets/LiveUiText.h"
#include "dsh/DshPluginPanel.h"

#include <QComboBox>
#include <QCompleter>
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
#include "util/UiIcons.h"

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
    m_profileCombo->setObjectName("dshPluginProfile");
    m_profileCombo->setEditable(true);
    m_profileCombo->setInsertPolicy(QComboBox::NoInsert);
    m_profileCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_profileCombo->setCurrentText("web");
    m_profileCombo->setMinimumWidth(160);
    topRow->addWidget(m_profileCombo);
    topRow->addSpacing(16);
    m_bundlesLabel = new QLabel(this);
    m_bundlesLabel->setTextFormat(Qt::PlainText);
    m_bundlesLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_bundlesLabel->setWordWrap(true);
    m_bundlesLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    topRow->addWidget(m_bundlesLabel, 1);
    m_refreshBtn = i18n::text(new QPushButton(this), [] { return tr("刷新"); });
    m_refreshBtn->setIcon(uiicon::icon(uiicon::Icon::Refresh));
    topRow->addWidget(m_refreshBtn);
    root->addLayout(topRow);

    connect(m_profileCombo, &QComboBox::currentTextChanged, this, &DshPluginPanel::reloadPlugins);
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

    // dsh-official-bundles: on-demand agents and connectors, not bundled defaults.
    auto *opLay = new QHBoxLayout;
    m_package = new QComboBox(this);
    m_package->setEditable(true);
    m_package->setInsertPolicy(QComboBox::NoInsert);
    m_package->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const auto *name : {"feishu", "wecom", "dingtalk", "tencent-meeting", "tencent-docs",
                             "notion", "linear", "subagent-claude-code", "subagent-codex"})
        m_package->addItem(QStringLiteral("@deepseek-ai/dsh-") + name);
    m_package->setCurrentIndex(-1);
    m_package->completer()->setCompletionMode(QCompleter::PopupCompletion);
    m_package->completer()->setFilterMode(Qt::MatchContains);
    m_package->lineEdit()->setObjectName("dshPackage");
    m_package->lineEdit()->setClearButtonEnabled(true);
    m_package->lineEdit()->setPlaceholderText("@scope/package@version");
    opLay->addWidget(m_package, 1);
    m_installBtn = i18n::text(new QPushButton(this), [] { return tr("安装插件"); });
    m_installBtn->setIcon(uiicon::fixedIcon(uiicon::Icon::Download, theme::tokens().onFill));
    theme::setVariant(m_installBtn, theme::Variant::Primary);
    m_updateBtn = i18n::text(new QPushButton(this), [] { return tr("更新所选"); });
    m_updateBtn->setObjectName("dshUpdatePlugin");
    m_updateBtn->setIcon(uiicon::icon(uiicon::Icon::Refresh));
    m_removeBtn = i18n::text(new QPushButton(this), [] { return tr("卸载所选"); });
    m_removeBtn->setObjectName("dshRemovePlugin");
    m_removeBtn->setIcon(uiicon::fixedIcon(uiicon::Icon::Trash, theme::tokens().onFill));
    theme::setVariant(m_removeBtn, theme::Variant::Danger);
    opLay->addWidget(m_installBtn);
    opLay->addWidget(m_updateBtn);
    opLay->addWidget(m_removeBtn);
    root->addLayout(opLay);

    connect(m_installBtn, &QPushButton::clicked, this, &DshPluginPanel::onInstallClicked);
    connect(m_package->lineEdit(), &QLineEdit::returnPressed, m_installBtn, &QPushButton::click);
    connect(m_package, &QComboBox::currentTextChanged, this, &DshPluginPanel::onSelectionChanged);
    connect(m_updateBtn, &QPushButton::clicked, this, [this] {
        auto *item = m_table->item(m_table->currentRow(), 0);
        if (!item) return;
        setBusy(true);
        m_manager->updatePlugin(currentProfile(), item->text());
    });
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

    onSelectionChanged();
}

QString DshPluginPanel::currentProfile() const
{
    return m_profileCombo->currentText().trimmed();
}

void DshPluginPanel::selectProfile(const QString &profile)
{
    if (m_manager->isPluginBusy()) return;
    m_profileCombo->setCurrentText(profile);
    if (profile == "tui") m_package->setEditText("deepseek-harness-tui");
    m_package->setFocus();
}

void DshPluginPanel::refresh()
{
    // 异步扫盘列举 profile，避免阻塞 GUI 线程；通过代次丢弃过期回调。
    for (int i = m_futures.size() - 1; i >= 0; --i) {
        if (m_futures.at(i).isFinished())
            m_futures.removeAt(i);
    }
    const quint64 gen = ++m_refreshGen;
    m_refreshBtn->setEnabled(false);
    QPointer<DshPluginPanel> guard(this);
    m_futures.append(QtConcurrent::run([guard, gen]() {
        const QStringList profiles = DshManager::availableProfiles();
        if (!guard)
            return;
        QMetaObject::invokeMethod(guard, [guard, gen, profiles]() {
            if (!guard || guard->m_refreshGen != gen)
                return;
            guard->m_refreshBtn->setEnabled(!guard->m_manager->isPluginBusy());
            {
                const auto keep = guard->currentProfile();
                const QSignalBlocker blocker(guard->m_profileCombo);
                guard->m_profileCombo->clear();
                guard->m_profileCombo->addItems(profiles);
                guard->m_profileCombo->setCurrentText(keep);
            }
            guard->reloadPlugins();
        }, Qt::QueuedConnection);
    }));
}

void DshPluginPanel::reloadPlugins()
{
    const quint64 gen = ++m_pluginGen;
    const QString profile = currentProfile();
    m_table->setRowCount(0);
    onSelectionChanged();
    if (!DshManager::validProfile(profile)) {
        m_bundlesLabel->clear();
        return;
    }

    for (int i = m_futures.size() - 1; i >= 0; --i) {
        if (m_futures.at(i).isFinished())
            m_futures.removeAt(i);
    }
    m_bundlesLabel->clear();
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

void DshPluginPanel::onSelectionChanged()
{
    m_installBtn->setEnabled(!m_manager->isPluginBusy() && !currentProfile().isEmpty()
                            && !m_package->currentText().trimmed().isEmpty());
    const bool hasSel = !m_table->selectedItems().isEmpty();
    m_updateBtn->setEnabled(hasSel && !m_manager->isPluginBusy());
    m_removeBtn->setEnabled(hasSel && !m_manager->isPluginBusy());
}

void DshPluginPanel::setBusy(bool busy)
{
    m_package->setEnabled(!busy);
    m_table->setEnabled(!busy);
    m_installBtn->setEnabled(false);
    m_updateBtn->setEnabled(false);
    m_removeBtn->setEnabled(false);
    m_profileCombo->setEnabled(!busy);
    m_refreshBtn->setEnabled(!busy);
    if (!busy) onSelectionChanged();
}

void DshPluginPanel::onInstallClicked()
{
    const QString profile = currentProfile();
    const QString pkg = m_package->currentText().trimmed();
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
        tr("确定从 profile「%1」卸载插件 %2 ?").arg(profile, pkg),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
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
        m_package->setCurrentIndex(-1);
        m_package->clearEditText();
        refresh(); // 插件列表/新建的 profile 都可能变了
    }
}

void DshPluginPanel::appendLog(const QString &text)
{
    m_logView->appendPlainText(text);
}

} // namespace cubeshell
