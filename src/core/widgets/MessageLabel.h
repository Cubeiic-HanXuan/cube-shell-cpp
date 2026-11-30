#pragma once

#include "util/UiMessage.h"
#include <QEvent>
#include <QLabel>

namespace cubeshell::i18n {

// For stateful labels: only the latest message is live. Never replay the
// operation which produced it (e.g. connect, save or transfer a file).
class MessageLabel : public QLabel {
public:
    MessageLabel(const QMetaObject &context, QWidget *parent)
        : QLabel(parent), m_context(context) {}

    void setMessage(Message message)
    {
        m_message = std::move(message);
        setText(m_message.render(m_context));
    }
protected:
    void changeEvent(QEvent *event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::LanguageChange)
            setText(m_message.render(m_context));
    }
private:
    const QMetaObject &m_context;
    Message m_message;
};

} // namespace cubeshell::i18n
