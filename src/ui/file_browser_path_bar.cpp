#include "file_browser_path_bar.h"
#include "util/UiIcons.h"
#include "widgets/LiveUiText.h"

#include <QDir>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QShortcut>
#include <QStackedWidget>
#include <QToolButton>
#include <utility>

namespace cubeshell {

FileBrowserPathBar::FileBrowserPathBar(PathKind kind, QWidget *parent)
    : QWidget(parent), m_kind(kind)
{
    setObjectName(QStringLiteral("fileBrowserPathBar"));
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(2);
    const auto action = [this, row](const char *name) {
        auto *button = new QToolButton(this);
        button->setObjectName(QLatin1String(name));
        button->setAutoRaise(true);
        button->setFixedSize(26, 26);
        button->setIconSize(QSize(16, 16));
        row->addWidget(button);
        return button;
    };
    m_up = action("fileBrowserUp");
    m_up->setText(QStringLiteral("↑"));
    auto *refresh = action("fileBrowserRefresh");
    refresh->setText(QStringLiteral("↻"));

    // 面包屑和输入框共用剩余宽度，长路径可以折叠，避免撑宽文件面板。
    m_stack = new QStackedWidget(this);
    m_stack->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_stack->setMinimumWidth(72);
    row->addWidget(m_stack, 1);
    m_edit = new QLineEdit(m_stack);
    m_edit->setObjectName(QStringLiteral("fileBrowserPathEdit"));
    m_edit->installEventFilter(this);
    auto *frame = new QFrame(m_stack);
    frame->setFrameShape(QFrame::StyledPanel);
    m_crumbs = frame;
    m_crumbs->setObjectName(QStringLiteral("fileBrowserBreadcrumbs"));
    // 主题 QSS 默认给 QToolButton 加了 5px 内边距和大号 18x18 menu-indicator 下拉箭头，
    // 在极窄路径栏里会撑高边框并与省略号重叠。这里收紧内边距并彻底隐藏冗余下拉箭头。
    m_crumbs->setStyleSheet(QStringLiteral(
        "QToolButton { padding: 1px 4px; }"
        "QToolButton#fileBrowserAncestors::menu-indicator, QToolButton::menu-indicator {"
        "  image: none; width: 0px; height: 0px; top: 0px; left: 0px;"
        "}"));
    m_crumbs->installEventFilter(this);
    m_crumbLayout = new QHBoxLayout(m_crumbs);
    m_crumbLayout->setContentsMargins(2, 0, 2, 0);
    m_crumbLayout->setSpacing(0);
    m_overflow = new QToolButton(m_crumbs);
    m_overflow->setObjectName(QStringLiteral("fileBrowserAncestors"));
    m_overflow->setText(QStringLiteral("…"));
    m_overflow->setAutoRaise(true);
    m_overflow->setFixedWidth(22);
    m_ancestorMenu = new QMenu(m_overflow);
    m_overflow->setMenu(m_ancestorMenu);
    m_overflow->setPopupMode(QToolButton::InstantPopup);
    m_crumbLayout->addWidget(m_overflow);
    m_crumbLayout->addStretch();
    m_stack->addWidget(m_crumbs);
    m_stack->addWidget(m_edit);

    m_newFolder = action("fileBrowserNewFolder");
    m_newFolder->setIcon(uiicon::icon(uiicon::Icon::FolderPlus));
    m_hidden = action("fileBrowserHiddenFiles");
    m_hidden->setText(QStringLiteral(".*"));
    m_hidden->setCheckable(true);
    m_hidden->setChecked(false); // 本地和 SFTP 文件面板默认都不显示隐藏文件。
    i18n::bind(this, [this, refresh] {
        m_up->setToolTip(tr("上级目录"));
        refresh->setToolTip(tr("刷新（F5）"));
        m_newFolder->setToolTip(tr("新建文件夹"));
        m_hidden->setToolTip(tr("显示隐藏文件"));
        m_overflow->setToolTip(tr("上级目录"));
        m_edit->setAccessibleName(tr("目录路径"));
        for (auto *button : {m_up, refresh, m_newFolder, m_hidden, m_overflow})
            button->setAccessibleName(button->toolTip());
        // 占位文字和目录按钮的提示也随界面语言切换，在这里一并更新。
        rebuildBreadcrumbs();
    });
    connect(m_up, &QToolButton::clicked, this, &FileBrowserPathBar::upRequested);
    connect(refresh, &QToolButton::clicked, this, &FileBrowserPathBar::refreshRequested);
    connect(m_newFolder, &QToolButton::clicked, this, &FileBrowserPathBar::newFolderRequested);
    connect(m_hidden, &QToolButton::toggled, this, &FileBrowserPathBar::hiddenFilesToggled);
    connect(m_edit, &QLineEdit::returnPressed, this, [this] {
        // finishEditing() 会恢复已确认的路径，先保存用户输入，再交给文件面板处理。
        const QString requested = m_edit->text().trimmed();
        finishEditing();
        emit pathRequested(requested);
    });
    // Ctrl+L 在文件面板及其子控件内生效，终端获得焦点时仍可使用自己的快捷键。
    auto *editShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+L")), parent ? parent : this);
    editShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(editShortcut, &QShortcut::activated, this, &FileBrowserPathBar::startEditing);
}

void FileBrowserPathBar::setPath(const QString &path)
{
    m_path = path;
    m_edit->setText(path);
    m_stack->setCurrentWidget(m_crumbs);
    rebuildBreadcrumbs();
}

bool FileBrowserPathBar::showsHiddenFiles() const
{
    return m_hidden->isChecked();
}

void FileBrowserPathBar::setFileActionsEnabled(bool enabled)
{
    m_newFolder->setEnabled(enabled);
    m_hidden->setEnabled(enabled);
}

void FileBrowserPathBar::startEditing()
{
    m_edit->setText(m_path);
    m_stack->setCurrentWidget(m_edit);
    m_edit->setFocus(Qt::ShortcutFocusReason);
    m_edit->selectAll();
}

void FileBrowserPathBar::finishEditing()
{
    m_stack->setCurrentWidget(m_crumbs);
    m_edit->setText(m_path);
}

bool FileBrowserPathBar::eventFilter(QObject *object, QEvent *event)
{
    if (object == m_crumbs) {
        if (event->type() == QEvent::Resize
            || event->type() == QEvent::FontChange
            || event->type() == QEvent::StyleChange)
            fitBreadcrumbs();
        else if (event->type() == QEvent::MouseButtonRelease) {
            if (static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton) {
                startEditing();
                return true;
            }
        }
    } else if (object == m_edit) {
        // Esc 或焦点移出都视为取消，直接回到上次确认的目录。
        if (event->type() == QEvent::KeyPress
            && static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
            finishEditing();
            return true;
        }
        if (event->type() == QEvent::FocusOut)
            finishEditing();
    }
    return QWidget::eventFilter(object, event);
}

void FileBrowserPathBar::rebuildBreadcrumbs()
{
    for (auto *segment : std::as_const(m_segments)) {
        m_crumbLayout->removeWidget(segment);
        segment->hide();
        segment->deleteLater(); // 当前按钮可能正在发送点击信号，待事件循环恢复后再销毁。
    }
    m_segments.clear();
    // SFTP 目录名可以包含反斜杠，因此仅对本地路径转换系统分隔符。
    QString path = m_kind == PathKind::Local ? QDir::fromNativeSeparators(m_path) : m_path;
    QString root;
    if (m_kind == PathKind::Local && path.startsWith(QLatin1String("//"))) {
        // UNC 路径以 //服务器/共享名 为根，面包屑把这两部分合成一个入口。
        const auto parts = path.mid(2).split(QLatin1Char('/'), Qt::SkipEmptyParts);
        root = QStringLiteral("//") + parts.mid(0, 2).join(QLatin1Char('/'));
    } else if (m_kind == PathKind::Local && path.size() >= 3
               && path.at(1) == QLatin1Char(':') && path.at(2) == QLatin1Char('/')) {
        root = path.left(3);
    } else if (path.startsWith(QLatin1Char('/'))) {
        root = QStringLiteral("/");
    }
    // 每段保存显示名称和从根累积的目标路径，以便点击任意一层或从菜单跳转。
    QList<QPair<QString, QString>> crumbs;
    if (!root.isEmpty()) crumbs.append({root, root});
    QString target = root;
    const auto parts = path.mid(root.size()).split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const auto &part : parts) {
        if (!target.isEmpty() && !target.endsWith(QLatin1Char('/'))) target += QLatin1Char('/');
        target += part;
        crumbs.append({part, target});
    }
    m_up->setEnabled(!path.isEmpty() && path != root);
    // 空路径时用占位按钮作为编辑入口，用户仍可点击后输入目录。
    if (crumbs.isEmpty()) crumbs.append({tr("输入路径…"), QString()});
    m_crumbs->setToolTip(tr("%1\n点击空白处编辑路径（Ctrl+L）").arg(m_path));
    for (int i = 0; i < crumbs.size(); ++i) {
        const QString label = crumbs.at(i).first;
        const QString destination = crumbs.at(i).second;
        const bool current = i == crumbs.size() - 1;
        auto *button = new QToolButton(m_crumbs);
        button->setAutoRaise(true);
        button->setObjectName(QStringLiteral("fileBrowserBreadcrumb"));
        button->setProperty("path", destination);
        button->setProperty("label", label + (current ? QString() : QStringLiteral(" ›")));
        button->setToolTip(current ? tr("%1\n点击编辑路径（Ctrl+L）").arg(destination) : destination);
        button->setAccessibleName(label);
        connect(button, &QToolButton::clicked, this, [this, destination, current] {
            if (current) startEditing();
            else emit pathRequested(destination);
        });
        m_crumbLayout->insertWidget(m_crumbLayout->count() - 1, button);
        m_segments.append(button);
    }
    fitBreadcrumbs();
}

