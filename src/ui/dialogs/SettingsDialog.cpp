#include "SettingsDialog.h"
#include "util/DesignTokens.h"

#include "app_settings_keys.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSizePolicy>
#include <QSpinBox>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStyleHints>
#include <QVBoxLayout>

#include "AiSettingsDialog.h"
#include "LanguageManager.h"
#include "config/GlobalState.h"
#include "qtermwidget.h"
#include "Session.h"
#include "TerminalDisplay.h"
#include "util/ThemeManager.h"

namespace cubeshell {

// theme.json 中 SSH 超时的键现由 GlobalState::sshConnectTimeoutSeconds() 持有
// （之前是本文件的 kSshTimeoutKey）。挪过去是因为要有人**读**它：SshClient
// 建连时取这个值当预算，在此之前这个设置项写了没人看，纯装饰。

// 表单字段统一最小宽度：各 Tab 里所有输入框/下拉框同宽，
// 避免长短不一显得杂乱，也给长下拉值留出显示空间。
constexpr int kFieldMinWidth = 280;

static void unifyFieldWidth(QWidget *w)
{
    w->setMinimumWidth(kFieldMinWidth);
    QSizePolicy sp = w->sizePolicy();
    sp.setHorizontalPolicy(QSizePolicy::Expanding);
    w->setSizePolicy(sp);
}

// 下拉框闭合态对超长值会省略显示，用 tooltip 兜底展示全值。
static void addFullTextToolTip(QComboBox *combo)
{
    QObject::connect(combo, &QComboBox::currentTextChanged, combo,
                     [combo](const QString &text) { combo->setToolTip(text); });
    combo->setToolTip(combo->currentText());
}

// QSettings 键（组织/应用名见 app/main.cpp 的 setOrganizationName）。
namespace settings_keys {
static const char kTheme[]      = "settings/theme";
static const char kLanguage[]   = "settings/language";
static const char kFontFamily[] = "settings/font_family";
static const char kFontSize[]   = "settings/font_size";
static const char kDeviceListFontSize[] = "settings/device_list_font_size";
static const char kSftpListFontSize[] = "settings/sftp_list_font_size";
static const char kSshTimeout[] = "settings/ssh_timeout";
static const char kEncoding[]   = "settings/terminal_encoding";
static const char kScrollback[] = "settings/scrollback_lines";
static const char kCommandCompletion[] = "settings/command_completion";
static const char kHostKeyVerification[] = "settings/host_key_verification";
static const char kKeepaliveEnabled[] = "settings/ssh_keepalive_enabled";
static const char kKeepaliveInterval[] = "settings/ssh_keepalive_interval_sec";
static const char kKeepaliveGrace[] = "settings/ssh_keepalive_grace_sec";
} // namespace settings_keys

// 对应Python: function/theme.py::MainWindow.__init__（设置窗布局）
SettingsDialog::SettingsDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("设置"));
    // 只给最小尺寸，窗口可自由拉大；各页内容区自带滚动，小屏 / 高缩放下不截断。
    setMinimumSize(720, 480);
    resize(780, 560);

    m_nav = new QListWidget(this);
    m_nav->setObjectName(QStringLiteral("settingsNav"));
    m_nav->setFixedWidth(168);
    m_nav->setSpacing(3);
    m_nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_nav->setMouseTracking(true);
    auto *viewport = m_nav->viewport();
    connect(m_nav, &QListWidget::itemEntered, viewport, [viewport] {
        viewport->setCursor(Qt::PointingHandCursor);
    });
    connect(m_nav, &QListWidget::viewportEntered, viewport, &QWidget::unsetCursor);

    theme::bindStyle(m_nav, [](const theme::Tokens &t) {
        return QStringLiteral(
            "QListWidget#settingsNav::item { min-height: 36px; padding: 0 12px;"
            " border-left: 3px solid transparent; border-radius: %1px; }"
            "QListWidget#settingsNav::item:hover:!selected { background: %2; }"
            "QListWidget#settingsNav::item:selected { background: %3; color: %4;"
            " border-left-color: %5; }")
            .arg(theme::radius::md).arg(theme::css(t.raised), theme::css(t.accentSoft),
                                        theme::css(t.text), theme::css(t.accent));
    });

    m_pages = new QStackedWidget(this);
    m_pages->setObjectName(QStringLiteral("settingsPages"));

    // 顺序必须与 Page 枚举一致（setCurrentPage 直接拿枚举值当行号）。
    buildAppearancePage();
    buildTerminalPage();
    buildConnectionPage();
    buildSessionLogPage();
    buildProxyPage();
    buildAiPage();

    connect(m_nav, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0)
            return;
        m_pages->setCurrentIndex(row);
        if (row == int(Page::Ai))
            ensureAiForm();
    });
    m_nav->setCurrentRow(int(Page::Appearance));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &SettingsDialog::reject);

    auto *body = new QHBoxLayout;
    body->setSpacing(12);
    body->addWidget(m_nav);
    body->addWidget(m_pages, 1);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(body, 1);
    layout->addWidget(buttons);

    loadCurrentSettings();

    // 选中外观即实时预览（确认前不落盘；Cancel 经 reject() 还原）。
    // 必须在 loadCurrentSettings 之后再接：回填下拉框不该触发一次换肤。
    // 对应Python: theme.py 单选切换后立即 applyAppearance
    connect(m_appearanceMode, &QComboBox::currentIndexChanged, this, [this](int) {
        ThemeManager::applyTheme(qApp, resolvedAppearance(selectedAppearanceMode()));
    });
    connect(m_terminalThemeMode, &QComboBox::currentIndexChanged, this, &SettingsDialog::updateTerminalPreview);
    connect(m_terminalPreset, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_terminalThemeMode->currentData().toBool()) {
            m_hasFixedPresetChoice = true;
            updateTerminalPreview();
        }
    });
    theme::onThemeChanged(this, [this] { updateTerminalPreview(); });
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, this, [this] {
        const QString appearance = resolvedAppearance(selectedAppearanceMode());
        if (isVisible() && theme::tokens().dark != (appearance == QLatin1String("dark")))
            ThemeManager::applyTheme(qApp, appearance);
    });
