// 设计变量（util/DesignTokens）无头回归测试：
//  - 深浅两套变量的文字/语义色在各表面上的对比度（WCAG AA，≥ 4.5:1）；
//  - 实心填充配 onFill 的对比度；
//  - 全局 QSS 追加 tone / variant 规则后仍能被 Qt 解析；
//  - setTone / setVariant / bindStyle / onThemeChanged 随主题切换生效，
//    context 销毁后回调自动注销。
// 风格同 tests/util_test.cpp（无 gtest，main + CHECK 宏）。

#include <QApplication>
#include <QColor>
#include <QDebug>
#include <QLabel>
#include <QPalette>
#include <QPushButton>
#include <QStringList>

#include <cmath>

#include "util/DesignTokens.h"
#include "util/ThemeManager.h"

using namespace cubeshell;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { qWarning() << "FAIL:" << #cond << "line" << __LINE__; ++failures; } } while (0)

// 运行期间 Qt 报出的样式表解析告警；全局 QSS 拼错时 Qt 只打一行 warning
// 然后整张样式表作废，所以必须当失败处理。
static QStringList styleWarnings;
static QtMessageHandler previousHandler = nullptr;
static void messageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (message.contains(QStringLiteral("Could not parse"), Qt::CaseInsensitive))
        styleWarnings.append(message);
    if (previousHandler)
        previousHandler(type, context, message);
}

static double channel(double value)
{
    return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
}

static double luminance(const QColor &color)
{
    return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF())
           + 0.0722 * channel(color.blueF());
}

static double contrast(const QColor &a, const QColor &b)
{
    double la = luminance(a), lb = luminance(b);
    if (la < lb)
        std::swap(la, lb);
    return (la + 0.05) / (lb + 0.05);
}

static void checkReadable(const char *theme, const char *name, const QColor &foreground,
                          const theme::Tokens &t)
{
    const struct { const char *name; QColor color; } surfaces[] = {
        {"canvas", t.canvas}, {"surface", t.surface}, {"raised", t.raised}, {"code", t.code},
    };
    for (const auto &surface : surfaces) {
        const double ratio = contrast(foreground, surface.color);
        if (ratio < 4.5) {
            qWarning() << "FAIL: contrast" << theme << name << "on" << surface.name << ratio;
            ++failures;
        }
    }
}

static void testContrast()
{
    for (const bool dark : {true, false}) {
        const char *name = dark ? "dark" : "light";
        const theme::Tokens t = theme::tokensFor(dark);
        CHECK(t.dark == dark);
        CHECK(t.accent == theme::accentFor(dark));
        checkReadable(name, "text", t.text, t);
        checkReadable(name, "muted", t.muted, t);
        checkReadable(name, "accent", t.accent, t);
        checkReadable(name, "success", t.success, t);
        checkReadable(name, "warning", t.warning, t);
        checkReadable(name, "danger", t.danger, t);
        checkReadable(name, "info", t.info, t);
        checkReadable(name, "synKeyword", t.synKeyword, t);
        checkReadable(name, "synString", t.synString, t);
        checkReadable(name, "synNumber", t.synNumber, t);
        checkReadable(name, "synFunction", t.synFunction, t);
        checkReadable(name, "synSymbol", t.synSymbol, t);
        // 选中行：主色淡底上的正文。
        CHECK(contrast(t.text, t.accentSoft) >= 4.5);
        // 实心填充上的白字。
        for (const QColor &fill : {t.successFill, t.warningFill, t.dangerFill, t.infoFill,
                                   t.neutralFill})
            CHECK(contrast(t.onFill, fill) >= 4.5);
    }
    // 深浅主色同色相（浅色不再是 Python 版的橙色）。
    CHECK(std::abs(theme::accentFor(true).hslHue() - theme::accentFor(false).hslHue()) <= 5);
}

