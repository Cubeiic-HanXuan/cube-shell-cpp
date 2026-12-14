// StatusBoxItem — 现代低噪状态栏指标胶囊实现。

#include "status_box_item.h"

#include "util/DesignTokens.h"

#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSizePolicy>
#include <QStyle>

namespace cubeshell {

namespace {

uiicon::Icon iconFromLegacyChar(const QString &ch)
{
    if (ch == QLatin1String("C"))
        return uiicon::Icon::StatusCpu;
    if (ch == QLatin1String("M"))
        return uiicon::Icon::StatusMem;
    if (ch == QLatin1String("↑"))
        return uiicon::Icon::StatusUpload;
    if (ch == QLatin1String("↓"))
        return uiicon::Icon::StatusDownload;
    if (ch == QLatin1String("T"))
        return uiicon::Icon::StatusUptime;
    if (ch == QLatin1String("U"))
        return uiicon::Icon::StatusUser;
    if (ch == QLatin1String("D"))
        return uiicon::Icon::StatusDisk;
    return uiicon::Icon::StatusHost;
}

} // namespace

StatusBoxItem::StatusBoxItem(uiicon::Icon iconId, const QString &text, QWidget *parent)
    : QFrame(parent)
    , m_iconId(iconId)
{
    initUi();
    setText(text);
}

StatusBoxItem::StatusBoxItem(const QString & /*iconColor*/, const QString &iconChar,
                             const QString &text, QWidget *parent)
    : QFrame(parent)
    , m_iconId(iconFromLegacyChar(iconChar))
{
    initUi();
    setText(text);
}

void StatusBoxItem::initUi()
{
    setObjectName(QStringLiteral("statusBoxItem"));
    setFrameShape(QFrame::NoFrame);
    setAttribute(Qt::WA_StyledBackground, true);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 2, 7, 2);
    layout->setSpacing(5);

    m_iconLabel = new QLabel(this);
    m_iconLabel->setFixedSize(14, 14);
    m_iconLabel->setAlignment(Qt::AlignCenter);
    m_iconLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    layout->addWidget(m_iconLabel);

    m_textLabel = new QLabel(this);
    m_textLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    // 等宽字体防止数值每秒跳变时整排状态栏左右抖动（tabular-nums 等价效果）。
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPixelSize(theme::fontPx::caption);
    m_textLabel->setFont(mono);
    layout->addWidget(m_textLabel);

    theme::onThemeChanged(this, [this]() { refreshVisuals(); });
    refreshVisuals();
}

void StatusBoxItem::setText(const QString &text)
{
    m_textLabel->setText(text);
}

QString StatusBoxItem::text() const
{
    return m_textLabel->text();
}

void StatusBoxItem::setUsagePercent(double percent)
{
    if (percent >= 90.0)
        setAlertLevel(AlertLevel::Danger);
    else if (percent >= 75.0)
        setAlertLevel(AlertLevel::Warning);
    else
        setAlertLevel(AlertLevel::Normal);
}

void StatusBoxItem::setAlertLevel(AlertLevel level)
{
    if (m_level == level && m_customTextColor.isEmpty())
        return;
    m_level = level;
    m_customTextColor.clear();
    refreshVisuals();
}

void StatusBoxItem::setClickable(bool clickable)
{
    if (m_clickable == clickable)
        return;
    m_clickable = clickable;
    setProperty("clickable", clickable);
    if (QStyle *s = style()) {
        s->unpolish(this);
        s->polish(this);
    }
    if (m_clickable)
        setCursor(Qt::PointingHandCursor);
    else
        unsetCursor();
    refreshVisuals();
}

void StatusBoxItem::setTextColor(const QString &color)
{
    m_customTextColor = color;
    refreshVisuals();
}

void StatusBoxItem::paintEvent(QPaintEvent *)
{
    if (m_bgColor.alpha() == 0 && m_borderColor.alpha() == 0)
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(rect()).adjusted(0.5, 1.5, -0.5, -1.5);
    p.setBrush(m_bgColor.alpha() > 0 ? QBrush(m_bgColor) : Qt::NoBrush);
    p.setPen(m_borderColor.alpha() > 0 ? QPen(m_borderColor, 1.0) : Qt::NoPen);
    p.drawRoundedRect(r, theme::radius::sm, theme::radius::sm);
}

void StatusBoxItem::enterEvent(QEnterEvent *event)
{
    if (m_clickable && !m_hovered) {
        m_hovered = true;
        refreshVisuals();
    }
    QFrame::enterEvent(event);
}

void StatusBoxItem::leaveEvent(QEvent *event)
{
    if (m_hovered) {
        m_hovered = false;
        refreshVisuals();
    }
    QFrame::leaveEvent(event);
}

void StatusBoxItem::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_clickable && event->button() == Qt::LeftButton && rect().contains(event->pos())) {
        emit clicked();
        event->accept();
        return;
    }
    QFrame::mouseReleaseEvent(event);
}

void StatusBoxItem::refreshVisuals()
{
    const theme::Tokens t = theme::tokens();

    QColor fg = theme::mix(t.muted, t.text, 0.45);
    QColor iconColor = t.muted;
    QColor bg(Qt::transparent);
    QColor border(Qt::transparent);

    if (m_level == AlertLevel::Danger) {
        fg = t.danger;
        iconColor = t.danger;
        bg = theme::mix(t.canvas, t.danger, t.dark ? 0.20 : 0.12);
        border = theme::mix(t.border, t.danger, 0.45);
    } else if (m_level == AlertLevel::Warning) {
        fg = t.warning;
        iconColor = t.warning;
        bg = theme::mix(t.canvas, t.warning, t.dark ? 0.18 : 0.12);
        border = theme::mix(t.border, t.warning, 0.40);
    } else if (m_clickable && m_hovered) {
        fg = t.text;
        iconColor = t.text;
        bg = t.raised;
    }

    const qreal dpr = qMax(1.0, devicePixelRatioF());
    m_iconLabel->setPixmap(uiicon::fixedIcon(m_iconId, iconColor).pixmap(QSize(14, 14), dpr));

    m_bgColor = bg;
    m_borderColor = border;

    const QString textCss = m_customTextColor.isEmpty() ? theme::css(fg) : m_customTextColor;
    m_textLabel->setStyleSheet(QStringLiteral(
        "QLabel { color: %1; background: transparent; border: none; padding: 0px; }")
        .arg(textCss));
    update();
}

} // namespace cubeshell
