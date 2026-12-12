#pragma once

// SettingsDialog.h — 统一的设置窗口：左侧分类导航 + 右侧页面。
// 对应Python: function/theme.py::MainWindow（主题设置窗）
//           + cube-shell.py::show_language_settings（语言设置）
//           + core/ai/ui.py::AISettingsDialog（AI 设置，现为其中一页）
//
// 以前主题 / 通用 / AI 是三个菜单项、两个对话框，「通用」一页塞了二十多项。
// 现在收成一个窗口，按用途分页（见 Page）。各菜单入口只是打开后定位到不同页。
//
// 外观选中即实时预览（ThemeManager），Cancel 撤销预览；
// OK 保存到 QSettings，并同步 GlobalState（theme.json，与 Python 版共享）。

#include <QDialog>

#include "ProxySettingsWidget.h"

class QCheckBox;
class QComboBox;
class QFontComboBox;
class QLineEdit;
class QLabel;
class QFormLayout;
class QListWidget;
class QSpinBox;
class QStackedWidget;
class QVBoxLayout;
class QTermWidget;

namespace cubeshell {

class AiSettingsWidget;
struct TerminalThemePreference;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(QWidget *parent = nullptr);

    // 页面顺序即左侧导航顺序。用枚举而不是下标：以前调用点写的是 0/2 这种
    // 字面量，页面一调整顺序入口就全部错位。
    enum class Page {
        Appearance,   // 外观：主题、语言、列表字号
        Terminal,     // 终端：字体、编码、回滚、补全、关闭确认
        Connection,   // SSH 连接：超时、主机密钥、保活
        SessionLog,   // 会话日志录制
        Proxy,        // 全局代理
        Ai,           // AI 助手（聊天模型 / 语音识别）
    };
    // 打开后定位到指定页，供不同菜单入口使用。
    void setCurrentPage(Page page);
    Page currentPage() const;

    // --- 代理页 ------------------------------------------------------------
    //
    // 全局代理的**配置**由本对话框自己读写（GlobalState/theme.json），但
    // **口令**与**跳板机候选**都要设备存储才拿得到，而这个对话框刻意不认识
    // DeviceConfigStore——由 MainWindow 喂进来 / 取回去，与 AddDeviceDialog
    // 那套 resolver 同一个路子。
    void setProxyDeviceCatalog(const QList<ProxyDeviceItem> &devices);
    void setHasStoredProxyPassword(bool has);
    // accept() 之后由 MainWindow 落进钥匙串：只有 edited 为真才该动已存的那份
    //（空口令框是"没改"，不是"清空"）。
    bool proxyPasswordEdited() const;
    QString proxyPassword() const;

    // OK：保存并应用（外观实时预览；语言在确认后立即切换）。
    void accept() override;
    // Cancel/Esc：撤销主题实时预览，恢复进入对话框时的外观。
    void reject() override;

    // 用户选择的 SSH 命令超时秒数（供上层 CommandExecutor 使用）。
    int sshTimeoutSeconds() const;
    // 默认终端编码（UTF-8 / GBK / GB2312）。
    QString terminalEncoding() const;

signals:
    // 外观已切换（"dark"/"light"），主窗口可刷新自绘部件。
    void appearanceChanged(const QString &appearance);
    // 字体设置已修改（family, pointSize），终端可即时应用。
    void fontChanged(const QString &family, int pointSize);
    // 设备列表字号已修改，设备列表可即时应用。
    void deviceListFontSizeChanged(int pointSize);
    // SFTP 文件列表字号已修改；本地与远程文件目录树都可即时应用。
    void sftpListFontSizeChanged(int pointSize);
    // 回滚行数已修改，已打开的终端可即时应用（setHistorySize）。
    void scrollbackLinesChanged(int lines);
    // 命令补全开关已修改，已打开的终端可即时生效（无需重开会话）。
    void commandCompletionEnabledChanged(bool enabled);
    // AI 页已保存（ai.json / 钥匙串已更新），主窗口据此刷新面板与各会话的 Agent。
    void aiSettingsSaved();

private:
    // 新建一页（标题 + 可滚动内容区）并登记到左侧导航，返回内容区的布局。
    QVBoxLayout *addPage(Page page, const QString &title);
    // 在页面里追加一个带小标题的表单分组。
    QFormLayout *addSection(QVBoxLayout *pageLayout, const QString &title);
    void buildAppearancePage();
    void updateTerminalPreview();
    TerminalThemePreference selectedTerminalTheme() const;
    void buildTerminalPage();
    void buildConnectionPage();
    void buildSessionLogPage();
    void buildProxyPage();
    void buildAiPage();
    // AI 表单首次切到该页时才创建：它一构造就会向钥匙串查询已存的 API Key，
    // 只想换个主题的人不该为此看到钥匙串授权框。
    void ensureAiForm();
    void loadCurrentSettings();
    // 外观下拉当前选中的模式（"system" / "dark" / "light"）及其解析结果。
    QString selectedAppearanceMode() const;
    QString resolvedAppearance(const QString &mode) const;

