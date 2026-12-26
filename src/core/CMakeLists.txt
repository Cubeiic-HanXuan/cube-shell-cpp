# Business-logic layer — C++ port of the Python `core/` and `function/`
# packages: SSH bridge, sessions, config, tunnels, AI integration, RDP glue.

set(CORE_SOURCES
    # --- ssh ---
    ssh/SshClient.cpp           # libssh2 wrapper (replaces paramiko.SSHClient)
    ssh/KnownHostsStore.cpp     # OpenSSH-compatible known_hosts persistence
    ssh/SshKeepaliveTimer.cpp   # periodic SSH keepalive sender
    ssh/SshBridge.cpp           # port of core/paramiko_bridge.py
    ssh/ShellMfaWatcher.cpp     # port of core/shell_mfa_watcher.py
    ssh/SftpClient.cpp          # port of SFTP operations (function/ssh_func.py)
    ssh/SftpTransferPool.cpp    # 并行传输连接池（每流一条独立 SSH 连接）
    ssh/PortForwarder.cpp       # port of core/forwarder.py (local/remote/dynamic)
    ssh/ForwarderManager.cpp    # port of core/forwarder.py (manager)
    ssh/CommandExecutor.cpp     # port of core/automation.py command execution
    ssh/RemoteMonitor.cpp       # port of remote monitoring collection
    ssh/MfaPromptHandler.cpp    # port of MFA prompt handling
    ssh/TunnelPool.cpp          # port of tunnel pool management
    ssh/SftpUploaderCore.cpp    # port of core/uploader (chunked/resumable upload)
    ssh/SshJumpChain.cpp        # 「跳转服务器」代理：逐跳建链 + direct-tcpip 中继
    ssh/SshKeyGenerator.cpp     # OpenSSH 兼容密钥对生成（OpenSSL EVP，无 ssh-keygen 子进程）
    ssh/SshKeyStore.cpp         # 密钥索引 ssh_keys.json + keys/ 目录 0600 私钥
    ssh/SshCopyIdWorker.cpp     # 一键 ssh-copy-id：幂等追加对端 authorized_keys

    # --- net (TCP / Telnet / 代理)：无条件编译。Qt6::Network 是顶层必需组件，
    #     且这是唯一在鸿蒙上也能跑的新协议（那里 Serial/RDP 被强制关闭）。 ---
    net/SocketUtil.cpp          # 裸 socket 跨平台工具（带超时的 connect / socket 对）
    net/ProxyConfig.cpp         # 代理配置数据模型（6 种类型 + JSON + 跳板链展平）
    net/ProxyConnector.cpp      # 代理拨号（HTTP CONNECT / SOCKS5 / 系统代理；跳板与代理命令走注入）
    net/LineEndings.cpp         # 协议无关的换行转换（原在 SerialBridge 里）
    net/TcpClient.cpp           # QTcpSocket 封装（建连/收发/超时/日志）
    net/TelnetProtocol.cpp      # RFC 854/855 IAC 选项协商状态机
    net/TcpBridge.cpp           # TCP/Telnet 字节流 ↔ qtermwidget Session

    # --- 连接探测 ---
    ConnectionTester.cpp        # 「添加设备」对话框的测试连接（SSH/TCP/Telnet/RDP/Serial）

    # --- config / persistence ---
    config/PickleReader.cpp     # minimal pickle reader for config.dat
    config/DeviceConfigStore.cpp # device config (read pickle / write JSON)
    config/GlobalState.cpp      # port of core/vars.py + function/theme.py state
    config/GroupManager.cpp     # port of core/group_manager.py
    config/snippets_store.cpp   # 用户自定义参数化片段（Snippets）存储
    config/FrequentlyUsedCommands.cpp # port of core/frequently_used_commands.py
    config/ConfigUtil.cpp       # JSON/TOML config loading helpers
    config/Secrets.cpp          # port of keyring-backed secret storage
    config/SecretMigration.cpp  # 明文密码 → 钥匙串的一次性迁移

    # --- util ---
    util/StringUtil.cpp         # port of function/util.py string helpers
    util/FileUtil.cpp           # port of function/traversal.py + core/compressor.py
    util/DataParser.cpp         # port of function/parse_data.py
    util/ThemeManager.cpp       # port of function/theme.py
    util/DesignTokens.cpp       # 全局设计变量（语义色/圆角/字号），随主题切换
    util/UiIcons.cpp            # 全局单色线性矢量图标引擎（随主题动态换色）
    util/BrandIcons.cpp         # 产品与提供商品牌 Logo，保留品牌色
    ${CMAKE_SOURCE_DIR}/resources/icons/brand_icons.qrc

    # --- terminal (命令提示数据层) ---
    terminal/CommandIndex.cpp   # port of function/ssh_prompt_client.py::load_linux_commands + _compute_suggestions
    terminal/CommandHistory.cpp # port of cube-shell.py::_add_history_entry/_history_suggestions 等
    terminal/session_recorder.cpp # 会话原始流录制（时间戳/轮转/自动命名，线程安全）

    # --- url dispatch ---
    url_dispatch/UrlHandler.cpp   # port of core/url_dispatch/url_handler.py
    url_dispatch/BastionClient.cpp # port of core/url_dispatch/bastion_client.py

    # --- platform integration ---
    platform/WindowsIntegration.cpp  # port of core/windows_integration.py (stub off-Windows)
    platform/UrlSchemeRegistrar.cpp  # port of core/url_dispatch/url_scheme_register.py

    # --- ai ---
    ai/SseClient.cpp            # generic SSE client (replaces openai SDK streaming)
    ai/AiPreferences.cpp        # port of core/ai/prefs.py + secrets.py
    ai/AiChatWorker.cpp         # port of core/ai/worker.py
    ai/CommandSafetyChecker.cpp # port of core/ai/safety.py
    ai/ChatHistory.cpp          # port of core/ai/conversation.py (+JSON persistence)
    ai/SensitiveDataMasker.cpp  # 发往大模型前的敏感信息脱敏（私钥/密码/IP）
    ai/MarkdownRenderer.cpp     # port of core/ai/ai_panel.py rendering logic
    ai/MarkdownView.cpp         # selectable Markdown with native code actions
    widgets/CodeHighlighter.cpp # shared, language-aware read-only highlighting
    widgets/FlowLayout.cpp # responsive wrapping layout shared by core & ui panels
    ai/SshAiAgent.cpp           # port of core/ai/ssh_agent.py
    ai/TerminalExecutor.cpp     # port of core/ai/ssh_agent.py::_TerminalExecutor
    ai/CommandConfirmDialog.cpp # port of core/ai/confirm_dialog.py
    ai/AiChatPanel.cpp          # port of core/ai/ai_panel.py UI
    ai/AiConversationModel.cpp  # session-owned live execution transcript
    ai/AiConversationView.cpp   # native execution timeline and final report
    widgets/ConversationWidgets.cpp # shared conversation primitives
    ai/ServerProfileBuilder.cpp # port of core/ai/server_profile.py

    # --- docker (compose YAML 解析；纯数据层，不起子进程) ---
    docker/ComposeYaml.cpp      # port of yaml.safe_load/dump + util.get_compose_service

    # --- kube (kubectl -o json 纯解析层 + 资源类型注册表，不起子进程) ---
    kube/KubeResourceParser.cpp # 对应 docs/Kubernetes功能实现方案.md §3

    # --- nginx (nginx.conf 词法/语法 + 站点抽取 + 生成；纯解析层，不起子进程) ---
    nginx/NginxConfigParser.cpp # 对应 docs/Nginx可视化管理实现方案.md §3

    # --- update ---
    update/UpdateChecker.cpp    # port of core/update/ (version + github_api + platform_match)
    update/UpdateDownloader.cpp # port of core/update/installer.py (下载+安装器调起)

    # --- hermes（HTTP/SSE 部分；本地 CLI 后端见 LOCALPROC 分支） ---
    hermes/HermesBackend.cpp    # port of core/hermes/backend.py (+自带 SSE 解析)
    hermes/HermesTaskModel.cpp  # port of core/hermes/cron_widget.py (CronWorker)
    hermes/HermesGateway.cpp    # port of core/hermes/gateway_widget.py + skills_widget.py
    hermes/HermesPanel.cpp      # port of core/hermes/ UI (7 Tab 容器面板)
    hermes/HermesAgentWidget.cpp  # port of core/hermes/agent_widget.py
    hermes/HermesStatusWidget.cpp # port of core/hermes/status_widget.py
    hermes/HermesConfigWidget.cpp # port of core/hermes/config_widget.py
    hermes/HermesMemoryWidget.cpp # port of core/hermes/memory_widget.py

    # --- claude code ---
    claude_code/ClaudeCodeBackend.cpp  # port of core/claude_code/backend.py (CLI + JSON-line)
    claude_code/ClaudeCodeRenderer.cpp # 轻量 Markdown→HTML (聊天渲染)
    claude_code/ClaudeCodePanel.cpp    # port of core/claude_code/claude_code_panel.py (容器+连接模式)
    claude_code/StatusPanel.cpp        # port of core/claude_code/status_widget.py (状态 Tab)
    claude_code/SessionPanel.cpp       # 会话列表与详情导航
    claude_code/SessionDetailPanel.cpp # 详情控制器：分页、目录、搜索与导出
    claude_code/SessionTimelineView.cpp # 变高时间线：可见行虚拟化与滚动锚点
    claude_code/SessionWidgets.cpp     # 消息 / 工具步骤 / 代码块及共享配色
    claude_code/ClaudeSessionData.cpp  # JSONL 增量解析、轮次摘要与 Markdown 导出
    claude_code/ClaudeSessionStore.cpp # 本地 / SSH 历史存储：采样缓存与字节分页
    claude_code/SettingsPanel.cpp      # port of core/claude_code/settings_widget.py (设置 Tab)
    claude_code/McpPanel.cpp           # port of core/claude_code/mcp_widget.py (MCP Tab)
    claude_code/McpEditDialog.cpp      # port of core/claude_code/mcp_widget.py::McpEditDialog
    claude_code/ClaudeSkillData.cpp    # Skill 元数据校验，保留 SKILL.md 原文
    claude_code/ClaudeSkillStore.cpp   # 本地 / SSH Skills 目录安全读写
    claude_code/SkillsPanel.cpp        # Skills 列表、详情与文件管理
    claude_code/SkillEditDialog.cpp    # SKILL.md 原文编辑与校验
)

