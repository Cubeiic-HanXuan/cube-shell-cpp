#pragma once

#include <QJsonObject>
#include <QString>

namespace cubeshell {

struct TerminalThemePreference {
    // An empty fixed scheme follows the resolved application appearance.
    QString fixedScheme;

    QString schemeFor(const QString &appearance) const
    {
        if (!fixedScheme.isEmpty())
            return fixedScheme;
        return appearance == QLatin1String("light") ? QStringLiteral("CatppuccinLatte")
                                                     : QStringLiteral("OneDarkPro");
    }

    static TerminalThemePreference fromJson(const QJsonObject &data)
    {
        if (data.value(QStringLiteral("terminal_theme_mode")) == QLatin1String("follow"))
            return {};
        // Older releases stored only the scheme, including Tango and Ubuntu.
        return {data.value(QStringLiteral("terminal_theme")).toString()};
    }

    void writeTo(QJsonObject &data) const
    {
        data.insert(QStringLiteral("terminal_theme_mode"),
                    fixedScheme.isEmpty() ? QStringLiteral("follow") : QStringLiteral("fixed"));
        // Older readers still receive a concrete scheme name.
        data.insert(QStringLiteral("terminal_theme"),
                    schemeFor(data.value(QStringLiteral("appearance")).toString()));
    }
};

} // namespace cubeshell
