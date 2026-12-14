#pragma once

// UiIcons.h — 双层矢量图标体系（24×24 坐标系，Retina/高分屏无损缩放）：
//
// 1. 内部功能与协议线性图标（Icon + Role）：
//    - 纯 UI 框架与工具控件（Home / Plus / Close / Search / 状态栏常态等）采用克制的单色线性笔触；
//    - 分组与连接协议（Folder / SSH / RDP / Serial / Telnet / TCP）支持 Role::Semantic 语义配色，
//      在深/浅主题下自动微调明度与对比度，避免列表与卡片色彩过于单一。
// 2. 三方产品与模型提供商品牌图标（Brand）：
//    - Claude Code、DeepSeek Harness、Hermes Agent、Docker、Kubernetes、Nginx 及主流大模型厂商
//      使用内置 Logo 资源，保留品牌色；黑白标志提供适合深/浅底的两个版本。

#include <QColor>
#include <QIcon>
#include <QString>

namespace cubeshell::uiicon {

enum class Icon {
    // --- 导航与标签栏 ---
    Home,
    Plus,
    Close,
    Search,
    Import,

    // --- 左侧 Activity Bar 与内部工具 ---
    AiSparkles,
    Container,
    AppGrid,
    Kubernetes,
    NginxProxy,
    SshTunnel,
    NatNetwork,
    ActivityPulse,
    AgentHermes,
    AgentClaude,
    AgentDeepSeek,

    // --- 连接协议与分组 ---
    Folder,
    ProtocolSsh,
    ProtocolRdp,
    ProtocolSerial,
    ProtocolTelnet,
    ProtocolTcp,

    // --- 状态栏指标 ---
    StatusHost,
    StatusCpu,
    StatusMem,
    StatusUpload,
    StatusDownload,
    StatusUptime,
    StatusUser,
    StatusDisk,

    // --- 通用菜单与操作图标 ---
    Download,
    Upload,
    Edit,
    FolderPlus,
    FilePlus,
    Refresh,
    Permissions,
    Trash,
    Rename,
    Archive,
    Unzip,
    Play,
    Stop,
    Restart,
    FileText,
    ExternalLink,
    Power,
};

// 三方产品、基础设施与大模型厂商品牌 Logo（本地资源，来源见 resources/icons/brands）。
enum class Brand {
    CubeShell,   // CubeShell 双层六边形红标
    ClaudeCode,  // Claude Code 官方赤陶粉像素吉祥物 Clawd
    Anthropic,   // Anthropic / Claude 十二芒星标志
    DeepSeek,    // DeepSeek / DeepSeek Harness 官方蓝鲸标志
    Hermes,      // Hermes Agent (Nous Research) 官方吉祥物徽章
    Docker,      // Docker 官方蓝鲸与集装箱标志
    Kubernetes,  // Kubernetes 官方蓝底七辐舵轮标志
    Nginx,       // Nginx 官方绿底六边形 N 标志
    OpenAI,      // OpenAI / Codex 六瓣旋结标志
    Gemini,      // Google Gemini 四芒星标志
    OpenRouter,  // OpenRouter 品牌标志
    Kimi,        // Kimi / Moonshot 蓝点 K 标志
    MiniMax,     // MiniMax 声波 M 标志
    ZhipuGlm,    // 智谱 GLM 标志
    Qwen,        // 通义千问标志
    Doubao,      // 豆包 / 火山引擎标志
    Spark,       // 讯飞星火标志
    Baichuan,    // 百川智能标志
    Xiaomi,      // 小米 MiLM 标志
};

// 线性图标在常规状态下的着色语义（绘制时自动从当前 theme::tokens() 取值）。
enum class Role {
    Muted,    // 默认次要色（工具栏内部入口/标签栏/状态栏常态），激活或选中时提亮为正文色
    Text,     // 默认正文色（主标题、正文内嵌图标）
    Accent,   // 品牌强调色（AI 入口、主操作）
    Semantic, // 按图标类型赋予区分度色相（协议绿/蓝/橙/紫、文件夹暖金等，随深浅主题自适应）
    Success,  // 正常/低负载语义色
    Warning,  // 预警阈值语义色
    Danger,   // 告警阈值语义色
};

// 返回随主题动态换色的线性矢量 QIcon。
QIcon icon(Icon id, Role role = Role::Muted);

// 返回固定颜色的线性矢量 QIcon（供特殊自绘或非标准底色场景使用）。
QIcon fixedIcon(Icon id, const QColor &color);

// 返回保留品牌配色的 QIcon；悬停/选中不染色，禁用只降低透明度。
QIcon brandIcon(Brand brand);

// 按提供商预设 key（如 "anthropic" / "deepseek" / "kimi" / "minimax"）返回品牌图标。
QIcon providerIcon(const QString &providerKey);

// 按消息网关平台 ID（如 "telegram" / "discord" / "slack" / "feishu" / "wecom" / "dingtalk" 等）返回品牌图标。
QIcon gatewayIcon(const QString &platformId);

// 按协议字符串（"ssh" / "rdp" / "serial" / "telnet" / "tcp"）返回对应图标与当前主题语义色。
Icon protocolIconId(const QString &protocol);
QColor protocolColor(const QString &protocol);
QIcon protocolIcon(const QString &protocol, Role role = Role::Semantic);

} // namespace cubeshell::uiicon
