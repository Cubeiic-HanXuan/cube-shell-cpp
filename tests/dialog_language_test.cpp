#include "LanguageManager.h"
#include "ai/AiConversationView.h"
#include <QTextBrowser>
#include <QToolButton>
#include "config/GlobalState.h"
#include "dialogs/ConfirmDialog.h"
#include "dialogs/SnippetsDialog.h"
#include "main_window.h"
#include "device_list_widget.h"
#include "editors/CodeEditor.h"
#include "editors/TextEditor.h"
#include "net_terminal_widget.h"
#include "terminal_tab_widget.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QSettings>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>

using namespace cubeshell;

// Exercise both a never-opened assistant and an already rendered conversation,
// without an AI provider, network request or command execution.
static bool switchAssistantLanguage(QApplication &app, LanguageManager &language)
{
    if (!language.setLanguage("zh_CN"))
        return false;
    AiChatPanel emptyPanel;
    emptyPanel.showNotice([] { return MainWindow::tr("请先连接一个 SSH 会话。"); });
    AiConversationModel model;
    AiConversationView timeline;
    timeline.resize(500, 700);
    timeline.setModel(&model);
    const auto turn = model.beginTurn("用户输入", "fixture");
    AiCommand cmd;
    cmd.cmd = "printf '原文'";
    const auto step = model.addCommand(cmd);
    AiCommandResult result;
    result.stepId = step;
    result.exitCode = 0;
    result.stdoutText = "原文";
    model.setCommandResult(result);
    model.setEntryExpanded(turn, step, true);
    model.finishTurn(AiTurnOutcome::Complete, "回答原文\n\n```text\n数据\n```");
    timeline.show();
    app.processEvents();

    for (const char *code : {"en_US", "zh_CN"}) {
        if (!language.setLanguage(code))
            return false;
        app.sendPostedEvents(nullptr, QEvent::LanguageChange);
        app.processEvents();
        const auto welcome = AiConversationView::tr("AI 运维助手\n\n描述你想完成的任务\n执行过程可随时展开，结果会单独呈现");
        bool foundWelcome = false, foundNotice = false, foundOutput = false;
        for (auto *label : emptyPanel.findChildren<QLabel *>()) {
            foundWelcome |= label->text() == welcome;
            foundNotice |= label->text() == MainWindow::tr("请先连接一个 SSH 会话。");
        }
        for (auto *output : timeline.findChildren<QPlainTextEdit *>("aiOutputText"))
            foundOutput |= output->toPlainText() == result.stdoutText;
        auto *jump = emptyPanel.findChild<QToolButton *>("aiJumpToLatest");
        auto *process = timeline.findChild<QToolButton *>(QStringLiteral("aiProcessToggle_%1").arg(turn));
        auto *toggle = timeline.findChild<QToolButton *>(QStringLiteral("aiCommandToggle_%1").arg(step));
        auto *copy = timeline.findChild<QToolButton *>("aiCopyCode");
        auto *report = timeline.findChild<QTextBrowser *>(QStringLiteral("aiFinalReport_%1").arg(turn));
        if (!foundWelcome || !foundNotice || !foundOutput || !jump || jump->text() != AiConversationView::tr("↓ 回到底部") ||
            !process || process->text() != app.translate("cubeshell::AiTurnWidget", "执行过程") ||
            !toggle || !toggle->isChecked() || toggle->toolTip() != app.translate("cubeshell::EntryWidget", "展开命令及完整输出") ||
            !copy || copy->text() != app.translate("cubeshell::MarkdownView", "复制") ||
            !report || !report->toPlainText().contains("回答原文") || !report->toPlainText().contains("数据")) {
            qWarning() << "Stale AI content after switching to" << code << "welcome:" << foundWelcome
                       << "process:" << (process ? process->text() : QString());
            return false;
        }
    }
    return true;
}

