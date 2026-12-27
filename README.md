<div align="center">
<a href="https://github.com/Cubeiic-HanXuan/cube-shell-cpp/">
<img src="docs/images/docs-log.png" width="350" alt="cubeShell logo">
</a>
</div>

<p align="center">
  <a href="./README.md">简体中文</a> |
  <a href="./README.en.md">English</a>
</p>

![platform-badge] ![Cpp-badge] ![License-badge] ![release-badge] ![download-badge] ![download-latest]

## cube-shell

#### 介绍

`cube-shell`是`linux` 服务器远程运维管理工具，可以代替Xshell、XSftp、MobaXterm 等工具对服务器进行管理，`cube-shell` 简洁且强大。市面上大多数ssh客户端工具都是集成了很多没有用的菜单，而且ui设计十分复杂，对于初用者不太友好。

`cube-shell`的设计初衷就是简洁且实用，没有任何多余的菜单干扰我们使用它。安装也很简单，解压不需要安装，就可以直接使用。

> 本仓库为 `cube-shell` 的 C++ 重写版本，基于 Qt6 和 libssh2 开发，提供更优异的性能和原生体验。

### cube-shell有哪些功能？
**1.设备列表**

<img src="docs/images/1.png" width="388" alt="设备列表">
- 链接
- 新增配置
- 编辑配置
- 删除配置
- 移到分组

**2.快捷菜单栏**

<img src="docs/images/2.png" width="388" alt="快捷菜单栏">

- 文件
  - 新增配置
  - 新增SSH 隧道
  - 导出设备配置
  - 导入设备配置
  - 退出
- 编辑
  - 复制
  - 粘贴
  - 查找
  - 查找下一个
  - 查找上一个
- 视图
  - 设备列表
  - 水平分屏
  - 垂直分屏
  - 下一个分屏
  - 上一个分屏
  - 关闭当前分屏
  - 均分所有分屏
  - 合并所有分屏
- 终端
  - 新建本机终端
  - 新建RDP链接
  - 新建串口连接
  - 新建 Telnet 连接
  - 新建 TCP 连接
  - 关闭标签页
  - 下一个标签页
  - 上一个标签页
- 工具
  - SSH 隧道管理
  - [Hermes Agent](docs/Hermes-Agent.md)
    - 选择本机或已连接的 SSH 主机，按名称、模型或别名搜索 Profile，按 Enter 打开对话。配置、记忆、技能和网关跟随所选 Profile。
    - 定时任务可直接选择频率和时间，也支持手写 Cron。勾选「所有 Profile」可跨 Agent 查看任务和最近输出。
  - Claude code
  - [Codex（本机 CLI）](docs/plans/2026-12-25-codex-management-design.md)
    - 状态页显示本机 CLI 版本、路径和登录状态。选择工作目录后可新建会话或打开 `codex agents`。安装、登录、退出、诊断与更新在终端中完成，完成后点击「刷新状态」。
    - 会话页按最近修改时间分页显示当前账号可见的本机会话。可用多个关键词搜索已加载的标题、预览、目录和 ID。双击记录、按 Enter 或点击「查看详情」打开时间线，Esc 返回列表。已归档会话也能查看。
    - 时间线按提问展示回复、可见的思考摘要和工具步骤。展开步骤可查看命令、参数、输出、退出码及文件改动。可筛选「对话」「改动」或点击失败计数，使用 Ctrl+F（macOS 为 ⌘F）搜索完整会话。没有公开摘要时显示占位，不读取隐藏思考。长会话按需分页，可用「最新」跳到末尾。
    - 浏览历史不会执行记录中的操作。点击「在终端恢复」或按 Ctrl+Enter 可从原目录继续会话，也可从列表分叉或归档。归档会尝试同时归档子会话，取消归档后才能恢复或分叉。
    - 设置页管理个人默认模型、推理强度、沙盒与网络搜索。和 CLI 共用 `CODEX_HOME`（默认 `~/.codex`）。遇到外部修改时先保留所需的输入，再重新载入。
    - MCP 页可添加 HTTP 或 stdio 服务，启用、停用或移除个人配置。stdio 参数填写 JSON 字符串数组，例如 `["--port", "3100"]`。
    - Skills 页默认只显示 Codex 内置技能、`CODEX_HOME/skills` 和 `CODEX_HOME/plugins` 下的技能。取消勾选「仅显示 Codex 专属技能」可查看当前工作目录下 Codex 发现的全部技能及报错，包括 `~/.agents/skills` 和项目共享技能。筛选只影响显示，选中技能后点击「启用」或「停用」才会更改配置。
    - 已在 Codex CLI 0.180.0 上验证。管理功能依赖本机 `codex app-server` 的标准输入输出接口。旧版无法加载时，可从状态页运行 `codex doctor` 或更新 CLI。
  - DeepSeek Harness（桌面版）
    - 状态：选择工作目录后启动 Web，端口设为「自动」可分配空闲端口；「更多操作」中可检查版本、安装或更新 dsh。优先使用本机 `dsh`，找不到时通过 `npx` 运行。
    - 插件：选择或输入 Profile 名称，从官方按需插件列表选择或填写 npm 包名，可安装、更新或卸载插件；包操作需要 pnpm。
    - 会话：按标题、ID 或目录查找会话，用内置 headless 继续提问，或用已安装的 tui 恢复交互。
    - 设置：编辑 Profile 或全局的 `cordis.patch.yml`，支持快捷设置默认模型。全局配置优先于同名的 Profile 配置。与本机 CLI 共用 `DSH_HOME`（默认 `~/.dsh`），不会自动改写旧的 `settings.yaml`。
