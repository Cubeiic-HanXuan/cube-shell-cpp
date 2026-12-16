#include "dsh/DshSettingsPanel.h"

#include "dsh/DshManager.h"
#include "hermes/HermesHighlighters.h"
#include "util/DesignTokens.h"
#include "util/UiIcons.h"
#include "widgets/LiveUiText.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QTextBlock>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace cubeshell {

DshSettingsPanel::DshSettingsPanel(QWidget *parent) : QWidget(parent)
{
    auto *root = new QVBoxLayout(this);
    auto *tools = new QHBoxLayout;
    tools->addWidget(i18n::text(new QLabel(this), [] { return tr("作用域："); }));
    m_profile = new QComboBox(this);
    m_profile->setObjectName("dshConfigProfile");
    tools->addWidget(m_profile);
    m_path = new QLabel(this);
    m_path->setTextFormat(Qt::PlainText);
    m_path->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_path->setWordWrap(true);
    m_path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    theme::setTone(m_path, theme::Tone::Muted);
    tools->addWidget(m_path, 1);
    root->addLayout(tools);

    auto *row = new QHBoxLayout;
    m_summary = new QLabel(this);
    m_summary->setWordWrap(true);
    m_summary->setTextFormat(Qt::PlainText);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    row->addWidget(m_summary, 1);
    m_model = i18n::text(new QPushButton(this), [] { return tr("默认模型"); });
    m_model->setObjectName("dshEditModel");
    m_model->setIcon(uiicon::icon(uiicon::Icon::Edit));
    row->addWidget(m_model);
    root->addLayout(row);

    m_editor = new QPlainTextEdit(this);
    m_editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_editor->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_editor->setAccessibleName("cordis.patch.yml");
    m_editor->setEnabled(false);
    new YamlHighlighter(m_editor->document());
    root->addWidget(m_editor, 1);

    auto *actions = new QHBoxLayout;
    auto *priority = i18n::text(new QLabel(this), [] { return tr("全局设置优先于 Profile 设置。"); });
    priority->setWordWrap(true);
    theme::setTone(priority, theme::Tone::Muted);
    actions->addWidget(priority, 1);
    m_reload = i18n::text(new QPushButton(this), [] { return tr("重新载入"); });
    m_reload->setIcon(uiicon::icon(uiicon::Icon::Refresh));
    m_save = i18n::text(new QPushButton(this), [] { return tr("保存"); });
    m_save->setObjectName("dshSavePatch");
    theme::setVariant(m_save, theme::Variant::Primary);
    m_save->setEnabled(false);
    actions->addWidget(m_reload);
    actions->addWidget(m_save);
    root->addLayout(actions);

    m_delay = new QTimer(this);
    m_delay->setSingleShot(true);
    connect(m_delay, &QTimer::timeout, this, &DshSettingsPanel::updateSummary);
    connect(m_editor, &QPlainTextEdit::textChanged, this, [this] { m_delay->start(200); });
    connect(m_editor->document(), &QTextDocument::modificationChanged, this, [this](bool modified) {
        m_save->setEnabled(modified && m_editor->isEnabled());
        m_path->setText((modified ? "* " : "") + m_config.path);
    });
    connect(m_profile, &QComboBox::currentIndexChanged, this, [this] {
        if (confirmChanges()) load(m_profile->currentData().toString());
        else {
            QSignalBlocker block(m_profile);
            m_profile->setCurrentIndex(m_profile->findData(m_config.profile));
        }
    });
    connect(m_reload, &QPushButton::clicked, this, [this] {
        if (!hasChanges() || QMessageBox::question(this, tr("重新载入"),
                tr("当前有未保存的修改，重新载入会丢弃它们。继续?"),
                QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard)
            load(m_profile->currentData().toString());
    });
    connect(m_model, &QPushButton::clicked, this, &DshSettingsPanel::editModel);
    connect(m_save, &QPushButton::clicked, this, &DshSettingsPanel::save);
    auto *shortcut = new QShortcut(QKeySequence::Save, this);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut, &QShortcut::activated, m_save, &QPushButton::click);
    i18n::bind(this, [this] {
        if (m_profile->count()) m_profile->setItemText(m_profile->count() - 1, tr("全局"));
        if (m_editor->isEnabled()) updateSummary();
    });
}

bool DshSettingsPanel::hasChanges() const
{
    return m_editor->document()->isModified();
}

