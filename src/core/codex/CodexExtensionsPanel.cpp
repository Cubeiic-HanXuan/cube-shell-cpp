#include "codex/CodexExtensionsPanel.h"

#include "codex/CodexClient.h"
#include "util/DesignTokens.h"
#include "util/UiIcons.h"
#include "widgets/LiveUiText.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace cubeshell {

namespace {

bool sameDirectory(const QString &left, const QString &right)
{
    if (left.isEmpty() || right.isEmpty()) return false;
    const auto leftInfo = QFileInfo(left);
    const auto rightInfo = QFileInfo(right);
    const auto leftCanonical = leftInfo.canonicalFilePath();
    const auto rightCanonical = rightInfo.canonicalFilePath();
    const auto a = QDir::cleanPath(leftCanonical.isEmpty() ? leftInfo.absoluteFilePath()
                                                            : leftCanonical);
    const auto b = QDir::cleanPath(rightCanonical.isEmpty() ? rightInfo.absoluteFilePath()
                                                             : rightCanonical);
#ifdef Q_OS_WIN
    return a.compare(b, Qt::CaseInsensitive) == 0;
#else
    return a == b;
#endif
}

// 同一个 user 作用域包含 Codex 安装的技能和 ~/.agents 共享技能。
// 按目录边界判断，技能和加载错误走同一条规则。
bool inCodexSkillDirectory(const QString &path, const QDir &home)
{
    if (path.isEmpty() || !QDir::isAbsolutePath(path)) return false;
    const auto relative = home.relativeFilePath(QDir::cleanPath(QDir::fromNativeSeparators(path)));
#ifdef Q_OS_WIN
    constexpr auto sensitivity = Qt::CaseInsensitive;
#else
    constexpr auto sensitivity = Qt::CaseSensitive;
#endif
    return relative.startsWith("skills/", sensitivity) || relative.startsWith("plugins/", sensitivity);
}

} // namespace

CodexExtensionsPanel::CodexExtensionsPanel(const CodexClient *client, Kind kind, QWidget *parent)
    : QWidget(parent), m_client(client), m_kind(kind)
{
    auto *root = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    m_filter = new QLineEdit(this);
    m_filter->setClearButtonEnabled(true);
    m_filter->addAction(uiicon::icon(uiicon::Icon::Search), QLineEdit::LeadingPosition);
    i18n::bind(m_filter, [this] {
        m_filter->setPlaceholderText(m_kind == Kind::Mcp ? tr("名称") : tr("搜索名称、目录或描述"));
    });
    top->addWidget(m_filter, 1);
    if (kind == Kind::Skills) {
        m_onlyCodex = i18n::text(new QCheckBox(this), [] { return tr("仅显示 Codex 专属技能"); });
        m_onlyCodex->setObjectName("codexOnlySkills");
        m_onlyCodex->setChecked(true);
        top->addWidget(m_onlyCodex);
        connect(m_onlyCodex, &QCheckBox::toggled, this, [this] {
            populateSkills();
            filterRows();
        });
    }
    m_refresh = i18n::text(new QPushButton(this), [] { return tr("刷新"); });
    m_refresh->setIcon(uiicon::icon(uiicon::Icon::Refresh));
    top->addWidget(m_refresh);
    root->addLayout(top);

    m_table = new QTableWidget(0, 3, this);
    m_table->setObjectName(kind == Kind::Mcp ? "codexMcp" : "codexSkills");
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    auto *header = m_table->horizontalHeader();
    header->setSectionResizeMode(0, QHeaderView::Stretch);
    header->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    root->addWidget(m_table, 1);
    m_details = new QLabel(this);
    m_details->setObjectName(kind == Kind::Mcp ? "codexMcpDetails" : "codexSkillsDetails");
    m_details->setWordWrap(true);
    m_details->setTextFormat(Qt::PlainText);
    m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_details->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_details->setMaximumHeight(120);
    root->addWidget(m_details);
    auto *actions = new QHBoxLayout;
    if (kind == Kind::Mcp) {
        m_add = i18n::text(new QPushButton(this), [] { return tr("添加"); });
        m_remove = i18n::text(new QPushButton(this), [] { return tr("删除"); });
        theme::setVariant(m_add, theme::Variant::Primary);
        connect(m_add, &QPushButton::clicked, this, &CodexExtensionsPanel::addServer);
        connect(m_remove, &QPushButton::clicked, this, &CodexExtensionsPanel::removeServer);
        actions->addWidget(m_add);
    }
    m_toggle = new QPushButton(this);
    m_toggle->setObjectName(kind == Kind::Mcp ? "codexToggleMcp" : "codexToggleSkill");
    actions->addWidget(m_toggle);
    if (m_remove) actions->addWidget(m_remove);
    actions->addStretch();
    root->addLayout(actions);
    connect(m_toggle, &QPushButton::clicked, this, &CodexExtensionsPanel::toggleSelected);
    connect(m_refresh, &QPushButton::clicked, this, [this] { refresh(m_project); });
    connect(m_filter, &QLineEdit::textChanged, this, &CodexExtensionsPanel::filterRows);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &CodexExtensionsPanel::updateActions);
    i18n::bind(this, [this] {
        m_table->setHorizontalHeaderLabels({tr("名称"), m_kind == Kind::Mcp ? tr("类型") : tr("作用域："),
                                           tr("状态")});
        for (int row = 0; row < m_table->rowCount(); ++row) {
            auto *status = m_table->item(row, 2);
            status->setText(status->data(Qt::UserRole).toBool() ? tr("已启用") : tr("已禁用"));
        }
        updateActions();
    });
}