// Switch through the actual settings dialog while a TCP session and an unsaved
// editor are live. A fresh window in each language would miss the original bug.
static bool switchInPlace(QApplication &app, LanguageManager &language)
{
    if (!language.setLanguage("zh_CN"))
        return false;
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost)) {
        qWarning() << "Cannot start loopback fixture:" << server.errorString();
        return false;
    }
    MainWindow window;
    window.show();
    TcpSettings settings;
    settings.mode = "tcp";
    settings.host = "127.0.0.1";
    settings.port = server.serverPort();
    window.openNetTab(settings);
    auto *tabs = window.findChild<TerminalTabWidget *>();
    auto *session = window.findChild<NetTerminalWidget *>();
    auto *search = window.findChild<QLineEdit *>("deviceSearch");
    if (!tabs || !session || !search)
        return false;
    QElapsedTimer deadline;
    deadline.start();
    while ((!session->client()->isOpen() || !server.hasPendingConnections()) && deadline.elapsed() < 3000)
        app.processEvents(QEventLoop::AllEvents, 20);
    auto *peer = server.nextPendingConnection();
    if (!peer) {
        qWarning() << "TCP session did not connect to loopback fixture";
        return false;
    }

    const auto menu = window.menuBar()->actions().first();
    const auto action = menu->menu()->actions().first();
    const auto shortcut = action->shortcut();
    const auto title = tabs->tabText(tabs->currentIndex());
    TextEditor editor;
    editor.setFileLabel("首页"); // User data that happens to be a translation key.
    editor.editor()->insertPlainText("未保存");
    search->setText("工具");
    editor.show();
    SnippetsDialog snippets(&window); // Remains open while application settings change.
    snippets.show();
    auto *draft = window.findChild<QPlainTextEdit *>("aiInput");
    auto *editorMessage = editor.findChild<QLabel *>("editorMessage");
    if (!draft || !editorMessage)
        return false;
    draft->setPlainText("草稿");
    for (const auto &code : {"en_US", "ar_SA", "zh_CN"}) {
        SettingsDialog dialog(&window);
        auto *choice = dialog.findChild<QComboBox *>("applicationLanguage");
        if (!choice || choice->currentData() != language.currentLanguage())
            return false;
        choice->setCurrentIndex(choice->findData(code));
        dialog.accept();
        app.processEvents(); // Deliver Qt's posted LanguageChange to existing windows.
        if (dialog.result() != QDialog::Accepted || language.currentLanguage() != code ||
            GlobalState::instance().language() != code || app.layoutDirection() != QLocale(code).textDirection() ||
            menu->text() != MainWindow::tr("文件") || action->text() != MainWindow::tr("&新增配置") ||
            action->shortcut() != shortcut || tabs->tabText(0) != MainWindow::tr("首页") ||
            search->placeholderText() != DeviceListWidget::tr("搜索设备（名称 / 地址）") || search->text() != "工具" ||
            tabs->currentWidget() != session || tabs->tabText(tabs->currentIndex()) != title ||
            !session->client()->isOpen() || peer->state() != QAbstractSocket::ConnectedState ||
            server.hasPendingConnections() || draft->toPlainText() != "草稿" ||
            snippets.windowTitle() != SnippetsDialog::tr("片段（Snippets）") ||
            editorMessage->text() != TextEditor::tr("就绪") ||
            !editor.isModified() || editor.toPlainText() != "未保存" ||
            editor.windowTitle() != TextEditor::tr("%1%2 - 文本编辑").arg("*", "首页")) {
            qWarning() << "Live switch failed:" << code << menu->text() << action->text()
                       << tabs->tabText(0) << search->placeholderText() << editor.windowTitle();
            return false;
        }
    }
    // Check the old socket still carries bytes, not just that the tab survived.
    if (!session->client()->write("live"))
        return false;
    deadline.restart();
    while (peer->bytesAvailable() < 4 && deadline.elapsed() < 3000)
        app.processEvents(QEventLoop::AllEvents, 20);
    if (peer->readAll() != "live")
        return false;

    SettingsDialog cancelled(&window);
    auto *choice = cancelled.findChild<QComboBox *>("applicationLanguage");
    choice->setCurrentIndex(choice->findData("en_US"));
    cancelled.reject();
    return !language.setLanguage("xx_MISSING") && language.currentLanguage() == "zh_CN"
        && GlobalState::instance().language() == "zh_CN" && MainWindow::tr("文件") == menu->text();
}