# 语音输入（QAudioSource 采集 + HTTP 识别）。HarmonyOS 上 QtMultimedia
# 支持不完整，CUBESHELL_WITH_VOICE=OFF 时整体不编译，也不链接 Qt6::Multimedia。
if(CUBESHELL_WITH_VOICE)
    list(APPEND CORE_SOURCES
        ai/VoiceInput.cpp       # port of core/ai/voice_input.py
    )
endif()

# 依赖 QProcess 起本地子进程的模块。HarmonyOS 沙箱禁止 exec，
# CUBESHELL_WITH_LOCALPROC=OFF 时整体不编译，UI 侧入口由同名宏摘除。
#   * frp 内网穿透  —— 需要下载并运行 frpc/frps 二进制
#   * docker CLI    —— 需要调用本机 docker 命令（ComposeYaml 纯解析层不受影响，
#                      走 SSH 管理远程 Docker 的路径也不在此列）
#   * 代理命令      —— ProxyCommand 就是「起一个本机进程当传输载体」，而鸿蒙上
#                      压根没有 nc/corkscrew 这类载体二进制
if(CUBESHELL_WITH_LOCALPROC)
    list(APPEND CORE_SOURCES
        # --- 代理（只有这一种代理类型要起子进程，其余都在无条件段里）---
        net/ProxyCommandDialer.cpp  # ProxyCommand：子进程 stdin/stdout ↔ socket pair

        # --- tunnels / forwarding ---
        forwarder/FrpManager.cpp    # port of core/frp_manager.py
        forwarder/FrpInstaller.cpp  # port of core/frp_manager.py (下载/解压/远端部署)
        forwarder/FrpConnectWorker.cpp # port of cube-shell.py::FRPConnectThread

        # --- docker (CLI 驱动部分) ---
        docker/DockerManager.cpp    # port of core/docker/ (CLI + compose 编辑)

        # --- kube (kubectl CLI 驱动部分；纯解析层 KubeResourceParser 在无条件段) ---
        kube/KubeManager.cpp        # 对应 docs/Kubernetes功能实现方案.md §4

        # --- nginx (nginx CLI 驱动部分；纯解析层 NginxConfigParser 在无条件段) ---
        nginx/NginxManager.cpp      # 对应 docs/Nginx可视化管理实现方案.md §4

        # --- 本机 CLI 探测与 Codex 管理 ---
        util/LocalCli.cpp
        codex/CodexClient.cpp          # CLI 探测、stdio 请求和版本化配置写入
        codex/CodexPanel.cpp           # 状态及终端入口
        codex/CodexSessionPanel.cpp    # 会话列表、详情导航、恢复、归档
        codex/CodexSessionHistory.cpp  # 分页读取轮次，转换为只读时间线快照
        codex/CodexSettingsPanel.cpp   # 用户层配置
        codex/CodexExtensionsPanel.cpp # MCP 与 Skills 列表

        # --- DeepSeek Harness（dsh web 本机进程管理；Python 版无对应实现） ---
        dsh/DshManager.cpp          # 托管 dsh web、插件和会话
        dsh/DshConfig.cpp           # Profile / Home 的 cordis.patch.yml
        dsh/DshPanel.cpp            # 管理面板容器（4 Tab：状态/插件/会话/设置）
        dsh/DshPluginPanel.cpp      # 插件 Tab（dsh plugin add/remove，转发 pnpm）
        dsh/DshSessionPanel.cpp     # 会话 Tab（<DSH_HOME>/sessions 列举/恢复/删除）
        dsh/DshSettingsPanel.cpp    # 设置 Tab（配置摘要 + YAML 编辑）
    )