#endif
    updateTerminalPreview();
}

void SettingsDialog::setCurrentPage(Page page)
{
    const int row = int(page);
    if (row >= 0 && row < m_nav->count())
        m_nav->setCurrentRow(row);
}

SettingsDialog::Page SettingsDialog::currentPage() const
{
    return Page(qMax(0, m_nav->currentRow()));
}

QVBoxLayout *SettingsDialog::addPage(Page page, const QString &title)
{
    Q_ASSERT(m_pages->count() == int(page));   // 建页顺序与枚举错位时立刻暴露
    Q_UNUSED(page);
    m_nav->addItem(title);

    // 内容放进滚动区：页面再长也不会把对话框撑出屏幕。
    auto *scroll = new QScrollArea(m_pages);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(4, 0, 12, 0);
    layout->setSpacing(10);
    scroll->setWidget(content);
    m_pages->addWidget(scroll);
    return layout;
}

QFormLayout *SettingsDialog::addSection(QVBoxLayout *pageLayout, const QString &title)
{
    QWidget *host = pageLayout->parentWidget();
    auto *heading = new QLabel(title, host);
    QFont f = heading->font();
    f.setBold(true);
    heading->setFont(f);
    pageLayout->addWidget(heading);

    auto *form = new QFormLayout;
    form->setContentsMargins(0, 0, 0, 8);
    form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    pageLayout->addLayout(form);
    return form;
}

