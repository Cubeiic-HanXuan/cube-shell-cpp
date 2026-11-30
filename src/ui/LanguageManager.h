#pragma once

// LanguageManager.h — 应用多语言管理（语言列表 / 动态切换 QTranslator /
// 设置持久化到 GlobalState）。
// 对应Python: i18n/language_manager.py::LanguageManager
//
// 应用、终端与弹窗共用 i18n/app_<locale>.ts；发布的 .qm 默认从内嵌资源加载。
// 词库更新与校验见 i18n/README.md。

#include <memory>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTranslator>
#include <QVector>

class QApplication;

namespace cubeshell {

// 对应Python: i18n/language_manager.py::SUPPORTED_LANGUAGES 的一项
struct LanguageInfo {
    QString code;        // "zh_CN"
    QString englishName; // "Chinese (Simplified)"
    QString nativeName;  // "简体中文"
};

class LanguageManager : public QObject {
    Q_OBJECT
public:
    // 对应Python: LanguageManager.instance()
    static LanguageManager &instance();

    LanguageManager(const LanguageManager &) = delete;
    LanguageManager &operator=(const LanguageManager &) = delete;

    // 对应Python: LanguageManager.initialize(app, translations_dir)
    // translationsDir 为空时自动探测（应用目录/i18n、工程 i18n/ 目录等）。
    void initialize(QApplication *app, const QString &translationsDir = QString());

    // 默认语言：无用户设置时使用简体中文（与 Python 版源码文案一致）。
    // 对应Python: LanguageManager.__init__ 里 _current_language = "zh_CN"
    static QString defaultLanguage() { return QStringLiteral("zh_CN"); }

    // 对应Python: get_supported_languages
    static QVector<LanguageInfo> supportedLanguages();
    // 对应Python: get_language_display_name
    static QString displayName(const QString &langCode);

    // 对应Python: get_current_language
    QString currentLanguage() const { return m_currentLanguage; }

    // 切换语言：卸载旧 QTranslator → 加载 app_<code>.qm →安装；
    // 成功后写入 GlobalState（theme.json 的 "language" 键）持久化。
    // 对应Python: set_language + theme.py 中语言项的写回
    bool setLanguage(const QString &langCode);

    // 启动时从配置恢复语言；langCode 为空（无用户设置）时回落到 defaultLanguage()。
    // 对应Python: load_from_config + 默认 zh_CN
    bool loadFromConfig(const QString &langCode);

    // 对应Python: get_system_language
    static QString systemLanguage();
    // 对应Python: is_rtl_language
    static bool isRtlLanguage(const QString &langCode);

signals:
    // 语言切换完成；Qt 同时向已有窗口分发 LanguageChange。
    void languageChanged(const QString &langCode);

private:
    LanguageManager() = default;

    QApplication *m_app = nullptr;
    std::unique_ptr<QTranslator> m_translator;        // 应用翻译（app_*.qm）
    QTranslator m_qtTranslator;      // Qt 基础翻译（qtbase_*.qm）
    QString m_currentLanguage = QStringLiteral("zh_CN");   // 默认简体中文
    QString m_translationsDir;
};

} // namespace cubeshell