endif()

# Finder integration: Objective-C++ on macOS, plain stub elsewhere.
# 对应Python: core/finder_integration.py (platform.system() == 'Darwin' 分支)
if(APPLE)
    enable_language(OBJCXX)
    list(APPEND CORE_SOURCES
        platform/FinderIntegration_mac.mm
        platform/WindowChrome_mac.mm
    )
else()
    list(APPEND CORE_SOURCES
        platform/FinderIntegration.cpp
        platform/WindowChrome.cpp
    )
endif()

# RDP support is opt-in (see CUBESHELL_WITH_RDP in the top-level CMakeLists).
# 对应Python: core/rdp/rdp_client.py
if(CUBESHELL_WITH_RDP)
    list(APPEND CORE_SOURCES
        rdp/RdpClient.cpp     # port of core/rdp/rdp_client.py (connection mgmt)
        rdp/RdpClipboard.cpp  # cliprdr 剪贴板重定向（Python 版无对应实现）
        rdp/RdpPanel.cpp      # port of core/rdp/rdp_client.py::RDPWidget (UI)
    )
endif()

# 串口支持（CUBESHELL_WITH_SERIAL，默认 ON）。Python 版无对应实现，
# 设计上取 RdpClient 的异步信号形态 + SshBridge 的终端接线方式。
if(CUBESHELL_WITH_SERIAL)
    list(APPEND CORE_SOURCES
        serial/SerialClient.cpp   # QSerialPort 封装（端口枚举/热插拔/日志）
        serial/SerialBridge.cpp   # 串口字节流 ↔ qtermwidget Session
        serial/SerialLineSender.cpp # 手动/自动逐行发送队列
    )
