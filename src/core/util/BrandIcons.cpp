// Product marks retain their own colors independently of the UI accent.
#include "UiIcons.h"

#include "DesignTokens.h"

#include <QFile>
#include <QHash>
#include <QIconEngine>
#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>
#include <QSvgRenderer>
#include <QtMath>

#include <memory>

// Keep the resource object reachable when cube_core is linked as a static library.
static void initBrandResources()
{
    Q_INIT_RESOURCE(brand_icons);
}

namespace cubeshell::uiicon {
namespace {

QByteArray svgSource(const QString &name)
{
    QFile file(QStringLiteral(":/brands/%1.svg").arg(name));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

std::shared_ptr<QSvgRenderer> svgRenderer(QByteArray source, bool dark)
{
    // Only theme-dependent ink changes; fixed brand colors and gradients survive.
    source.replace("currentColor", dark ? "#FAFAFA" : "#18181B");
    return std::make_shared<QSvgRenderer>(source);
}

class BrandIconEngine final : public QIconEngine {
public:
    explicit BrandIconEngine(const QString &name, bool hasDarkVariant = false)
        : m_name(name)
    {
        const QByteArray source = svgSource(name);
        m_light = svgRenderer(source, false);
        m_dark = hasDarkVariant ? svgRenderer(svgSource(name + QStringLiteral("-dark")), true)
                               : source.contains("currentColor") ? svgRenderer(source, true)
                                                                 : m_light;
    }

    QIconEngine *clone() const override { return new BrandIconEngine(*this); }
    bool isNull() override { return !m_light->isValid(); }

    void paint(QPainter *p, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        if (rect.isEmpty())
            return;
        // Include both the screen DPR and any painter scaling in the raster size.
        const QTransform transform = p->deviceTransform();
        const qreal scale = qMax(qHypot(transform.m11(), transform.m12()),
                                 qHypot(transform.m21(), transform.m22()));
        const QSize pixels(qCeil(rect.width() * scale), qCeil(rect.height() * scale));
        p->save();
        p->setRenderHint(QPainter::SmoothPixmapTransform);
        p->drawPixmap(rect, renderedPixmap(pixels, mode == QIcon::Disabled));
        p->restore();
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State) override
    {
        return renderedPixmap(size, mode == QIcon::Disabled);
    }

    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        // Qt 6.8+ passes logical pixels; older QIcon versions already scale size.
        QPixmap result = pixmap(size * scale, mode, state);
#else
        QPixmap result = pixmap(size, mode, state);
#endif
        result.setDevicePixelRatio(scale);
        return result;
    }

private:
    QPixmap renderedPixmap(const QSize &pixels, bool disabled)
    {
        const bool dark = theme::tokens().dark;
        const auto &renderer = dark ? m_dark : m_light;
        if (pixels.isEmpty() || !renderer->isValid())
            return {};
        const QString key = QStringLiteral("cubeshell/brand-svg/%1/%2/%3x%4/%5")
                                .arg(m_name).arg(dark).arg(pixels.width())
                                .arg(pixels.height()).arg(disabled);
        QPixmap result;
        if (QPixmapCache::find(key, &result))
            return result;

        if (disabled) {
            result = renderedPixmap(pixels, false);
            QPainter painter(&result);
            // Apply opacity once to the complete logo, including overlapping paths.
            painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            painter.fillRect(result.rect(), QColor(0, 0, 0, 102));
        } else {
            result = QPixmap(pixels);
            result.fill(Qt::transparent);
            const QSizeF size = renderer->viewBoxF().size().scaled(QSizeF(pixels), Qt::KeepAspectRatio);
            const QRectF target((pixels.width() - size.width()) / 2,
                                (pixels.height() - size.height()) / 2,
                                size.width(), size.height());
            QPainter painter(&result);
            painter.setRenderHint(QPainter::Antialiasing);
            renderer->render(&painter, target);
        }
        // QPixmapCache bounds memory use and evicts unused sizes automatically.
        QPixmapCache::insert(key, result);
        return result;
    }

    QString m_name;
    std::shared_ptr<QSvgRenderer> m_light;
    std::shared_ptr<QSvgRenderer> m_dark;
};

} // namespace

QIcon brandIcon(Brand brand)
{
    static const bool initialized = [] { initBrandResources(); return true; }();
    Q_UNUSED(initialized);
    // Share parsed SVGs across controls and QIconEngine clones (GUI thread only).
    static QHash<int, QIcon> icons;
    const int id = static_cast<int>(brand);
    const auto cached = icons.constFind(id);
    if (cached != icons.cend())
        return cached.value();
    const char *name = nullptr;
    bool hasDarkVariant = false;
    switch (brand) {
    case Brand::CubeShell:  name = "cubeshell"; break;
    case Brand::ClaudeCode: name = "claude-code"; break;
    case Brand::Anthropic:  name = "claude"; break;
    case Brand::DeepSeek:   name = "deepseek"; break;
    case Brand::Hermes:     name = "hermes"; hasDarkVariant = true; break;
    case Brand::Docker:     name = "docker"; break;
    case Brand::Kubernetes: name = "kubernetes"; break;
    case Brand::Nginx:      name = "nginx"; break;
    case Brand::OpenAI:     name = "openai"; break;
    case Brand::Gemini:     name = "gemini"; break;
    case Brand::OpenRouter: name = "openrouter"; break;
    case Brand::Kimi:       name = "kimi"; break;
    case Brand::MiniMax:    name = "minimax"; break;
    case Brand::ZhipuGlm:   name = "zhipu"; break;
    case Brand::Qwen:       name = "qwen"; break;
    case Brand::Doubao:     name = "doubao"; break;
    case Brand::Spark:      name = "spark"; break;
    case Brand::Baichuan:   name = "baichuan"; break;
    case Brand::Xiaomi:     name = "xiaomi"; break;
    }
    if (!name)
        return {};
    const QIcon result(new BrandIconEngine(QLatin1String(name), hasDarkVariant));
    icons.insert(id, result);
    return result;
}

QIcon providerIcon(const QString &providerKey)
{
    const QString key = providerKey.trimmed().toLower();
    static const QHash<QString, Brand> brands = {
        {QStringLiteral("anthropic"), Brand::Anthropic},
        {QStringLiteral("claude"), Brand::Anthropic},
        {QStringLiteral("claude-code"), Brand::ClaudeCode},
        {QStringLiteral("deepseek"), Brand::DeepSeek},
        {QStringLiteral("hermes"), Brand::Hermes},
        {QStringLiteral("nous"), Brand::Hermes},
        {QStringLiteral("openai"), Brand::OpenAI},
        {QStringLiteral("codex"), Brand::OpenAI},
        {QStringLiteral("google"), Brand::Gemini},
        {QStringLiteral("gemini"), Brand::Gemini},
        {QStringLiteral("openrouter"), Brand::OpenRouter},
        {QStringLiteral("moonshot"), Brand::Kimi},
        {QStringLiteral("kimi"), Brand::Kimi},
        {QStringLiteral("minimax"), Brand::MiniMax},
        {QStringLiteral("zhipuai"), Brand::ZhipuGlm},
        {QStringLiteral("zhipu"), Brand::ZhipuGlm},
        {QStringLiteral("glm"), Brand::ZhipuGlm},
        {QStringLiteral("aliyun"), Brand::Qwen},
        {QStringLiteral("qwen"), Brand::Qwen},
        {QStringLiteral("doubao"), Brand::Doubao},
        {QStringLiteral("volcengine"), Brand::Doubao},
        {QStringLiteral("spark"), Brand::Spark},
        {QStringLiteral("baichuan"), Brand::Baichuan},
        {QStringLiteral("xiaomi"), Brand::Xiaomi},
    };
    const auto found = brands.constFind(key);
    return found == brands.cend() ? icon(Icon::AiSparkles) : brandIcon(found.value());
}

} // namespace cubeshell::uiicon
