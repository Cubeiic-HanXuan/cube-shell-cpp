#include "codex/CodexPanel.h"

#include "codex/CodexExtensionsPanel.h"
#include "codex/CodexSessionPanel.h"
#include "codex/CodexSettingsPanel.h"
#include "util/DesignTokens.h"
#include "util/UiIcons.h"
#include "widgets/FlowLayout.h"
#include "widgets/LiveUiText.h"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace cubeshell {

namespace {

QString accountTypeLabel(const QString &type)
{
    if (type == "chatgpt") return QStringLiteral("ChatGPT");
    if (type == "apiKey") return QStringLiteral("API key");
    if (type == "amazonBedrock") return QStringLiteral("Amazon Bedrock");
    if (type == "gcp") return QStringLiteral("Google Cloud");
    return type;
}

QString displayExecutablePath(const CodexClient &client)
{
    const auto raw = client.executable.isEmpty() ? client.program : client.executable;
    if (raw.isEmpty()) return {};
    const QFileInfo info(raw);
    // 保留用户实际调用的入口（尤其是 npm 的 bin 链接或 Windows 的 .cmd），
    // 不把它解析成内部 node_modules 文件，便于复制路径和排查 PATH。
    return QDir::toNativeSeparators(info.absoluteFilePath());
}

} // namespace

CodexPanel::CodexPanel(QWidget *parent) : QWidget(parent)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName("codexTabs");
    root->addWidget(m_tabs);
    m_status = buildStatusPage();
    m_sessions = new CodexSessionPanel(&m_client, this);
    m_settings = new CodexSettingsPanel(&m_client, this);
    using Kind = CodexExtensionsPanel::Kind;
    m_mcp = new CodexExtensionsPanel(&m_client, Kind::Mcp, this);
    m_skills = new CodexExtensionsPanel(&m_client, Kind::Skills, this);
    i18n::addTab(m_tabs, m_status, [] { return tr("状态"); });
    i18n::addTab(m_tabs, m_sessions, [] { return tr("会话"); });
    i18n::addTab(m_tabs, m_settings, [] { return tr("设置"); });
    m_tabs->addTab(m_mcp, "MCP");
    m_tabs->addTab(m_skills, "Skills");
    connect(m_tabs, &QTabWidget::currentChanged, this, &CodexPanel::refreshPage);
    connect(m_sessions, &CodexSessionPanel::openRequested, this, &CodexPanel::launch);

    m_tabs->tabBar()->setCursor(Qt::PointingHandCursor);
    for (auto *button : findChildren<QAbstractButton *>()) button->setCursor(Qt::PointingHandCursor);
    for (auto *combo : findChildren<QComboBox *>()) combo->setCursor(Qt::PointingHandCursor);
    i18n::bind(this, [this] { showStatus(); });
    refreshEnvironment();
}