void CodexExtensionsPanel::refresh(const QString &project)
{
    // 项目可能在上次加载期间变更。旧请求结束后再加载新目录，避免旧结果覆盖当前页。
    m_project = project;
    if (m_busy) return;
    m_error.clear();
    m_skillEntry = {};
    m_skillErrors.clear();
    m_version.clear();
    m_table->setRowCount(0);
    if (m_kind == Kind::Skills && (!QDir::isAbsolutePath(project) || !QFileInfo(project).isDir())) {
        m_error = tr("项目目录不存在");
        updateActions();
        return;
    }
    m_busy = true;
    updateActions();
    const bool mcp = m_kind == Kind::Mcp;
    const QJsonObject params = mcp ? QJsonObject{{"includeLayers", true}}
                                  : QJsonObject{{"cwds", QJsonArray{project}}, {"forceReload", true}};
    m_client->request(this, mcp ? "config/read" : "skills/list", params, [this, project](const auto &reply) {
        m_busy = false;
        if (project != m_project) {
            refresh(m_project);
            return;
        }
        m_error = reply.error;
        if (reply.ok()) populate(reply.result);
        filterRows();
    });
}

void CodexExtensionsPanel::populate(const QJsonObject &result)
{
    if (m_kind == Kind::Mcp) {
        m_version = result["version"].toString();
        const auto servers = result["servers"].toObject();
        for (auto it = servers.begin(); it != servers.end(); ++it) {
            const auto server = it.value().toObject();
            appendRow(it.key(), server["type"].toString(), server["enabled"].toBool(true));
        }
        return;
    }
    const auto data = result["data"].toArray();
    if (data.isEmpty()) {
        m_error = tr("加载失败");
        return;
    }
    QJsonObject entry;
    for (const auto &value : data) {
        const auto candidate = value.toObject();
        if (sameDirectory(candidate["cwd"].toString(), m_project)) {
            entry = candidate;
            break;
        }
        if (entry.isEmpty()) entry = candidate;
    }
    if (!entry["skills"].isArray()) {
        m_error = tr("加载失败");
        return;
    }
    m_skillEntry = entry;
    populateSkills();
}

void CodexExtensionsPanel::appendRow(const QString &name, const QString &source, bool enabled,
                                     const QString &path, const QString &description)
{
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    auto *item = new QTableWidgetItem(name);
    item->setData(Qt::UserRole, path);
    item->setData(Qt::UserRole + 1, description);
    m_table->setItem(row, 0, item);
    m_table->setItem(row, 1, new QTableWidgetItem(source));
    auto *status = new QTableWidgetItem(enabled ? tr("已启用") : tr("已禁用"));
    status->setData(Qt::UserRole, enabled);
    m_table->setItem(row, 2, status);
}

