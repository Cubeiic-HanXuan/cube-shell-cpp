// Exercise the embedded files and Qt's SVG icon engine, including HiDPI scaling.
#include "file_icons.h"

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QSet>
#include <QSvgRenderer>
#include <QXmlStreamReader>
#include <cstdio>

static int failures = 0;
static QString currentResource;
static QtMessageHandler previousMessageHandler = nullptr;
#define CHECK(condition) do { if (!(condition)) { qWarning() << "FAIL:" << #condition << "line" << __LINE__; ++failures; } } while (0)

static void checkSvgWarnings(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (type == QtWarningMsg && QString::fromLatin1(context.category).startsWith(QLatin1String("qt.svg"))) {
        ++failures;
        std::fprintf(stderr, "SVG warning in %s: %s\n", qPrintable(currentResource), qPrintable(message));
    }
    if (previousMessageHandler)
        previousMessageHandler(type, context, message);
    else
        std::fprintf(stderr, "%s\n", qPrintable(message));
}

static bool hasVisiblePixels(const QImage &image)
{
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qAlpha(image.pixel(x, y)) > 0)
                return true;
    return false;
}

static void checkResources()
{
    const QDir resources(QStringLiteral(":/"));
    const auto names = resources.entryList({QStringLiteral("*.svg")}, QDir::Files);
    CHECK(names.size() >= 120);
    const QSet<QString> retainedLogos = {
        QStringLiteral("logo.png"), QStringLiteral("logo.ico"),
        QStringLiteral("logo.icns"), QStringLiteral("cubeShell.png"),
        QStringLiteral("docs-log.png")
    };
    for (const auto &name : resources.entryList(QDir::Files)) {
        if (!name.endsWith(QLatin1String(".svg")) && !name.endsWith(QLatin1String(".txt")))
            CHECK(retainedLogos.contains(name));
    }
    for (const auto &name : names) {
        const QString resource = resources.filePath(name);
        currentResource = resource;
        QFile file(resource);
        CHECK(file.open(QIODevice::ReadOnly));
        const QByteArray source = file.readAll();
        QXmlStreamReader xml(source);
        while (!xml.atEnd()) {
            xml.readNext();
            if (!xml.isStartElement())
                continue;
            // A raster wrapped in SVG or an external asset would defeat migration.
            CHECK(xml.name() != QLatin1String("image"));
            CHECK(xml.name() != QLatin1String("text"));
            CHECK(xml.name() != QLatin1String("script"));
            for (const auto &attr : xml.attributes())
                if (attr.name() == QLatin1String("href"))
                    CHECK(attr.value().startsWith(QLatin1Char('#')));
        }
        CHECK(!xml.hasError());
        QSvgRenderer renderer(source);
        if (!renderer.isValid()) {
            qWarning() << "Invalid SVG:" << resource;
            ++failures;
            continue;
        }
        CHECK(!renderer.viewBoxF().isEmpty());
        const QIcon icon(resource);
        CHECK(!icon.isNull());
        for (int size : {16, 24, 48}) {
            QImage direct(size, size, QImage::Format_ARGB32_Premultiplied);
            direct.fill(Qt::transparent);
            QPainter painter(&direct);
            renderer.render(&painter);
            painter.end();
            CHECK(hasVisiblePixels(direct));
            for (qreal dpr : {1.0, 2.0, 3.0}) {
                for (auto mode : {QIcon::Normal, QIcon::Disabled, QIcon::Selected}) {
                    const QPixmap pixmap = icon.pixmap(QSize(size, size), dpr, mode);
                    if (pixmap.isNull() || !hasVisiblePixels(pixmap.toImage())) {
                        qWarning() << "Empty icon:" << resource << size << dpr << mode;
                        ++failures;
                    }
                    CHECK(pixmap.width() == qRound(size * dpr));
                    CHECK(pixmap.height() == qRound(size * dpr));
                    CHECK(qFuzzyCompare(pixmap.devicePixelRatio(), dpr));
                }
            }
        }
    }
    qInfo() << "Verified" << names.size() << "embedded SVGs at 16/24/48 px and 1x/2x/3x DPR.";
}

static void checkFileDispatch()
{
    // Prefixes, case folding and executable/symlink priority must survive migration.
    const struct { const char *file; const char *icon; bool link = false; quint32 mode = 0; } cases[] = {
        {"report.PNG", "icons8-png-48"}, {"photo.jpeg", "icons8-jpg-48"},
        {"README.md", "icons8-md-48"}, {"App.tsx", "icons8-react-48"},
        {"main.cpp", "icons8-c-48"}, {"Program.cs", "icons8-cs-48"}, {"main.py", "icons8-python-48"},
        {"server.go", "icons8-golang-48"}, {"page.html", "icons8-html-48"},
        {"style.css", "icons8-css-48"}, {"config.yml", "icons8-yaml-48"},
        {"service.toml", "icons-toml-48"}, {"data.json", "icons8-json-48"},
        {".env.local", "icons8-env-48"}, {".eslintrc.js", "icons8-eslintrc-48"},
        {".gitignore", "icons8-gitignore-48"}, {".editorconfig", "icons8-editorconfig-48"},
        {"package.tar", "icons8-zip-48"}, {"archive.gz", "icons8-zip-48"},
        {"run.sh", "icons8-ssh-48"}, {"run.sh", "icons8-exec-48", false, 0755},
        {"script.py", "icons8-kj-48", true, 0755}
    };
    for (const auto &test : cases) {
        const auto actual = cubeshell::iconForFile(QString::fromLatin1(test.file), false, test.link, test.mode);
        const QIcon expected(QStringLiteral(":/%1.svg").arg(QString::fromLatin1(test.icon)));
        const auto actualImage = actual.pixmap(QSize(32, 32), 2.0).toImage();
        CHECK(hasVisiblePixels(actualImage));
        CHECK(actualImage == expected.pixmap(QSize(32, 32), 2.0).toImage());
    }
}

static void checkServiceDispatch()
{
    // Standard catalog services; user-defined services keep the existing fallback.
    const QStringList services = QStringLiteral(
        "nacos seata redis elasticsearch logstash kibana zookeeper kafka minio "
        "rmqnamesrv rmqbroker postgresql mysql dmdb kingbase opengauss oceanbase "
        "nginx jenkins grafana clickhouse mongodb consul etcd").split(QLatin1Char(' '));
    for (const QString &service : services) {
        const QString resource = QStringLiteral(":/%1_128.svg").arg(service);
        CHECK(QFile::exists(resource));
        CHECK(hasVisiblePixels(QIcon(resource).pixmap(60, 60).toImage()));
    }
    qInfo() << "Verified" << services.size() << "Docker catalog service icons.";
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    previousMessageHandler = qInstallMessageHandler(checkSvgWarnings);
    checkResources();
    checkFileDispatch();
    checkServiceDispatch();
    qInstallMessageHandler(previousMessageHandler);
    return failures ? 1 : 0;
}