// 外观页：主题 + 语言 + 两处列表字号。
// 对应Python: theme.py 的 dark/light 单选 + cube-shell.py::show_language_settings
void SettingsDialog::buildAppearancePage()
{
    QVBoxLayout *page = addPage(Page::Appearance, tr("外观"));
    QWidget *host = page->parentWidget();

    QFormLayout *themeForm = addSection(page, tr("主题"));
    m_appearanceMode = new QComboBox(host);
    m_appearanceMode->setObjectName(QStringLiteral("appearanceMode"));
    // 问不到系统配色的 Qt 版本（< 6.5）不提供这一项，免得选了没反应。
    if (ThemeManager::canFollowSystem())
        m_appearanceMode->addItem(tr("跟随系统"), QStringLiteral("system"));
    for (const QString &name : ThemeManager::availableThemes()) {
        m_appearanceMode->addItem(
            name.compare(QLatin1String("light"), Qt::CaseInsensitive) == 0
                ? tr("亮色") : tr("暗色"),
            name);
    }
    unifyFieldWidth(m_appearanceMode);
    themeForm->addRow(tr("界面主题"), m_appearanceMode);

    m_terminalThemeMode = new QComboBox(host);
    m_terminalThemeMode->setObjectName(QStringLiteral("terminalThemeMode"));
    m_terminalThemeMode->addItem(tr("跟随界面"), true);
    m_terminalThemeMode->addItem(tr("固定方案"), false);
    m_terminalThemeMode->setAccessibleName(tr("终端配色"));
    m_terminalPreset = new QComboBox(host);
    m_terminalPreset->setObjectName(QStringLiteral("terminalPreset"));
    m_terminalPreset->setAccessibleName(tr("固定方案"));
    for (const QString &name : QTermWidget::availableColorSchemes())
        m_terminalPreset->addItem(QTermWidget::colorSchemeDisplayName(name), name);
    addFullTextToolTip(m_terminalPreset);
    m_followedPreset = new QLabel(host);
    theme::setTone(m_followedPreset, theme::Tone::Muted);
    auto *paletteFields = new QHBoxLayout;
    paletteFields->addWidget(m_terminalThemeMode);
    paletteFields->addWidget(m_terminalPreset, 1);
    paletteFields->addWidget(m_followedPreset, 1);
    themeForm->addRow(tr("终端配色"), paletteFields);

    m_terminalPreview = new QTermWidget(0, host);
    m_terminalPreview->setObjectName(QStringLiteral("terminalThemePreview"));
    m_terminalPreview->setFocusProxy(nullptr);
    m_terminalPreview->setFocusPolicy(Qt::NoFocus);
    m_terminalPreview->terminalDisplay()->setFocusPolicy(Qt::NoFocus);
    m_terminalPreview->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_terminalPreview->setTerminalSizeHint(false);
    m_terminalPreview->setHistorySize(0);
    m_terminalPreview->setMargin(8);
    const auto &state = GlobalState::instance();
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (!state.fontFamily().isEmpty())
        font.setFamily(state.fontFamily());
    font.setPointSize(qBound(8, state.fontSize(), 40));
    m_terminalPreview->setTerminalFont(font);
    m_terminalPreview->setFixedHeight(4 * m_terminalPreview->terminalDisplay()->fontHeight() + 16);
    m_terminalPreview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    // A resize can reflow the screen and clear selection. Repaint the sample
    // at the new grid size using terminal output only; no shell is started.
    connect(m_terminalPreview->session(), &Konsole::Session::terminalSizeApplied,
            m_terminalPreview, [preview = m_terminalPreview] {
        static const QByteArray sample = "\033[?25l\033[2J\033[H$ tail deploy.log\r\n"
                                         "\033[32mINFO\033[0m  connected\r\n"
                                         "\033[33mWARN\033[0m  retry scheduled\r\n"
                                         "      release.log";
        preview->session()->onReceiveBlock(sample.constData(), sample.size());
        preview->setSelectionStart(3, 6);
        preview->setSelectionEnd(3, 16);
    });
    themeForm->addRow(m_terminalPreview);
    auto *tip = new QLabel(tr("选中即可实时预览，点“确定”后应用并保存。"), host);
    tip->setWordWrap(true);
    theme::setTone(tip, theme::Tone::Muted);
    themeForm->addRow(tip);

    QFormLayout *langForm = addSection(page, tr("语言"));
    m_language = new QComboBox(host);
    m_language->setObjectName(QStringLiteral("applicationLanguage"));
    const auto langs = LanguageManager::supportedLanguages();
    for (const LanguageInfo &info : langs)
        m_language->addItem(QStringLiteral("%1 (%2)").arg(info.nativeName, info.code), info.code);
    unifyFieldWidth(m_language);
    addFullTextToolTip(m_language);
    langForm->addRow(tr("选择应用程序语言"), m_language);

    QFormLayout *listForm = addSection(page, tr("列表"));
    // 设备列表（左侧分组/设备树）字号，与终端字号相互独立。
    m_deviceListFontSize = new QSpinBox(host);
    m_deviceListFontSize->setRange(8, 40);
    unifyFieldWidth(m_deviceListFontSize);
    listForm->addRow(tr("设备列表字体大小:"), m_deviceListFontSize);

    // 文件目录树字号独立于终端和设备列表；名称沿用“SFTP 列表”，实际同时
    // 应用于本地连接与远程连接，避免同一文件区域在两种会话下字号不一致。
    m_sftpListFontSize = new QSpinBox(host);
    m_sftpListFontSize->setObjectName(QStringLiteral("sftpListFontSize"));
    m_sftpListFontSize->setRange(8, 40);
    m_sftpListFontSize->setToolTip(tr("本地与远程 SFTP 文件目录树的字号，保存后立即生效。"));
    unifyFieldWidth(m_sftpListFontSize);
    listForm->addRow(tr("SFTP 列表字体大小:"), m_sftpListFontSize);

    page->addStretch(1);
}

