#pragma once

#include <QCoreApplication>
#include <QMessageBox>

#include "config/GlobalState.h"
#include "qtermwidget.h"

namespace cubeshell {

// Bind only live sessions. The settings sample manages its own local palette.
inline void bindTerminalTheme(QTermWidget *term)
{
    auto &state = GlobalState::instance();
    term->setDefaultColorScheme(state.terminalTheme());
    QObject::connect(&state, &GlobalState::terminalThemeChanged,
                     term, &QTermWidget::setDefaultColorScheme);
    QObject::connect(term, &QTermWidget::defaultColorSchemeRequested, term,
                     [term](const QString &name) {
        auto &state = GlobalState::instance();
        QString error;
        if (!state.saveAppearance(state.appearanceMode(), state.appearance(), {name}, &error)) {
            QMessageBox::warning(term, QCoreApplication::translate("qtermwidget", "切换终端主题"),
                                 QCoreApplication::translate("cubeshell::SettingsDialog", "保存设置失败: %1").arg(error));
            return;
        }
        term->setSessionColorScheme({});
    });
}

} // namespace cubeshell
