#pragma once
#include "widgets/LiveUiText.h"
#include "util/DesignTokens.h"
#include <QCoreApplication>
#include <QLabel>
#include <QLineEdit>
#include <QStyledItemDelegate>
#include <QShortcut>
#include <QTimer>
#include <QTreeWidget>

namespace cubeshell::managerui {

// 管理面板共用的搜索框。焦点位于该面板或其子控件时，系统查找快捷键会选中搜索词。
inline QLineEdit *searchField(QWidget *parent)
{
    auto *search = new QLineEdit(parent);
    search->setObjectName(QStringLiteral("managerSearch"));
    search->setClearButtonEnabled(true);
    auto *find = new QShortcut(QKeySequence::Find, parent);
    find->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(find, &QShortcut::activated, search, [search] {
        search->setFocus();
        search->selectAll();
    });
    i18n::bind(search, [search] { search->setPlaceholderText(QCoreApplication::translate("ManagerUi", "搜索…")); });
    return search;
}

// 状态标签使用成功色或次要文字色，切换主题时从控件属性读取最新状态。
inline void statusPill(QLabel *label, bool positive)
{
    label->setProperty("positiveStatus", positive);
    const auto style = [label](const theme::Tokens &t) {
        const auto color = label->property("positiveStatus").toBool() ? t.success : t.muted;
        return QStringLiteral("QLabel { color: %1; background: %2; border-radius: 10px; padding: 4px 9px; }")
            .arg(theme::css(color), theme::css(theme::mix(t.surface, color, 0.12)));
    };
    // 每个标签只订阅一次主题变化。服务状态刷新时直接用当前主题重算样式。
    if (!label->property("statusStyleBound").toBool()) {
        label->setProperty("statusStyleBound", true);
        theme::bindStyle(label, style);
    } else {
        label->setStyleSheet(style(theme::tokens()));
    }
}

// 统一树表行高，同时给大字号保留上下留白。
class RowDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        auto size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(qMax(34, option.fontMetrics.height() + 12));
        return size;
    }
};

// 逐列搜索文字和提示，忽略大小写。祖先命中时显示整棵子树，
// 子项命中时保留并展开通往它的祖先。返回值表示此分支应当可见。
inline bool filterItem(QTreeWidgetItem *item, const QString &query, bool ancestorMatches = false)
{
    bool match = ancestorMatches || query.isEmpty();
    for (int c = 0; !match && c < item->columnCount(); ++c)
        match = item->text(c).contains(query, Qt::CaseInsensitive)
            || item->toolTip(c).contains(query, Qt::CaseInsensitive);
    bool childMatches = false;
    // 每个子项都要更新可见状态，找到首个匹配后仍需访问其余兄弟项。
    for (int i = 0; i < item->childCount(); ++i)
        childMatches |= filterItem(item->child(i), query, match);
    item->setHidden(!match && !childMatches);
    // 清空搜索词后保留当前展开状态，方便继续浏览刚找到的分支。
    if (!query.isEmpty() && childMatches)
        item->setExpanded(true);
    return match || childMatches;
}

// 为资源树配置统一外观，并在输入或模型数据变化时重新应用搜索条件。
inline void configureTree(QTreeWidget *tree, QLineEdit *search)
{
    tree->setAlternatingRowColors(true);
    tree->setUniformRowHeights(true);
    tree->setItemDelegate(new RowDelegate(tree));
    theme::bindStyle(tree, [](const theme::Tokens &t) {
        return QStringLiteral("QTreeWidget { background: %1; alternate-background-color: %2; }")
            .arg(theme::css(t.surface), theme::css(theme::mix(t.surface, t.raised, 0.5)));
    });
    auto *timer = new QTimer(tree);
    timer->setSingleShot(true);
    timer->setInterval(0);
    auto filter = [tree, search] {
        // 执行筛选时再读取搜索框，排队中的模型刷新也能用到最新搜索词。
        const QString query = search->text().trimmed();
        for (int i = 0; i < tree->topLevelItemCount(); ++i)
            filterItem(tree->topLevelItem(i), query);
        // 当前行被隐藏时清掉选择和当前项，避免后续操作作用于看不见的资源。
        if (tree->currentItem() && tree->currentItem()->isHidden()) {
            tree->clearSelection();
            tree->setCurrentItem(nullptr);
        }
    };
    // 输入变化立即筛选。模型批量刷新产生的连续通知合并到下一轮事件循环处理。
    QObject::connect(search, &QLineEdit::textChanged, tree, filter);
    QObject::connect(timer, &QTimer::timeout, tree, filter);
    auto schedule = [timer] { timer->start(); };
    QObject::connect(tree->model(), &QAbstractItemModel::rowsInserted, tree, schedule);
    QObject::connect(tree->model(), &QAbstractItemModel::rowsRemoved, tree, schedule);
    QObject::connect(tree->model(), &QAbstractItemModel::dataChanged, tree, schedule);
    QObject::connect(tree->model(), &QAbstractItemModel::modelReset, tree, schedule);
}
}
