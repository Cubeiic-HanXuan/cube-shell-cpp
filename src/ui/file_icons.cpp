#include "file_icons.h"

#include "util/UiIcons.h"

#include <QHash>
#include <QVector>

namespace cubeshell {

// 扩展名 → 图标资源路径映射（与 Python 版一比一）。
// 对应Python: function/util.py::_EXT_ICON_MAP
static QHash<QString, QString> makeExtIconMap()
{
    return {
        {QStringLiteral(".sh"), QStringLiteral(":/icons8-ssh-48.svg")},
        {QStringLiteral(".sql"), QStringLiteral(":/icons8-sql-48.svg")},
        {QStringLiteral(".py"), QStringLiteral(":/icons8-python-48.svg")},
        {QStringLiteral(".java"), QStringLiteral(":/icons8-java-48.svg")},
        {QStringLiteral(".go"), QStringLiteral(":/icons8-golang-48.svg")},
        {QStringLiteral(".c"), QStringLiteral(":/icons8-c-48.svg")},
        {QStringLiteral(".cpp"), QStringLiteral(":/icons8-c-48.svg")},
        {QStringLiteral(".cs"), QStringLiteral(":/icons8-cs-48.svg")},
        {QStringLiteral(".csproj"), QStringLiteral(":/icons8-csproj-48.svg")},
        {QStringLiteral(".resx"), QStringLiteral(":/icons8-csproj-48.svg")},
        {QStringLiteral(".sln"), QStringLiteral(":/icons8-csproj-48.svg")},
        {QStringLiteral(".dll"), QStringLiteral(":/icons8-dll-48.svg")},
        {QStringLiteral(".js"), QStringLiteral(":/icons8-js-48.svg")},
        {QStringLiteral(".vue"), QStringLiteral(":/icons8-vuejs-48.svg")},
        {QStringLiteral(".html"), QStringLiteral(":/icons8-html-48.svg")},
        {QStringLiteral(".css"), QStringLiteral(":/icons8-css-48.svg")},
        {QStringLiteral(".exe"), QStringLiteral(":/icons8-windows-48.svg")},
        {QStringLiteral(".dmg"), QStringLiteral(":/icons8-dmg-48.svg")},
        {QStringLiteral(".bat"), QStringLiteral(":/icons8-bat-48.svg")},
        {QStringLiteral(".vbs"), QStringLiteral(":/icons8-bat-48.svg")},
        {QStringLiteral(".ini"), QStringLiteral(":/icons8-ini-48.svg")},
        {QStringLiteral(".tsx"), QStringLiteral(":/icons8-react-48.svg")},
        {QStringLiteral(".ts"), QStringLiteral(":/icons8-ts-48.svg")},
        {QStringLiteral(".editorconfig"), QStringLiteral(":/icons8-editorconfig-48.svg")},
        {QStringLiteral(".jar"), QStringLiteral(":/icons8-jar-48.svg")},
        {QStringLiteral(".so"), QStringLiteral(":/icons8-linux-48.svg")},
        {QStringLiteral(".tar"), QStringLiteral(":/icons8-zip-48.svg")},
        {QStringLiteral(".gz"), QStringLiteral(":/icons8-zip-48.svg")},
        {QStringLiteral(".zip"), QStringLiteral(":/icons8-zip-48.svg")},
        {QStringLiteral(".cfg"), QStringLiteral(":/icons8-settings-40.svg")},
        {QStringLiteral(".gitconfig"), QStringLiteral(":/icons8-settings-40.svg")},
        {QStringLiteral(".conf"), QStringLiteral(":/icons8-settings-40.svg")},
        {QStringLiteral(".png"), QStringLiteral(":/icons8-png-48.svg")},
        {QStringLiteral(".gif"), QStringLiteral(":/icons8-gif-48.svg")},
        {QStringLiteral(".jpg"), QStringLiteral(":/icons8-jpg-48.svg")},
        {QStringLiteral(".jpeg"), QStringLiteral(":/icons8-jpg-48.svg")},
        {QStringLiteral(".license"), QStringLiteral(":/icons8-license-48.svg")},
        {QStringLiteral(".json"), QStringLiteral(":/icons8-json-48.svg")},
        {QStringLiteral(".txt"), QStringLiteral(":/icons8-txt-48.svg")},
        {QStringLiteral(".gitignore"), QStringLiteral(":/icons8-gitignore-48.svg")},
        {QStringLiteral(".md"), QStringLiteral(":/icons8-md-48.svg")},
        {QStringLiteral(".yaml"), QStringLiteral(":/icons8-yaml-48.svg")},
        {QStringLiteral(".yml"), QStringLiteral(":/icons8-yaml-48.svg")},
        {QStringLiteral(".properties"), QStringLiteral(":/icons8-properties-48.svg")},
        {QStringLiteral(".log"), QStringLiteral(":/icons-log-48.svg")},
        {QStringLiteral(".toml"), QStringLiteral(":/icons-toml-48.svg")},
        {QStringLiteral(".xml"), QStringLiteral(":/xml-48.svg")},
        {QStringLiteral(".swift"), QStringLiteral(":/icons8-swift-48.svg")},
        {QStringLiteral(".svg"), QStringLiteral(":/icons8-svg-48.svg")},
        {QStringLiteral(".db"), QStringLiteral(":/icons8-db-48.svg")},
        {QStringLiteral(".lock"), QStringLiteral(":/icons8-lock-48.svg")},
    };
}

QIcon iconForFile(const QString &name, bool isDir, bool isSymlink, quint32 mode)
{
    // 目录：统一使用主题自适应的语义线性文件夹图标，消除与扁平 SVG 文件图标的风格割裂。
    if (isDir) {
        static const QIcon folderIcon = uiicon::icon(uiicon::Icon::Folder, uiicon::Role::Semantic);
        return folderIcon;
    }

    // 符号链接优先于可执行位与扩展名（链接目标类型未知）。
    // 对应Python: n[0] 以 'l' 开头 → QIcon(':icons8-kj-48.svg')
    if (isSymlink) {
        static const QIcon symlinkIcon(QStringLiteral(":/icons8-kj-48.svg"));
        return symlinkIcon;
    }

    // 任一执行位（u/g/o）置位即视为可执行文件。
    // 对应Python: n[0] 形如 "-rwxr-xr-x" → QIcon(':icons8-exec-48.svg')
    if ((mode & 0111) != 0) {
        static const QIcon execIcon(QStringLiteral(":/icons8-exec-48.svg"));
        return execIcon;
    }

    static const QHash<QString, QString> extMap = makeExtIconMap();
    // QIcon 对象缓存：避免每次 QIcon(path) 重复加载。对应Python: _FILE_ICON_CACHE
    static QHash<QString, QIcon> iconCache;

    // 1) 先按文件名前缀匹配（.eslintrc 必须先于 .env，避免 .eslintrc.js 走到 .env）。
    // 对应Python: _PREFIX_ICON_MAP
    static const QVector<QPair<QString, QString>> prefixMap = {
        {QStringLiteral(".eslintrc"), QStringLiteral(":/icons8-eslintrc-48.svg")},
        {QStringLiteral(".env"), QStringLiteral(":/icons8-env-48.svg")},
    };
    for (const auto &p : prefixMap) {
        if (name.startsWith(p.first)) {
            auto it = iconCache.find(p.first);
            if (it == iconCache.end())
                it = iconCache.insert(p.first, QIcon(p.second));
            return it.value();
        }
    }

    // 2) 按扩展名查表（含点，最后一个 '.' 起，小写）。
    // 对应Python: qt_str[qt_str.rfind('.'):].lower()
    const int dotIdx = name.lastIndexOf(QLatin1Char('.'));
    const QString ext = dotIdx != -1 ? name.mid(dotIdx).toLower() : QString();

    auto cached = iconCache.constFind(ext);
    if (cached != iconCache.constEnd())
        return cached.value();

    const QString path = extMap.value(ext);
    if (!path.isEmpty()) {
        const QIcon icon(path);
        iconCache.insert(ext, icon);
        return icon;
    }

    // 3) 兜底：统一线性文档图标，与目录/文件图标体系保持一致。
    static const QIcon defaultFileIcon = uiicon::icon(uiicon::Icon::FileText, uiicon::Role::Muted);
    return defaultFileIcon;
}

} // namespace cubeshell
