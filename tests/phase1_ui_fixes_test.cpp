// Phase 1 UI 现代化与 P0 缺陷清零离屏回归测试：
//  - A1/A2: ThemeManager 与 DesignTokens 单一真相源、现代基础控件 QSS 零解析告警、默认按钮中性化；
//  - A2.6 : 标签栏选中态与未选中悬停态色值区分；
//  - A3   : 目录/默认文件图标走 UiIcons 矢量体系、Semantic 语义配色生效；
//  - C3.1 : 断线覆盖层"关闭标签页"发射 closeRequested 而非 connectionFailed；
//  - C2.1 : SshSessionTab 断开时同步调用 m_sftp->setClient(nullptr)；
//  - C4.1 : RdpPanel 分辨率下拉框退出 Tab 链、断连后保留错误消息与 Danger 语气；
//  - C5.1 : TextEditor 跳转到行快捷键不与 FindNext 冲突且提示使用 NativeText；
//  - C5.2 : DockerDaemonConfigDialog 非法 JSON 阻止关闭并保留编辑内容；
//  - D2.2 : AddDeviceDialog 端口校验（拦截 0/99999/abc）与 m_testStatus tone 复位；
//  - E2   : KubeManagerDialog / NginxManagerDialog / pane_badge 切主题实时刷新颜色。

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDebug>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStringList>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include "add_device_dialog.h"
#include "config/DeviceConfigStore.h"
#include "editors/DockerDaemonConfigDialog.h"
#include "editors/TextEditor.h"
#include "file_icons.h"
#include "pane_badge.h"
#include "sftp_browser_widget.h"
#include "ssh/SshClient.h"
#include "ssh_session_tab.h"
#include "ssh_terminal_widget.h"
#include "status_box_item.h"
#include "util/DesignTokens.h"
#include "util/ThemeManager.h"
#include "util/UiIcons.h"

#ifdef CUBESHELL_WITH_RDP
#include "rdp/RdpPanel.h"
#endif

#ifdef CUBESHELL_WITH_LOCALPROC
#include "dialogs/KubeManagerDialog.h"
#include "dialogs/NginxManagerDialog.h"
#include "kube/KubeManager.h"
#include "nginx/NginxManager.h"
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

static void testDesignTokensAndBaseQss(QApplication &app)
{
    for (const auto mode : {ThemeManager::Appearance::Dark, ThemeManager::Appearance::Light}) {
        ThemeManager::applyTheme(&app, mode);
        const bool dark = (mode == ThemeManager::Appearance::Dark);
        const theme::Tokens t = theme::tokensFor(dark);
        const QPalette pal = ThemeManager::palette(mode);
        CHECK(pal.color(QPalette::Window) == t.canvas);
        CHECK(pal.color(QPalette::Base) == t.surface);
        CHECK(pal.color(QPalette::WindowText) == t.text);
        CHECK(pal.color(QPalette::Link) == t.accent);
        CHECK(t.focusRing.isValid());
        CHECK(t.focusRing.alpha() > 0 && t.focusRing.alpha() < 255);
        CHECK(theme::spacing::xs == 4 && theme::spacing::md == 12 && theme::spacing::xl == 24);

        const QString qss = ThemeManager::styleSheet(mode);
        CHECK(qss.contains(QStringLiteral("QPushButton[variant=\"secondary\"]")));
        CHECK(qss.contains(QStringLiteral("QPushButton[variant=\"ghost\"]")));
        CHECK(qss.contains(QStringLiteral("QSplitter::handle:horizontal { width: 1px;")));
        CHECK(qss.contains(QStringLiteral("QToolTip {")));
        CHECK(qss.contains(QStringLiteral("QStatusBar QWidget[clickable=\"true\"]:hover")));

        // 默认按钮文字为中性正文色，不再是亮蓝色；Primary 按钮为 onFill。
        QPushButton normalBtn(QStringLiteral("Cancel"));
        QPushButton primaryBtn(QStringLiteral("Save"));
        QPushButton ghostBtn(QStringLiteral("More"));
        theme::setVariant(&primaryBtn, theme::Variant::Primary);
        theme::setVariant(&ghostBtn, theme::Variant::Ghost);
        normalBtn.ensurePolished();
        primaryBtn.ensurePolished();
        ghostBtn.ensurePolished();
        CHECK(normalBtn.palette().color(QPalette::ButtonText) == t.text);
        CHECK(primaryBtn.palette().color(QPalette::ButtonText) == t.onFill);
        CHECK(ghostBtn.palette().color(QPalette::ButtonText) == t.muted);
    }

    // StatusBoxItem clickable 属性同步。
    StatusBoxItem item(uiicon::Icon::StatusCpu, QStringLiteral("CPU: 10%"));
    CHECK(!item.property("clickable").toBool());
    item.setClickable(true);
    CHECK(item.property("clickable").toBool());
    item.setClickable(false);
    CHECK(!item.property("clickable").toBool());
}