bool DshSettingsPanel::confirmChanges()
{
    if (!hasChanges()) return true;
    QMessageBox box(QMessageBox::Question, tr("未保存的修改"), tr("文档已修改，关闭前是否保存？"),
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    box.setInformativeText(m_config.path);
    box.setDefaultButton(QMessageBox::Save);
    const auto choice = box.exec();
    return choice == QMessageBox::Discard || (choice == QMessageBox::Save && save());
}

void DshSettingsPanel::refresh()
{
    if (hasChanges() || !m_reload->isEnabled()) return;
    load(m_profile->count() ? m_config.profile : QStringLiteral("web"));
}

void DshSettingsPanel::load(const QString &profile)
{
    m_delay->stop();
    m_profile->setEnabled(false);
    m_editor->setEnabled(false);
    m_save->setEnabled(false);
    m_reload->setEnabled(false);
    m_model->setEnabled(false);
    m_summary->setText(tr("正在加载…"));
    using Result = QPair<QStringList, DshConfig>;
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        const auto result = watcher->result();
        watcher->deleteLater();
        m_config = result.second;
        const QSignalBlocker block(m_profile);
        m_profile->clear();
        for (const QString &name : result.first) m_profile->addItem(name, name);
        if (!m_config.profile.isEmpty() && !result.first.contains(m_config.profile))
            m_profile->addItem(m_config.profile, m_config.profile);
        m_profile->addItem(tr("全局"), QStringLiteral(""));
        m_profile->setCurrentIndex(m_profile->findData(m_config.profile));
        m_profile->setEnabled(true);
        m_reload->setEnabled(true);
        m_path->setText(m_config.path);
        m_path->setToolTip(m_config.path);
        m_editor->setPlainText(m_config.existed ? QString::fromUtf8(m_config.bytes) : QStringLiteral("[]\n"));
        m_delay->stop();
        m_editor->setEnabled(m_config.error.isEmpty());
        m_save->setEnabled(false);
        updateSummary();
    });
    watcher->setFuture(QtConcurrent::run([profile] {
        return Result{DshManager::availableProfiles(), DshConfig::load(profile)};
    }));
}

void DshSettingsPanel::updateSummary()
{
    const auto info = DshConfig::inspect(m_editor->toPlainText());
    const QString error = m_config.error.isEmpty() ? info.error : m_config.error;
    theme::setTone(m_summary, error.isEmpty() ? theme::Tone::Default : theme::Tone::Danger);
    m_model->setEnabled(error.isEmpty());
    if (!error.isEmpty()) {
        m_summary->setText(error);
    } else if (info.model.isEmpty()) {
        m_summary->setText(tr("关键设置") + ": " + (info.entries.isEmpty() ? QStringLiteral("—") : info.entries.join(", ")));
    } else {
        m_summary->setText(tr("默认模型") + ": " + info.provider + " / " + info.model
                           + (info.effort.isEmpty() ? QString() : " · " + info.effort));
    }
}

void DshSettingsPanel::editModel()
{
    QString text = m_editor->toPlainText();
    const auto info = DshConfig::inspect(text);
    if (!info.error.isEmpty()) { updateSummary(); return; }
    QDialog dialog(this);
    dialog.setWindowTitle(tr("默认模型"));
    auto *form = new QFormLayout(&dialog);
    auto *provider = new QLineEdit(info.provider.isEmpty() ? "deepseek-official" : info.provider, &dialog);
    auto *model = new QComboBox(&dialog);
    model->setObjectName("dshModelId");
    model->setEditable(true);
    model->addItems({"deepseek-flash", "deepseek-v4-pro"});
    if (!info.model.isEmpty()) model->setCurrentText(info.model);
    form->addRow(tr("模型提供商"), provider);
    form->addRow(tr("模型"), model);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    const auto validate = [provider, model, buttons] {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!provider->text().trimmed().isEmpty()
                                                         && !model->currentText().trimmed().isEmpty());
    };
    connect(provider, &QLineEdit::textChanged, &dialog, validate);
    connect(model, &QComboBox::currentTextChanged, &dialog, validate);
    validate();
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    if (!DshConfig::setModel(text, provider->text().trimmed(), model->currentText().trimmed())) {
        m_summary->setText(tr("请在 YAML 中编辑默认模型。"));
        m_editor->setTextCursor(QTextCursor(m_editor->document()->findBlockByNumber(qMax(0, info.modelLine))));
    } else {
        QTextCursor cursor(m_editor->document());
        cursor.select(QTextCursor::Document);
        cursor.insertText(text);
        updateSummary();
    }
    m_editor->setFocus();
}

bool DshSettingsPanel::save()
{
    m_delay->stop();
    const auto error = m_config.save(m_editor->toPlainText());
    if (!error.isEmpty()) {
        theme::setTone(m_summary, theme::Tone::Danger);
        m_summary->setText(tr("保存失败") + ": " + error);
        return false;
    }
    m_editor->document()->setModified(false);
    updateSummary();
    m_path->setText(tr("已保存") + " · " + m_config.path);
    return true;
}

} // namespace cubeshell
