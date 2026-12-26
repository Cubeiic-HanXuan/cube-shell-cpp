#include "codex/CodexSettingsPanel.h"

#include "codex/CodexClient.h"
#include "util/DesignTokens.h"
#include "widgets/LiveUiText.h"

#include <QComboBox>
#include <QDir>
#include <QFormLayout>
#include <QJsonArray>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QShortcut>
#include <QVBoxLayout>
#include <utility>

namespace cubeshell {

CodexSettingsPanel::CodexSettingsPanel(const CodexClient *client, QWidget *parent)
    : QWidget(parent), m_client(client)
{
    auto *root = new QVBoxLayout(this);
    m_path = new QLabel(this);
    m_path->setTextFormat(Qt::PlainText);
    m_path->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_path->setWordWrap(true);
    theme::setTone(m_path, theme::Tone::Muted);
    root->addWidget(m_path);

    auto *form = new QFormLayout;
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    root->addLayout(form);
    auto field = [this](const QString &key, const QStringList &choices) {
        auto *box = new QComboBox(this);
        box->setObjectName("codex_" + key);
        if (key == "model") {
            box->setEditable(true);
            box->setInsertPolicy(QComboBox::NoInsert);
            box->lineEdit()->setClearButtonEnabled(true);
            i18n::bind(box, [box] { box->lineEdit()->setPlaceholderText(tr("自动")); });
        } else {
            box->addItem(QString(), QString());
            i18n::bind(box, [box] { box->setItemText(0, tr("自动")); });
            for (const auto &choice : choices) box->addItem(choice, choice);
        }
        m_fields.insert(key, box);
        return box;
    };
    i18n::addRow(form, [] { return tr("默认模型"); }, field("model", {}));
    i18n::addRow(form, [] { return tr("推理强度:"); }, field("model_reasoning_effort", {}));
    i18n::addRow(form, [] { return tr("权限模式:"); }, field("sandbox_mode", {"read-only", "workspace-write"}));
    i18n::addRow(form, [] { return tr("网络搜索"); }, field("web_search", {"disabled", "cached", "live"}));
    auto *hint = i18n::text(new QLabel(this), [] { return tr("自动表示移除用户层设置，沿用 Codex 默认值。"); });
    hint->setWordWrap(true);
    theme::setTone(hint, theme::Tone::Muted);
    root->addWidget(hint);
    root->addStretch();
    m_status = new QLabel(this);
    m_status->setObjectName("codexSettingsStatus");
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    root->addWidget(m_status);
    auto *actions = new QHBoxLayout;
    actions->addStretch();
    m_reload = i18n::text(new QPushButton(this), [] { return tr("重新载入"); });
    m_save = i18n::text(new QPushButton(this), [] { return tr("保存"); });
    m_save->setObjectName("codexSave");
    theme::setVariant(m_save, theme::Variant::Primary);
    actions->addWidget(m_reload);
    actions->addWidget(m_save);
    root->addLayout(actions);
    connect(m_reload, &QPushButton::clicked, this, [this] {
        if (changes().isEmpty() || QMessageBox::question(this, tr("重新载入"),
                tr("当前有未保存的修改，重新载入会丢弃它们。继续?"),
                QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard)
            load();
    });
    connect(m_save, &QPushButton::clicked, this, &CodexSettingsPanel::save);
    auto *shortcut = new QShortcut(QKeySequence::Save, this);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut, &QShortcut::activated, m_save, &QPushButton::click);
    connect(m_fields.value("model"), &QComboBox::currentTextChanged,
            this, &CodexSettingsPanel::updateEfforts);
    for (auto *box : std::as_const(m_fields))
        connect(box, &QComboBox::currentTextChanged, this, &CodexSettingsPanel::updateActions);
    updateActions();
}

void CodexSettingsPanel::refresh()
{
    if (!m_busy && changes().isEmpty()) load();
}

bool CodexSettingsPanel::confirmClose()
{
    if (changes().isEmpty()) return true;
    if (m_busy) return false; // 保存进行中，不能把已经提交的写入当作可放弃的编辑。
    return QMessageBox::question(this, tr("未保存的修改"), tr("放弃未保存的修改？"),
                                 QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel)
           == QMessageBox::Discard;
}

void CodexSettingsPanel::load()
{
    m_busy = true;
    m_version.clear();
    updateActions();
    m_path->setText(QDir::toNativeSeparators(QDir(m_client->home).filePath("config.toml")));
    theme::setTone(m_status, theme::Tone::Muted);
    m_status->setText(tr("正在加载…"));
    m_client->request(this, "config/read", {{"includeLayers", true}}, [this](const auto &reply) {
        m_original = reply.result["settings"].toObject();
        m_version = reply.result["version"].toString();
        for (auto it = m_fields.cbegin(); it != m_fields.cend(); ++it) {
            auto *box = it.value();
            const QSignalBlocker block(box);
            const auto value = m_original[it.key()].toString();
            if (box->isEditable()) {
                box->setEditText(value);
                continue;
            }
            // 保留当前 CLI 新增的枚举值；保存其他字段时不能把未知值清空。
            if (box->findData(value) < 0) box->addItem(value, value);
            box->setCurrentIndex(box->findData(value));
        }
        updateEfforts();
        m_busy = false;
        m_status->setText(reply.error);
        if (!reply.ok()) theme::setTone(m_status, theme::Tone::Warning);
        updateActions();
    });

    loadModels();
}

// 目录仅作输入提示，第三方提供商仍可手工填写模型 ID。迟到的列表不能覆盖输入。
void CodexSettingsPanel::loadModels()
{
    if (m_loadingModels) return;
    m_loadingModels = true;
    m_client->request(this, "model/list", {{"limit", 100}}, [this](const auto &reply) {
        m_loadingModels = false;
        if (!reply.ok()) return;
        auto *model = m_fields.value("model");
        const QSignalBlocker block(model);
        const auto text = model->currentText();
        model->clear();
        m_efforts.clear();
        for (const auto &value : reply.result["data"].toArray()) {
            const auto entry = value.toObject();
            const auto name = entry["model"].toString();
            if (name.isEmpty() || entry["hidden"].toBool()) continue;
            model->addItem(name);
            QStringList efforts;
            for (const auto &option : entry["supportedReasoningEfforts"].toArray()) {
                const auto effort = option.toObject()["reasoningEffort"].toString();
                if (!effort.isEmpty()) efforts.append(effort);
            }
            m_efforts.insert(name, efforts);
            if (entry["isDefault"].toBool()) m_efforts.insert(QString(), efforts);
        }
        model->setEditText(text);
        updateEfforts();
    });
}

void CodexSettingsPanel::updateEfforts()
{
    auto *box = m_fields.value("model_reasoning_effort");
    const QSignalBlocker block(box);
    const auto current = box->currentData().toString();
    auto options = m_efforts.value(m_fields.value("model")->currentText().trimmed());
    if (options.isEmpty()) options = {"low", "medium", "high", "xhigh"};
    // 用户切换模型时不擅自抹掉已有设置，模型目录里没有的值也允许还原。
    if (!current.isEmpty() && !options.contains(current)) options.append(current);
    while (box->count() > 1) box->removeItem(box->count() - 1);
    for (const auto &effort : options) box->addItem(effort, effort);
    box->setCurrentIndex(box->findData(current));
}

QJsonObject CodexSettingsPanel::changes() const
{
    QJsonObject result;
    if (m_version.isEmpty()) return result;
    for (auto it = m_fields.cbegin(); it != m_fields.cend(); ++it) {
        const auto *box = it.value();
        const auto text = box->isEditable() ? box->currentText().trimmed() : box->currentData().toString();
        if (text != m_original[it.key()].toString())
            result.insert(it.key(), text.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(text));
    }
    return result;
}

void CodexSettingsPanel::updateActions()
{
    const bool editable = !m_busy && !m_version.isEmpty();
    for (auto *box : std::as_const(m_fields)) box->setEnabled(editable);
    m_reload->setEnabled(!m_busy);
    m_save->setEnabled(editable && !changes().isEmpty());
}

void CodexSettingsPanel::save()
{
    const auto edits = changes();
    if (m_busy || edits.isEmpty()) return;
    m_busy = true;
    updateActions();
    m_status->setText(tr("正在加载…"));
    m_client->writeConfig(this, m_version, edits, [this, edits](const auto &reply) {
        m_busy = false;
        if (reply.ok()) {
            m_version = reply.result["version"].toString();
            for (auto it = edits.begin(); it != edits.end(); ++it)
                m_original.insert(it.key(), it.value());
            const bool overridden = reply.result["status"] == "okOverridden";
            m_status->setText(overridden ? tr("已保存，但被更高优先级的配置覆盖。") : tr("设置已保存"));
            theme::setTone(m_status, overridden ? theme::Tone::Warning : theme::Tone::Success);
        } else {
            m_status->setText(reply.error);
            theme::setTone(m_status, theme::Tone::Warning);
        }
        updateActions();
    });
}

} // namespace cubeshell
