# Headless smoke tests for the ported qtermwidget library.

# Load actual QRC assets through Qt's SVG renderer and icon engine at multiple DPRs.
qt_add_executable(svg_icon_resources_test
    svg_icon_resources_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ui/file_icons.cpp
    ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc
)
target_include_directories(svg_icon_resources_test PRIVATE ${CMAKE_SOURCE_DIR}/src/ui)
target_link_libraries(svg_icon_resources_test PRIVATE cube_core Qt6::Widgets Qt6::Svg)
add_test(NAME svg_icon_resources_test COMMAND svg_icon_resources_test)
set_tests_properties(svg_icon_resources_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    TIMEOUT 30
)

qt_add_executable(qterm_smoke
    qterm_smoke.cpp
)

target_include_directories(qterm_smoke PRIVATE
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)

target_link_libraries(qterm_smoke PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    qtermwidget
)

# Shift+Tab（Backtab）必须到达远端：验证焦点链没有把该键吞掉。
qt_add_executable(shift_tab_test
    shift_tab_test.cpp
)

target_include_directories(shift_tab_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)

target_link_libraries(shift_tab_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    qtermwidget
)

# Pickle reader + device config store test.
qt_add_executable(pickle_test
    pickle_test.cpp
)
target_include_directories(pickle_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(pickle_test PRIVATE
    Qt6::Core
    cube_core
)

# Config store CRUD + host:port parse/format test.
qt_add_executable(config_store_test
    config_store_test.cpp
)
target_include_directories(config_store_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(config_store_test PRIVATE
    Qt6::Core
    cube_core
)

# KnownHostsStore parser / checker / persistence test.
qt_add_executable(known_hosts_test
    known_hosts_test.cpp
)
target_include_directories(known_hosts_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(known_hosts_test PRIVATE
    Qt6::Core
    cube_core
)

# SshCredentialKind JSON 序列化 + 旧格式推断 test.
qt_add_executable(credential_kind_test
    credential_kind_test.cpp
)
target_include_directories(credential_kind_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(credential_kind_test PRIVATE
    Qt6::Core
    cube_core
)

# SessionRecorder 会话日志录制（时间戳/轮转/自动命名）test.
qt_add_executable(session_recorder_test
    session_recorder_test.cpp
)
target_include_directories(session_recorder_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(session_recorder_test PRIVATE
    Qt6::Core
    cube_core
)

# SnippetsStore 参数化片段（占位符提取/展开/CRUD）test.
qt_add_executable(snippets_store_test
    snippets_store_test.cpp
)
target_include_directories(snippets_store_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(snippets_store_test PRIVATE
    Qt6::Core
    cube_core
)

# SshKeyGenerator + SshKeyStore 单元测试（密钥生成/公钥 blob/指纹/索引 CRUD/0600）。
qt_add_executable(ssh_key_store_test
    ssh_key_store_test.cpp
)
target_include_directories(ssh_key_store_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(ssh_key_store_test PRIVATE
    Qt6::Core
    cube_core
)

# GroupManager / FrequentlyUsedCommands / ConfigUtil / GlobalState / Secrets test.
qt_add_executable(config_group_test
    config_group_test.cpp
    # 命令库的内置副本（打包产物里 conf/ 不存在时的兜底），一并编进测试可执行
    # 文件，testEmbeddedCommandsResource 校验它确实在。
    ${CMAKE_SOURCE_DIR}/conf/conf.qrc
)
target_include_directories(config_group_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(config_group_test PRIVATE
    Qt6::Core
    cube_core
)

# StringUtil / FileUtil / DataParser / ThemeManager test.
qt_add_executable(util_test
    util_test.cpp
    # ThemeManager::styleSheet() 读的是 qdarktheme 导出资源，一并编进测试可执行
    # 文件，使测试走真实资源路径而不是内置兜底 QSS。
    # 对应资源注册：src/app/CMakeLists.txt
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
)
target_include_directories(util_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(util_test PRIVATE
    Qt6::Core
    Qt6::Gui
    cube_core
)

# 设计变量：对比度、全局 QSS 可解析、tone/variant/bindStyle 随主题切换。
qt_add_executable(design_tokens_test
    design_tokens_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
)
target_include_directories(design_tokens_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(design_tokens_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    cube_core
)

# End-to-end SSH integration test (needs a reachable sshd; see file header).
qt_add_executable(ssh_integration_test
    ssh_integration_test.cpp
)
target_include_directories(ssh_integration_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)
target_link_libraries(ssh_integration_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    qtermwidget
    cube_core
    cube_ui
)

# agent forwarding 回归测试（需要 tests/docker/ssh-enhance 环境；见文件头）。
qt_add_executable(agent_forward_test
    agent_forward_test.cpp
)
target_include_directories(agent_forward_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(agent_forward_test PRIVATE
    Qt6::Core
    Qt6::Network
    cube_core
)

# SSH 密钥管理端到端测试（生成 → copy-id 部署 → 私钥回连；需 tests/docker/ssh-enhance
# 环境，见文件头）。依赖真实 sshd，不随 ctest 默认跑。
qt_add_executable(ssh_key_copyid_test
    ssh_key_copyid_test.cpp
)
target_include_directories(ssh_key_copyid_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(ssh_key_copyid_test PRIVATE
    Qt6::Core
    cube_core
)

# SFTP integration test (needs a reachable sshd; see file header).
qt_add_executable(sftp_integration_test
    sftp_integration_test.cpp
)
target_include_directories(sftp_integration_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(sftp_integration_test PRIVATE
    Qt6::Core
    cube_core
)

# CommandExecutor / RemoteMonitor / MfaPromptHandler test (pure-logic part
# always runs; network part needs a reachable sshd, exits 2 to SKIP).
qt_add_executable(command_executor_test
    command_executor_test.cpp
)
target_include_directories(command_executor_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(command_executor_test PRIVATE
    Qt6::Core
    cube_core
)

# SftpUploaderCore test (pure-logic part always runs; real SFTP upload part
# needs a reachable sshd, exits 2 to SKIP).
qt_add_executable(uploader_test
    uploader_test.cpp
)
target_include_directories(uploader_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(uploader_test PRIVATE
    Qt6::Core
    cube_core
)

# 上传进行中销毁上传器的卡死回归测试（需要 sshd；连不上则直接通过跳过）。
qt_add_executable(upload_teardown_test
    upload_teardown_test.cpp
)
target_include_directories(upload_teardown_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(upload_teardown_test PRIVATE
    Qt6::Core
    cube_core
)

# 取消上传后立即重传不能卡死（手动运行，需要活的 sshd；不注册进 ctest）。
qt_add_executable(cancel_reupload_test
    cancel_reupload_test.cpp
)
target_include_directories(cancel_reupload_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(cancel_reupload_test PRIVATE
    Qt6::Core
    cube_core
)

# 并行上传吞吐对比工具（手动运行，需要活的 sshd；不注册进 ctest）。
qt_add_executable(parallel_bench
    parallel_bench.cpp
)
target_include_directories(parallel_bench PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(parallel_bench PRIVATE
    Qt6::Core
    cube_core
)

# SftpTransferPool / 并行分片规划的纯逻辑测试（无网络：验证降级与水位语义）。
qt_add_executable(transfer_pool_test
    transfer_pool_test.cpp
)
target_include_directories(transfer_pool_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(transfer_pool_test PRIVATE
    Qt6::Core
    cube_core
)

# 主 session 通道多路复用（jms token / MFA 并行路径）的集成测试。
# 强制 setCloningEnabled(false) 走通道路径；需要活的 sshd，连不上 exit 2 跳过。
qt_add_executable(channel_multiplex_test
    channel_multiplex_test.cpp
)
target_include_directories(channel_multiplex_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(channel_multiplex_test PRIVATE
    Qt6::Core
    cube_core
)

# 「测试连接」后台探测：本地 QTcpServer 验证 TCP 可达/不可达、SSH refused、
# 重入闸门（无外部依赖；SSH 成功路径可选，由 CUBESSH_* 环境变量驱动）。
qt_add_executable(connection_tester_test
    connection_tester_test.cpp
)
target_include_directories(connection_tester_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(connection_tester_test PRIVATE
    Qt6::Core
    Qt6::Network
    cube_core
)

# UrlHandler / BastionClient unit test (pure logic, no network).
qt_add_executable(url_dispatch_test
    url_dispatch_test.cpp
)
target_include_directories(url_dispatch_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(url_dispatch_test PRIVATE
    Qt6::Core
    cube_core
)

# Platform integration test (Finder/Windows/UrlScheme facade; read-only probes,
# never touches the user's real registry / ~/Library/Services).
qt_add_executable(platform_test
    platform_test.cpp
)
target_include_directories(platform_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(platform_test PRIVATE
    Qt6::Core
    cube_core
)

# SSE parser unit test (line buffering / CRLF / [DONE] / finish flush;
# pure logic, no network).
qt_add_executable(sse_parser_test
    sse_parser_test.cpp
)
target_include_directories(sse_parser_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(sse_parser_test PRIVATE
    Qt6::Core
    cube_core
)

# CommandSafetyChecker rule engine + command extraction test (pure logic).
qt_add_executable(safety_checker_test
    safety_checker_test.cpp
)
target_include_directories(safety_checker_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(safety_checker_test PRIVATE
    Qt6::Core
    cube_core
)

# SensitiveDataMasker 脱敏规则 test（私钥/密码/IP；pure logic）。
qt_add_executable(sensitive_masker_test
    sensitive_masker_test.cpp
)
target_include_directories(sensitive_masker_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(sensitive_masker_test PRIVATE
    Qt6::Core
    cube_core
)

# ComposeYaml parse/dump/round-trip + predefined services loading test
# (yaml-cpp comes in transitively through cube_core; pure logic).
qt_add_executable(compose_yaml_test
    compose_yaml_test.cpp
)
target_include_directories(compose_yaml_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(compose_yaml_test PRIVATE
    Qt6::Core
    cube_core
)

# KubeResourceParser 注册表 + kubectl -o json 解析测试（纯逻辑，无 kubectl/网络）。
# 解析层无条件编译（纯数据层），测试也不带 LOCALPROC 门控。
qt_add_executable(kube_resource_parser_test
    kube_resource_parser_test.cpp
)
target_include_directories(kube_resource_parser_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(kube_resource_parser_test PRIVATE
    Qt6::Core
    cube_core
)

# NginxConfigParser 解析 / 抽取 / 生成测试（纯逻辑，无 nginx / 网络）。
# 解析层无条件编译（纯数据层），测试也不带 LOCALPROC 门控。
qt_add_executable(nginx_config_parser_test
    nginx_config_parser_test.cpp
)
target_include_directories(nginx_config_parser_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(nginx_config_parser_test PRIVATE
    Qt6::Core
    cube_core
)

# DockerManager static parse helpers + compose path rule test (pure logic,
# no docker CLI / network)。DockerManager 本体在 CUBESHELL_WITH_LOCALPROC=OFF
#（鸿蒙）时不编译，测试同步摘除。
# NginxManager 纯逻辑测试（列表解析 / 命令拼装）。NginxManager 本体在
# CUBESHELL_WITH_LOCALPROC=OFF（鸿蒙）时不编译，测试同步摘除。
if(CUBESHELL_WITH_LOCALPROC)
qt_add_executable(nginx_manager_test
    nginx_manager_test.cpp
)
target_include_directories(nginx_manager_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(nginx_manager_test PRIVATE
    Qt6::Core
    cube_core
)
endif()

if(CUBESHELL_WITH_LOCALPROC)
qt_add_executable(docker_manager_test
    docker_manager_test.cpp
)
target_include_directories(docker_manager_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(docker_manager_test PRIVATE
    Qt6::Core
    cube_core
)
endif()

# FRP 模块：包名映射 + FrpInstaller 纯函数 + traversal 配置逐字对比 +
# frpc.toml 写入/回读往返（离线，不发起网络请求）。
# CUBESHELL_WITH_LOCALPROC=OFF（鸿蒙）时 FrpInstaller/FrpManager 不编译，测试同步摘除。
if(CUBESHELL_WITH_LOCALPROC)
qt_add_executable(frp_installer_test
    frp_installer_test.cpp
)
target_include_directories(frp_installer_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(frp_installer_test PRIVATE
    Qt6::Core
    cube_core
)
endif()

# CommandIndex / CommandHistory / extractCommandFromPrompt unit test
# (pure logic, no network, no GUI display).
qt_add_executable(command_suggest_test
    command_suggest_test.cpp
)
target_include_directories(command_suggest_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)
target_link_libraries(command_suggest_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    cube_ui
    cube_core
)

# TerminalPrompt 的按键归类 / UTF-8 退格（纯逻辑，无网络、无显示）。
# 连接时在终端里输密码的手感就靠这两个函数：方向键不进密码、粘贴带换行
# 算提交、退格整字符删。
qt_add_executable(terminal_prompt_test
    terminal_prompt_test.cpp
)
target_include_directories(terminal_prompt_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)
target_link_libraries(terminal_prompt_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    cube_ui
    cube_core
)

# SFTP 面板「代理端不提供文件浏览」判定（纯逻辑，无网络、无显示）。
qt_add_executable(sftp_transfer_feedback_test sftp_transfer_feedback_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
    ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc)
target_link_libraries(sftp_transfer_feedback_test PRIVATE cube_ui)
add_test(NAME sftp_transfer_feedback_test COMMAND sftp_transfer_feedback_test)
set_tests_properties(sftp_transfer_feedback_test PROPERTIES TIMEOUT 30)

qt_add_executable(file_browser_navigation_test file_browser_navigation_test.cpp)
target_link_libraries(file_browser_navigation_test PRIVATE cube_ui)
add_test(NAME file_browser_navigation_test COMMAND file_browser_navigation_test)
set_tests_properties(file_browser_navigation_test PROPERTIES TIMEOUT 30)

qt_add_executable(sftp_browser_test
    sftp_browser_test.cpp
)
target_include_directories(sftp_browser_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)
target_link_libraries(sftp_browser_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    cube_ui
    cube_core
)

# SSH 隧道表单：等宽字段、模式文字不截断，以及深/浅主题和大字体回归。
qt_add_executable(add_tunnel_ui_test
    add_tunnel_ui_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
)
target_include_directories(add_tunnel_ui_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
)
target_link_libraries(add_tunnel_ui_test PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets cube_ui cube_core
)
add_test(NAME add_tunnel_ui_test COMMAND add_tunnel_ui_test)
set_tests_properties(add_tunnel_ui_test PROPERTIES TIMEOUT 30)

# 进程管理：连接替换、旧回调隔离、旧快照提示，以及真实 channel-open 发送失败。
qt_add_executable(process_manager_test process_manager_test.cpp)
target_include_directories(process_manager_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
    ${LIBSSH2_INCLUDE_DIRS}
)
target_link_libraries(process_manager_test PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets cube_ui cube_core
)
add_test(NAME process_manager_test COMMAND process_manager_test)
add_test(NAME process_manager_integration_test COMMAND process_manager_test --integration)
set_tests_properties(process_manager_test PROPERTIES TIMEOUT 30)
set_tests_properties(process_manager_integration_test PROPERTIES SKIP_RETURN_CODE 2 TIMEOUT 60)

# SSH 监控重连：对象换代/旧帧隔离/线程回收 + 真实终端重连后底部指标恢复。
qt_add_executable(remote_monitor_reconnect_test remote_monitor_reconnect_test.cpp)
target_include_directories(remote_monitor_reconnect_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
)
target_link_libraries(remote_monitor_reconnect_test PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets cube_ui cube_core
)
add_test(NAME remote_monitor_reconnect_test COMMAND remote_monitor_reconnect_test)
add_test(NAME remote_monitor_reconnect_integration_test COMMAND remote_monitor_reconnect_test --integration)
set_tests_properties(remote_monitor_reconnect_test PROPERTIES TIMEOUT 30)
set_tests_properties(remote_monitor_reconnect_integration_test PROPERTIES SKIP_RETURN_CODE 2 TIMEOUT 90)

# SFTP 重连：离屏生命周期回归 + 可选真实 sshd 的目录/上传/下载恢复。
qt_add_executable(sftp_reconnect_test sftp_reconnect_test.cpp)
target_include_directories(sftp_reconnect_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
)
target_link_libraries(sftp_reconnect_test PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets cube_ui cube_core
)
add_test(NAME sftp_reconnect_test COMMAND sftp_reconnect_test)
add_test(NAME sftp_reconnect_integration_test COMMAND sftp_reconnect_test --integration)
add_test(NAME sftp_initial_directory_integration_test COMMAND sftp_reconnect_test --initial-directory)
add_test(NAME sftp_initial_directory_sync_integration_test
    COMMAND sftp_reconnect_test --initial-directory --sync-while-loading)
set_tests_properties(sftp_initial_directory_integration_test sftp_initial_directory_sync_integration_test
    PROPERTIES SKIP_RETURN_CODE 2 TIMEOUT 60)
set_tests_properties(sftp_reconnect_test PROPERTIES TIMEOUT 60)
set_tests_properties(sftp_reconnect_integration_test PROPERTIES SKIP_RETURN_CODE 2 TIMEOUT 120)

qt_add_executable(dialog_language_test dialog_language_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/translations/app/app_translations.qrc)
target_link_libraries(dialog_language_test PRIVATE cube_ui)
add_test(NAME dialog_language_test COMMAND dialog_language_test)
set_tests_properties(dialog_language_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

qt_add_executable(terminal_theme_ui_test terminal_theme_ui_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/translations/app/app_translations.qrc
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc)
target_link_libraries(terminal_theme_ui_test PRIVATE cube_ui)
add_test(NAME terminal_theme_ui_test COMMAND terminal_theme_ui_test)
set_tests_properties(terminal_theme_ui_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

# P0 UI 现代化回归：原生标题栏同步、单色线性图标、Launchpad 首页与去彩虹语义状态栏。
qt_add_executable(p0_ui_modernization_test
    p0_ui_modernization_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
    ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc
)
target_include_directories(p0_ui_modernization_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
)
target_link_libraries(p0_ui_modernization_test PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets cube_ui cube_core
)
add_test(NAME p0_ui_modernization_test COMMAND p0_ui_modernization_test)
set_tests_properties(p0_ui_modernization_test PROPERTIES TIMEOUT 30)

# Phase 1 UI 现代化与 P0 缺陷清零回归测试。
qt_add_executable(phase1_ui_fixes_test
    phase1_ui_fixes_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
    ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc
)
target_include_directories(phase1_ui_fixes_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
)
target_link_libraries(phase1_ui_fixes_test PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets cube_ui cube_core
)
add_test(NAME phase1_ui_fixes_test COMMAND phase1_ui_fixes_test)
set_tests_properties(phase1_ui_fixes_test PROPERTIES TIMEOUT 30)

# F2 四大 Agent 面板视觉与信息架构收敛回归测试。
qt_add_executable(f2_agent_panels_test
    f2_agent_panels_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
    ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc
)
target_include_directories(f2_agent_panels_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
)
target_link_libraries(f2_agent_panels_test PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets cube_ui cube_core
)
add_test(NAME f2_agent_panels_test COMMAND f2_agent_panels_test)
set_tests_properties(f2_agent_panels_test PROPERTIES TIMEOUT 30)

if(CUBESHELL_WITH_LOCALPROC)
    qt_add_executable(hermes_management_test hermes_management_test.cpp
        ${CMAKE_SOURCE_DIR}/resources/translations/app/app_translations.qrc
        ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
        ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc)
    target_link_libraries(hermes_management_test PRIVATE cube_ui Qt6::Widgets)
    add_test(NAME hermes_management_test COMMAND hermes_management_test)
    set_tests_properties(hermes_management_test PROPERTIES TIMEOUT 45)

    # Codex 使用测试进程模拟 stdio 服务，隔离真实账号、项目与会话。
    qt_add_executable(codex_management_test codex_management_test.cpp
        ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
        ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc
        ${CMAKE_SOURCE_DIR}/resources/translations/app/app_translations.qrc)
    target_link_libraries(codex_management_test PRIVATE cube_ui Qt6::Widgets)
    add_test(NAME codex_management_test COMMAND codex_management_test)
    set_tests_properties(codex_management_test PROPERTIES TIMEOUT 45)

    qt_add_executable(dsh_management_test dsh_management_test.cpp
        ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
        ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc)
    target_link_libraries(dsh_management_test PRIVATE cube_core Qt6::Widgets Qt6::Network)
    add_test(NAME dsh_management_test COMMAND dsh_management_test)
    set_tests_properties(dsh_management_test PROPERTIES TIMEOUT 35)
endif()

# 关闭确认运行嵌套事件循环：分屏和目标页在用户应答前可能已消失。
qt_add_executable(session_close_test session_close_test.cpp)
target_link_libraries(session_close_test PRIVATE cube_ui)
add_test(NAME session_close_test COMMAND session_close_test)
set_tests_properties(session_close_test PROPERTIES TIMEOUT 30)

if(CUBESHELL_WITH_LOCALPROC)
    qt_add_executable(extension_manager_ui_test extension_manager_ui_test.cpp
        ${CMAKE_SOURCE_DIR}/resources/translations/app/app_translations.qrc
        ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
        ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc)
    target_link_libraries(extension_manager_ui_test PRIVATE cube_ui)
    add_test(NAME extension_manager_ui_test COMMAND extension_manager_ui_test)
    set_tests_properties(extension_manager_ui_test PROPERTIES TIMEOUT 45)
endif()

# 文件树筛选/排序与浏览器界面回归；嵌入应用同款图标与主题样式，验证真实资源渲染。
qt_add_executable(file_browser_test
    file_browser_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
)
target_include_directories(file_browser_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)
target_link_libraries(file_browser_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    cube_ui
    cube_core
)

# 文本编辑器：智能缩进、查找替换、保存竞态与窗口状态的无头回归测试。
qt_add_executable(text_editor_test
    text_editor_test.cpp
)
target_include_directories(text_editor_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)
target_link_libraries(text_editor_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    cube_ui
    cube_core
)

# 设备列表右键菜单的作用范围（多选删除 / 右键落在选区外时收敛选区）。
# 走真实的 onContextMenu + QMenu，离屏平台，不碰用户 groups.json。
qt_add_executable(device_list_test
    device_list_test.cpp
)
target_include_directories(device_list_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)
target_link_libraries(device_list_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    cube_ui
    cube_core
)

# Screen reflow unit test (resizeImage with reflow=true; pure logic, no GUI).
qt_add_executable(screen_reflow_test
    screen_reflow_test.cpp
)
target_include_directories(screen_reflow_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)
target_link_libraries(screen_reflow_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    qtermwidget
)

# 终端内容搜索：命中定位换算 + 序号判定 + 正则构造规则（纯逻辑，无 PTY）。
qt_add_executable(terminal_search_test
    terminal_search_test.cpp
)
target_include_directories(terminal_search_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)
target_link_libraries(terminal_search_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    qtermwidget
)

# 更新检查：仓库地址、版本号解析/比较、Release JSON 解析、平台 asset 匹配
# （纯逻辑，不发起网络请求）。
qt_add_executable(update_checker_test
    update_checker_test.cpp
)
target_include_directories(update_checker_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(update_checker_test PRIVATE
    Qt6::Core
    cube_core
)

# 明文密码 → 钥匙串的迁移正确性测试。跑真实钥匙串后端（macOS 上一个聚合条目）。
# 重点不是「能迁移」，而是「迁移失败时一条密码都不会少」。
qt_add_executable(secrets_migration_test
    secrets_migration_test.cpp
)
target_include_directories(secrets_migration_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(secrets_migration_test PRIVATE
    Qt6::Core
    cube_core
)

# 串口模块：换行转换纯函数 + SerialSettings 默认值 + 端口枚举 +
# 下拉框取值解析（含手输回归用例）+ DeviceEntry 串口字段 JSON 往返
# （无硬件也能全部跑过）。
if(CUBESHELL_WITH_SERIAL)
    qt_add_executable(serial_test
        serial_test.cpp
    )
    target_include_directories(serial_test PRIVATE
        ${CMAKE_SOURCE_DIR}/src/core
        ${CMAKE_SOURCE_DIR}/src/ui          # serialcombo 辅助函数（下拉框取值）
        ${CMAKE_SOURCE_DIR}/src/qtermwidget   # SerialBridge.h 间接引用 Session
    )
    target_link_libraries(serial_test PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        cube_core
        cube_ui
    )

    qt_add_executable(serial_line_sender_test serial_line_sender_test.cpp)
    target_link_libraries(serial_line_sender_test PRIVATE cube_core cube_ui)
endif()

# TCP/Telnet 模块：IAC 状态机（含分块边界）、协商应答字节、自动登录提示词匹配、
# defaultPortFor、netcombo 下拉框助手、telnet:// URL 解析、DeviceEntry 的
# tcp/telnet 字段 JSON 往返（无对端也能全部跑过）。
# 不带 if() 包裹——TCP/Telnet 无条件编译（Qt6::Network 是顶层必需组件）。
qt_add_executable(telnet_test
    telnet_test.cpp
)
target_include_directories(telnet_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/ui          # netcombo 助手 + netSettingsFromDevice
    ${CMAKE_SOURCE_DIR}/src/qtermwidget   # TcpBridge.h 间接引用 Session
)
target_link_libraries(telnet_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    cube_core
    cube_ui
)

# 「代理命令」拨号器（子进程 stdin/stdout ↔ socket pair 双向中继）。用 /bin/cat
# 当回环载体，不需要任何外部服务。与实现同一个门控——CUBESHELL_WITH_LOCALPROC
# 关掉时 ProxyCommandDialer.cpp 压根不进 cube_core，链接会缺符号。
if(CUBESHELL_WITH_LOCALPROC)
    qt_add_executable(proxy_command_test
        proxy_command_test.cpp
    )
    target_include_directories(proxy_command_test PRIVATE
        ${CMAKE_SOURCE_DIR}/src/core
    )
    target_link_libraries(proxy_command_test PRIVATE
        Qt6::Core
        Qt6::Network
        cube_core
    )
endif()

# 代理功能端到端集成测试（HTTP CONNECT / SOCKS5 / 代理命令 / 跳转服务器）。
# 需要 tests/docker/proxy 那套 compose 在跑；探不到就 exit(2) → SKIPPED。
qt_add_executable(proxy_integration_test
    proxy_integration_test.cpp
)
target_include_directories(proxy_integration_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(proxy_integration_test PRIVATE
    Qt6::Core
    Qt6::Network
    cube_core
)

# Telnet 端到端集成测试（需要一个可达的 telnetd；见文件头的 socat 一行命令）。
# 目标不可达时 exit(2) → CTest 记为 SKIPPED。
qt_add_executable(telnet_integration_test
    telnet_integration_test.cpp
)
target_include_directories(telnet_integration_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/qtermwidget
)
target_link_libraries(telnet_integration_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    qtermwidget
    cube_core
    cube_ui
)

# KubeManager 远程后端集成测试（经 SSH 会话驱动 kubectl 全链路）。
# 需要 tests/docker/kube 环境在跑；连不上堡垒机 exit(2) → SKIPPED。
# KubeManager 在 CUBESHELL_WITH_LOCALPROC=OFF 时不编译，测试同步摘除。
if(CUBESHELL_WITH_LOCALPROC)
qt_add_executable(kube_integration_test
    kube_integration_test.cpp
)
target_include_directories(kube_integration_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core
)
target_link_libraries(kube_integration_test PRIVATE
    Qt6::Core
    cube_core
)
endif()

# Claude 会话解析 / 存储及离屏界面回归，全部使用合成日志，不访问用户真实历史。
# 界面测试嵌入应用同款主题与图标资源，覆盖主题切换、字体缩放及会话导航。
qt_add_executable(claude_session_test claude_session_test.cpp)
target_include_directories(claude_session_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(claude_session_test PRIVATE Qt6::Core cube_core)
qt_add_executable(claude_session_ui_test claude_session_ui_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
    ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc
)
target_include_directories(claude_session_ui_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(claude_session_ui_test PRIVATE Qt6::Widgets cube_core)
add_test(NAME claude_session_test COMMAND claude_session_test)
add_test(NAME claude_session_ui_test COMMAND claude_session_ui_test)
set_tests_properties(claude_session_test claude_session_ui_test PROPERTIES TIMEOUT 60)

# Skills 使用隔离配置目录；远程脚本在本地 shell 上验证，不访问真实 SSH 或用户技能。
qt_add_executable(claude_skill_test claude_skill_test.cpp)
target_include_directories(claude_skill_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(claude_skill_test PRIVATE Qt6::Core cube_core)
qt_add_executable(claude_skill_ui_test claude_skill_ui_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
    ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc
)
target_include_directories(claude_skill_ui_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(claude_skill_ui_test PRIVATE Qt6::Widgets cube_core)
add_test(NAME claude_skill_test COMMAND claude_skill_test)
add_test(NAME claude_skill_ui_test COMMAND claude_skill_ui_test)
set_tests_properties(claude_skill_test claude_skill_ui_test PROPERTIES TIMEOUT 120)

# 设置页表单对齐：亮暗主题、窗口伸缩和字体缩放，不读取真实设置。
qt_add_executable(claude_settings_ui_test claude_settings_ui_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
    ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc
)
target_include_directories(claude_settings_ui_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(claude_settings_ui_test PRIVATE Qt6::Widgets cube_core)
add_test(NAME claude_settings_ui_test COMMAND claude_settings_ui_test)
set_tests_properties(claude_settings_ui_test PROPERTIES TIMEOUT 60)

# AI request/agent lifecycle uses loopback fixtures and a fake executor only.
qt_add_executable(ai_agent_lifecycle_test ai_agent_lifecycle_test.cpp)
target_include_directories(ai_agent_lifecycle_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(ai_agent_lifecycle_test PRIVATE Qt6::Network cube_core)
qt_add_executable(ai_conversation_ui_test ai_conversation_ui_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc
    ${CMAKE_SOURCE_DIR}/resources/icons/icons.qrc)
target_include_directories(ai_conversation_ui_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core ${CMAKE_SOURCE_DIR}/src/qtermwidget)
target_link_libraries(ai_conversation_ui_test PRIVATE Qt6::Widgets Qt6::Network cube_core qtermwidget)
add_test(NAME ai_agent_lifecycle_test COMMAND ai_agent_lifecycle_test)
add_test(NAME ai_conversation_ui_test COMMAND ai_conversation_ui_test)
set_tests_properties(ai_agent_lifecycle_test ai_conversation_ui_test PROPERTIES TIMEOUT 90)
qt_add_executable(ai_composer_ui_test ai_composer_ui_test.cpp
    ${CMAKE_SOURCE_DIR}/resources/qdarktheme/qdarktheme.qrc)
target_include_directories(ai_composer_ui_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
target_link_libraries(ai_composer_ui_test PRIVATE Qt6::Widgets cube_core)
add_test(NAME ai_composer_ui_test COMMAND ai_composer_ui_test)
set_tests_properties(ai_composer_ui_test PROPERTIES TIMEOUT 60)
# Compile the real ASR settings/UI with test-only config/keychain seams, avoiding
# both the user's files and their OS keychain (including on headless CI).
qt_add_executable(ai_settings_ui_test ai_settings_ui_test.cpp
    ${CMAKE_SOURCE_DIR}/src/core/ai/AiPreferences.cpp
    ${CMAKE_SOURCE_DIR}/src/core/util/UiIcons.cpp
    ${CMAKE_SOURCE_DIR}/src/core/util/BrandIcons.cpp
    ${CMAKE_SOURCE_DIR}/src/core/util/DesignTokens.cpp
    ${CMAKE_SOURCE_DIR}/resources/icons/brand_icons.qrc
    ${CMAKE_SOURCE_DIR}/src/ui/dialogs/AiSettingsDialog.cpp)
target_include_directories(ai_settings_ui_test PRIVATE
    ${CMAKE_SOURCE_DIR}/src/core ${CMAKE_SOURCE_DIR}/src/ui)
target_link_libraries(ai_settings_ui_test PRIVATE Qt6::Widgets Qt6::Svg)
add_test(NAME ai_settings_ui_test COMMAND ai_settings_ui_test)
set_tests_properties(ai_settings_ui_test PROPERTIES TIMEOUT 60)
if(CUBESHELL_WITH_VOICE)
    target_compile_definitions(ai_settings_ui_test PRIVATE CUBESHELL_WITH_VOICE)
    qt_add_executable(voice_input_test voice_input_test.cpp
        ${CMAKE_SOURCE_DIR}/src/core/ai/AiPreferences.cpp
        ${CMAKE_SOURCE_DIR}/src/core/ai/VoiceInput.cpp)
    target_include_directories(voice_input_test PRIVATE ${CMAKE_SOURCE_DIR}/src/core)
    target_link_libraries(voice_input_test PRIVATE Qt6::Network Qt6::Multimedia)
    add_test(NAME voice_input_test COMMAND voice_input_test)
    set_tests_properties(voice_input_test PROPERTIES TIMEOUT 60)
endif()

# ---------------------------------------------------------------------------
# CTest registration
# ---------------------------------------------------------------------------
add_test(NAME qterm_smoke COMMAND qterm_smoke)
add_test(NAME shift_tab_test COMMAND shift_tab_test)
add_test(NAME pickle_test COMMAND pickle_test)
add_test(NAME config_store_test COMMAND config_store_test)
add_test(NAME known_hosts_test COMMAND known_hosts_test)
add_test(NAME credential_kind_test COMMAND credential_kind_test)
add_test(NAME session_recorder_test COMMAND session_recorder_test)
add_test(NAME snippets_store_test COMMAND snippets_store_test)
add_test(NAME ssh_key_store_test COMMAND ssh_key_store_test)
add_test(NAME config_group_test COMMAND config_group_test)
add_test(NAME util_test COMMAND util_test)
add_test(NAME design_tokens_test COMMAND design_tokens_test)
add_test(NAME url_dispatch_test COMMAND url_dispatch_test)
add_test(NAME platform_test COMMAND platform_test)
add_test(NAME sse_parser_test COMMAND sse_parser_test)
add_test(NAME safety_checker_test COMMAND safety_checker_test)
add_test(NAME sensitive_masker_test COMMAND sensitive_masker_test)
add_test(NAME compose_yaml_test COMMAND compose_yaml_test)
add_test(NAME kube_resource_parser_test COMMAND kube_resource_parser_test)
add_test(NAME nginx_config_parser_test COMMAND nginx_config_parser_test)
add_test(NAME connection_tester_test COMMAND connection_tester_test)
if(CUBESHELL_WITH_LOCALPROC)
    add_test(NAME docker_manager_test COMMAND docker_manager_test)
    add_test(NAME nginx_manager_test COMMAND nginx_manager_test)
    add_test(NAME frp_installer_test COMMAND frp_installer_test)
    add_test(NAME proxy_command_test COMMAND proxy_command_test)
endif()
add_test(NAME command_suggest_test COMMAND command_suggest_test)
add_test(NAME terminal_prompt_test COMMAND terminal_prompt_test)
add_test(NAME sftp_browser_test COMMAND sftp_browser_test)
add_test(NAME file_browser_test COMMAND file_browser_test)
add_test(NAME text_editor_test COMMAND text_editor_test)
add_test(NAME device_list_test COMMAND device_list_test)
add_test(NAME screen_reflow_test COMMAND screen_reflow_test)
add_test(NAME terminal_search_test COMMAND terminal_search_test)
add_test(NAME update_checker_test COMMAND update_checker_test)
add_test(NAME secrets_migration_test COMMAND secrets_migration_test)
if(CUBESHELL_WITH_SERIAL)
    add_test(NAME serial_test COMMAND serial_test)
    add_test(NAME serial_line_sender_test COMMAND serial_line_sender_test)
    set_tests_properties(serial_line_sender_test PROPERTIES TIMEOUT 60)
endif()
add_test(NAME telnet_test COMMAND telnet_test)

# Integration tests need a reachable sshd; they exit(2) when the target host
# is unavailable, which CTest records as SKIPPED instead of FAILED.
add_test(NAME ssh_integration_test COMMAND ssh_integration_test)
add_test(NAME agent_forward_test COMMAND agent_forward_test)
add_test(NAME sftp_integration_test COMMAND sftp_integration_test)
add_test(NAME command_executor_test COMMAND command_executor_test)
add_test(NAME uploader_test COMMAND uploader_test)
add_test(NAME upload_teardown_test COMMAND upload_teardown_test)
add_test(NAME transfer_pool_test COMMAND transfer_pool_test)
add_test(NAME channel_multiplex_test COMMAND channel_multiplex_test)
add_test(NAME telnet_integration_test COMMAND telnet_integration_test)
add_test(NAME proxy_integration_test COMMAND proxy_integration_test)
if(CUBESHELL_WITH_LOCALPROC)
    add_test(NAME kube_integration_test COMMAND kube_integration_test)
    set_tests_properties(kube_integration_test PROPERTIES SKIP_RETURN_CODE 2)
endif()
set_tests_properties(ssh_integration_test sftp_integration_test
    agent_forward_test
    command_executor_test uploader_test upload_teardown_test
    channel_multiplex_test
    telnet_integration_test
    proxy_integration_test PROPERTIES
    SKIP_RETURN_CODE 2
)

# 代理测试要逐个场景建 SSH 链（含 2 跳的跳板链）再灌 400KB 数据，比其它测试慢，
# 单独放宽超时。默认的 1500s 其实也够，写出来是为了让"卡死"和"慢"分得开。
set_tests_properties(proxy_integration_test PROPERTIES TIMEOUT 600)