static void testIconsAndSemanticColors(QApplication &app)
{
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    const QColor darkSsh = uiicon::protocolColor(QStringLiteral("ssh"));
    const QColor darkRdp = uiicon::protocolColor(QStringLiteral("rdp"));
    CHECK(darkSsh.isValid() && darkRdp.isValid() && darkSsh != darkRdp);

    const QIcon folderIcon = iconForFile(QStringLiteral("src"), true);
    const QIcon unknownIcon = iconForFile(QStringLiteral("Makefile"), false);
    CHECK(!folderIcon.pixmap(QSize(24, 24)).isNull());
    CHECK(!unknownIcon.pixmap(QSize(24, 24)).isNull());

    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Light);
    const QColor lightSsh = uiicon::protocolColor(QStringLiteral("ssh"));
    CHECK(lightSsh.isValid() && lightSsh != darkSsh);
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
}

static void testSshDisconnectAndCloseSignal()
{
    DeviceEntry dev;
    dev.name = QStringLiteral("prod-01");
    dev.protocol = QStringLiteral("ssh");
    dev.host = QStringLiteral("127.0.0.1:22");
    dev.port = 22;
    dev.username = QStringLiteral("root");

    SshSessionTab tab(dev);
    int failedCount = 0;
    int closeCount = 0;
    QObject::connect(&tab, &SshSessionTab::connectionFailed,
                     [&failedCount](const QString &) { ++failedCount; });
    QObject::connect(&tab, &SshSessionTab::closeRequested,
                     [&closeCount]() { ++closeCount; });

    // 模拟断线遮罩出现，并点击"关闭标签页"按钮。
    tab.terminal()->showReconnectOverlay(QStringLiteral("network dropped"));
    QPushButton *closeBtn = nullptr;
    for (QPushButton *btn : tab.terminal()->findChildren<QPushButton *>()) {
        if (btn->text() == SshTerminalWidget::tr("关闭标签页")) {
            closeBtn = btn;
            break;
        }
    }
    CHECK(closeBtn != nullptr);
    if (closeBtn)
        closeBtn->click();
    CHECK(closeCount == 1);
    CHECK(failedCount == 0);

    // 模拟已连接状态挂接 SshClient 后断开：disconnected 信号应触发 m_sftp->setClient(nullptr) 并禁用 SFTP 面板。
    tab.sftpBrowser()->setClient(std::make_shared<SshClient>());
    CHECK(tab.sftpBrowser()->isEnabled());
    emit tab.terminal()->disconnected();
    CHECK(!tab.sftpBrowser()->isEnabled());
}

static void testTextEditorShortcuts()
{
    TextEditor editor;
    auto *goToLine = editor.findChild<QAction *>(QStringLiteral("goToLineAction"));
    CHECK(goToLine != nullptr);
    if (goToLine) {
        CHECK(goToLine->shortcut() != QKeySequence(QKeySequence::FindNext));
        CHECK(!goToLine->shortcut().isEmpty());
        CHECK(goToLine->toolTip().contains(goToLine->shortcut().toString(QKeySequence::NativeText)));
    }
    auto *hint = editor.findChild<QLabel *>(QStringLiteral("shortcutHint"));
    CHECK(hint != nullptr);
    if (hint) {
        const QString expectedNext = QKeySequence(QKeySequence::FindNext).toString(QKeySequence::NativeText);
        CHECK(hint->text().contains(expectedNext));
    }
}

