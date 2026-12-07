// DockerSoftDialog.cpp — see DockerSoftDialog.h.
// 对应Python: cube-shell.py:1047-1077 + 4807-4908 + 6396-6458

#include "widgets/LiveUiText.h"
#include "DockerSoftDialog.h"
#include "util/UiIcons.h"
#include "util/DesignTokens.h"

#include <QCursor>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "docker/ComposeYaml.h"
#include "editors/DockerComposeEditor.h"

namespace cubeshell {

namespace {

// 安装 / 已安装按钮的尺寸。填充色不在这里写：分别走设计变量的 Primary /
// Success 变体（原先照抄 Python 的 #007BFF / #00f260，亮绿底白字几乎看不清）。
const char *const kActionButtonGeometry =
    "QPushButton { border-radius: 5px; padding: 8px 16px; }";

// 对应Python: function/util.py:288-295 clear_grid_layout（递归清空子布局）
void clearLayoutRecursive(QLayout *layout)
{
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget()) {
            w->deleteLater();
        } else if (QLayout *child = item->layout()) {
            clearLayoutRecursive(child); // 递归清空子布局
        }
        delete item;
    }
}

} // namespace

DockerSoftDialog::DockerSoftDialog(DockerManager *manager, QWidget *parent)
    : QDialog(parent)
    , m_manager(manager)
{
    // 对应Python: cube-shell.py:1052-1055
    i18n::bind(this, [this] { setWindowTitle(tr("常用容器安装")); });
    setMinimumSize(800, 550);
    setModal(false);

    // 对应Python: cube-shell.py:1057-1064（外层 VBox + 内容 QGridLayout）
    auto *layout = new QVBoxLayout(this);
    auto *contentWidget = new QWidget(this);
    m_grid = new QGridLayout(contentWidget);
    m_grid->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(contentWidget);

    // 信号来自工作线程，显式 QueuedConnection（见 DockerManager.h 线程模型）
    connect(m_manager, &DockerManager::commonContainersReady,
            this, &DockerSoftDialog::onCommonContainersReady, Qt::QueuedConnection);
}

// 对应Python: cube-shell.py:4807-4838 refresh_docker_common_containers
void DockerSoftDialog::refreshInfo()
{
    clearGrid();

    // 显示加载状态（qss 照抄 4824 行）
    auto *loadingLabel = new QLabel(tr("正在加载常用容器信息..."));
    loadingLabel->setAlignment(Qt::AlignCenter);
    loadingLabel->setStyleSheet(QStringLiteral("font-size: 16px;"));
    theme::setTone(loadingLabel, theme::Tone::Muted);
    m_grid->addWidget(loadingLabel);

    // 对应Python: CommonContainersThread(ssh_conn, abspath('docker-compose-full.yml'))
    m_manager->checkCommonContainers(ComposeYaml::defaultComposeFullPath());
}

// 对应Python: cube-shell.py:4840-4908 update_common_containers_ui
void DockerSoftDialog::onCommonContainersReady(
    const QList<cubeshell::CommonServiceInfo> &services, bool hasDocker)
{
    clearGrid();

    if (hasDocker) {
        // 每行最多四个小块 (原文是8，注释写每行最多四个但变量是8，保留原逻辑)
        const int maxColumns = 8;

        // 创建滚动区域
        auto *scrollArea = new QScrollArea();
        scrollArea->setWidgetResizable(true);                          // 允许内容自适应大小
        scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn); // 始终显示垂直滚动条

        // 创建滚动内容容器
        auto *scrollContent = new QWidget();
        scrollArea->setWidget(scrollContent);

        // 使用网格布局管理滚动内容
        auto *gridLayout = new QGridLayout(scrollContent);
        gridLayout->setContentsMargins(0, 0, 0, 0); // 设置布局边距
        gridLayout->setHorizontalSpacing(2);        // 设置水平间距
        gridLayout->setVerticalSpacing(2);          // 设置垂直间距

        // 将滚动区域添加到原布局位置（替换原来的gridLayout_7）
        m_grid->addWidget(scrollArea);

        // 遍历列表创建小块
        for (int index = 0; index < services.size(); ++index) {
            const int row = index / maxColumns;
            const int col = index % maxColumns;

            // 创建外层容器
            auto *containerWidget = new QWidget();
            containerWidget->setFixedSize(95, 143); // 固定每个小块的尺寸
            auto *containerLayout = new QVBoxLayout(containerWidget);
            containerLayout->setContentsMargins(0, 0, 0, 0); // 移除内边距

            // 创建自定义组件
            containerLayout->addWidget(createCard(services.at(index)));

            // 添加到网格布局
            gridLayout->addWidget(containerWidget, row, col);
        }
    } else {
        // 对应Python: cube-shell.py:4891-4908 else 分支（文案照抄）
        auto *containerWidget = new QWidget();
        auto *containerLayout = new QVBoxLayout();
        containerWidget->setLayout(containerLayout);
        containerLayout->setContentsMargins(0, 0, 0, 0); // 去掉布局的内边距

        auto *textBrowser = new QTextBrowser(containerWidget);
        textBrowser->append(QStringLiteral("\n"));
        textBrowser->append(QStringLiteral("\n"));
        textBrowser->append(QStringLiteral("\n"));
        textBrowser->append(tr("服务器还没有安装docker容器"));
        // 设置内容居中对齐
        textBrowser->setAlignment(Qt::AlignCenter);

        containerLayout->addWidget(textBrowser);
        m_grid->addWidget(containerWidget);
    }
}

