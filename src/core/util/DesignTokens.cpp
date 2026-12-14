// DesignTokens.cpp — 全局设计变量实现。见 DesignTokens.h 的说明。

#include "DesignTokens.h"

#include <QApplication>
#include <QObject>
#include <QPalette>
#include <QPointer>
#include <QStyle>
#include <QVariant>
#include <QWidget>

#include <utility>
#include <vector>

namespace cubeshell::theme {

namespace {

// 0xRRGGBB → 不透明 QColor（比解析 "#rrggbb" 字符串便宜，自绘路径每帧都会取色）。
QColor rgb(unsigned int value)
{
    return QColor(int((value >> 16) & 0xff), int((value >> 8) & 0xff), int(value & 0xff));
}

struct Callback {
    QPointer<QObject> context;
    std::function<void()> fn;
};

std::vector<Callback> &callbacks()
{
    static std::vector<Callback> list;
    return list;
}

const char *toneName(Tone tone)
{
    switch (tone) {
    case Tone::Muted:   return "muted";
    case Tone::Success: return "success";
    case Tone::Warning: return "warning";
    case Tone::Danger:  return "danger";
    case Tone::Info:    return "info";
    case Tone::Accent:  return "accent";
    case Tone::Default: break;
    }
    return nullptr;
}

const char *variantName(Variant variant)
{
    switch (variant) {
    case Variant::Primary:   return "primary";
    case Variant::Secondary: return "secondary";
    case Variant::Ghost:     return "ghost";
    case Variant::Success:   return "success";
    case Variant::Danger:    return "danger";
    case Variant::Default:   break;
    }
    return nullptr;
}

// 动态属性变化后，属性选择器不会自动重新匹配，需要手动重新 polish。
void setStyleProperty(QWidget *widget, const char *name, const char *value)
{
    if (!widget)
        return;
    const QVariant next = value ? QVariant(QString::fromLatin1(value)) : QVariant();
    if (widget->property(name) == next)
        return;
    widget->setProperty(name, next);
    if (QStyle *style = widget->style()) {
        style->unpolish(widget);
        style->polish(widget);
    }
    widget->update();
}

} // namespace

QColor accentFor(bool dark)
{
    return dark ? rgb(0x00A1FF) : rgb(0x0074B8);
}

QColor mix(const QColor &a, const QColor &b, double amount)
{
    return QColor::fromRgbF(a.redF() * (1 - amount) + b.redF() * amount,
                            a.greenF() * (1 - amount) + b.greenF() * amount,
                            a.blueF() * (1 - amount) + b.blueF() * amount);
}

QString css(const QColor &color)
{
    if (color.alpha() == 255)
        return color.name(QColor::HexRgb);
    return QStringLiteral("rgba(%1, %2, %3, %4)")
        .arg(color.red()).arg(color.green()).arg(color.blue())
        .arg(color.alphaF(), 0, 'f', 3);
}

Tokens tokensFor(bool dark, const QColor &accent, const QColor &canvas)
{
    Tokens t;
    t.dark = dark;

    // 窗口底色与 qdarktheme 全局 QSS / ThemeManager::palette 一致。
    t.canvas = canvas.isValid() ? canvas : (dark ? rgb(0x202124) : rgb(0xF8F9FA));
    t.surface = dark ? rgb(0x24272e) : rgb(0xffffff);
    t.raised = dark ? rgb(0x2d313a) : rgb(0xf0f3f8);
    t.code = dark ? rgb(0x21242b) : rgb(0xf5f7fa);
    t.border = dark ? rgb(0x363b45) : rgb(0xe1e6ee);

    t.text = dark ? rgb(0xe5e9f0) : rgb(0x283244);
    // 浅色的次要文字原为 #6b7688，在窗口底色上只有 4.36:1；压暗一档到 #646f81，
    // 四种表面上都 ≥ 4.5:1（design_tokens_test 有断言）。
    t.muted = dark ? rgb(0x969eae) : rgb(0x646f81);
    t.disabled = dark ? rgb(0x697177) : rgb(0xBABDC2);

    t.accent = accent.isValid() ? accent : accentFor(dark);
    t.accentHover = mix(t.accent, dark ? rgb(0xffffff) : rgb(0x000000), 0.12);
    t.accentPressed = mix(t.accent, rgb(0x000000), dark ? 0.16 : 0.22);
    t.accentSoft = mix(t.canvas, t.accent, dark ? .15 : .09);
    t.focusRing = t.accent;
    t.focusRing.setAlphaF(dark ? 0.45 : 0.35);

    t.success = dark ? rgb(0x6fc7a5) : rgb(0x247b5c);
    t.warning = dark ? rgb(0xe6b66b) : rgb(0x946000);
    t.danger = dark ? rgb(0xf08c96) : rgb(0xb94052);
    t.info = dark ? rgb(0x7fb8f0) : rgb(0x1f6fb5);

    // 实心填充配白字：对白色的对比度都在 5:1 以上，深浅主题共用一套。
    t.successFill = rgb(0x247b5c);
    t.warningFill = rgb(0x946000);
    t.dangerFill = rgb(0xb94052);
    t.infoFill = rgb(0x1f6fb5);
    t.neutralFill = rgb(0x5f6877);
    t.onFill = rgb(0xffffff);

    t.user = mix(t.surface, t.accent, dark ? .11 : .07);
    t.userBorder = mix(t.border, t.accent, .26);

    t.synKeyword = dark ? rgb(0xc4afff) : rgb(0x7040a0);
    t.synString = dark ? rgb(0x9ad6ae) : rgb(0x267346);
    t.synNumber = dark ? rgb(0xedbd8b) : rgb(0x925513);
    t.synFunction = dark ? rgb(0x8fc7ff) : rgb(0x1f5fa8);
    t.synSymbol = dark ? rgb(0x80cddd) : rgb(0x166d85);
    t.synComment = t.muted;
    return t;
}

Tokens tokens(const QPalette &palette)
{
    const QColor window = palette.color(QPalette::Window);
    return tokensFor(window.lightness() < 128, palette.color(QPalette::Link), window);
}

Tokens tokens()
{
    // 没有 QApplication（纯逻辑单测）时退回深色默认值。
    if (!qApp)
        return tokensFor(true);
    return tokens(QApplication::palette());
}

QColor hue(Hue value)
{
    switch (value) {
    case Hue::Blue:   return rgb(0x3d8bd4);
    case Hue::Green:  return rgb(0x2ea063);
    case Hue::Orange: return rgb(0xd47b2f);
    case Hue::Purple: return rgb(0x9b59b6);
    case Hue::Red:    return rgb(0xc0505a);
    case Hue::Teal:   return rgb(0x179b9b);
    case Hue::Slate:  return rgb(0x636e72);
    }
    return rgb(0x636e72);
}

QColor hue(int index)
{
    const int i = ((index % kHueCount) + kHueCount) % kHueCount;
    return hue(static_cast<Hue>(i));
}

void setTone(QWidget *widget, Tone tone)
{
    setStyleProperty(widget, "tone", toneName(tone));
}

void setVariant(QWidget *button, Variant variant)
{
    setStyleProperty(button, "variant", variantName(variant));
}

QString globalStyleSheet(const Tokens &t)
{
    QString qss;
    const QColor white(255, 255, 255), black(0, 0, 0);
    // 主按钮用"按下态"那档较深的主色打底：深色主题的 #00A1FF 太亮，直接放白字
    // 对比度不到 3:1。
    const QColor primaryFill = t.dark ? mix(t.accent, black, 0.28) : t.accent;
    const QColor primaryHover = t.dark ? mix(t.accent, black, 0.18) : mix(t.accent, white, 0.12);
    const QColor primaryPressed = mix(t.accent, black, t.dark ? 0.38 : 0.20);
    const QColor borderHover = mix(t.border, t.text, 0.22);
    const QColor tableGrid = mix(t.surface, t.border, 0.5);
    const QColor headerDivider = mix(t.canvas, t.border, 0.5);

    // --- 现代桌面基础控件覆写（收敛 pyqtdarktheme 遗留的旧风格细节） ---
    // 1. 默认按钮中性化：普通按钮用正文色+表面底，把品牌色留给 Primary / :default；
    // 2. 输入框与下拉框：表面底 + 细描边 + 聚焦主色框；
    // 3. 分割线瘦身为 1px 细线，去除粗灰块与虚线图标；
    // 4. QToolTip 补齐描边、圆角与内边距；
    // 5. 平底现代 QHeaderView 与柔和 QTableView，去除树视图老式虚线分支；
    // 6. 移除 CheckBox/RadioButton 悬停蓝底线，以及 StatusBar 非交互标签误亮 hover。
    qss += QStringLiteral(
               "QPushButton {"
               "    color: %1;"
               "    background-color: %2;"
               "    border: 1px solid %3;"
               "    border-radius: %4px;"
               "    padding: 5px 12px;"
               "}"
               "QPushButton:hover {"
               "    background-color: %5;"
               "    border-color: %6;"
               "}"
               "QPushButton:pressed, QPushButton:checked:enabled {"
               "    background-color: %7;"
               "    border-color: %8;"
               "}"
               "QPushButton:focus {"
               "    border-color: %8;"
               "}"
               "QPushButton:disabled {"
               "    color: %9;"
               "    background-color: %10;"
               "    border-color: %3;"
               "}"
               "QPushButton:flat {"
               "    background-color: transparent;"
               "    border: 1px solid transparent;"
               "}"
               "QPushButton:flat:hover {"
               "    background-color: %5;"
               "}")
               .arg(css(t.text), css(t.surface), css(t.border))
               .arg(radius::md)
               .arg(css(t.raised), css(borderHover), css(t.accentSoft), css(t.accent),
                    css(t.disabled), css(t.canvas));

    qss += QStringLiteral(
               "QPushButton:default {"
               "    background-color: %1;"
               "    border: 1px solid %1;"
               "    color: %2;"
               "}"
               "QPushButton:default:hover {"
               "    background-color: %3;"
               "    border-color: %3;"
               "}"
               "QPushButton:default:pressed, QPushButton:default:checked {"
               "    background-color: %4;"
               "    border-color: %4;"
               "}"
               "QPushButton:default:disabled, QPushButton:default:checked:disabled {"
               "    background-color: %5;"
               "    border-color: %6;"
               "    color: %7;"
               "}")
               .arg(css(primaryFill), css(t.onFill), css(primaryHover), css(primaryPressed),
                    css(t.raised), css(t.border), css(t.disabled));

    qss += QStringLiteral(
               "QLineEdit, QAbstractSpinBox, QComboBox {"
               "    background-color: %1;"
               "    color: %2;"
               "    border: 1px solid %3;"
               "    border-radius: %4px;"
               "    padding: 4px 8px;"
               "}"
               "QLineEdit:hover, QAbstractSpinBox:hover, QComboBox:hover {"
               "    border-color: %5;"
               "}"
               "QLineEdit:focus, QAbstractSpinBox:focus, QComboBox:focus, QComboBox:open {"
               "    border-color: %6;"
               "}"
               "QLineEdit:disabled, QAbstractSpinBox:disabled, QComboBox:disabled {"
               "    background-color: %7;"
               "    color: %8;"
               "}"
               "QLineEdit[invalid=\"true\"], QAbstractSpinBox[invalid=\"true\"] {"
               "    border-color: %9;"
               "}")
               .arg(css(t.surface), css(t.text), css(t.border))
               .arg(radius::md)
               .arg(css(borderHover), css(t.accent), css(t.canvas), css(t.disabled), css(t.danger));

    qss += QStringLiteral(
               "QSplitter::handle {"
               "    background-color: %1;"
               "    margin: 0px;"
               "    image: none;"
               "}"
               "QSplitter::handle:horizontal { width: 1px; image: none; }"
               "QSplitter::handle:vertical { height: 1px; image: none; }"
               "QSplitter::handle:hover, QSplitter::handle:pressed {"
               "    background-color: %2;"
               "}"
               "QMainWindow::separator {"
               "    width: 1px;"
               "    height: 1px;"
               "    background-color: %1;"
               "}"
               "QMainWindow::separator:hover, QMainWindow::separator:pressed {"
               "    background-color: %2;"
               "}"
               "QToolTip {"
               "    background-color: %3;"
               "    color: %4;"
               "    border: 1px solid %1;"
               "    border-radius: %5px;"
               "    padding: 4px 8px;"
               "}")
               .arg(css(t.border), css(t.accent), css(t.raised), css(t.text))
               .arg(radius::md);

    qss += QStringLiteral(
               "QTableView {"
               "    background-color: %1;"
               "    gridline-color: %2;"
               "    border: 1px solid %3;"
               "}"
               "QTreeView > QHeaderView, QTableView > QHeaderView, QHeaderView {"
               "    background-color: %4;"
               "    border: none;"
               "}"
               "QTreeView > QHeaderView::section, QTableView > QHeaderView::section, QHeaderView::section {"
               "    background-color: %4;"
               "    color: %5;"
               "    border: none;"
               "    border-bottom: 1px solid %3;"
               "    border-right: 1px solid %6;"
               "    padding: 5px 8px;"
               "    font-weight: 600;"
               "}"
               "QHeaderView::section:last, QHeaderView::section:only-one {"
               "    border-right: none;"
               "}"
               "QTreeView::branch, QTreeView::branch:active {"
               "    border-image: none;"
               "}"
               "QCheckBox:hover, QRadioButton:hover {"
               "    border-bottom: 2px solid transparent;"
               "}"
               "QStatusBar QWidget:hover, QStatusBar QWidget:pressed, QStatusBar QWidget:checked {"
               "    background: transparent;"
               "}"
               "QStatusBar QWidget[clickable=\"true\"]:hover {"
               "    background-color: %7;"
               "}")
               .arg(css(t.surface), css(tableGrid), css(t.border), css(t.canvas),
                    css(t.muted), css(headerDivider), css(t.raised));

    // --- 语义文字色（动态属性 tone） ---
    const auto tone = [&qss](const char *name, const QColor &color) {
        qss += QStringLiteral("*[tone=\"%1\"] { color: %2; }")
                   .arg(QLatin1String(name), css(color));
    };
    tone("muted", t.muted);
    tone("success", t.success);
    tone("warning", t.warning);
    tone("danger", t.danger);
    tone("info", t.info);
    tone("accent", t.accent);

    // --- 按钮语义变体（动态属性 variant） ---
    const auto variant = [&qss, &t](const char *name, const QColor &fill,
                                    const QColor &hover, const QColor &pressed) {
        const QString sel = QStringLiteral("QPushButton[variant=\"%1\"]").arg(QLatin1String(name));
        qss += QStringLiteral(
                   "%1 { background-color: %2; border: 1px solid %2; color: %3; }"
                   "%1:hover { background-color: %4; border-color: %4; }"
                   "%1:pressed { background-color: %5; border-color: %5; }"
                   "%1:disabled { background-color: %6; border-color: %7; color: %8; }")
                   .arg(sel, css(fill), css(t.onFill), css(hover), css(pressed),
                        css(t.raised), css(t.border), css(t.disabled));
    };
    variant("primary", primaryFill, primaryHover, primaryPressed);
    variant("success", t.successFill, mix(t.successFill, white, 0.12),
            mix(t.successFill, black, 0.15));
    variant("danger", t.dangerFill, mix(t.dangerFill, white, 0.12),
            mix(t.dangerFill, black, 0.15));

    qss += QStringLiteral(
               "QPushButton[variant=\"secondary\"] {"
               "    background-color: %1; border: 1px solid %2; color: %3;"
               "}"
               "QPushButton[variant=\"secondary\"]:hover {"
               "    background-color: %4; border-color: %5;"
               "}"
               "QPushButton[variant=\"secondary\"]:pressed {"
               "    background-color: %6; border-color: %7;"
               "}"
               "QPushButton[variant=\"secondary\"]:disabled {"
               "    background-color: %8; border-color: %2; color: %9;"
               "}"
               "QPushButton[variant=\"ghost\"] {"
               "    background-color: transparent; border: 1px solid transparent; color: %10;"
               "}"
               "QPushButton[variant=\"ghost\"]:hover {"
               "    background-color: %4; color: %3;"
               "}"
               "QPushButton[variant=\"ghost\"]:pressed {"
               "    background-color: %6; color: %3;"
               "}"
               "QPushButton[variant=\"ghost\"]:disabled {"
               "    background-color: transparent; color: %9;"
               "}")
               .arg(css(t.surface), css(t.border), css(t.text), css(t.raised),
                    css(borderHover), css(t.accentSoft), css(t.accent), css(t.canvas),
                    css(t.disabled), css(t.muted));
    return qss;
}

void onThemeChanged(QObject *context, std::function<void()> callback)
{
    if (!context || !callback)
        return;
    callbacks().push_back({QPointer<QObject>(context), std::move(callback)});
    // context 销毁即注销，避免短命控件（对话框、列表行）把回调表越堆越大。
    QObject::connect(context, &QObject::destroyed, [context]() {
        auto &list = callbacks();
        for (auto it = list.begin(); it != list.end();) {
            // destroyed 发出时 QPointer 可能已清空，也可能还指着 context，两种都要删。
            if (it->context.isNull() || it->context.data() == context)
                it = list.erase(it);
            else
                ++it;
        }
    });
}

void notifyThemeChanged()
{
    // 回调里可能注册新回调或销毁控件，遍历快照而不是原表。
    const std::vector<Callback> snapshot = callbacks();
    for (const Callback &entry : snapshot) {
        if (entry.context && entry.fn)
            entry.fn();
    }
}

void bindStyle(QWidget *widget, std::function<QString(const Tokens &)> builder)
{
    if (!widget || !builder)
        return;
    widget->setStyleSheet(builder(tokens()));
    onThemeChanged(widget, [widget, builder = std::move(builder)]() {
        widget->setStyleSheet(builder(tokens()));
    });
}

} // namespace cubeshell::theme
