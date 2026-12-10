#pragma once

#include <QLayout>
#include <QList>

namespace cubeshell {

// 工具栏里的子项按各自的建议宽度排列，空间不足时换行。
// 同时指定最小和最大卡片宽度后，每行按可用宽度排成等宽卡片。
class FlowLayout : public QLayout {
public:
    explicit FlowLayout(QWidget *parent = nullptr, int spacing = 8,
                        int minimumCardWidth = 0, int maximumCardWidth = 0);
    ~FlowLayout() override;
    void addItem(QLayoutItem *item) override;
    int count() const override { return m_items.size(); }
    QLayoutItem *itemAt(int index) const override { return m_items.value(index); }
    // 取出的布局项由调用方接管，索引越界时返回空指针。
    QLayoutItem *takeAt(int index) override;
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize minimumSize() const override;
    // 父布局可先按最小尺寸分配宽度，再用 heightForWidth() 查询换行后的总高度。
    QSize sizeHint() const override { return minimumSize(); }
    void setGeometry(const QRect &rect) override;
private:
    // 预估高度和实际排版共用换行算法。apply 为 true 时才设置子项的位置和尺寸。
    int arrange(const QRect &rect, bool apply) const;
    QList<QLayoutItem *> m_items;
    int m_minWidth;
    int m_maxWidth;
};
}
