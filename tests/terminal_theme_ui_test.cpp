#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>

#include "dialogs/SettingsDialog.h"
#include "LanguageManager.h"
#include "terminal_theme_util.h"
#include "util/DesignTokens.h"
#include "util/ThemeManager.h"

using namespace cubeshell;

static int failures = 0;
#define CHECK(expr) do { if (!(expr)) { qWarning() << "FAIL" << __LINE__ << #expr; ++failures; } } while (false)

static QByteArray contents(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

static void checkResources()
{
    const QDir source(QFileInfo(QString::fromUtf8(__FILE__)).dir().filePath("../src/qtermwidget/color-schemes"));
    const QDir embedded(":/color-schemes");
    const QStringList filters{"*.colorscheme"};
    const QStringList names = source.entryList(filters, QDir::Files, QDir::Name);
    CHECK(names.size() >= 20);
    CHECK(embedded.entryList(filters, QDir::Files, QDir::Name) == names);
    const QStringList available = QTermWidget::availableColorSchemes();
    for (const QString &file : names) {
        CHECK(contents(embedded.filePath(file)) == contents(source.filePath(file)));
        CHECK(available.contains(QFileInfo(file).completeBaseName()));
    }
}

static QAction *actionNamed(QMenu *menu, const QString &name)
{
    if (menu) {
        for (QAction *action : menu->actions()) {
            if (action->text() == name || action->data().toString() == name)
                return action;
        }
    }
    return nullptr;
}

static void chooseFromMenu(QTermWidget &term, const QString &scope, const QString &chosen,
                           const QString &checked)
{
    bool inspected = false;
    const auto connection = QObject::connect(&term, &QTermWidget::contextMenuAboutToShow,
                                              &term, [&](QMenu *root) {
        QTimer::singleShot(0, root, [&, root] {
            QAction *themes = actionNamed(root, "切换终端主题");
            QAction *section = actionNamed(themes ? themes->menu() : nullptr, scope);
            QMenu *menu = section ? section->menu() : nullptr;
            QAction *current = actionNamed(menu, checked);
            QAction *choice = actionNamed(menu, chosen);
            CHECK(current && current->isChecked());
            CHECK(choice);
            if (choice)
                choice->trigger();
            inspected = true;
            root->close();
        });
    });
    CHECK(QMetaObject::invokeMethod(&term, "showContextMenu", Q_ARG(QPoint, QPoint())));
    QObject::disconnect(connection);
    CHECK(inspected);
}

static void checkSessionScopes(const QString &path)
{
    auto &state = GlobalState::instance();
    QTermWidget pinned(0), other(0), inherits(0);
    bindTerminalTheme(&pinned);
    bindTerminalTheme(&other);
    bindTerminalTheme(&inherits);
    chooseFromMenu(pinned, "仅当前会话", "Nord", "OneDarkPro");
    CHECK(!QFile::exists(path));
    CHECK(other.colorScheme() == "OneDarkPro");
    state.setAppearance("light");
    CHECK(pinned.colorScheme() == "Nord");
    CHECK(other.colorScheme() == "CatppuccinLatte");
    chooseFromMenu(other, "仅当前会话", "Tango", "CatppuccinLatte");
    chooseFromMenu(other, "设为默认", "TokyoNight", "CatppuccinLatte");
    CHECK(other.colorScheme() == "TokyoNight" && inherits.colorScheme() == "TokyoNight");
    CHECK(pinned.colorScheme() == "Nord");
    chooseFromMenu(pinned, "仅当前会话", "使用默认方案", "Nord");
    CHECK(pinned.colorScheme() == "TokyoNight");
    state.setAppearance("dark");
    CHECK(inherits.colorScheme() == "TokyoNight");
    CHECK(state.loadTheme(path));
    QTermWidget reopened(0);
    bindTerminalTheme(&reopened);
    CHECK(reopened.colorScheme() == "TokyoNight");
}

static void waitForPreview()
{
    QEventLoop loop;
    QTimer::singleShot(350, &loop, &QEventLoop::quit);
    loop.exec();
}

static void checkSettings(const QString &path, bool save)
{
    auto &state = GlobalState::instance();
    ThemeManager::applyTheme(qApp, state.appearance());
    const QByteArray before = contents(path);
    QTermWidget live(0);
    bindTerminalTheme(&live);
    SettingsDialog settings;
    settings.show();
    auto *mode = settings.findChild<QComboBox *>("terminalThemeMode");
    auto *presets = settings.findChild<QComboBox *>("terminalPreset");
    auto *appearance = settings.findChild<QComboBox *>("appearanceMode");
    auto *sample = settings.findChild<QTermWidget *>("terminalThemePreview");
    CHECK(mode && presets && appearance && sample);
    if (!mode || !presets || !appearance || !sample)
        return;
    CHECK(presets->count() == QTermWidget::availableColorSchemes().size());
    CHECK(presets->currentData().toString() == "TokyoNight");
    presets->setCurrentIndex(presets->findData("GitHubDark"));
    CHECK(sample->colorScheme() == "GitHubDark");
    mode->setCurrentIndex(mode->findData(true));
    appearance->setCurrentIndex(appearance->findData("dark"));
    CHECK(sample->colorScheme() == "OneDarkPro");
    appearance->setCurrentIndex(appearance->findData("light"));
    CHECK(sample->colorScheme() == "CatppuccinLatte");
    CHECK(live.colorScheme() == "TokyoNight");
    waitForPreview();
    CHECK(sample->getShellPID() <= 0);
    CHECK(sample->selectedText(false) == "release.log");
    CHECK(contents(path) == before);
    const QString shot = qEnvironmentVariable("CUBESHELL_THEME_SETTINGS_SCREENSHOT");
    if (save && !shot.isEmpty())
        CHECK(settings.grab().save(shot));
    if (save) {
        settings.accept();
        CHECK(settings.result() == QDialog::Accepted);
        CHECK(live.colorScheme() == "CatppuccinLatte");
        CHECK(state.loadTheme(path));
        CHECK(state.terminalThemePreference().fixedScheme.isEmpty());
        state.setAppearance("dark");
        CHECK(live.colorScheme() == "OneDarkPro");
    } else {
        appearance->setCurrentIndex(appearance->findData("dark"));
        CHECK(theme::tokens().dark);
        settings.reject();
        CHECK(!theme::tokens().dark);
        CHECK(contents(path) == before);
        CHECK(state.terminalThemePreference().fixedScheme == "TokyoNight");
    }
}

static void checkFixedSettings(const QString &path)
{
    auto &state = GlobalState::instance();
    QTermWidget first(0), second(0);
    bindTerminalTheme(&first);
    bindTerminalTheme(&second);
    first.setSessionColorScheme("Nord");
    SettingsDialog settings;
    auto *mode = settings.findChild<QComboBox *>("terminalThemeMode");
    auto *presets = settings.findChild<QComboBox *>("terminalPreset");
    auto *appearance = settings.findChild<QComboBox *>("appearanceMode");
    appearance->setCurrentIndex(appearance->findData("light"));
    mode->setCurrentIndex(mode->findData(false));
    CHECK(presets->currentText() == "Catppuccin Latte");
    presets->setCurrentIndex(presets->findData("Tango"));
    settings.accept();
    CHECK(first.colorScheme() == "Nord" && second.colorScheme() == "Tango");
    CHECK(state.loadTheme(path) && state.terminalThemePreference().fixedScheme == "Tango");
}

int main(int argc, char **argv)
{
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    QApplication app(argc, argv);
    app.setOrganizationName("CubeShellTests");
    app.setApplicationName("terminal_theme_ui_test");
    LanguageManager::instance().initialize(&app);
    LanguageManager::instance().loadFromConfig("zh_CN");
    checkResources();
    const QString path = tmp.filePath("theme.json");
    auto &state = GlobalState::instance();
    CHECK(state.loadTheme(path));
    CHECK(state.terminalTheme() == "OneDarkPro");
    const QString seed = tmp.filePath("seed.json");
    const QByteArray legacy = R"({"appearance":"light","terminal_theme":"Ubuntu","legacy":1})";
    QFile file(seed);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(file.write(legacy) == legacy.size());
    file.close();
    CHECK(state.loadTheme(path, nullptr, seed));
    CHECK(state.terminalThemePreference().fixedScheme == "Ubuntu");
    CHECK(state.saveTheme());
    CHECK(contents(seed) == legacy && state.theme().value("legacy").toInt() == 1);
    const QString fresh = tmp.filePath("fresh.json");
    CHECK(state.loadTheme(fresh));
    checkSessionScopes(fresh);
    checkSettings(fresh, false);
    checkSettings(fresh, true);
    checkFixedSettings(fresh);
    // A failed write must leave the effective default and its saved mode intact.
    CHECK(state.loadTheme(tmp.filePath("missing/subdir/theme.json")));
    QString error;
    CHECK(!state.saveAppearance("light", "light", {"Tango"}, &error));
    CHECK(!error.isEmpty() && state.terminalTheme() == "OneDarkPro");
    return failures ? 1 : 0;
}