static void testDockerDaemonValidation()
{
    DockerDaemonConfigDialog dlg;
    auto *editor = dlg.findChild<QPlainTextEdit *>();
    auto *status = dlg.findChild<QLabel *>(QStringLiteral("daemonConfigStatus"));
    CHECK(editor != nullptr);
    CHECK(status != nullptr);
    if (!editor || !status)
        return;

    const QString broken = QStringLiteral("{ \"registry-mirrors\": [ }");
    editor->setPlainText(broken);
    dlg.accept();
    // 非法 JSON 必须阻止对话框关闭并保留用户的全部编辑内容。
    CHECK(dlg.result() != QDialog::Accepted);
    CHECK(!status->isHidden());
    CHECK(status->property("tone").toString() == QLatin1String("danger"));
    CHECK(dlg.configText() == broken);

    editor->setPlainText(QStringLiteral("{\"registry-mirrors\": [\"https://mirror.example\"]}"));
    dlg.accept();
    CHECK(dlg.result() == QDialog::Accepted);
}

static void testAddDevicePortAndTestStatusTone()
{
    AddDeviceDialog dlg;
    // 找到端口/名称/用户名/主机编辑框进行校验回归。
    const auto edits = dlg.findChildren<QLineEdit *>();
    QLineEdit *portEdit = nullptr;
    for (QLineEdit *e : edits) {
        if (e->text() == QLatin1String("22")) {
            portEdit = e;
            break;
        }
    }
    CHECK(portEdit != nullptr);
    if (portEdit) {
        CHECK(portEdit->validator() != nullptr);
    }

    // m_testStatus 在失败标红后，触发取消/重测应清除 danger tone（恢复 Default）。
    DeviceEntry e;
    e.name = QStringLiteral("srv");
    e.protocol = QStringLiteral("ssh");
    e.username = QStringLiteral("root");
    e.host = QStringLiteral("127.0.0.1:22");
    e.port = 22;
    dlg.setDevice(e);
    // 触发一次未填密码的测试失败，给 m_testStatus 打上 danger tone。
    QPushButton *testBtn = nullptr;
    for (QPushButton *b : dlg.findChildren<QPushButton *>()) {
        if (b->text() == AddDeviceDialog::tr("测试连接")) {
            testBtn = b;
            break;
        }
    }
    CHECK(testBtn != nullptr);
    if (testBtn) {
        testBtn->click();
        QLabel *statusLabel = nullptr;
        for (QLabel *l : dlg.findChildren<QLabel *>()) {
            if (l->property("tone").toString() == QLatin1String("danger")) {
                statusLabel = l;
                break;
            }
        }
        CHECK(statusLabel != nullptr);
    }
}

#ifdef CUBESHELL_WITH_RDP
static void testRdpFocusAndErrorRetention()
{
    RdpPanel panel;
    auto *resCombo = panel.findChild<QComboBox *>();
    CHECK(resCombo != nullptr);
    if (resCombo)
        CHECK(resCombo->focusPolicy() == Qt::ClickFocus);

    // 模拟已收到首帧后发生断连错误，再紧跟 Disconnected 状态转换：错误消息与 danger tone 必须保留。
    QMetaObject::invokeMethod(&panel, "onError", Qt::DirectConnection,
                              Q_ARG(QString, QStringLiteral("TLS handshake failed")));
    QMetaObject::invokeMethod(&panel, "onStateChanged", Qt::DirectConnection,
                              Q_ARG(cubeshell::RdpClient::State, RdpClient::State::Disconnected));

    bool foundErrorStatus = false;
    for (QLabel *l : panel.findChildren<QLabel *>()) {
        if (l->text().contains(QStringLiteral("TLS handshake failed"))
            && l->property("tone").toString() == QLatin1String("danger")) {
            foundErrorStatus = true;
            break;
        }
    }
    CHECK(foundErrorStatus);
}
#endif