// 终端页：字体 / 编码 / 回滚 / 补全 / 关闭确认。
// 对应Python: theme.py::apply_font_settings
void SettingsDialog::buildTerminalPage()
{
    QVBoxLayout *page = addPage(Page::Terminal, tr("终端"));
    QWidget *host = page->parentWidget();

    QFormLayout *fontForm = addSection(page, tr("字体与编码"));
    m_fontFamily = new QFontComboBox(host);
    m_fontFamily->setFontFilters(QFontComboBox::MonospacedFonts);
    unifyFieldWidth(m_fontFamily);
    addFullTextToolTip(m_fontFamily);
    fontForm->addRow(tr("终端字体"), m_fontFamily);

    m_fontSize = new QSpinBox(host);
    m_fontSize->setRange(8, 40);
    unifyFieldWidth(m_fontSize);
    fontForm->addRow(tr("终端字体大小:"), m_fontSize);

    m_encoding = new QComboBox(host);
    m_encoding->addItems({QStringLiteral("UTF-8"), QStringLiteral("GBK"),
                          QStringLiteral("GB2312")});
    unifyFieldWidth(m_encoding);
    addFullTextToolTip(m_encoding);
    fontForm->addRow(tr("默认终端编码："), m_encoding);

    QFormLayout *behaviorForm = addSection(page, tr("行为"));
    // 回滚行数：决定能往回翻多少输出，也决定「查找」能检索到多大范围。
    m_scrollback = new QSpinBox(host);
    m_scrollback->setRange(0, 1000000);
    m_scrollback->setSingleStep(1000);
    m_scrollback->setSuffix(tr(" 行"));
    m_scrollback->setSpecialValueText(tr("不保留"));   // 0
    m_scrollback->setToolTip(tr("终端保留的历史输出行数，也是“查找”能检索的范围。\n"
                                "行数越大越占内存，排查线上日志建议 10000 以上。"));
    unifyFieldWidth(m_scrollback);
    behaviorForm->addRow(tr("终端回滚行数："), m_scrollback);

    // 命令补全总开关：关掉后终端输入时不再弹候选窗、Ctrl+Space 也不唤起。
    // 默认开启，保持加开关之前的行为；历史命令始终照常记录。
    m_commandCompletion = new QCheckBox(tr("启用（输入时自动弹出候选，Ctrl+Space 手动唤起）"), host);
    m_commandCompletion->setToolTip(tr("开启后在终端输入时自动弹出命令补全候选（历史命令 + 常用命令）。\n"
                                       "关闭则完全不弹候选窗，Ctrl+Space 也不再唤起。"));
    behaviorForm->addRow(tr("终端命令补全："), m_commandCompletion);

    // 关闭确认：两个开关与确认框里的"不再提示"是同一份设置，
    // 在确认框里勾掉之后从这里恢复。
    m_confirmCloseSession = new QCheckBox(tr("关闭活动会话前确认"), host);
    m_confirmCloseSession->setToolTip(tr("关闭仍连着的会话标签（或正在运行的本机终端）前弹出确认。"));
    behaviorForm->addRow(tr("关闭确认："), m_confirmCloseSession);
    m_confirmQuit = new QCheckBox(tr("有活动会话时退出前确认"), host);
    m_confirmQuit->setToolTip(tr("还有活动会话时退出应用前弹出确认，避免误触丢掉全部连接。"));
    behaviorForm->addRow(QString(), m_confirmQuit);

    page->addStretch(1);
}

// SSH 连接页：超时 / 主机密钥校验 / 保活。
void SettingsDialog::buildConnectionPage()
{
    QVBoxLayout *page = addPage(Page::Connection, tr("SSH 连接"));
    QWidget *host = page->parentWidget();

    QFormLayout *connForm = addSection(page, tr("建立连接"));
    m_sshTimeout = new QSpinBox(host);
    m_sshTimeout->setRange(5, 600);
    m_sshTimeout->setSuffix(tr(" 秒"));
    unifyFieldWidth(m_sshTimeout);
    connForm->addRow(tr("SSH 连接超时："), m_sshTimeout);

    // 主机密钥校验策略：决定首次连接或密钥变更时如何提示/阻断。
    m_hostKeyVerification = new QComboBox(host);
    m_hostKeyVerification->addItem(tr("询问（首次连接确认，变更时阻断）"), 1); // Ask
    m_hostKeyVerification->addItem(tr("自动接受新密钥并保存"), 2);            // AcceptNew
    m_hostKeyVerification->addItem(tr("严格（拒绝未知和变更）"), 0);           // Strict
    m_hostKeyVerification->addItem(tr("关闭校验"), 3);                        // Off
    m_hostKeyVerification->setToolTip(tr("严格模式会拒绝任何未知或已变更密钥的主机；\n"
                                         "询问模式会在首次连接时弹窗确认；\n"
                                         "自动接受新模式会静默记录首次密钥但拒绝变更。"));
    unifyFieldWidth(m_hostKeyVerification);
    addFullTextToolTip(m_hostKeyVerification);
    connForm->addRow(tr("SSH 主机密钥校验："), m_hostKeyVerification);

    QFormLayout *keepForm = addSection(page, tr("保活"));
    m_keepaliveEnabled = new QCheckBox(tr("启用 SSH 保活"), host);
    m_keepaliveEnabled->setToolTip(tr("周期性发送 SSH keepalive，防止 NAT/防火墙切断空闲连接。"));
    keepForm->addRow(tr("SSH 保活："), m_keepaliveEnabled);

    m_keepaliveInterval = new QSpinBox(host);
    m_keepaliveInterval->setRange(5, 600);
    m_keepaliveInterval->setSuffix(tr(" 秒"));
    m_keepaliveInterval->setToolTip(tr("向服务器发送 keepalive 的间隔。"));
    unifyFieldWidth(m_keepaliveInterval);
    keepForm->addRow(tr("保活间隔："), m_keepaliveInterval);

    m_keepaliveGrace = new QSpinBox(host);
    m_keepaliveGrace->setRange(10, 300);
    m_keepaliveGrace->setSuffix(tr(" 秒"));
    m_keepaliveGrace->setToolTip(tr("连续多久未收到 keepalive 应答后判定连接已断开。"));
    unifyFieldWidth(m_keepaliveGrace);
    keepForm->addRow(tr("无响应判定断开："), m_keepaliveGrace);
    // 保活关掉时下面两项不起作用，置灰免得让人以为还在生效。
    const auto syncKeepalive = [this](bool on) {
        m_keepaliveInterval->setEnabled(on);
        m_keepaliveGrace->setEnabled(on);
    };
    connect(m_keepaliveEnabled, &QCheckBox::toggled, this, syncKeepalive);
    syncKeepalive(m_keepaliveEnabled->isChecked());

    page->addStretch(1);
}

