#pragma once

// DesignTokens.h — 全局设计变量：语义色、圆角、字号，以及让控件跟随主题的小工具。
//
// 背景：业务代码里曾有一百多处 setStyleSheet、上百种写死的十六进制颜色，
// 圆角 9 种、字号 7 种；其中不少只按深色（或只按浅色）取值，切主题后要么
// 看不清要么突兀。这里把它们收敛成一组**按用途命名**的变量——
// 业务代码只说"这是次要文字 / 这是危险操作"，具体色值由本文件按主题给出。
//
// 来源关系（单一真相源）：
//   - 窗口底色、主色来自 QPalette（由 ThemeManager::palette 设置，与 qdarktheme
//     导出的全局 QSS 一致）；
//   - 其余表面/文字/语义色沿用 AI 面板 sessionui::colors 那套已经在深浅两个主题下
//     调过对比度的取值，sessionui::colors 现在只是本文件的一层转发。
//
// 用法速查：
//   theme::setTone(label, theme::Tone::Muted);          // 次要/提示文字
//   theme::setVariant(button, theme::Variant::Primary); // 实心主按钮
//   theme::bindStyle(w, [](const theme::Tokens &t) {    // 复杂 QSS，切主题自动重算
//       return QStringLiteral("border:1px solid %1;").arg(theme::css(t.border)); });
//   const auto t = theme::tokens();                     // 自绘 / HTML 渲染时取色
//
// 线程：全部函数只能在 GUI 线程调用。

#include <QColor>
#include <QString>

#include <functional>

class QObject;
class QPalette;
class QWidget;

namespace cubeshell::theme {

struct Tokens {
    bool dark = true;

    // --- 表面（由低到高）---
    QColor canvas;   // 窗口底色
    QColor surface;  // 卡片、输入区、列表项
    QColor raised;   // hover / 抬升 / 次级色块
    QColor code;     // 代码块、日志输出底色
    QColor border;   // 分隔线、描边

    // --- 文字 ---
    QColor text;     // 正文
    QColor muted;    // 次要文字、提示、占位说明
    QColor disabled; // 不可用

    // --- 主色 ---
    QColor accent;        // 品牌主色（深浅主题同色相，仅明度不同）
    QColor accentHover;
    QColor accentPressed;
    QColor accentSoft;    // 主色的淡底（选中行、标签底）
    QColor focusRing;     // 键盘焦点高亮描边/光环色

    // --- 语义色：用于文字、图标、细描边（已按当前底色调过对比度）---
    QColor success;
    QColor warning;
    QColor danger;
    QColor info;

    // --- 语义实心填充：其上放 onFill（白字）也满足对比度，深浅主题通用 ---
    QColor successFill;
    QColor warningFill;
    QColor dangerFill;
    QColor infoFill;
    QColor neutralFill;
    QColor onFill;        // 实心填充 / 主色块上的文字

    // --- 对话气泡（AI 面板用户消息）---
    QColor user;
    QColor userBorder;

    // --- 语法高亮 ---
    QColor synKeyword;
    QColor synString;
    QColor synNumber;
    QColor synFunction;
    QColor synSymbol;   // 类型、属性名、标点类符号
    QColor synComment;
};

// 品牌主色。深色 #00A1FF；浅色取同色相、压低明度到白底对比度 ≥ 4.5:1 的 #0074B8。
// 必须与 resources/qdarktheme/export_from_venv.py 里注入 qss 的 primary 保持一致
//（全局 QSS 里的主色是导出时烘进去的，改这里要同步重新导出）。
QColor accentFor(bool dark);

// 按深/浅取一整套变量。accent / canvas 传无效色时用默认值。
Tokens tokensFor(bool dark, const QColor &accent = QColor(), const QColor &canvas = QColor());
// 由调色板推导：Window 明度决定深浅，Window → canvas，Link → accent。
Tokens tokens(const QPalette &palette);
// 当前应用主题（qApp 调色板）。
Tokens tokens();

// QSS 颜色字面量：不透明色输出 #rrggbb，带透明度输出 rgba(r,g,b,a)。
QString css(const QColor &color);
// 线性混色：amount=0 得 a，amount=1 得 b。
QColor mix(const QColor &a, const QColor &b, double amount);

// 分类色：一组色相不同、明度相近的实心色，其上白字可读。用于需要"彼此区分"
// 而非表达语义的小色块（分屏徽章、状态栏指标图标）。
enum class Hue { Blue, Green, Orange, Purple, Red, Teal, Slate };
inline constexpr int kHueCount = 7;
QColor hue(Hue hue);
QColor hue(int index);   // 循环取色

// 圆角（px）：sm 用于小标签/输入框，md 用于按钮/卡片，lg 用于面板/气泡。
namespace radius {
inline constexpr int sm = 4;
inline constexpr int md = 6;
inline constexpr int lg = 10;
} // namespace radius

// 间距（px）：全应用统一 4px 基准栅格。
namespace spacing {
inline constexpr int xs = 4;
inline constexpr int sm = 8;
inline constexpr int md = 12;
inline constexpr int lg = 16;
inline constexpr int xl = 24;
} // namespace spacing

// 字号（px）：caption 用于辅助说明，body 为正文，title 为小标题。
namespace fontPx {
inline constexpr int caption = 11;
inline constexpr int body = 13;
inline constexpr int title = 16;
} // namespace fontPx

// 文字语义色。通过动态属性 + 全局 QSS 生效，切主题时自动跟随，
// 调用方不需要自己 setStyleSheet，也不需要监听主题变化。
enum class Tone { Default, Muted, Success, Warning, Danger, Info, Accent };
void setTone(QWidget *widget, Tone tone);

// 按钮变体（同样走动态属性 + 全局 QSS）。
enum class Variant { Default, Primary, Secondary, Ghost, Success, Danger };
void setVariant(QWidget *button, Variant variant);

// setTone / setVariant 依赖的全局 QSS 片段。由 ThemeManager::styleSheet 追加到
// 应用级样式表末尾。
QString globalStyleSheet(const Tokens &tokens);

// 主题切换通知。ThemeManager::applyTheme 在换完调色板和全局 QSS 之后调用
// notifyThemeChanged()；onThemeChanged 注册的回调随 context 销毁自动注销。
void onThemeChanged(QObject *context, std::function<void()> callback);
void notifyThemeChanged();

// 给控件设置由变量生成的 QSS，并在主题切换时自动重算。
// 用于结构复杂、无法用 setTone / setVariant 表达的局部样式。
void bindStyle(QWidget *widget, std::function<QString(const Tokens &)> builder);

} // namespace cubeshell::theme
