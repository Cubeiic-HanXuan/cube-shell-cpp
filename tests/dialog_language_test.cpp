#include "LanguageManager.h"
#include "config/GlobalState.h"
#include "dialogs/ConfirmDialog.h"
#include "main_window.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>

using namespace cubeshell;

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir tmp;
    if (!tmp.isValid() || !GlobalState::instance().loadTheme(tmp.filePath("theme.json")))
        return 1;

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
    return 0;
}
