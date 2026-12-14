#include "ssh_session_tab.h"

#include <QVBoxLayout>

#include "sftp_browser_widget.h"
#include "ssh_terminal_widget.h"
#include "qtermwidget.h"
#include "ssh/RemoteMonitor.h"
#include "ssh/SshClient.h"
#include "ssh/SshKeepaliveTimer.h"

namespace cubeshell {

SshSessionTab::SshSessionTab(const DeviceEntry &device, QWidget *parent)
    : QWidget(parent)
    , m_device(device)
{
    m_term = new SshTerminalWidget(device, this);

    // SFTP 浏览器由本 tab 创建，但连接成功后被主窗口 reparent 到左侧面板
    // 显示（对应Python: 左侧 treeWidget 连接后切换为远程文件树）。
    m_sftp = new SftpBrowserWidget(this);
    m_sftp->setVisible(false);
    // 必须在这里（而不是等 connected 信号）标记：下面的 connected 处理器一进来
    // 就 setClient() → 触发首次 loadPath，而首次加载正是要靠这个标记判断
    // "代理端不提供文件浏览"的那一次。晚一步设置就赶不上。
    m_sftp->setBastionProxied(device.viaBastion);
    // SFTP 面板「执行脚本」：命令送进本 tab 自己的终端。
    // 刻意不走 MainWindow::sendCommandToActiveTerminal 的"当前活动终端"语义——
    // 面板与终端同属一个会话，脚本必须跑在它所属的那台主机上；分屏/多标签下
    // 用户可能正看着别的会话。
    // 换行符沿用 AI 命令下发到 SSH 终端的做法（main_window.cpp 无条件 "\n"）：
    // 那里的 Q_OS_WIN + "\r" 分支是给本地 ConPTY 终端的，远端 pty 收 "\n" 即回车。
    connect(m_sftp, &SftpBrowserWidget::terminalCommandRequested, this,
            [this](const QString &command) {
                if (m_term && m_term->terminal())
                    m_term->terminal()->sendText(command + QStringLiteral("\n"));
            });

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_term, 1);

    // Relay signals.
    connect(m_term, &SshTerminalWidget::connected, this, [this]() {
        // 挂接 SFTP：首次由 SFTP 解析登录用户目录，重连恢复当前浏览目录。
        // 传 shared_ptr：让 SftpBrowserWidget 共享 SshClient 所有权，保证应用关闭
        // 时 client 比 SftpClient 后析构（m_monitor 的注释同此约定）。
        if (m_term->sshClient())
            m_sftp->setClient(m_term->sshClient());
        // 重连会产生新的 SshClient，监控和心跳必须一起绑定新连接。
        bindConnectionServices(m_term->sshClient());
        emit connected();
    });
    connect(m_term, &SshTerminalWidget::connectionFailed, this, &SshSessionTab::connectionFailed);
    connect(m_term, &SshTerminalWidget::closeRequested, this, &SshSessionTab::closeRequested);
    connect(m_term, &SshTerminalWidget::disconnected, this, [this]() {
        if (m_monitor)
            m_monitor->stop();
        if (m_keepalive)
            m_keepalive->stop();
        if (m_sftp)
            m_sftp->setClient(nullptr);
        emit disconnected();
    });
    connect(m_term, &SshTerminalWidget::mfaRequested, this, &SshSessionTab::mfaRequested);
    connect(m_term, &SshTerminalWidget::awaitingPassword, this, &SshSessionTab::awaitingPassword);
    connect(m_term, &SshTerminalWidget::cwdChanged, this, &SshSessionTab::cwdChanged);
}

SshSessionTab::~SshSessionTab()
{
    // 关闭标签页时 UI 线程绝不能死等工作线程退出（否则 GNOME 弹 "not responding"）。
    // 顺序：
    //  1. 先 shutdown 底层 socket —— 强制唤醒阻塞在 select/read 上的监控线程、
    //     bridge 读线程，让它们立刻拿到 EOF/错误返回并重查取消标志退出。
    //  2. 再停监控线程（stop 已是有界等待 + 后台自删，不会卡住）。
    //  3. bridge/terminal 由 QObject 子对象析构链处理（~SshTerminalWidget →
    //     SshBridge::stop，其内部同样因 socket 已断而快速退出）。
    if (m_term && m_term->sshClient())
        m_term->sshClient()->shutdownSocket();
    releaseConnectionServices();
}

void SshSessionTab::releaseConnectionServices()
{
    m_servicesClient.reset();
    if (m_monitor) {
        // 老采集线程即使暂时没退，也由自身完成后回收，不能随标签先析构。
        m_monitor->retire();
        m_monitor = nullptr;
    }
    delete m_keepalive; // QTimer 和回调在 UI 线程中回收，不涉及后台线程。
    m_keepalive = nullptr;
}

void SshSessionTab::bindConnectionServices(const std::shared_ptr<SshClient> &client)
{
    if (client && m_servicesClient.lock() == client && m_monitor && m_keepalive)
        return; // 重复的 connected 通知不重建、不重复订阅。
    releaseConnectionServices();
    if (!client)
        return;
    m_servicesClient = client;
    m_monitor = new RemoteMonitor(client, this);
    m_keepalive = new SshKeepaliveTimer(client, this);
    connect(m_keepalive, &SshKeepaliveTimer::connectionDied, this,
            [this, source = std::weak_ptr<SshClient>(client)](const QString &reason) {
                const auto failedClient = source.lock();
                // 旧定时器已入队的通知不能把重连后的新会话再次标成断线。
                if (failedClient && m_servicesClient.lock() == failedClient
                    && m_term && m_term->sshClient() == failedClient)
                    m_term->notifyConnectionLost(reason);
            });
    m_keepalive->start();
    // 在第一帧采集前安装 UI 订阅；订阅方也可以在这里同步复选框状态。
    emit monitorReady();
    setMonitoringEnabled(m_monitoringEnabled);
}

void SshSessionTab::setMonitoringEnabled(bool enabled)
{
    m_monitoringEnabled = enabled;
    if (!m_monitor)
        return;
    if (enabled) m_monitor->start();
    else m_monitor->stop();
}

void SshSessionTab::connectToHost()
{
    m_term->connectToHost();
}

} // namespace cubeshell