    QListWidget *m_nav = nullptr;         // 左侧分类导航
    QStackedWidget *m_pages = nullptr;    // 右侧页面，顺序与 Page 一致
    QComboBox *m_appearanceMode = nullptr; // 跟随系统 / 深色 / 浅色（选中即实时预览）
    QComboBox *m_terminalThemeMode = nullptr;
    QComboBox *m_terminalPreset = nullptr;
    QLabel *m_followedPreset = nullptr;
    QTermWidget *m_terminalPreview = nullptr;
    bool m_hasFixedPresetChoice = false;
    QComboBox *m_language = nullptr;      // LanguageManager 支持列表
    QFontComboBox *m_fontFamily = nullptr;
    QSpinBox *m_fontSize = nullptr;
    QSpinBox *m_deviceListFontSize = nullptr; // 设备列表字号
    QSpinBox *m_sftpListFontSize = nullptr;   // 本地/远程文件目录树字号
    QSpinBox *m_sshTimeout = nullptr;     // 秒
    QComboBox *m_encoding = nullptr;      // UTF-8 / GBK / GB2312
    QSpinBox *m_scrollback = nullptr;     // 终端回滚行数（搜索可检索的范围）
    QCheckBox *m_commandCompletion = nullptr; // 终端命令补全开关（默认开启）
    QCheckBox *m_confirmCloseSession = nullptr; // 关闭活动会话前确认（默认开启）
    QCheckBox *m_confirmQuit = nullptr;         // 有活动会话时退出前确认（默认开启）
    QComboBox *m_hostKeyVerification = nullptr; // 主机密钥校验策略
    QCheckBox *m_keepaliveEnabled = nullptr;    // SSH 保活开关
    QSpinBox *m_keepaliveInterval = nullptr;    // SSH 保活间隔（秒）
    QSpinBox *m_keepaliveGrace = nullptr;       // keepalive 无应答判定断开（秒）
    // 会话日志录制（SSH/Telnet/串口 共用；C++ 独有，只写 GlobalState）
    QLineEdit *m_logDir = nullptr;              // 录制目录（空=默认 dataDir()/session-logs）
    QCheckBox *m_logAutoName = nullptr;         // 自动按 设备名+时间 命名
    QCheckBox *m_logTimestamps = nullptr;       // 行首时间戳
    QSpinBox *m_logMaxMB = nullptr;             // 单文件上限 MB（0=不轮转）
    QSpinBox *m_logBackupCount = nullptr;       // 轮转保留卷数
    ProxySettingsWidget *m_proxy = nullptr;   // 「代理」页：那份全局代理
    QVBoxLayout *m_aiPageLayout = nullptr;    // 「AI」页容器（表单惰性创建）
    AiSettingsWidget *m_ai = nullptr;         // 首次进入 AI 页时创建
    QString m_originalAppearance;         // 打开时实际生效的外观；Cancel 时还原实时预览
};

} // namespace cubeshell