static void testHelpers()
{
    CHECK(theme::css(QColor(0x12, 0x34, 0x56)) == QStringLiteral("#123456"));
    CHECK(theme::css(QColor(1, 2, 3, 128)).startsWith(QStringLiteral("rgba(1, 2, 3, 0.50")));
    CHECK(theme::mix(QColor(0, 0, 0), QColor(255, 255, 255), 0.0) == QColor(0, 0, 0));
    CHECK(theme::mix(QColor(0, 0, 0), QColor(255, 255, 255), 1.0) == QColor(255, 255, 255));
    // 分类色循环取用，负数下标不越界。
    CHECK(theme::hue(0) == theme::hue(theme::Hue::Blue));
    CHECK(theme::hue(theme::kHueCount) == theme::hue(0));
    CHECK(theme::hue(-1) == theme::hue(theme::kHueCount - 1));
}

static void testThemeSwitch(QApplication &app)
{
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    CHECK(theme::tokens().dark);
    CHECK(theme::tokens().accent == theme::accentFor(true));

    QLabel hint(QStringLiteral("hint"));
    theme::setTone(&hint, theme::Tone::Muted);
    QPushButton primary(QStringLiteral("ok"));
    theme::setVariant(&primary, theme::Variant::Primary);
    QLabel bound;
    theme::bindStyle(&bound, [](const theme::Tokens &t) {
        return QStringLiteral("color: %1;").arg(theme::css(t.danger));
    });

    int calls = 0;
    auto *shortLived = new QObject;
    int shortLivedCalls = 0;
    theme::onThemeChanged(&hint, [&calls]() { ++calls; });
    theme::onThemeChanged(shortLived, [&shortLivedCalls]() { ++shortLivedCalls; });

    // 动态属性选择器真的匹配上了：polish 之后控件调色板里就是变量的颜色。
    hint.ensurePolished();
    primary.ensurePolished();
    const theme::Tokens darkTokens = theme::tokens();
    CHECK(hint.palette().color(QPalette::WindowText) == darkTokens.muted);
    CHECK(primary.palette().color(QPalette::ButtonText) == darkTokens.onFill);
    CHECK(bound.styleSheet().contains(theme::css(darkTokens.danger)));

    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Light);
    const theme::Tokens lightTokens = theme::tokens();
    CHECK(!lightTokens.dark);
    CHECK(lightTokens.accent == theme::accentFor(false));
    CHECK(lightTokens.muted != darkTokens.muted);
    CHECK(calls == 1);
    CHECK(shortLivedCalls == 1);
    hint.ensurePolished();
    CHECK(hint.palette().color(QPalette::WindowText) == lightTokens.muted);
    CHECK(bound.styleSheet().contains(theme::css(lightTokens.danger)));
    CHECK(!bound.styleSheet().contains(theme::css(darkTokens.danger)));

    // 取消语义色后恢复为主题默认的正文色。
    theme::setTone(&hint, theme::Tone::Default);
    hint.ensurePolished();
    CHECK(hint.palette().color(QPalette::WindowText) != lightTokens.muted);

    // context 销毁即注销：之后的切换不再回调，也不会访问悬空对象。
    delete shortLived;
    ThemeManager::applyTheme(&app, ThemeManager::Appearance::Dark);
    CHECK(calls == 2);
    CHECK(shortLivedCalls == 1);
    CHECK(bound.styleSheet().contains(theme::css(darkTokens.danger)));

    // 全局样式表里两套主题都带 tone / variant 规则。
    for (const auto appearance : {ThemeManager::Appearance::Dark, ThemeManager::Appearance::Light}) {
        const QString qss = ThemeManager::styleSheet(appearance);
        CHECK(qss.contains(QStringLiteral("*[tone=\"muted\"]")));
        CHECK(qss.contains(QStringLiteral("QPushButton[variant=\"primary\"]")));
        CHECK(qss.contains(QStringLiteral("QPushButton[variant=\"danger\"]:disabled")));
    }
}

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    previousHandler = qInstallMessageHandler(messageHandler);
    QApplication app(argc, argv);

    testContrast();
    testHelpers();
    testThemeSwitch(app);

    for (const QString &warning : std::as_const(styleWarnings))
        qWarning() << "FAIL: stylesheet warning:" << warning;
    failures += int(styleWarnings.size());

    if (failures == 0)
        qInfo("design_tokens_test: all checks passed");
    else
        qWarning("design_tokens_test: %d check(s) failed", failures);
    return failures == 0 ? 0 : 1;
}
