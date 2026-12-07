// UiIcons.cpp — 全局单色线性矢量图标绘制引擎实现。

#include "UiIcons.h"

#include "DesignTokens.h"

#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <cmath>

namespace cubeshell::uiicon {

namespace {

void drawIconPath(QPainter *p, Icon id)
{
    const auto line = [p](qreal x1, qreal y1, qreal x2, qreal y2) {
        p->drawLine(QPointF(x1, y1), QPointF(x2, y2));
    };

    switch (id) {
    case Icon::Home: {
        QPainterPath roof;
        roof.moveTo(3.5, 10.5);
        roof.lineTo(12.0, 3.5);
        roof.lineTo(20.5, 10.5);
        p->drawPath(roof);
        QPainterPath body;
        body.moveTo(5.5, 9.2);
        body.lineTo(5.5, 19.5);
        body.lineTo(18.5, 19.5);
        body.lineTo(18.5, 9.2);
        p->drawPath(body);
        p->drawRoundedRect(QRectF(9.8, 13.5, 4.4, 6.0), 1.0, 1.0);
        break;
    }
    case Icon::Plus:
        line(12.0, 5.0, 12.0, 19.0);
        line(5.0, 12.0, 19.0, 12.0);
        break;

    case Icon::Close:
        line(6.5, 6.5, 17.5, 17.5);
        line(17.5, 6.5, 6.5, 17.5);
        break;

    case Icon::Search:
        p->drawEllipse(QPointF(10.8, 10.8), 6.3, 6.3);
        line(15.4, 15.4, 20.0, 20.0);
        break;

    case Icon::Import: {
        line(12.0, 3.8, 12.0, 14.8);
        line(8.0, 11.0, 12.0, 15.0);
        line(16.0, 11.0, 12.0, 15.0);
        QPainterPath tray;
        tray.moveTo(4.0, 14.5);
        tray.lineTo(4.0, 19.0);
        tray.quadTo(4.0, 20.2, 5.2, 20.2);
        tray.lineTo(18.8, 20.2);
        tray.quadTo(20.0, 20.2, 20.0, 19.0);
        tray.lineTo(20.0, 14.5);
        p->drawPath(tray);
        break;
    }
    case Icon::AiSparkles: {
        // 四芒主星 + 右上角副星（现代 AI 助手标准符号）
        QPainterPath star;
        star.moveTo(10.5, 3.2);
        star.quadTo(10.8, 9.2, 16.8, 9.5);
        star.quadTo(10.8, 9.8, 10.5, 15.8);
        star.quadTo(10.2, 9.8, 4.2, 9.5);
        star.quadTo(10.2, 9.2, 10.5, 3.2);
        p->drawPath(star);
        line(18.2, 14.2, 18.2, 20.2);
        line(15.2, 17.2, 21.2, 17.2);
        line(18.5, 4.0, 18.5, 7.0);
        line(17.0, 5.5, 20.0, 5.5);
        break;
    }
    case Icon::Container: {
        // 等轴测立方体容器
        QPolygonF hex;
        hex << QPointF(12.0, 3.2) << QPointF(20.0, 7.6) << QPointF(20.0, 16.4)
            << QPointF(12.0, 20.8) << QPointF(4.0, 16.4) << QPointF(4.0, 7.6);
        p->drawPolygon(hex);
        line(4.0, 7.6, 12.0, 12.0);
        line(20.0, 7.6, 12.0, 12.0);
        line(12.0, 12.0, 12.0, 20.8);
        line(8.0, 5.4, 16.0, 9.8);
        break;
    }
    case Icon::AppGrid: {
        p->drawRoundedRect(QRectF(3.8, 3.8, 6.8, 6.8), 1.8, 1.8);
        p->drawRoundedRect(QRectF(13.4, 3.8, 6.8, 6.8), 1.8, 1.8);
        p->drawRoundedRect(QRectF(3.8, 13.4, 6.8, 6.8), 1.8, 1.8);
        p->drawRoundedRect(QRectF(13.4, 13.4, 6.8, 6.8), 1.8, 1.8);
        break;
    }
    case Icon::Kubernetes: {
        // 七边形/六边形舵轮拓扑
        QPolygonF outer;
        for (int i = 0; i < 6; ++i) {
            const double angle = (i * 60.0 - 90.0) * M_PI / 180.0;
            outer << QPointF(12.0 + 8.4 * std::cos(angle), 12.0 + 8.4 * std::sin(angle));
        }
        p->drawPolygon(outer);
        p->drawEllipse(QPointF(12.0, 12.0), 2.5, 2.5);
        for (int i = 0; i < 6; i += 2) {
            const double angle = (i * 60.0 - 90.0) * M_PI / 180.0;
            line(12.0 + 2.5 * std::cos(angle), 12.0 + 2.5 * std::sin(angle),
                 12.0 + 8.2 * std::cos(angle), 12.0 + 8.2 * std::sin(angle));
        }
        break;
    }
    case Icon::NginxProxy: {
        // 六边形外框 + 内部线性 N（网关/反向代理）
        QPolygonF hex;
        hex << QPointF(12.0, 3.0) << QPointF(20.0, 7.5) << QPointF(20.0, 16.5)
            << QPointF(12.0, 21.0) << QPointF(4.0, 16.5) << QPointF(4.0, 7.5);
        p->drawPolygon(hex);
        QPainterPath nPath;
        nPath.moveTo(9.0, 15.6);
        nPath.lineTo(9.0, 8.4);
        nPath.lineTo(15.0, 15.6);
        nPath.lineTo(15.0, 8.4);
        p->drawPath(nPath);
        break;
    }
    case Icon::SshTunnel: {
        // 双节点加密隧道桥接
        p->drawEllipse(QPointF(5.5, 16.5), 2.5, 2.5);
        p->drawEllipse(QPointF(18.5, 7.5), 2.5, 2.5);
        QPainterPath curve;
        curve.moveTo(8.0, 16.5);
        curve.cubicTo(13.5, 16.5, 10.5, 7.5, 16.0, 7.5);
        p->drawPath(curve);
        p->drawArc(QRectF(4.2, 4.2, 15.6, 15.6), 45 * 16, 90 * 16);
        break;
    }
    case Icon::NatNetwork: {
        // 地球经纬网 + 穿透箭头
        p->drawEllipse(QPointF(11.5, 12.0), 7.8, 7.8);
        line(3.8, 12.0, 19.2, 12.0);
        p->drawEllipse(QPointF(11.5, 12.0), 3.6, 7.8);
        line(15.5, 5.2, 20.5, 5.2);
        line(20.5, 5.2, 20.5, 10.2);
        line(14.5, 11.2, 20.5, 5.2);
        break;
    }
    case Icon::ActivityPulse: {
        // 性能脉搏折线
        QPainterPath pulse;
        pulse.moveTo(3.0, 12.0);
        pulse.lineTo(7.2, 12.0);
        pulse.lineTo(10.0, 5.2);
        pulse.lineTo(14.0, 18.8);
        pulse.lineTo(16.8, 12.0);
        pulse.lineTo(21.0, 12.0);
        p->drawPath(pulse);
        break;
    }
    case Icon::AgentHermes: {
        // 闪电执行代理图标
        QPolygonF bolt;
        bolt << QPointF(13.2, 3.2) << QPointF(5.5, 13.2) << QPointF(11.8, 13.2)
             << QPointF(10.8, 20.8) << QPointF(18.5, 10.8) << QPointF(12.2, 10.8);
        p->drawPolygon(bolt);
        break;
    }
    case Icon::AgentClaude: {
        // 代码终端 + 顶部智能天线点
        p->drawRoundedRect(QRectF(3.5, 5.5, 17.0, 14.0), 2.8, 2.8);
        line(7.5, 10.2, 10.5, 12.5);
        line(10.5, 12.5, 7.5, 14.8);
        line(12.5, 14.8, 16.5, 14.8);
        line(12.0, 3.0, 12.0, 5.5);
        break;
    }
    case Icon::AgentDeepSeek: {
        // 深度探索罗盘图标
        p->drawEllipse(QPointF(12.0, 12.0), 8.2, 8.2);
        QPolygonF needle;
        needle << QPointF(15.8, 8.2) << QPointF(13.4, 13.4)
               << QPointF(8.2, 15.8) << QPointF(10.6, 10.6);
        p->drawPolygon(needle);
        break;
    }
    case Icon::Folder: {
        QPainterPath path;
        path.moveTo(3.2, 6.8);
        path.quadTo(3.2, 5.2, 4.8, 5.2);
        path.lineTo(9.4, 5.2);
        path.lineTo(11.4, 7.6);
        path.lineTo(19.2, 7.6);
        path.quadTo(20.8, 7.6, 20.8, 9.2);
        path.lineTo(20.8, 17.6);
        path.quadTo(20.8, 19.2, 19.2, 19.2);
        path.lineTo(4.8, 19.2);
        path.quadTo(3.2, 19.2, 3.2, 17.6);
        path.closeSubpath();
        p->drawPath(path);
        break;
    }
    case Icon::ProtocolSsh: {
        p->drawRoundedRect(QRectF(3.2, 4.5, 17.6, 15.0), 2.5, 2.5);
        line(7.2, 9.5, 10.6, 12.0);
        line(10.6, 12.0, 7.2, 14.5);
        line(12.2, 14.8, 16.6, 14.8);
        break;
    }
    case Icon::ProtocolRdp: {
        p->drawRoundedRect(QRectF(3.2, 4.2, 17.6, 12.2), 2.2, 2.2);
        line(12.0, 16.4, 12.0, 19.8);
        line(8.0, 19.8, 16.0, 19.8);
        break;
    }
    case Icon::ProtocolSerial: {
        // 串口梯形接口 + 针脚点
        QPolygonF port;
        port << QPointF(4.0, 7.5) << QPointF(20.0, 7.5)
             << QPointF(18.0, 16.5) << QPointF(6.0, 16.5);
        p->drawPolygon(port);
        line(8.8, 10.8, 9.4, 10.8);
        line(11.7, 10.8, 12.3, 10.8);
        line(14.6, 10.8, 15.2, 10.8);
        line(10.2, 13.6, 10.8, 13.6);
        line(13.2, 13.6, 13.8, 13.6);
        break;
    }
    case Icon::ProtocolTelnet: {
        p->drawRoundedRect(QRectF(3.2, 5.0, 14.2, 14.0), 2.2, 2.2);
        line(6.8, 9.8, 9.6, 12.0);
        line(9.6, 12.0, 6.8, 14.2);
        p->drawArc(QRectF(14.0, 4.0, 6.8, 6.8), -15 * 16, 105 * 16);
        break;
    }
    case Icon::ProtocolTcp: {
        // 双向网络套接字流
        line(4.0, 9.0, 20.0, 9.0);
        line(16.2, 5.5, 20.0, 9.0);
        line(16.2, 12.5, 20.0, 9.0);
        line(20.0, 15.0, 4.0, 15.0);
        line(7.8, 11.5, 4.0, 15.0);
        line(7.8, 18.5, 4.0, 15.0);
        break;
    }
    case Icon::StatusHost: {
        p->drawRoundedRect(QRectF(3.5, 4.5, 17.0, 6.2), 1.6, 1.6);
        p->drawRoundedRect(QRectF(3.5, 13.3, 17.0, 6.2), 1.6, 1.6);
        line(7.2, 7.6, 7.8, 7.6);
        line(7.2, 16.4, 7.8, 16.4);
        break;
    }
    case Icon::StatusCpu: {
        p->drawRoundedRect(QRectF(6.2, 6.2, 11.6, 11.6), 2.0, 2.0);
        p->drawRect(QRectF(9.5, 9.5, 5.0, 5.0));
        for (qreal pos : {9.2, 14.8}) {
            line(pos, 3.2, pos, 6.2);
            line(pos, 17.8, pos, 20.8);
            line(3.2, pos, 6.2, pos);
            line(17.8, pos, 20.8, pos);
        }
        break;
    }
    case Icon::StatusMem: {
        p->drawRoundedRect(QRectF(3.2, 7.0, 17.6, 9.2), 1.8, 1.8);
        line(7.6, 10.0, 7.6, 13.2);
        line(12.0, 10.0, 12.0, 13.2);
        line(16.4, 10.0, 16.4, 13.2);
        line(6.5, 16.2, 6.5, 18.6);
        line(12.0, 16.2, 12.0, 18.6);
        line(17.5, 16.2, 17.5, 18.6);
        break;
    }
    case Icon::StatusUpload:
        line(12.0, 19.2, 12.0, 4.8);
        line(6.8, 10.0, 12.0, 4.8);
        line(17.2, 10.0, 12.0, 4.8);
        break;

    case Icon::StatusDownload:
        line(12.0, 4.8, 12.0, 19.2);
        line(6.8, 14.0, 12.0, 19.2);
        line(17.2, 14.0, 12.0, 19.2);
        break;

    case Icon::StatusUptime:
        p->drawEllipse(QPointF(12.0, 12.0), 8.2, 8.2);
        line(12.0, 7.2, 12.0, 12.2);
        line(12.0, 12.2, 15.6, 14.4);
        break;

    case Icon::StatusUser: {
        p->drawEllipse(QPointF(12.0, 8.2), 3.8, 3.8);
        QPainterPath shoulders;
        shoulders.moveTo(5.2, 19.5);
        shoulders.cubicTo(5.8, 14.8, 18.2, 14.8, 18.8, 19.5);
        p->drawPath(shoulders);
        break;
    }
    case Icon::StatusDisk: {
        p->drawRoundedRect(QRectF(3.5, 5.5, 17.0, 13.0), 2.2, 2.2);
        line(3.5, 13.5, 20.5, 13.5);
        line(16.2, 16.0, 17.2, 16.0);
        break;
    }
    }
}

QColor resolveRoleColor(Role role, QIcon::Mode mode, QIcon::State state)
{
    const theme::Tokens t = theme::tokens();
    if (mode == QIcon::Disabled)
        return t.disabled;
    if (state == QIcon::On)
        return t.accent;
    if (mode == QIcon::Active || mode == QIcon::Selected) {
        if (role == Role::Muted)
            return t.text;
    }
    switch (role) {
    case Role::Muted:   return t.muted;
    case Role::Text:    return t.text;
    case Role::Accent:  return t.accent;
    case Role::Success: return t.success;
    case Role::Warning: return t.warning;
    case Role::Danger:  return t.danger;
    }
    return t.muted;
}

class ThemeIconEngine final : public QIconEngine {
public:
    ThemeIconEngine(Icon id, Role role, QColor explicitColor = QColor())
        : m_id(id)
        , m_role(role)
        , m_explicitColor(std::move(explicitColor))
    {
    }

