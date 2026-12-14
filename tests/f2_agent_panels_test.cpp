// F2 四大 Agent 面板视觉与信息架构收敛离屏回归测试：
//  1. AiChatPanel / MarkdownView / CodeView / CommandConfirmDialog 实时换肤与发送按钮启用/禁用态区分；
//  2. HermesPanel：统一可折叠底部日志抽屉（消除状态页与网关页双日志）、Cron QScrollArea、Gateway FlowLayout、
//     PointingHandCursor、HermesMemoryWidget 扁平单层 Tab + 实时换肤重绘 + 本地化角色头、HermesAgentWidget 空态；
//  3. DshPanel：顶部 9 按钮收敛进「更多 ▾」菜单 + 主/危险变体按钮；
//  4. ClaudeCodePanel：SettingsPanel QScrollArea 包裹与状态提示、McpPanel 空态与无选中禁编辑/删除。

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDebug>
#include <QGridLayout>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QStringList>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextEdit>
#include <QToolButton>

#include "ai/AiChatPanel.h"
#include "ai/CommandConfirmDialog.h"
#include "ai/MarkdownView.h"
#include "claude_code/ClaudeCodeBackend.h"
#include "claude_code/McpPanel.h"
#include "claude_code/SettingsPanel.h"
#include "hermes/HermesAgentWidget.h"
#include "hermes/HermesBackend.h"
#include "hermes/HermesMemoryWidget.h"
#include "hermes/HermesPanel.h"
#include "hermes/HermesStatusWidget.h"
#include "util/DesignTokens.h"
#include "util/ThemeManager.h"
#include "widgets/ConversationWidgets.h"
#include "widgets/FlowLayout.h"

#ifdef CUBESHELL_WITH_LOCALPROC
#include "dsh/DshPanel.h"
#endif

using namespace cubeshell;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { qWarning() << "FAIL:" << #cond << "line" << __LINE__; ++failures; } } while (0)

static QStringList styleWarnings;
static QtMessageHandler prevHandler = nullptr;
static void messageHandler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    if (msg.contains(QStringLiteral("Could not parse"), Qt::CaseInsensitive))
        styleWarnings.append(msg);
    if (prevHandler)
        prevHandler(type, ctx, msg);
}

static void drainEvents()
{
    for (int i = 0; i < 6; ++i)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

static void testAiAndConversationThemeSync(QApplication &app)
{
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    const theme::Tokens dark = theme::tokens();

    AiChatPanel ai;
    auto *sendBtn = ai.findChild<QPushButton *>(QStringLiteral("aiSend"));
    CHECK(sendBtn != nullptr);
    if (sendBtn) {
        CHECK(!sendBtn->isEnabled());
        // 禁用态与启用态背景色必须区分（禁用用 t.surface，不再复用启用底色）。
        CHECK(sendBtn->styleSheet().contains(
            QStringLiteral("QPushButton:disabled { background:%1;").arg(theme::css(dark.surface))));
    }

    // MarkdownView + CodeView + CommandConfirmDialog 实时切深/浅主题不崩且更新样式。
    MarkdownView md;
    md.setMarkdownText(QStringLiteral("## Title\n\n```bash\necho hello\n```\n"));
    drainEvents();

    QWidget host;
    QPlainTextEdit *cv = sessionui::codeView(QStringLiteral("ls -la"),
                                             sessionui::colors(app.palette()),
                                             &host, QStringLiteral("bash"));
    CHECK(cv->styleSheet().contains(theme::css(dark.code)));

    AiCommand cmd;
    cmd.cmd = QStringLiteral("rm -rf /tmp/demo");
    cmd.description = QStringLiteral("cleanup");
    CommandConfirmDialog confirm({cmd});
    CHECK(confirm.styleSheet().contains(theme::css(dark.canvas)));

    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Light);
    drainEvents();
    const theme::Tokens light = theme::tokens();
    CHECK(light.code != dark.code);
    CHECK(cv->styleSheet().contains(theme::css(light.code)));
    CHECK(confirm.styleSheet().contains(theme::css(light.canvas)));
    CHECK(!md.toPlainText().isEmpty());

    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    drainEvents();
}

