#pragma once

#include <QMetaObject>
#include <QString>
#include <functional>
#include <utility>

namespace cubeshell::i18n {

// Snapshot the parameters of a status message, not a formatted translation or
// a reference to its (possibly already closed) session. Raw messages from a
// remote host and user-supplied names are never looked up in the catalog.
class Message {
public:
    Message() = default;
    Message(QString literal)
        : m_render([s = std::move(literal)](const QMetaObject &) { return s; }) {}

    // source is a QT_TR_NOOP literal in the caller's translation context.
    template<class... Args>
    Message(const char *source, Args... args) : m_render([=](const QMetaObject &context) {
        const QString format = context.tr(source, nullptr);
        if constexpr (sizeof...(Args) == 0)
            return format;
        else
            return format.arg(args...); // substitute together: a path may itself contain "%2"
    }) {}

    QString render(const QMetaObject &context) const
    {
        return m_render ? m_render(context) : QString();
    }
private:
    std::function<QString(const QMetaObject &)> m_render;
};

} // namespace cubeshell::i18n