// 会话日志录制页（SSH/Telnet/串口 共用；C++ 独有，只写 GlobalState）。
void SettingsDialog::buildSessionLogPage()
{
    QVBoxLayout *page = addPage(Page::SessionLog, tr("会话日志"));
    QWidget *host = page->parentWidget();

    QFormLayout *form = addSection(page, tr("录制"));
    auto *logDirRow = new QWidget(host);
    auto *logDirLayout = new QHBoxLayout(logDirRow);
    logDirLayout->setContentsMargins(0, 0, 0, 0);
    m_logDir = new QLineEdit(logDirRow);
    m_logDir->setPlaceholderText(tr("留空使用默认目录（数据目录/session-logs）"));
    m_logDir->setToolTip(tr("会话日志的保存目录。"));
    auto *browseBtn = new QPushButton(tr("浏览…"), logDirRow);
    connect(browseBtn, &QPushButton::clicked, this, [this]() {
        const QString d = QFileDialog::getExistingDirectory(
            this, tr("选择会话日志目录"), m_logDir->text());
        if (!d.isEmpty())
            m_logDir->setText(d);
    });
    logDirLayout->addWidget(m_logDir, 1);
    logDirLayout->addWidget(browseBtn);
    form->addRow(tr("日志录制目录："), logDirRow);

    m_logAutoName = new QCheckBox(tr("自动按“设备名 + 时间”命名"), host);
    m_logAutoName->setToolTip(tr("开启后录制直接落到上面目录，无需每次另存为。"));
    form->addRow(tr("日志命名："), m_logAutoName);

    m_logTimestamps = new QCheckBox(tr("行首加时间戳"), host);
    m_logTimestamps->setToolTip(tr("审计定位用：在每行输出前加 [HH:MM:SS.zzz]。"));
    form->addRow(tr("日志时间戳："), m_logTimestamps);

    QFormLayout *rotateForm = addSection(page, tr("轮转"));
    m_logMaxMB = new QSpinBox(host);
    m_logMaxMB->setRange(0, 10240);
    m_logMaxMB->setSuffix(tr(" MB"));
    m_logMaxMB->setSpecialValueText(tr("不轮转"));
    m_logMaxMB->setToolTip(tr("单个日志文件超过该大小就切到新卷；0 表示不轮转。"));
    unifyFieldWidth(m_logMaxMB);
    rotateForm->addRow(tr("单文件上限："), m_logMaxMB);

    m_logBackupCount = new QSpinBox(host);
    m_logBackupCount->setRange(1, 100);
    m_logBackupCount->setToolTip(tr("轮转时保留的历史卷数，最老的超出即删除。"));
    unifyFieldWidth(m_logBackupCount);
    rotateForm->addRow(tr("保留卷数："), m_logBackupCount);

    page->addStretch(1);
}

// 代理页：那份「全局代理」。设备的代理类型选「全局代理」时取的就是这里。
// Python 版没有代理功能，故无对应实现。
void SettingsDialog::buildProxyPage()
{
    QVBoxLayout *page = addPage(Page::Proxy, tr("代理"));
    QWidget *host = page->parentWidget();

    auto *tip = new QLabel(
        tr("这里配置的是「全局代理」：在设备的代理类型里选「全局代理」的设备都走这一份，\n"
           "改一处即全部生效。设备也可以各自配自己的代理，与这份互不影响。"),
        host);
    tip->setWordWrap(true);
    theme::setTone(tip, theme::Tone::Muted);
    page->addWidget(tip);

    // 关掉「全局代理」这一项：这一页**自己就是**全局代理，选出 Global→Global
    // 是唯一的无限递归入口（见 ProxySettingsWidget::setGlobalOptionEnabled）。
    m_proxy = new ProxySettingsWidget(host);
    m_proxy->setGlobalOptionEnabled(false);
    page->addWidget(m_proxy);
    page->addStretch(1);
}

// AI 页：只搭容器，表单在首次进入该页时由 ensureAiForm 创建。
void SettingsDialog::buildAiPage()
{
    m_aiPageLayout = addPage(Page::Ai, tr("AI 助手"));
}

