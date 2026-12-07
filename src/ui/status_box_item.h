#pragma once

// StatusBoxItem — 现代低噪状态栏指标胶囊：单色线性矢量图标 + 等宽防抖文本 + 语义阈值预警。
// 常态保持克制的次要灰度，仅在负载越过预警（≥75%）或告警（≥90%）阈值时切换语义色；
// 可选开启点击交互（如点击 CPU / 内存直接唤起远程进程管理器）。

#include "util/UiIcons.h"

#include <QFrame>
#include <QString>

class QLabel;
class QMouseEvent;

namespace cubeshell {

class StatusBoxItem : public QFrame {
    Q_OBJECT
public:
    enum class AlertLevel {
        Normal,
        Warning,
        Danger,
    };

    explicit StatusBoxItem(uiicon::Icon iconId,
                           const QString &text = QStringLiteral("—"),
                           QWidget *parent = nullptr);

    // 兼容旧签名（忽略底色字符串，按字符推断线性图标）。
    explicit StatusBoxItem(const QString &iconColor, const QString &iconChar,
                           const QString &text = QStringLiteral("—"),
                           QWidget *parent = nullptr);

    void setText(const QString &text);
    QString text() const;

    // 按负载百分比（0–100）自动设置阈值状态：<75 Normal，75–90 Warning，≥90 Danger。
    void setUsagePercent(double percent);
    void setAlertLevel(AlertLevel level);
    AlertLevel alertLevel() const { return m_level; }

    // 开启后鼠标移入呈现手型与柔和悬浮底色，左键点击发出 clicked()。
    void setClickable(bool clickable);
    bool isClickable() const { return m_clickable; }

    // 兼容旧接口：显式覆盖文本颜色。
    void setTextColor(const QString &color);

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    void initUi();
    void refreshVisuals();

    uiicon::Icon m_iconId = uiicon::Icon::StatusHost;
    AlertLevel m_level = AlertLevel::Normal;
    bool m_clickable = false;
    bool m_hovered = false;
    QColor m_bgColor = Qt::transparent;
    QColor m_borderColor = Qt::transparent;
    QString m_customTextColor;
    QLabel *m_iconLabel = nullptr;
    QLabel *m_textLabel = nullptr;
};

} // namespace cubeshell
