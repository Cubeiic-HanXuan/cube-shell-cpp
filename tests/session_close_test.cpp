// 真实主窗口和确认框，终端不启动 shell，不需要远程服务。
#include "app_settings_keys.h"
#include "main_window.h"
#include "qtermwidget.h"
#include "terminal_tab_widget.h"

#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <functional>

namespace cubeshell {
namespace {
int failures = 0;
#define CHECK(expr) do { if (!(expr)) { qWarning() << "FAIL line" << __LINE__ << #expr; ++failures; } } while (0)

// 在 exec 的下一轮事件中操作真实的确认框，而不是 mock 确认结果。
void answer(MainWindow &window, bool proceed, std::function<void()> whileOpen = {}, bool dontAsk = false)
{
    QTimer::singleShot(0, &window, [=] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        CHECK(box);
        if (!box)
            return;
        CHECK(box->defaultButton() == box->button(QMessageBox::Cancel));
        if (whileOpen)
            whileOpen();
        box->checkBox()->setChecked(dontAsk);
        for (auto *button : box->buttons()) {
            if (box->buttonRole(button) == (proceed ? QMessageBox::AcceptRole : QMessageBox::RejectRole)) {
                button->click();
                return;
            }
        }
        CHECK(false);
        box->reject();
    });
}
}

struct SessionCloseTestAccess {
    static void exercise(MainWindow &window)
    {
        auto *first = window.m_panes.first();
        auto add = [](QTabWidget *pane, const QString &title) {
            auto *term = new QTermWidget(0, pane);
            pane->setCurrentIndex(pane->addTab(term, title));
            return QPointer<QWidget>(term);
        };
        const auto exiting = add(first, QStringLiteral("exiting"));
        window.splitTab(first, first->indexOf(exiting), Qt::Horizontal);
        const QPointer<TerminalTabWidget> secondary = window.m_panes.last();
        CHECK(secondary != first && secondary->count() == 1);

        // 次分屏的最后一个终端在确认期间自行退出。确保分屏和页面确实都已销毁。
        answer(window, true, [&] {
            window.closeTabIn(secondary, secondary->indexOf(exiting));
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            CHECK(!secondary && !exiting);
        });
        window.requestCloseTab(secondary, 0);
        CHECK(window.m_panes.size() == 1 && first->count() == 1);

        const auto keep = add(first, QStringLiteral("keep"));
        const auto gone = add(first, QStringLiteral("gone"));
        const auto other = add(first, QStringLiteral("other"));
        QPointer<QWidget> replacement;
        // 部分目标消失、新标签占了原下标。确认只关原目标；取消则一个都不关。
        answer(window, false, {}, true);
        window.requestCloseTabs(first, {gone, other});
        CHECK(first->indexOf(gone) >= 0 && first->indexOf(other) >= 0);
        CHECK(QSettings().value(app_settings::kConfirmCloseSession, true).toBool());
        answer(window, true, [&] {
            window.closeTabIn(first, first->indexOf(gone));
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            CHECK(!gone);
            replacement = add(first, QStringLiteral("replacement"));
        }, true);
        window.requestCloseTabs(first, {gone, other});
        CHECK(first->indexOf(other) < 0 && first->indexOf(keep) >= 0 && first->indexOf(replacement) >= 0);
        CHECK(!QSettings().value(app_settings::kConfirmCloseSession, true).toBool());
        CHECK(window.windowTitle().contains(QStringLiteral("replacement")));

        // 退出确认与标签的“不再提示”独立；取消不保存布局，确认后才保存。
        answer(window, false);
        CHECK(!window.close());
        CHECK(!QSettings().contains(app_settings::kWindowState));
        answer(window, true);
        CHECK(window.close());
        CHECK(!QSettings().value(app_settings::kWindowState).toByteArray().isEmpty());
        CHECK(!QSettings().value(app_settings::kMainSplitter).toByteArray().isEmpty());
    }
};
} // namespace cubeshell

int main(int argc, char **argv)
{
    QTemporaryDir home;
    if (!home.isValid() || !QDir::setCurrent(home.path()))
        return 1;
    qputenv("HOME", home.path().toUtf8());
    qputenv("XDG_CONFIG_HOME", home.filePath("config").toUtf8());
    qputenv("XDG_DATA_HOME", home.filePath("data").toUtf8());
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("CubeShellTests"));
    app.setApplicationName(QStringLiteral("session_close_test"));
    cubeshell::MainWindow window;
    window.show();
    app.processEvents();
    cubeshell::SessionCloseTestAccess::exercise(window);
    return cubeshell::failures ? 1 : 0;
}