void CodexExtensionsPanel::populateSkills()
{
    // skills/list 不支持按来源请求。切换范围时复用同一份结果，不再次启动 CLI。
    m_table->setRowCount(0);
    m_skillErrors.clear();
    const bool onlyCodex = m_onlyCodex->isChecked();
    const QDir home(m_client->home);
    for (const auto &value : m_skillEntry["skills"].toArray()) {
        const auto skill = value.toObject();
        const auto path = skill["path"].toString();
        const auto scope = skill["scope"].toString();
        if (onlyCodex && scope != "system" && !inCodexSkillDirectory(path, home)) continue;
        appendRow(skill["name"].toString(), scope, skill["enabled"].toBool(true),
                  path, skill["description"].toString());
    }
    for (const auto &value : m_skillEntry["errors"].toArray()) {
        const auto error = value.toObject();
        const auto path = QDir::toNativeSeparators(error["path"].toString());
        if (onlyCodex && !path.isEmpty() && !inCodexSkillDirectory(path, home)) continue;
        const auto message = error["message"].toString();
        if (path.isEmpty() && message.isEmpty()) continue;
        m_skillErrors.append(path.isEmpty() ? message : path + " · " + message);
    }
}

void CodexExtensionsPanel::filterRows()
{
    const auto query = m_filter->text().trimmed();
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const auto *item = m_table->item(row, 0);
        const bool match = item->text().contains(query, Qt::CaseInsensitive)
            || item->data(Qt::UserRole).toString().contains(query, Qt::CaseInsensitive)
            || item->data(Qt::UserRole + 1).toString().contains(query, Qt::CaseInsensitive);
        if (!match && m_table->currentRow() == row) m_table->clearSelection();
        m_table->setRowHidden(row, !match);
    }
    updateActions();
}

void CodexExtensionsPanel::updateActions()
{
    const int row = m_table->currentRow();
    const auto *item = m_table->item(row, 0);
    const bool selected = item && item->isSelected() && !m_table->isRowHidden(row);
    const bool active = selected && m_table->item(row, 2)->data(Qt::UserRole).toBool();
    const bool mcp = m_kind == Kind::Mcp;
    const bool valid = selected && (mcp ? CodexClient::validServerName(item->text())
                                        : QDir::isAbsolutePath(item->data(Qt::UserRole).toString()));
    m_refresh->setEnabled(!m_busy);
    if (m_onlyCodex) m_onlyCodex->setEnabled(!m_busy);
    m_toggle->setEnabled(!m_busy && valid);
    m_toggle->setText(active ? tr("停用") : tr("启用"));
    if (mcp) {
        m_add->setEnabled(!m_busy && !m_version.isEmpty());
        m_remove->setEnabled(!m_busy && valid);
    }
    const auto error = m_error.isEmpty() && !m_skillErrors.isEmpty() ? tr("部分技能加载失败") : m_error;
    QString details = mcp ? tr("用户全局") + " · " + QDir(m_client->home).filePath("config.toml")
                          : m_project;
    if (selected && !mcp)
        details = item->data(Qt::UserRole).toString() + "\n" + item->data(Qt::UserRole + 1).toString();
    else if (!m_table->rowCount() && !m_busy && error.isEmpty())
        details += "\n" + (mcp ? tr("当前作用域暂无 MCP Server，点击「添加」新建") : tr("已加载 %1 个技能").arg(0));
    if (!error.isEmpty()) {
        details = error + "\n" + details;
        if (!m_skillErrors.isEmpty()) {
            const int visibleErrors = qMin(3, m_skillErrors.size());
            details += "\n" + m_skillErrors.mid(0, visibleErrors).join("\n");
            if (m_skillErrors.size() > visibleErrors)
                details += "\n…";
            m_details->setToolTip(m_skillErrors.join("\n"));
        } else {
            m_details->setToolTip(error);
        }
    } else {
        m_details->setToolTip(QString());
    }
    theme::setTone(m_details, error.isEmpty() ? theme::Tone::Muted : theme::Tone::Warning);
    m_details->setText(m_busy ? tr("正在加载…") : details);
}