- 设置
  - AI 设置
  - 通用设置
  - 右键菜单集成
- 帮助
  - 关于
  - 检查更新
  - Linux常用命令
  - 帮助


**3.支持sftp协议对文件的操作**

<img src="docs/images/3.png" width="388" alt="支持sftp协议对文件的操作">

- 下载文件（支持批量下载）
- 上传文件（支持批量上传）
- 删除文件和文件夹（支持批量删除）
- 编辑文件
- 创建文件夹
- 创建文件
- 刷新

**4.支持ssh协议远程操作linux系统**

<img src="docs/images/4.png" width="588" alt="支持ssh协议远程操作linux系统">

- 可以进行终端操作
- 支持多标签（支持相同服务器）
- 支持多分屏功能
- 支持标签拖动顺序
- 支持复制、粘贴、清屏
- 代码高亮显示
- 支持切换终端主题
- 支持命令行补全功能
- 支持多标签之间终端和`sftp`文件区域联动
- 支持 SSH AI助手


**5.主题切换**

支持两种主题切换，暗主题和亮主题两种

<img src="docs/images/5.png" width="588" alt="主题切换">

<img src="docs/images/6.png" width="588" alt="主题切换">

**6.状态栏**

<img src="docs/images/7.png" width="588" alt="状态栏">

- CPU 监控
- 内存监控
- 磁盘监控
- 网络上行
- 网络下行
- 操作系统
- 内核
- 运行时长

**7.扩展功能区**
- SSH隧道功能
  ![](docs/images/8.png)
- 内网穿透功能
  ![](docs/images/9.png)
- 容器管理功能
  ![](docs/images/10.png)
- 常用容器功能
  ![](docs/images/11.png)

**8.支持 Telnet 与裸 TCP 连接**

交换机、路由器、串口服务器（Console Server）的默认远程口是 Telnet；裸 TCP 则相当于
`nc host port`，用来调试自研 TCP 服务或明文协议。两者只依赖 `Qt6::Network`，无需任何
第三方库，也不受 RDP / 串口构建开关影响。

- Telnet 选项协商（NAWS 窗口尺寸、TERMINAL-TYPE、ECHO、SGA、BINARY）
- Telnet 自动登录（默认关闭，需显式勾选）
- 发送换行可选 CR / LF / CRLF，接收可选补 CR
- 本地回显开关；服务端 `WILL ECHO` 时自动关闭
- 会话原始流录制到日志文件
- 可保存为设备配置，双击直连；支持 `telnet://user@host:port` URL 唤起


### 软件架构
`cube-shell`主要使用`C++`语言开发，构建系统为 CMake，第三方依赖由 vcpkg 管理。

主要使用技术：
|   名字  |  版本   |  描述   |
| --- | --- | --- |
|  C++   |  17   |  编译标准   |
|  Qt   |  6.x   |  跨平台GUI框架   |
|  libssh2   |  1.11+   |  SSH协议库   |
|  OpenSSL   |  3.x   |  TLS/加密库   |
|  yaml-cpp   |  0.8+   |  YAML解析库   |
|  FreeRDP   |  3.x   |  RDP远程桌面协议库（可选，默认关闭）   |
|  cJSON   |  1.7+   |  JSON解析库   |
|  vcpkg   |  latest   |  C++包管理器   |
|  frp   |   0.61.0  |  内网穿透套件   |

**图标主要来源以下两个图标库：**

`https://icons8.com/icons/color`

`https://www.iconfont.cn/`

#### 安装教程