void FileBrowserPathBar::fitBreadcrumbs()
{
    if (m_segments.isEmpty()) return;
    const QMargins margins = m_crumbLayout->contentsMargins();
    const int inner = qMax(0, m_crumbs->contentsRect().width() - margins.left() - margins.right());
    if (inner <= 0) {
        m_overflow->hide();
        for (auto *button : std::as_const(m_segments)) {
            QString label = button->property("label").toString();
            button->setText(label.replace(QLatin1Char('&'), QStringLiteral("&&")));
            button->show();
        }
        return;
    }
    // 宽裕时给末尾留出可点击空白；极窄时优先把空间留给当前目录名（点击当前目录本身即可进入编辑）。
    constexpr int kTrailingGap = 16;
    constexpr int kButtonPad = 10; // 与 QToolButton { padding: 1px 4px; } 对齐并留 2px 余量
    constexpr int kMaxSegmentWidth = 180;
    const int comfortAvailable = qMax(0, inner - kTrailingGap);

    QList<int> widths;
    widths.reserve(m_segments.size());
    int total = 0;
    for (auto *button : std::as_const(m_segments)) {
        const QString label = button->property("label").toString();
        const int w = qMin(kMaxSegmentWidth, button->fontMetrics().horizontalAdvance(label) + kButtonPad);
        widths.append(w);
        total += w;
        button->show();
    }

    m_ancestorMenu->clear();
    const bool overflow = total > comfortAvailable && m_segments.size() > 1;
    const int overflowWidth = qMax(20, m_overflow->fontMetrics().horizontalAdvance(QStringLiteral("…")) + kButtonPad);
    m_overflow->setFixedWidth(overflowWidth);
    m_overflow->setVisible(overflow);
    if (overflow) total += overflowWidth;

    // 从根开始把祖先收入省略号菜单，优先保留离当前目录最近的几级。
    for (int i = 0; total > comfortAvailable && i < m_segments.size() - 1; ++i) {
        auto *button = m_segments.at(i);
        total -= widths.at(i);
        button->hide();
        const QString path = button->property("path").toString();
        m_ancestorMenu->addAction(QString(path).replace(QLatin1Char('&'), QStringLiteral("&&")),
                                  this, [this, path] { emit pathRequested(path); });
    }

    // 当前目录始终留在栏内；若剩余空间不足，优先占满整个内宽（不再为末尾留白挤没目录名），
    // 再按实际剩余宽度从名称中间省略文字。
    const int lastBudget = overflow ? qMax(0, inner - overflowWidth) : inner;
    if (total > inner)
        widths.last() = qMin(widths.last(), qMax(0, widths.last() - (total - inner)));
    if (widths.last() > lastBudget)
        widths.last() = lastBudget;

    for (int i = 0; i < m_segments.size(); ++i) {
        auto *button = m_segments.at(i);
        if (button->isHidden()) continue;
        const int w = widths.at(i);
        if (w < 12) {
            button->hide();
            continue;
        }
        button->setFixedWidth(w);
        QString label = button->fontMetrics().elidedText(
            button->property("label").toString(), Qt::ElideMiddle, qMax(0, w - 8));
        // Qt 会把单个 & 解释为助记键标记，转义后才能按目录原名显示。
        button->setText(label.replace(QLatin1Char('&'), QStringLiteral("&&")));
    }
}

} // namespace cubeshell
