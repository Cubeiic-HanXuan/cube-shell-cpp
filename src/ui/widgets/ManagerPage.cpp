#include "ManagerPage.h"
#include "widgets/LiveUiText.h"
#include "util/DesignTokens.h"
#include <QCloseEvent>
#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

namespace cubeshell {
ManagerPage::ManagerPage(QDialog *dialog, QWidget *parent)
    : QWidget(parent), m_dialog(dialog)
{
    setObjectName(QStringLiteral("managerPage"));
    setWindowIcon(dialog->windowIcon());
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *header = new QHBoxLayout;
    header->setContentsMargins(12, 6, 12, 6);
    m_context = new QLabel(this);
    // 窄分屏中允许长会话名收缩，给右侧的窗口切换按钮留出空间。
    m_context->setMinimumWidth(0);
    m_context->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    theme::setTone(m_context, theme::Tone::Muted);
    header->addWidget(m_context, 1);
    m_toggle = new QToolButton(this);
    m_toggle->setObjectName(QStringLiteral("managerPresentation"));
    m_toggle->setAutoRaise(true);
    header->addWidget(m_toggle);
    layout->addLayout(header, 0);
    // 把对话框作为普通子控件放入滚动区。分屏窄于编辑器的最小宽度时仍可滚动查看。
    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    dialog->setParent(scroll, Qt::Widget);
    scroll->setWidget(dialog);
    layout->addWidget(scroll, 1);
    connect(m_toggle, &QToolButton::clicked, this, &ManagerPage::presentationChangeRequested);
    connect(dialog, &QDialog::finished, this, &ManagerPage::closeRequested);
    // 主窗口监听管理页的标题变化，把对话框的新标题同步到对应标签。
    connect(dialog, &QWidget::windowTitleChanged, this, &QWidget::setWindowTitle);
    i18n::bind(this, [this] { updateText(); });
    setWindowTitle(dialog->windowTitle());
}
void ManagerPage::setSource(QWidget *source, const QString &name)
{
    // 重新绑定前解除旧来源的监听，避免旧会话稍后销毁时禁用新会话的工具。
    disconnect(m_sourceDestroyed);
    m_source = source;
    m_sourceName = name;
    if (source)
        m_sourceDestroyed = connect(source, &QObject::destroyed, this, [this] { setSourceAvailable(false); });
    setSourceAvailable(true);
}
void ManagerPage::setSourceAvailable(bool available)
{
    // 会话断开时禁用工具内容，页头仍可用来切换显示方式或查看来源名称。
    m_available = available;
    m_dialog->setEnabled(available);
    updateText();
}
void ManagerPage::setDetached(bool detached)
{
    m_detached = detached;
    updateText();
}
void ManagerPage::updateText()
{
    m_toggle->setText(m_detached ? tr("作为标签页打开") : tr("弹出独立窗口"));
    m_context->setText(m_available ? m_sourceName : tr("来源会话已断开"));
    m_context->setToolTip(m_sourceName);
}
void ManagerPage::reveal()
{
    // 对话框结束后可能已自行隐藏，重新打开管理页时需要把它一起显示。
    m_dialog->show();
    show();
}
void ManagerPage::closeEvent(QCloseEvent *event)
{
    // 将独立窗口的关闭操作也交给主窗口，复用关闭标签页时的收起逻辑。
    event->ignore();
    emit closeRequested();
}
}