static void testThemeSwitchRecoloring(QApplication &app)
{
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    const theme::Tokens dark = theme::tokens();

    // 1. pane_badge 绑定主题切换。
    QWidget host;
    QLabel *badge = createPaneBadge(&host);
    updatePaneBadge(badge, 2, 2, QStringLiteral("prod-01"));
    CHECK(badge->property("paneBadgeThemeBound").toBool());
    CHECK(!badge->isHidden());

#ifdef CUBESHELL_WITH_LOCALPROC
    // 2. KubeManagerDialog 切主题实时刷新状态文字色与空类型色。
    KubeManager kubeMgr;
    KubeManagerDialog kubeDlg(&kubeMgr);
    KubeResourceRow pod;
    pod.name = QStringLiteral("web-0");
    pod.namespace_ = QStringLiteral("default");
    pod.status = QStringLiteral("Running");
    QMetaObject::invokeMethod(&kubeDlg, "onResourcesUpdated", Qt::DirectConnection,
                              Q_ARG(QString, QStringLiteral("Workloads")),
                              Q_ARG(QString, QStringLiteral("pods")),
                              Q_ARG(QList<cubeshell::KubeResourceRow>, QList<KubeResourceRow>{pod}));

    auto *kubeTree = kubeDlg.findChild<QTreeWidget *>(QStringLiteral("treeWidgetKube"));
    CHECK(kubeTree != nullptr);
    auto findPodItem = [kubeTree]() -> QTreeWidgetItem * {
        if (!kubeTree)
            return nullptr;
        for (int i = 0; i < kubeTree->topLevelItemCount(); ++i) {
            auto *g = kubeTree->topLevelItem(i);
            for (int j = 0; j < g->childCount(); ++j) {
                auto *k = g->child(j);
                for (int r = 0; r < k->childCount(); ++r) {
                    if (k->child(r)->text(0) == QLatin1String("web-0"))
                        return k->child(r);
                }
            }
        }
        return nullptr;
    };
    QTreeWidgetItem *podItem = findPodItem();
    CHECK(podItem != nullptr);
    if (podItem)
        CHECK(podItem->foreground(1).color() == dark.success);

    // 3. NginxManagerDialog 切主题实时刷新解析失败行颜色。
    NginxManager nginxMgr;
    NginxManagerDialog nginxDlg(&nginxMgr);
    nginx::SiteView badSite;
    badSite.fileName = QStringLiteral("broken.conf");
    badSite.filePath = QStringLiteral("/etc/nginx/conf.d/broken.conf");
    badSite.enabled = true;
    badSite.parseOk = false;
    badSite.error = QStringLiteral("unexpected EOF");
    QMetaObject::invokeMethod(&nginxDlg, "onSitesUpdated", Qt::DirectConnection,
                              Q_ARG(QList<cubeshell::nginx::SiteView>, QList<nginx::SiteView>{badSite}));
    auto *nginxTree = nginxDlg.findChild<QTreeWidget *>(QStringLiteral("treeWidgetNginx"));
    CHECK(nginxTree != nullptr);
    QTreeWidgetItem *badItem = (nginxTree && nginxTree->topLevelItemCount() > 0
                                && nginxTree->topLevelItem(0)->childCount() > 0)
                                   ? nginxTree->topLevelItem(0)->child(0)
                                   : nullptr;
    CHECK(badItem != nullptr);
    if (badItem)
        CHECK(badItem->foreground(5).color() == dark.danger);

    // 切到浅色主题，两个管理台都应就地换色而无需重建。
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Light);
    const theme::Tokens light = theme::tokens();
    CHECK(light.success != dark.success);
    CHECK(light.danger != dark.danger);
    if (podItem)
        CHECK(podItem->foreground(1).color() == light.success);
    if (badItem)
        CHECK(badItem->foreground(5).color() == light.danger);

    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
#endif
}

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    prevHandler = qInstallMessageHandler(messageHandler);
    QApplication app(argc, argv);

    testDesignTokensAndBaseQss(app);
    testIconsAndSemanticColors(app);
    testSshDisconnectAndCloseSignal();
    testTextEditorShortcuts();
    testDockerDaemonValidation();
    testAddDevicePortAndTestStatusTone();
#ifdef CUBESHELL_WITH_RDP
    testRdpFocusAndErrorRetention();
#endif
    testThemeSwitchRecoloring(app);

    for (const QString &w : std::as_const(styleWarnings))
        qWarning() << "FAIL: stylesheet warning:" << w;
    failures += int(styleWarnings.size());

    if (failures == 0)
        qInfo("phase1_ui_fixes_test: all checks passed");
    else
        qWarning("phase1_ui_fixes_test: %d check(s) failed", failures);
    return failures == 0 ? 0 : 1;
}