可以直接下载 [Releases](https://github.com/Cubeiic-HanXuan/cube-shell-cpp/releases) 中最新发行版应用程序，也可以克隆源代码自行编译。

`cube-shell` 使用 [CMake](https://cmake.org/) 构建，第三方依赖通过 [vcpkg](https://vcpkg.io/) 以清单模式（`vcpkg.json`）自动获取并编译。

##### 前置条件

| 条件 | 说明                                                        |
| --- |-----------------------------------------------------------|
| CMake | **3.24** 或更高版本                                            |
| C++ 编译器 | 支持 C++17（GCC 9+、Clang 10+、MSVC 2019+）                     |
| Qt | **6.5** 或更高版本，包含 QtSvg（产品 Logo 的矢量渲染）                 |
| vcpkg | 用于管理第三方依赖                                                 |
| Git | 用于克隆仓库                                                    |
| 磁盘空间 | 建议至少预留 **3 GB**（vcpkg 编译依赖 + 构建文件）                        |

##### 通用步骤（所有平台）

克隆仓库：

```bash
git clone https://github.com/Cubeiic-HanXuan/cube-shell-cpp.git
cd cube-shell-cpp
```

##### 编译 macOS 程序

```bash
# 安装 vcpkg（如未安装）
git clone https://github.com/microsoft/vcpkg.git
./vcpkg/bootstrap-vcpkg.sh

# 配置并构建
cmake -B build -DCMAKE_TOOLCHAIN_FILE=./vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release -j$(sysctl -n hw.ncpu)
```

##### 编译 Linux (Ubuntu/Debian) 程序

```bash
# 安装系统依赖
sudo apt-get install -y build-essential cmake pkg-config \
    qt6-base-dev qt6-tools-dev qt6-svg-dev libgl1-mesa-dev qt6-multimedia-dev qt6-serialport-dev

# 安装 vcpkg（如未安装）
git clone https://github.com/microsoft/vcpkg.git
./vcpkg/bootstrap-vcpkg.sh

# 配置并构建
cmake -B build -DCMAKE_TOOLCHAIN_FILE=./vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release -j$(nproc)
```

##### 编译 Windows 程序

```powershell
# 安装 vcpkg（如未安装）
git clone https://github.com/microsoft/vcpkg.git
.\vcpkg\bootstrap-vcpkg.bat

# 配置并构建（使用 MSVC）
cmake -B build -DCMAKE_TOOLCHAIN_FILE=.\vcpkg\scripts\buildsystems\vcpkg.cmake
cmake --build build --config Release
```

##### 产物说明

产物位于 `build/bin/` 目录。

> RDP 远程桌面支持默认关闭，如需启用请在配置阶段追加 `-DCUBESHELL_WITH_RDP=ON`。

#### 参与贡献
欢迎各位朋友积极参与代码贡献。

1.  Fork 本仓库
2.  新建 Feat_xxx 分支
3.  提交代码
4.  新建 Pull Request

#### 视频教程地址
[cube-shell-video](https://mp.weixin.qq.com/s/ntDuDipnCqN4v2Y4Urzo6w)

#### 有任何不懂的可以加交流群
<div>
<img src="docs/images/QQ.png" width="185" alt="follow on QQ">
<img src="docs/images/weixin.png" width="554" alt="follow on Weixin">
<img src="docs/images/ZFB.png" width="150" alt="维护不易，觉得不错的可以赞助一下">
<img src="docs/images/wei_zf.png" width="175" alt="维护不易，觉得不错的可以赞助一下">
</div>

[platform-link]: https://github.com/Cubeiic-HanXuan/cube-shell-cpp/releases "Platform"
[platform-badge]: https://img.shields.io/badge/platform-Windows%20%7C%20macOS%20%7C%20Linux-lightgrey.svg "Platform"
[License-link]: https://github.com/Cubeiic-HanXuan/cube-shell-cpp/blob/master/LICENSE "License"
[License-badge]: https://img.shields.io/badge/License-LGPL%20v3-blue.svg "License"
[Cpp-link]: https://isocpp.org/ "C++"
[Cpp-badge]: https://img.shields.io/badge/C%2B%2B-17-blue.svg "C++"
[release-link]: https://github.com/Cubeiic-HanXuan/cube-shell-cpp/releases "Release status"
[release-badge]: https://img.shields.io/github/release/Cubeiic-HanXuan/cube-shell-cpp.svg?style=flat-square "Release status"
[download-link]: https://github.com/Cubeiic-HanXuan/cube-shell-cpp/releases/latest "Download status"
[download-badge]: https://img.shields.io/github/downloads/Cubeiic-HanXuan/cube-shell-cpp/total.svg "Download status"
[download-latest]: https://img.shields.io/github/downloads/Cubeiic-HanXuan/cube-shell-cpp/latest/total.svg "latest status"