QWidget *CodexPanel::buildStatusPage()
{
    auto *page = new QWidget(this);
    auto *root = new QVBoxLayout(page);
    root->setSpacing(theme::spacing::md);
    auto *header = new QHBoxLayout;
    auto *logo = new QLabel(page);
    auto updateIcon = [logo] {
        logo->setPixmap(uiicon::brandIcon(uiicon::Brand::OpenAI).pixmap(28, 28));
    };
    updateIcon();
    theme::onThemeChanged(logo, updateIcon);
    header->addWidget(logo);
    auto *title = new QLabel("Codex CLI", page);
    auto font = title->font();
    font.setBold(true);
    title->setFont(font);
    header->addWidget(title);
    m_version = new QLabel(page);
    header->addWidget(m_version, 1);
    m_refresh = i18n::text(new QPushButton(page), [] { return tr("刷新状态"); });
    m_refresh->setObjectName("codexRefresh");
    m_refresh->setIcon(uiicon::icon(uiicon::Icon::Refresh));
    connect(m_refresh, &QPushButton::clicked, this, &CodexPanel::refreshEnvironment);
    header->addWidget(m_refresh);
    root->addLayout(header);

    auto *info = new QGroupBox(page);
    auto *form = new QFormLayout(info);
    // macOS 默认按 sizeHint 分配宽度，下面的 Ignored 标签会被压到零宽。
    // 让值列使用剩余空间，同时允许长路径在窄窗口内换行。
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_account = new QLabel(info);
    m_account->setObjectName("codexAccount");
    m_executable = new QLabel(info);
    m_home = new QLabel(info);
    for (auto *label : {m_account, m_executable, m_home}) {
        label->setTextFormat(Qt::PlainText);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setWordWrap(true);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }
    i18n::addRow(form, [] { return tr("认证状态"); }, m_account);
    i18n::addRow(form, [] { return tr("安装路径"); }, m_executable);
    form->addRow("CODEX_HOME", m_home);
    root->addWidget(info);

    auto *project = new QHBoxLayout;
    project->addWidget(i18n::text(new QLabel(page), [] { return tr("工作目录"); }));
    m_project = new QLineEdit(page);
    m_project->setObjectName("codexProject");
    m_project->setText(QSettings().value("codex/project", QDir::homePath()).toString());
    connect(m_project, &QLineEdit::editingFinished, this, [this] {
        const auto path = m_project->text();
        if (QDir::isAbsolutePath(path) && QFileInfo(path).isDir())
            QSettings().setValue("codex/project", path);
    });
    project->addWidget(m_project, 1);
    auto *browse = new QToolButton(page);
    browse->setIcon(uiicon::icon(uiicon::Icon::Folder, uiicon::Role::Semantic));
    i18n::bind(browse, [browse] { browse->setToolTip(tr("选择项目文件夹")); });
    connect(browse, &QToolButton::clicked, this, [this] {
        const QString dir = QFileDialog::getExistingDirectory(this, tr("选择项目文件夹"), m_project->text());
        if (dir.isEmpty()) return;
        m_project->setText(dir);
        QSettings().setValue("codex/project", dir);
    });
    project->addWidget(browse);
    root->addLayout(project);

    const auto installCommand = QStringLiteral("npm install -g @openai/codex@latest");
    m_install = new QPushButton(installCommand, page);
    connect(m_install, &QPushButton::clicked, this, [this, installCommand] {
        if (QMessageBox::question(this, tr("确认执行"), installCommand,
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
            == QMessageBox::Yes)
            emit openTerminalRequested({{}, {}, {}, QDir::homePath(), installCommand});
    });
    root->addWidget(m_install, 0, Qt::AlignLeft);

    m_actions = new QWidget(page);
    auto *buttons = new FlowLayout(m_actions);
    buttons->setContentsMargins(0, 0, 0, 0);
    auto *start = i18n::text(new QPushButton(page), [] { return tr("新建会话"); });
    start->setObjectName("codexStart");
    theme::setVariant(start, theme::Variant::Primary);
    buttons->addWidget(start);
    connect(start, &QPushButton::clicked, this, [this] { launch({}, m_project->text()); });
    for (const QString &verb : QStringList{"agents", "login", "logout", "doctor", "update"}) {
        auto *button = new QPushButton("codex " + verb, page);
        buttons->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, verb] {
            if (verb == "logout" || verb == "update") {
                const auto prompt = verb == "update" ? tr("更新可能中断正在运行的任务。继续？")
                                                      : tr("退出登录？");
                if (QMessageBox::question(this, "Codex", prompt, QMessageBox::Yes | QMessageBox::Cancel,
                                          QMessageBox::Cancel) != QMessageBox::Yes) return;
            }
            launch({verb}, verb == "agents" ? m_project->text() : QDir::homePath());
        });
    }
    root->addWidget(m_actions);
    auto *hint = i18n::text(new QLabel(page), [] { return tr("在终端完成操作后，请刷新状态。"); });
    hint->setWordWrap(true);
    theme::setTone(hint, theme::Tone::Muted);
    root->addWidget(hint);
    root->addStretch();
    return page;
}