void CodexExtensionsPanel::toggleSelected()
{
    const int row = m_table->currentRow();
    if (m_busy || !m_toggle->isEnabled() || row < 0) return;
    const auto *item = m_table->item(row, 0);
    const bool enable = !m_table->item(row, 2)->data(Qt::UserRole).toBool();
    if (m_kind == Kind::Mcp) {
        writeServer(item->text() + ".enabled", enable);
        return;
    }
    m_busy = true;
    updateActions();
    m_client->request(this, "skills/config/write",
                      {{"path", item->data(Qt::UserRole).toString()}, {"enabled", enable}},
                      [this, enable](const auto &reply) {
        if (reply.ok() && reply.result["effectiveEnabled"].toBool(!enable) != enable)
            finishWrite(tr("保存失败"));
        else
            finishWrite(reply.error);
    });
}

void CodexExtensionsPanel::addServer()
{
    QDialog dialog(this);
    dialog.setWindowTitle("MCP");
    auto *form = new QFormLayout(&dialog);
    auto *name = new QLineEdit(&dialog);
    name->setPlaceholderText("my-server_1");
    auto *type = new QComboBox(&dialog);
    type->addItems({"HTTP", "stdio"});
    auto *target = new QLineEdit(&dialog);
    auto *args = new QLineEdit("[]", &dialog);
    form->addRow(tr("名称"), name);
    form->addRow(tr("类型"), type);
    form->addRow("URL / Command", target);
    form->addRow(tr("输入参数 · JSON"), args);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    // 参数按 JSON 字符串数组原样保存，不经 shell 拆词。添加时不运行服务。
    QJsonObject server;
    auto validate = [&] {
        const bool http = type->currentIndex() == 0;
        form->setRowVisible(args, !http);
        target->setPlaceholderText(http ? "https://example.org/mcp" : "command");
        const auto key = name->text().trimmed();
        const auto text = target->text().trimmed();
        bool valid = CodexClient::validServerName(key) && !text.isEmpty();
        for (int row = 0; row < m_table->rowCount(); ++row)
            if (m_table->item(row, 0)->text() == key) valid = false;
        if (http) {
            const QUrl url(text, QUrl::StrictMode);
            valid = valid && url.isValid() && (url.scheme() == "https" || url.scheme() == "http")
                && !url.host().isEmpty() && url.userInfo().isEmpty() && !url.hasFragment();
            server = {{"url", text}};
        } else {
            const auto parsed = QJsonDocument::fromJson(args->text().toUtf8());
            valid = valid && parsed.isArray();
            for (const auto &arg : parsed.array()) valid = valid && arg.isString();
            server = {{"command", text}, {"args", parsed.array()}};
        }
        buttons->button(QDialogButtonBox::Ok)->setEnabled(valid);
    };
    for (auto *line : {name, target, args}) connect(line, &QLineEdit::textChanged, &dialog, validate);
    connect(type, &QComboBox::currentIndexChanged, &dialog, [&] {
        // 两种传输方式的地址语义不同，切换时不能把 URL 当作本机命令提交。
        target->clear();
        validate();
    });
    validate();
    if (dialog.exec() == QDialog::Accepted) writeServer(name->text().trimmed(), server);
}

void CodexExtensionsPanel::removeServer()
{
    if (!m_remove->isEnabled()) return;
    const auto name = m_table->item(m_table->currentRow(), 0)->text();
    if (QMessageBox::question(this, tr("确认删除"), tr("确定要删除 MCP Server \"%1\" 吗？").arg(name),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
        writeServer(name, QJsonValue::Null);
}

void CodexExtensionsPanel::writeServer(const QString &key, const QJsonValue &value)
{
    m_busy = true;
    updateActions();
    m_client->writeConfig(this, m_version, {{"mcp_servers." + key, value}},
                          [this](const auto &reply) { finishWrite(reply.error); });
}

void CodexExtensionsPanel::finishWrite(const QString &error)
{
    m_busy = false;
    m_error = error;
    if (error.isEmpty()) refresh(m_project);
    else updateActions();
}

} // namespace cubeshell
