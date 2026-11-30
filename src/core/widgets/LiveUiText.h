#pragma once

#include <QEvent>
#include <QLabel>
#include <QFormLayout>
#include <QTabWidget>
#include <QWidget>
#include <functional>
#include <utility>

namespace cubeshell::i18n {

// Hand-built Qt forms have no uic-generated retranslateUi(). Keep the translation
// next to the control; run just the presentation code, never the setup/connection code.
class LanguageBinding final : public QObject {
public:
    LanguageBinding(QWidget *widget, std::function<void()> apply)
        : QObject(widget), m_apply(std::move(apply))
    {
        widget->installEventFilter(this);
        m_apply();
    }
private:
    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::LanguageChange)
            m_apply();
        return false;
    }
    std::function<void()> m_apply;
};

inline void bind(QWidget *owner, std::function<void()> apply)
{
    new LanguageBinding(owner, std::move(apply));
}

template<class Widget, class Translate>
Widget *text(Widget *widget, Translate translate)
{
    bind(widget, [widget, translate] { widget->setText(translate()); });
    return widget;
}

// Keep the QFormLayout-generated label (including its buddy) and the tab page
// itself. A page can be moved after construction, so never retain its index.
template<class Field, class Translate>
void addRow(QFormLayout *form, Translate translate, Field *field)
{
    form->addRow(translate(), field);
    if (auto *label = qobject_cast<QLabel *>(form->labelForField(field)))
        text(label, translate);
}

template<class Translate>
void addTab(QTabWidget *tabs, QWidget *page, Translate translate)
{
    tabs->addTab(page, translate());
    bind(page, [tabs, page, translate] {
        const int index = tabs->indexOf(page);
        if (index >= 0)
            tabs->setTabText(index, translate());
    });
}

} // namespace cubeshell::i18n