void CodexPanel::refreshEnvironment()
{
    if (m_detecting) return;
    // 重新探测账号 / CODEX_HOME 后不能复用上一个来源的列表、游标或详情。
    m_sessions->reset();
    m_detecting = true;
    m_accountType.clear();
    m_accountPlan.clear();
    m_requiresAuth = false;
    m_error.clear();
    showStatus();
    auto *watcher = new QFutureWatcher<CodexClient>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        m_client = watcher->result();
        watcher->deleteLater();
        m_detecting = !m_client.program.isEmpty();
        showStatus();
        if (!m_detecting) return;
        m_client.request(this, "account/read", {{"refreshToken", false}}, [this](const auto &reply) {
            m_detecting = false;
            const auto account = reply.result["account"].toObject();
            m_accountType = account["type"].toString();
            m_accountPlan = account["planType"].toString();
            m_requiresAuth = reply.result["requiresOpenaiAuth"].toBool(false);
            m_error = reply.error;
            showStatus();
        });
    });
    watcher->setFuture(QtConcurrent::run(&CodexClient::detect));
}

void CodexPanel::showStatus()
{
    const bool installed = !m_client.program.isEmpty();
    m_refresh->setEnabled(!m_detecting);
    m_install->setVisible(!m_detecting && !installed);
    m_actions->setVisible(installed);
    m_actions->setEnabled(!m_detecting);
    for (int i = 1; i < m_tabs->count(); ++i)
        m_tabs->setTabEnabled(i, installed && !m_detecting);
    m_home->setText(m_client.home.isEmpty() ? QStringLiteral("—")
                                            : QDir::toNativeSeparators(m_client.home));
    const auto path = displayExecutablePath(m_client);
    m_executable->setText(!path.isEmpty() ? path : m_detecting ? tr("检测中…") : tr("未安装"));
    m_executable->setToolTip(path);
    m_account->setToolTip(QString());
    if (m_detecting) {
        m_version->setText(m_client.version.isEmpty() ? tr("检测中…") : m_client.version);
        m_account->setText(tr("检测中…"));
        return;
    }
    m_version->setText(!installed ? tr("未安装") : m_client.version.isEmpty()
                       ? tr("已安装（版本未知）") : m_client.version);
    theme::setTone(m_version, installed ? theme::Tone::Success : theme::Tone::Warning);
    theme::setTone(m_account, m_error.isEmpty() ? theme::Tone::Default : theme::Tone::Warning);
    if (!m_error.isEmpty()) {
        m_account->setText(CodexClient::tr("加载失败"));
        m_account->setToolTip(m_error + " · codex doctor");
    } else if (!installed) {
        m_account->setText(tr("未安装"));
    } else if (m_accountType.isEmpty()) {
        // requiresOpenaiAuth 描述提供商的认证要求，已登录时也可能为 true。
        m_account->setText(m_requiresAuth ? tr("未登录") : tr("无需 OpenAI 认证"));
    } else {
        auto status = tr("已登录") + " · " + accountTypeLabel(m_accountType);
        if (!m_accountPlan.isEmpty()) status += " · " + m_accountPlan;
        m_account->setText(status);
    }
}

void CodexPanel::refreshPage()
{
    QWidget *page = m_tabs->currentWidget();
    if (page == m_sessions) m_sessions->refresh();
    else if (page == m_settings) m_settings->refresh();
    else if (page == m_mcp) m_mcp->refresh();
    else if (page == m_skills) m_skills->refresh(m_project->text());
}

void CodexPanel::launch(const QStringList &args, const QString &directory)
{
    if (!QDir::isAbsolutePath(directory) || !QFileInfo(directory).isDir()) {
        QMessageBox::warning(this, "Codex", tr("项目目录不存在"));
        return;
    }
    CodexLaunch launch;
    launch.directory = directory;
    launch.program = m_client.program;
    launch.arguments = m_client.prefix + args;
    launch.environment = {"PATH=" + m_client.environment.value("PATH"), "CODEX_HOME=" + m_client.home};
    launch.displayCommand = (QStringList{"codex"} + args).join(' ');
    emit openTerminalRequested(launch);
}

bool CodexPanel::confirmClose()
{
    if (m_settings->confirmClose()) return true;
    m_tabs->setCurrentWidget(m_settings);
    return false;
}

} // namespace cubeshell
