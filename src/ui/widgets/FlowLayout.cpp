#include "FlowLayout.h"
#include <QWidget>
#include <QStyle>

namespace cubeshell {
FlowLayout::FlowLayout(QWidget *parent, int gap, int minimumCardWidth, int maximumCardWidth)
    : QLayout(parent), m_minWidth(minimumCardWidth), m_maxWidth(maximumCardWidth)
{
    setContentsMargins(0, 0, 0, 0);
    setSpacing(gap);
}
FlowLayout::~FlowLayout()
{
    // 布局持有布局项，子控件本身由 Qt 的父子对象关系管理。
    while (auto *item = takeAt(0))
        delete item;
}
void FlowLayout::addItem(QLayoutItem *item) { m_items.append(item); }
QLayoutItem *FlowLayout::takeAt(int index)
{
    return index >= 0 && index < m_items.size() ? m_items.takeAt(index) : nullptr;
}
int FlowLayout::heightForWidth(int width) const { return arrange(QRect(0, 0, width, 0), false); }
QSize FlowLayout::minimumSize() const
{
    // 窄面板里可以逐项换行，最小宽度按单项计算。卡片模式使用指定的最小卡宽。
    QSize result;
    for (auto *item : m_items)
        if (!item->isEmpty())
            result = result.expandedTo(item->minimumSize());
    if (m_minWidth)
        result.setWidth(m_minWidth);
    const auto margins = contentsMargins();
    return result + QSize(margins.left() + margins.right(), margins.top() + margins.bottom());
}
void FlowLayout::setGeometry(const QRect &rect)
{
    QLayout::setGeometry(rect);
    arrange(rect, true);
}
int FlowLayout::arrange(const QRect &rect, bool apply) const
{
    const auto margins = contentsMargins();
    const QRect area = rect.marginsRemoved(margins);
    // 先按最小卡宽算出能容纳的列数，再扣除列间距均分宽度，并限制卡片的最大宽度。
    const int columns = m_minWidth ? qMax(1, (area.width() + spacing()) / (m_minWidth + spacing())) : 0;
    const int cardWidth = columns ? qMin(m_maxWidth, (area.width() - (columns - 1) * spacing()) / columns) : 0;
    int x = area.x(), y = area.y(), rowHeight = 0;
    for (auto *item : m_items) {
        if (item->isEmpty())
            continue;
        const int width = columns ? cardWidth : item->sizeHint().width();
        // 自动换行的文字可能占多行，子项高度要按本次分配的宽度测量。
        const int height = item->hasHeightForWidth() ? item->heightForWidth(width) : item->sizeHint().height();
        // 同行子项可能高矮不同，换行时要越过本行最高的子项。
        if (x > area.x() && x + width > area.right() + 1) {
            x = area.x();
            y += rowHeight + spacing();
            rowHeight = 0;
        }
        if (apply) {
            // 换行统一用从左到右的坐标计算，最后再按界面书写方向映射到实际位置。
            const auto direction = parentWidget() ? parentWidget()->layoutDirection() : Qt::LeftToRight;
            item->setGeometry(QStyle::visualRect(direction, area, QRect(x, y, width, height)));
        }
        x += width + spacing();
        rowHeight = qMax(rowHeight, height);
    }
    // y 从内容区顶部起算，减去布局原点后已计入上边距，只需再补下边距。
    return y + rowHeight - rect.y() + margins.bottom();
}
}