void SettingsDialog::ensureAiForm()
{
    if (m_ai)
        return;
    m_ai = new AiSettingsWidget(m_aiPageLayout->parentWidget());
    m_ai->setObjectName(QStringLiteral("aiSettingsForm"));
    m_aiPageLayout->addWidget(m_ai);
    m_aiPageLayout->addStretch(1);
}

QString SettingsDialog::selectedAppearanceMode() const
{
    const QString mode = m_appearanceMode->currentData().toString();
    return mode.isEmpty() ? m_originalAppearance : mode;
}

// "system" 解析成当前系统配色；问不到时保持打开对话框时的外观不变。
QString SettingsDialog::resolvedAppearance(const QString &mode) const
{
    return ThemeManager::resolveAppearanceMode(mode, m_originalAppearance);
}

TerminalThemePreference SettingsDialog::selectedTerminalTheme() const
{
    if (m_terminalThemeMode->currentData().toBool())
        return {};
    return {m_terminalPreset->currentData().toString()};
}

void SettingsDialog::updateTerminalPreview()
{
    const bool follow = m_terminalThemeMode->currentData().toBool();
    m_terminalPreset->setVisible(!follow);
    m_followedPreset->setVisible(follow);
    const QString name = selectedTerminalTheme().schemeFor(resolvedAppearance(selectedAppearanceMode()));
    if (follow && !m_hasFixedPresetChoice)
        m_terminalPreset->setCurrentIndex(m_terminalPreset->findData(name));
    m_followedPreset->setText(QTermWidget::colorSchemeDisplayName(name));
    m_terminalPreview->setColorScheme(name);
}

void SettingsDialog::setProxyDeviceCatalog(const QList<ProxyDeviceItem> &devices)
{
    // excludeId 留空：全局代理不属于任何设备，没有"自己"要排除。
    // （成环由连接期的 flattenJumpChain 兜住——某台跳板机自己又选了「全局代理」
    //   而全局代理正是跳转服务器时会绕回来。）
    m_proxy->setDeviceCatalog(devices);
}

void SettingsDialog::setHasStoredProxyPassword(bool has) { m_proxy->setHasStoredPassword(has); }
bool SettingsDialog::proxyPasswordEdited() const { return m_proxy->passwordEdited(); }
QString SettingsDialog::proxyPassword() const { return m_proxy->config().password; }

// 对应Python: function/theme.py::MainWindow._load_current_settings
// QSettings 优先，缺省回退 GlobalState（theme.json，与 Python 版共享）。
void SettingsDialog::loadCurrentSettings()
{
    GlobalState &state = GlobalState::instance();
    QSettings qs;

    // 外观：打开时**实际生效**的是 state.appearance()（启动时已按模式解析过，
    // 系统切换深浅色时也会同步更新），Cancel 就还原到它。
    // 模式（跟随系统 / 深 / 浅）只存 GlobalState：这是 C++ 独有的键，
    // 理由同下面的代理——不再造 QSettings 里的第二份真相。
    m_originalAppearance = state.appearance();
    int modeIdx = m_appearanceMode->findData(state.appearanceMode());
    if (modeIdx < 0)   // 存的是 "system" 但这个 Qt 版本不支持 → 落到当前外观
        modeIdx = m_appearanceMode->findData(m_originalAppearance);
    m_appearanceMode->setCurrentIndex(qMax(0, modeIdx));

    const auto terminal = state.terminalThemePreference();
    m_hasFixedPresetChoice = !terminal.fixedScheme.isEmpty();
    m_terminalThemeMode->setCurrentIndex(m_terminalThemeMode->findData(terminal.fixedScheme.isEmpty()));
    const QString scheme = terminal.schemeFor(m_originalAppearance);
    // Preserve custom file paths and temporarily unavailable saved schemes.
    if (m_terminalPreset->findData(scheme) < 0)
        m_terminalPreset->addItem(scheme, scheme);
    m_terminalPreset->setCurrentIndex(m_terminalPreset->findData(scheme));

    const int langIdx = m_language->findData(LanguageManager::instance().currentLanguage());
    if (langIdx >= 0)
        m_language->setCurrentIndex(langIdx);

    const QString family =
        qs.value(settings_keys::kFontFamily, state.fontFamily()).toString();
    if (!family.isEmpty())
        m_fontFamily->setCurrentFont(QFont(family));
    m_fontSize->setValue(qs.value(settings_keys::kFontSize, state.fontSize()).toInt());
    m_deviceListFontSize->setValue(
        qs.value(settings_keys::kDeviceListFontSize, state.deviceListFontSize()).toInt());
    m_sftpListFontSize->setValue(
        qs.value(settings_keys::kSftpListFontSize, state.sftpListFontSize()).toInt());

    m_sshTimeout->setValue(qs.value(
        settings_keys::kSshTimeout,
        state.sshConnectTimeoutSeconds()).toInt());

    const int encIdx = m_encoding->findText(
        qs.value(settings_keys::kEncoding, QStringLiteral("UTF-8")).toString());
    if (encIdx >= 0)
        m_encoding->setCurrentIndex(encIdx);

    m_scrollback->setValue(
        qs.value(settings_keys::kScrollback, state.scrollbackLines()).toInt());

    m_commandCompletion->setChecked(
        qs.value(settings_keys::kCommandCompletion,
                 state.commandCompletionEnabled()).toBool());

    m_confirmCloseSession->setChecked(
        qs.value(QLatin1String(app_settings::kConfirmCloseSession), true).toBool());
    m_confirmQuit->setChecked(
        qs.value(QLatin1String(app_settings::kConfirmQuit), true).toBool());

    const int hkv = qs.value(settings_keys::kHostKeyVerification,
                             state.hostKeyVerification()).toInt();
    const int hkvIdx = m_hostKeyVerification->findData(hkv);
    if (hkvIdx >= 0)
        m_hostKeyVerification->setCurrentIndex(hkvIdx);

    m_keepaliveEnabled->setChecked(
        qs.value(settings_keys::kKeepaliveEnabled, state.sshKeepaliveEnabled()).toBool());
    m_keepaliveInterval->setValue(
        qs.value(settings_keys::kKeepaliveInterval, state.sshKeepaliveIntervalSeconds()).toInt());
    m_keepaliveGrace->setValue(
        qs.value(settings_keys::kKeepaliveGrace, state.sshKeepaliveGraceSeconds()).toInt());

    // 全局代理：**只从 GlobalState 读**，不走 QSettings。
    //
    // 上面每一项都是双写（QSettings + theme.json），因为那些键 Python 版也在用。
    // 代理是 C++ 独有的，而真正读它的只有 GlobalState::sshProxyConfig()
    //（SshClient 建连时取），再存一份 QSettings 副本就是造出第二个真相源——
    // 两边一旦不一致，连接期用的是哪一份完全看不出来。
    m_proxy->setConfig(state.sshProxyConfig());

    // 会话日志录制：同为 C++ 独有，读它的只有录制路径（SshTerminalWidget），
    // 与代理同理只走 GlobalState 单一真相源。
    m_logDir->setText(state.sessionLogDir());
    m_logAutoName->setChecked(state.sessionLogAutoName());
    m_logTimestamps->setChecked(state.sessionLogTimestamps());
    m_logMaxMB->setValue(state.sessionLogMaxMB());
    m_logBackupCount->setValue(state.sessionLogBackupCount());
}