    QIconEngine *clone() const override
    {
        return new ThemeIconEngine(m_id, m_role, m_explicitColor);
    }

    void paint(QPainter *p, const QRect &rect, QIcon::Mode mode, QIcon::State state) override
    {
        if (rect.isEmpty())
            return;
        p->save();
        p->setRenderHint(QPainter::Antialiasing, true);
        p->translate(rect.left(), rect.top());
        const qreal sx = rect.width() / 24.0;
        const qreal sy = rect.height() / 24.0;
        const qreal scale = qMin(sx, sy);
        p->translate((rect.width() - 24.0 * scale) * 0.5,
                     (rect.height() - 24.0 * scale) * 0.5);
        p->scale(scale, scale);

        QColor color = m_explicitColor.isValid()
                           ? m_explicitColor
                           : resolveRoleColor(m_role, mode, state);
        if (m_explicitColor.isValid() && mode == QIcon::Disabled)
            color.setAlpha(90);

        p->setPen(QPen(color, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->setBrush(Qt::NoBrush);
        drawIconPath(p, m_id);
        p->restore();
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        if (size.isEmpty())
            return QPixmap();
        QPixmap pm(size);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        paint(&p, QRect(QPoint(0, 0), size), mode, state);
        return pm;
    }

private:
    Icon m_id;
    Role m_role;
    QColor m_explicitColor;
};

} // namespace

QIcon icon(Icon id, Role role)
{
    return QIcon(new ThemeIconEngine(id, role));
}

QIcon fixedIcon(Icon id, const QColor &color)
{
    return QIcon(new ThemeIconEngine(id, Role::Text, color));
}

Icon protocolIconId(const QString &protocol)
{
    const QString p = protocol.trimmed().toLower();
    if (p == QLatin1String("rdp"))
        return Icon::ProtocolRdp;
    if (p == QLatin1String("serial"))
        return Icon::ProtocolSerial;
    if (p == QLatin1String("telnet"))
        return Icon::ProtocolTelnet;
    if (p == QLatin1String("tcp"))
        return Icon::ProtocolTcp;
    return Icon::ProtocolSsh;
}

QIcon protocolIcon(const QString &protocol, Role role)
{
    return icon(protocolIconId(protocol), role);
}

} // namespace cubeshell::uiicon