endif()

set(CORE_PLACEHOLDER ${CMAKE_CURRENT_SOURCE_DIR}/core_placeholder.cpp)
if(NOT CORE_SOURCES)
    set(CORE_SOURCES ${CORE_PLACEHOLDER})
endif()

add_library(cube_core STATIC ${CORE_SOURCES})

target_include_directories(cube_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(cube_core PUBLIC
    Qt6::Core
    Qt6::Gui       # ThemeManager (QPalette/QColor)
    Qt6::Widgets   # ThemeManager (QApplication)
    Qt6::Svg       # BrandIcons renders embedded SVGs at the requested resolution
    Qt6::Network
    Qt6::Concurrent
    qtermwidget
)

# 语音输入（VoiceInput，QAudioSource/QMediaDevices）。宏用 PUBLIC：
# cube_ui 侧的 AI 面板要靠它摘除麦克风按钮等入口代码。
if(CUBESHELL_WITH_VOICE)
    target_compile_definitions(cube_core PUBLIC CUBESHELL_WITH_VOICE=1)
    target_link_libraries(cube_core PUBLIC Qt6::Multimedia)
endif()

# 本地子进程工具集（frp / docker CLI）。同样 PUBLIC：cube_ui 的
# NatDialog / DockerManagerDialog 等入口要按此摘除。
if(CUBESHELL_WITH_LOCALPROC)
    target_compile_definitions(cube_core PUBLIC CUBESHELL_WITH_LOCALPROC=1)
endif()

# ComposeYaml 解析任意 Compose YAML。对应Python: PyYAML。
# 目标名已在顶层 CMakeLists 统一为 yaml-cpp::yaml-cpp（find_package/FetchContent 兼容）。
target_link_libraries(cube_core PRIVATE yaml-cpp::yaml-cpp)

# AiPreferences 在开发环境下回退到源码树的 conf/llm_providers.json（安装包
# 内则用 appDir 相对路径探测）。对应Python: prefs.py 直接读工程根 conf/。
target_compile_definitions(cube_core PRIVATE
    CUBESHELL_SOURCE_CONF_DIR="${CMAKE_SOURCE_DIR}/conf"
)

# Secrets.cpp talks to the macOS Keychain directly; FinderIntegration_mac.mm
# needs Cocoa/AppKit (NSBundle/NSWorkspace/NSFileManager) and CoreServices
# (LSRegisterURL).
if(APPLE)
    target_link_libraries(cube_core PRIVATE
        "-framework Security" "-framework CoreFoundation"
        "-framework Cocoa" "-framework AppKit" "-framework CoreServices"
    )
endif()

# Secrets.cpp 的 Windows 后端用 DPAPI（CryptProtectData/CryptUnprotectData），
# 这两个函数在 Crypt32.dll 里，必须显式链接。
if(WIN32)
    target_link_libraries(cube_core PRIVATE Crypt32)
endif()

# Secrets.cpp 的 Linux 后端用 dlopen("libsecret-1.so.0") 运行期加载（见该文件
# 注释：rockylinux:8 容器 + portable tarball 不能 link-time 依赖 libsecret）。
# 只需链接 libdl 提供 dlopen/dlsym。
if(UNIX AND NOT APPLE AND NOT CUBESHELL_PLATFORM_OHOS)
    target_link_libraries(cube_core PRIVATE ${CMAKE_DL_LIBS})
endif()

if(CUBESHELL_WITH_SSH)
    target_compile_definitions(cube_core PUBLIC CUBESHELL_WITH_SSH=1)
    target_include_directories(cube_core PRIVATE ${LIBSSH2_INCLUDE_DIRS})
    # Static libssh2 pulls in OpenSSL and zlib.
    find_package(OpenSSL REQUIRED)
    find_package(ZLIB REQUIRED)
    target_link_libraries(cube_core PRIVATE
        ${LIBSSH2_LIBRARIES}
        OpenSSL::SSL OpenSSL::Crypto ZLIB::ZLIB
    )
endif()

# 串口后端（CUBESHELL_WITH_SERIAL=ON）。Qt6::SerialPort 与宏都用 PUBLIC：
# cube_ui 里的串口面板既要包含 QSerialPort 头（枚举类型出现在 SerialSettings
# 里），也要用 CUBESHELL_WITH_SERIAL 摘除入口代码。
if(CUBESHELL_WITH_SERIAL)
    target_compile_definitions(cube_core PUBLIC CUBESHELL_WITH_SERIAL=1)
    target_link_libraries(cube_core PUBLIC Qt6::SerialPort)
endif()

# ---------------------------------------------------------------------------
# RDP backend resolution (only when CUBESHELL_WITH_RDP=ON)
# ---------------------------------------------------------------------------
# RdpClient has two backends (see src/core/rdp/RdpClient.h):
#   1. FreeRDP library  -> compiled in when the package is found; the client
#                          renders frames itself and emits frameUpdated().
#   2. command line     -> fallback, QProcess drives xfreerdp / mstsc.
# FreeRDP is frequently absent (no brew formula on macOS), so the lookup is
# QUIET and the fallback keeps the build green either way.
if(CUBESHELL_WITH_RDP)
    target_compile_definitions(cube_core PUBLIC CUBESHELL_WITH_RDP=1)

    # cJSON 已由根 CMakeLists 在 add_subdirectory() 之前导入（那里才能让 src/app
    # 的最终链接也看见 cjson 目标）。这里再调一次只为让本目录单独配置时
    # 仍能拿到目标；根作用域已找到时此调用是无副作用的重复。
    # 关键约束不变：必须先于 find_package(FreeRDP)，否则 WinPR 的
    # INTERFACE_LINK_LIBRARIES 里的裸名 `cjson` 会变成不带路径的 cjson.lib。
    find_package(cJSON CONFIG QUIET)

    find_package(FreeRDP CONFIG QUIET)
    if(NOT FreeRDP_FOUND)
        # Distro packages ship pkg-config files rather than a CMake config.
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(FREERDP QUIET freerdp3 freerdp2 freerdp)
        endif()
    endif()

    if(FreeRDP_FOUND)
        message(STATUS "FreeRDP found (CMake config): RDP uses the library backend")
        target_compile_definitions(cube_core PRIVATE CUBESHELL_HAVE_FREERDP=1)
        target_link_libraries(cube_core PRIVATE freerdp winpr)
        # freerdp_client_load_channels()（PreConnect 里加载虚拟通道插件）不在 freerdp
        # 主库里，而在单独打包的 freerdp-client 中，须另找一次并单独链接。
        find_package(FreeRDP-Client CONFIG QUIET)
        if(TARGET freerdp-client)
            message(STATUS "FreeRDP-Client found: virtual channel loading enabled")
            target_compile_definitions(cube_core PRIVATE CUBESHELL_HAVE_FREERDP_CLIENT=1)
            target_link_libraries(cube_core PRIVATE freerdp-client)
        endif()
        # Static builds do not re-export cJSON transitively; link it explicitly.
        # vcpkg exports it as the lowercase, unnamespaced target `cjson`.
        if(TARGET cjson)
            target_link_libraries(cube_core PRIVATE cjson)
        endif()
    elseif(FREERDP_FOUND)
        message(STATUS "FreeRDP found (pkg-config ${FREERDP_VERSION}): RDP uses the library backend")
        target_compile_definitions(cube_core PRIVATE CUBESHELL_HAVE_FREERDP=1)
        target_include_directories(cube_core PRIVATE ${FREERDP_INCLUDE_DIRS})
        target_link_libraries(cube_core PRIVATE ${FREERDP_LIBRARIES})
        target_link_directories(cube_core PRIVATE ${FREERDP_LIBRARY_DIRS})
        # 同上：虚拟通道加载入口在 freerdp-client 里，freerdp3.pc 不带它。
        pkg_check_modules(FREERDP_CLIENT QUIET freerdp-client3)
        if(FREERDP_CLIENT_FOUND)
            message(STATUS "FreeRDP-Client found (pkg-config): virtual channel loading enabled")
            target_compile_definitions(cube_core PRIVATE CUBESHELL_HAVE_FREERDP_CLIENT=1)
            target_include_directories(cube_core PRIVATE ${FREERDP_CLIENT_INCLUDE_DIRS})
            target_link_libraries(cube_core PRIVATE ${FREERDP_CLIENT_LIBRARIES})
            target_link_directories(cube_core PRIVATE ${FREERDP_CLIENT_LIBRARY_DIRS})
        endif()
    else()
        message(STATUS "FreeRDP not found: RDP falls back to xfreerdp/mstsc command line")
    endif()

    # 第三道兜底：若调用方自定义了 VCPKG_INSTALLED_DIR（不在根 CMakeLists 的
    # ${CMAKE_BINARY_DIR}/vcpkg_installed 下），根里的 link_directories 就指不到位。
    # PUBLIC：cube_core 是静态库，搜索路径必须传递到 cube-shell.exe 的最终链接。
    if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
        target_link_directories(cube_core PUBLIC
            "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib"
        )
    elseif(DEFINED CMAKE_PREFIX_PATH)
        # Fallback: resolve cjson to an absolute path ourselves.
        find_library(CJSON_LIBRARY NAMES cjson)
        if(CJSON_LIBRARY)
            target_link_libraries(cube_core PRIVATE ${CJSON_LIBRARY})
        endif()
    endif()
endif()