int main(int argc, char **argv)
{
    QTemporaryDir tmp;
    if (!tmp.isValid() || !QDir::setCurrent(tmp.path()))
        return 1;
    qputenv("CFFIXED_USER_HOME", tmp.path().toUtf8());
    qputenv("HOME", tmp.path().toUtf8());
    qputenv("XDG_CONFIG_HOME", tmp.filePath("config").toUtf8());
    qputenv("XDG_DATA_HOME", tmp.filePath("data").toUtf8());
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    QApplication app(argc, argv);
    app.setOrganizationName("CubeShellTests");
    app.setApplicationName("dialog_language_test");
    if (QFileInfo::exists(GlobalState::configFilePath("devices.json")) ||
        QFileInfo::exists(GlobalState::configFilePath("config.dat")) ||
        !GlobalState::instance().loadTheme(tmp.filePath("theme.json"))) {
        qWarning() << "Cannot use clean test config" << GlobalState::configDir();
        return 1;
    }

    auto &language = LanguageManager::instance();
    language.initialize(&app, tmp.path()); // 空目录：只从内嵌 app_*.qm 读取应用译文。
    struct Labels { QString language, ok, cancel, close; };
    for (const Labels &l : {Labels{"", "确定", "取消", "关闭"},
                            Labels{"en_US", "OK", "Cancel", "Close"},
                            Labels{"zh_TW", "確定", "取消", "關閉"},
                            Labels{"en_GB", "OK", "Cancel", "Close"},
                            Labels{"zh_CN", "确定", "取消", "关闭"}}) {
        language.loadFromConfig(l.language);
        QDialogButtonBox standard(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        QMessageBox closeSession;
        auto *close = closeSession.addButton(MainWindow::tr("关闭"), QMessageBox::AcceptRole);
        auto *cancel = closeSession.addButton(QMessageBox::Cancel);
        ConfirmDialog custom;
        QStringList customLabels;
        for (auto *button : custom.findChildren<QPushButton *>())
            customLabels << button->text();

        const auto okText = standard.button(QDialogButtonBox::Ok)->text();
        const auto cancelText = standard.button(QDialogButtonBox::Cancel)->text();
        if (okText != l.ok || cancelText != l.cancel || close->text() != l.close ||
            cancel->text() != l.cancel || !customLabels.contains(l.ok) || !customLabels.contains(l.cancel)) {
            qWarning() << "Wrong button labels for" << language.currentLanguage()
                       << okText << cancelText << close->text() << cancel->text() << customLabels;
            return 1;
        }
    }
    // 强制走 qrc，不从开发机的 resources/translations 或系统语言获取应用文案。
    for (const auto &locale : LanguageManager::supportedLanguages()) {
        if (!language.setLanguage(locale.code) ||
            app.layoutDirection() != QLocale(locale.code).textDirection()) {
            qWarning() << "Cannot activate embedded locale" << locale.code;
            return 1;
        }
        if (locale.code == QStringLiteral("hi_IN")) {
            const auto tools = MainWindow::tr("工具");
            if (tools != QStringLiteral("उपकरण")) {
                qWarning() << "Wrong Hindi Tools menu label:" << tools;
                return 1;
            }
        }
        const auto appearance = QCoreApplication::translate("cubeshell::SettingsDialog", "外观");
        const auto matches = QCoreApplication::translate("Konsole::SearchBar", "共 %n 处匹配", nullptr, 7);
        const bool chinese = locale.code.startsWith(QStringLiteral("zh_"));
        if (appearance.isEmpty() || (!chinese && appearance == QStringLiteral("外观")) ||
            !matches.contains(QLatin1Char('7')) || matches.contains(QStringLiteral("%n")) ||
            (!chinese && matches.contains(QStringLiteral("处匹配")))) {
            qWarning() << "Missing navigation or plural translation" << locale.code << appearance << matches;
            return 1;
        }
        const auto closeLabel = QDialog::tr("关闭");
        if (closeLabel != QCoreApplication::translate("QPlatformTheme", "Close")) {
            qWarning() << "Inconsistent dialog close label" << locale.code << closeLabel;
            return 1;
        }
        QDialogButtonBox standard(QDialogButtonBox::Cancel | QDialogButtonBox::Ok);
        ConfirmDialog custom;
        QStringList customLabels;
        for (auto *button : custom.findChildren<QPushButton *>())
            customLabels << button->text();
        if (!customLabels.contains(standard.button(QDialogButtonBox::Ok)->text()) ||
            !customLabels.contains(standard.button(QDialogButtonBox::Cancel)->text())) {
            qWarning() << "Inconsistent standard/custom labels" << locale.code << customLabels;
            return 1;
        }
    }
    if (!switchAssistantLanguage(app, language) || !switchInPlace(app, language)) {
        qWarning() << "In-place language test failed at locale" << language.currentLanguage();
        return 1;
    }
    return 0;
}
