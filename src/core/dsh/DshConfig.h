#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace cubeshell {

// A snapshot of one patch layer. Empty profile selects the shared home patch.
// Keep the original bytes: round-tripping YAML would lose comments and custom tags.
struct DshConfig {
    QString profile;
    QString path;
    QByteArray bytes;
    bool existed = false;
    QString error;

    struct Summary {
        QStringList entries;
        QString provider, model, effort;
        int modelLine = -1;
        QString error;
    };
    static DshConfig load(const QString &profile);
    static Summary inspect(const QString &text);
    static bool setModel(QString &text, const QString &provider, const QString &model);
    QString save(const QString &text);
};

} // namespace cubeshell