// 对应Python: cube-shell.py:6396-6454 CustomWidget.__init__
QWidget *DockerSoftDialog::createCard(const CommonServiceInfo &service)
{
    auto *card = new QWidget();
    auto *cardLayout = new QVBoxLayout(card);

    // 创建图标标签（资源缺失时 pixmap 为空，与 Python 一致地留白回退）
    auto *iconLabel = new QLabel(card);
    const QIcon icon = service.key.compare(QStringLiteral("nginx"), Qt::CaseInsensitive) == 0
        ? uiicon::brandIcon(uiicon::Brand::Nginx)
        : QIcon(QStringLiteral(":/%1_128.svg").arg(service.key));
    iconLabel->setPixmap(icon.pixmap(60, 60));
    iconLabel->setAlignment(Qt::AlignCenter);
    cardLayout->addWidget(iconLabel);

    // 创建按钮布局
    auto *buttonLayout = new QHBoxLayout();

    if (!service.has) {
        // 安装按钮
        auto *installButton = new QPushButton(tr("安装"), card);
        installButton->setCursor(QCursor(Qt::PointingHandCursor));
        connect(installButton, &QPushButton::clicked,
                this, &DockerSoftDialog::openComposeEditor);
        installButton->setStyleSheet(QString::fromUtf8(kActionButtonGeometry));
        theme::setVariant(installButton, theme::Variant::Primary);
        buttonLayout->addWidget(installButton);
    } else {
        // 已安装按钮
        auto *installButton = new QPushButton(tr("已安装"), card);
        installButton->setCursor(QCursor(Qt::PointingHandCursor));
        // 按钮是禁用的（只表示状态）。实心变体的禁用态是灰的，看不出"已装好"，
        // 所以单独给一个成功色淡底。
        theme::bindStyle(installButton, [](const theme::Tokens &t) {
            return QStringLiteral(
                       "QPushButton, QPushButton:disabled {"
                       " border-radius: 5px; padding: 8px 16px;"
                       " background-color: %1; border: 1px solid %2; color: %3; }")
                .arg(theme::css(theme::mix(t.surface, t.success, 0.14)),
                     theme::css(theme::mix(t.border, t.success, 0.45)), theme::css(t.success));
        });
        installButton->setDisabled(true);
        buttonLayout->addWidget(installButton);
    }

    cardLayout->addLayout(buttonLayout);

    // 这里原先给 card 设了一段照抄 Python 的 QSS，但那段文本本身无法解析
    //（"border - radius"、"5 px"），两边都不生效，已删除。
    return card;
}

// 对应Python: cube-shell.py:6456-6458 container_orchestration —— 每次点击
// 新建一个编辑器窗口；C++ 侧无 GC，用 WA_DeleteOnClose 在关闭时回收。
void DockerSoftDialog::openComposeEditor()
{
    auto *compose = new DockerComposeEditor(m_manager);
    compose->setAttribute(Qt::WA_DeleteOnClose);
    compose->show();
}

// 对应Python: util.clear_grid_layout(self.ui.gridLayout_7)
void DockerSoftDialog::clearGrid()
{
    clearLayoutRecursive(m_grid);
}

} // namespace cubeshell