int SettingsDialog::sshTimeoutSeconds() const
{
    return m_sshTimeout->value();
}

QString SettingsDialog::terminalEncoding() const
{
    return m_encoding->currentText();
}

// 对应Python: function/theme.py::MainWindow._set_appearance / apply_font_settings
void SettingsDialog::accept()
{
    GlobalState &state = GlobalState::instance();
    QSettings qs;

    // 代理页先校验，不通过就停在原地。填了一半的代理配置比压根不填更糟：
    // 连接期只会得到一句"连接超时"，没人能从那句话看出是代理地址空着。
    QString proxyErr;
    if (!m_proxy->validate(&proxyErr)) {
        setCurrentPage(Page::Proxy);
        QMessageBox::warning(this, tr("代理设置"), proxyErr);
        return;   // 刻意不调 QDialog::accept()：对话框留着让用户改
    }

    // AI 页：只有用户进过这一页才有表单（惰性创建）。它自己校验并落盘
    //（ai.json + 钥匙串），失败时已弹出原因——同样停在原地，且排在其余设置
    // 落盘之前，免得"前半截存了、后半截没存"。
    if (m_ai) {
        if (!m_ai->save()) {
            setCurrentPage(Page::Ai);
            return;
        }
        emit aiSettingsSaved();
    }

    const QString langCode = m_language->currentData().toString();
    auto &language = LanguageManager::instance();
    if (langCode != language.currentLanguage() && !language.setLanguage(langCode)) {
        setCurrentPage(Page::Appearance);
        QMessageBox::warning(this, tr("语言设置"),
                             QCoreApplication::translate("cubeshell::MainWindow", "加载失败")
                                 + QStringLiteral(": ") + LanguageManager::displayName(langCode));
        return;
    }

    // 外观：实时预览已应用，这里确认并落盘。
    // theme.json 的 appearance 写解析后的 dark/light（Python 版只认这两个值），
    // "跟随系统"这个意图另存在 appearance_mode。
    const QString appearanceMode = selectedAppearanceMode();
    const QString appearance = resolvedAppearance(appearanceMode);
    const bool appearanceDirty = appearance != state.appearance();
    const TerminalThemePreference terminal = selectedTerminalTheme();
    if (appearanceDirty || appearanceMode != state.appearanceMode()
        || terminal.fixedScheme != state.terminalThemePreference().fixedScheme) {
        QString error;
        if (!state.saveAppearance(appearanceMode, appearance, terminal, &error)) {
            setCurrentPage(Page::Appearance);
            QMessageBox::warning(this, windowTitle(), tr("保存设置失败: %1").arg(error));
            return;
        }
    }
    ThemeManager::applyTheme(qApp, appearance);

    const QString family = m_fontFamily->currentFont().family();
    const int size = m_fontSize->value();
    const bool fontDirty = family != state.fontFamily() || size != state.fontSize();
    state.setFont(family, size);

    const int deviceListSize = m_deviceListFontSize->value();
    const bool deviceListFontDirty = deviceListSize != state.deviceListFontSize();
    state.setDeviceListFontSize(deviceListSize);

    const int sftpListSize = m_sftpListFontSize->value();
    const bool sftpListFontDirty = sftpListSize != state.sftpListFontSize();
    state.setSftpListFontSize(sftpListSize);

    state.setSshConnectTimeoutSeconds(m_sshTimeout->value());
    state.setHostKeyVerification(m_hostKeyVerification->currentData().toInt());
    state.setSshKeepaliveEnabled(m_keepaliveEnabled->isChecked());
    state.setSshKeepaliveIntervalSeconds(m_keepaliveInterval->value());
    state.setSshKeepaliveGraceSeconds(m_keepaliveGrace->value());

    // 全局代理：只写 GlobalState（理由见 loadCurrentSettings 里那段）。
    // 口令不在这里——writeJson 不写它，落钥匙串由 MainWindow 在本对话框
    // 返回之后办（见 proxyPasswordEdited()）。
    state.setSshProxyConfig(m_proxy->config());

    // 会话日志录制：同样只写 GlobalState（单一真相源）。
    state.setSessionLogDir(m_logDir->text().trimmed());
    state.setSessionLogAutoName(m_logAutoName->isChecked());
    state.setSessionLogTimestamps(m_logTimestamps->isChecked());
    state.setSessionLogMaxMB(m_logMaxMB->value());
    state.setSessionLogBackupCount(m_logBackupCount->value());

    const int scrollback = m_scrollback->value();
    const bool scrollbackDirty = scrollback != state.scrollbackLines();
    state.setScrollbackLines(scrollback);

    const bool completion = m_commandCompletion->isChecked();
    const bool completionDirty = completion != state.commandCompletionEnabled();
    state.setCommandCompletionEnabled(completion);

    // QSettings 持久化（本对话框全部设置项）。
    qs.setValue(settings_keys::kTheme, appearance);
    qs.setValue(settings_keys::kLanguage, langCode);
    qs.setValue(settings_keys::kFontFamily, family);
    qs.setValue(settings_keys::kFontSize, size);
    qs.setValue(settings_keys::kDeviceListFontSize, deviceListSize);
    qs.setValue(settings_keys::kSftpListFontSize, sftpListSize);
    qs.setValue(settings_keys::kSshTimeout, m_sshTimeout->value());
    qs.setValue(settings_keys::kEncoding, m_encoding->currentText());
    qs.setValue(settings_keys::kScrollback, scrollback);
    qs.setValue(settings_keys::kCommandCompletion, completion);
    qs.setValue(QLatin1String(app_settings::kConfirmCloseSession),
                m_confirmCloseSession->isChecked());
    qs.setValue(QLatin1String(app_settings::kConfirmQuit), m_confirmQuit->isChecked());
    qs.setValue(settings_keys::kHostKeyVerification, m_hostKeyVerification->currentData().toInt());
    qs.setValue(settings_keys::kKeepaliveEnabled, m_keepaliveEnabled->isChecked());
    qs.setValue(settings_keys::kKeepaliveInterval, m_keepaliveInterval->value());
    qs.setValue(settings_keys::kKeepaliveGrace, m_keepaliveGrace->value());

    // theme.json 同步写回（与 Python 版共享配置）。
    QString err;
    if (!state.saveTheme(&err) && !err.isEmpty())
        QMessageBox::warning(this, windowTitle(), tr("保存设置失败: %1").arg(err));

    if (appearanceDirty)
        emit appearanceChanged(appearance);
    if (fontDirty)
        emit fontChanged(family, size);
    if (deviceListFontDirty)
        emit deviceListFontSizeChanged(deviceListSize);
    if (sftpListFontDirty)
        emit sftpListFontSizeChanged(sftpListSize);
    if (scrollbackDirty)
        emit scrollbackLinesChanged(scrollback);
    if (completionDirty)
        emit commandCompletionEnabledChanged(completion);

    QDialog::accept();
}

// Cancel/Esc：撤销主题实时预览，恢复打开对话框时的外观。
void SettingsDialog::reject()
{
    const QString committed = GlobalState::instance().appearance();
    if (theme::tokens().dark != (committed == QLatin1String("dark")))
        ThemeManager::applyTheme(qApp, committed);
    QDialog::reject();
}

} // namespace cubeshell