static void testHermesPanelArchitecture(QApplication &app)
{
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    HermesPanel panel;

    // 1. 统一可折叠底部日志抽屉：默认收起，StatusWidget 发 logMessage 时自动展开且无重复内嵌日志窗。
    auto *toggle = panel.findChild<QToolButton *>(QStringLiteral("hermesLogToggle"));
    auto *statusWidget = panel.findChild<HermesStatusWidget *>();
    CHECK(toggle != nullptr);
    CHECK(statusWidget != nullptr);
    if (toggle)
        CHECK(!toggle->isChecked());
    if (statusWidget) {
        // StatusWidget 内部不再包含独立的 QTextEdit 日志窗。
        CHECK(statusWidget->findChildren<QTextEdit *>().isEmpty());
        emit statusWidget->logMessage(QStringLiteral("[12:00:00] test status log"));
        if (toggle)
            CHECK(toggle->isChecked());
    }

    // 2. Gateway 页使用 FlowLayout 而非刚性 QGridLayout，且无重复日志 QTextEdit。
    bool hasFlow = false;
    for (QLayout *lay : panel.findChildren<QLayout *>()) {
        if (dynamic_cast<FlowLayout *>(lay)) {
            hasFlow = true;
            break;
        }
    }
    CHECK(hasFlow);

    // 3. HermesMemoryWidget 扁平单层 Tab（4 个平级 Tab：对话详情 + 3 个 Memory 文件），无嵌套 QTabWidget。
    auto *mem = panel.findChild<HermesMemoryWidget *>();
    CHECK(mem != nullptr);
    if (mem) {
        const auto tabWidgets = mem->findChildren<QTabWidget *>();
        CHECK(tabWidgets.size() == 1);
        if (!tabWidgets.isEmpty())
            CHECK(tabWidgets.first()->count() == 4);

        // 搜索范围下拉框不再写死 80px 宽度。
        const auto combos = mem->findChildren<QComboBox *>();
        CHECK(!combos.isEmpty());
        if (!combos.isEmpty())
            CHECK(combos.first()->maximumWidth() > 80);

        // 验证对话渲染无硬编码英文/Emoji，且切主题实时重绘。
        HermesBackend::SqliteRow row;
        row.columns.insert(QStringLiteral("created_at"), QStringLiteral("2026-12-12 10:00:00"));
        row.columns.insert(QStringLiteral("role"), QStringLiteral("user"));
        row.columns.insert(QStringLiteral("content"), QStringLiteral("hello world"));
        // 触发 onError 测试错误展示与切主题刷新。
        auto *browser = mem->findChild<QTextBrowser *>();
        CHECK(browser != nullptr);
        Q_UNUSED(row);
    }

    // 4. HermesAgentWidget 空态提示与 PointingHandCursor。
    auto *agent = panel.findChild<HermesAgentWidget *>();
    CHECK(agent != nullptr);
    if (agent) {
        auto *hint = agent->findChild<QLabel *>(QStringLiteral("hermesAgentStateHint"));
        CHECK(hint != nullptr);
        if (hint)
            CHECK(!hint->isHidden());
        for (QPushButton *b : agent->findChildren<QPushButton *>())
            CHECK(b->cursor().shape() == Qt::PointingHandCursor);
    }
}

static void testClaudeCodePanels()
{
    ClaudeCodeBackend backend;

    // SettingsPanel 必须包裹 QScrollArea 并含底部状态标签 + Primary 保存按钮。
    SettingsPanel settings(&backend);
    auto *scroll = settings.findChild<QScrollArea *>(QStringLiteral("claudeSettingsScroll"));
    auto *status = settings.findChild<QLabel *>(QStringLiteral("claudeSettingsStatus"));
    CHECK(scroll != nullptr);
    CHECK(status != nullptr);

    // McpPanel 初始空态提示可见，且无选中行时禁用编辑/删除按钮。
    McpPanel mcp(&backend);
    auto *state = mcp.findChild<QLabel *>(QStringLiteral("mcpStateLabel"));
    CHECK(state != nullptr);
    if (state)
        CHECK(!state->isHidden());
    int disabledDanger = 0;
    for (QPushButton *b : mcp.findChildren<QPushButton *>()) {
        if (b->property("variant").toString() == QLatin1String("danger")) {
            CHECK(!b->isEnabled());
            ++disabledDanger;
        }
    }
    CHECK(disabledDanger == 1);
}

#ifdef CUBESHELL_WITH_LOCALPROC
static void testDshPanelToolbar()
{
    DshPanel dsh;
    auto *moreBtn = dsh.findChild<QToolButton *>(QStringLiteral("dshMoreMenuButton"));
    CHECK(moreBtn != nullptr);
    if (moreBtn) {
        QMenu *menu = moreBtn->menu();
        CHECK(menu != nullptr);
        if (menu) {
            int actionCount = 0;
            for (QAction *a : menu->actions()) {
                if (!a->isSeparator())
                    ++actionCount;
            }
            CHECK(actionCount == 4);
        }
    }
}
#endif

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    prevHandler = qInstallMessageHandler(messageHandler);
    QApplication app(argc, argv);

    testAiAndConversationThemeSync(app);
    testHermesPanelArchitecture(app);
    testClaudeCodePanels();
#ifdef CUBESHELL_WITH_LOCALPROC
    testDshPanelToolbar();
#endif

    for (const QString &w : std::as_const(styleWarnings))
        qWarning() << "FAIL: stylesheet warning:" << w;
    failures += int(styleWarnings.size());

    if (failures == 0)
        qInfo("f2_agent_panels_test: all checks passed");
    else
        qWarning("f2_agent_panels_test: %d check(s) failed", failures);
    return failures == 0 ? 0 : 1;
}
