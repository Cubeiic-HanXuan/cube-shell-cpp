#include "DockerSoftDialog.h"
#include "widgets/FlowLayout.h"
#include "widgets/LiveUiText.h"
#include "util/UiIcons.h"
#include "util/DesignTokens.h"
#include "docker/ComposeYaml.h"
#include "editors/DockerComposeEditor.h"
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace cubeshell {
DockerSoftDialog::DockerSoftDialog(DockerManager *manager, QWidget *parent)
    : QDialog(parent), m_manager(manager)
{
    i18n::bind(this, [this] { setWindowTitle(tr("常用容器安装")); });
    resize(960, 640);
    setMinimumSize(280, 300);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(12);
    auto *toolbar = new FlowLayout;
    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("catalogSearch"));
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumWidth(220);
    i18n::bind(m_search, [this] { m_search->setPlaceholderText(tr("搜索服务…")); });
    toolbar->addWidget(m_search);
    m_category = new QComboBox(this);
    m_category->setObjectName(QStringLiteral("catalogCategory"));
    for (int i = 0; i < 5; ++i)
        m_category->addItem(QString(), i);
    i18n::bind(m_category, [this] {
        m_category->setItemText(0, tr("全部"));
        for (int i = 1; i < 5; ++i)
            m_category->setItemText(i, categoryText(i));
    });
    toolbar->addWidget(m_category);
    auto *refresh = i18n::text(new QPushButton(this), [] { return tr("刷新"); });
    refresh->setAutoDefault(false);
    toolbar->addWidget(refresh);
    connect(refresh, &QPushButton::clicked, this, &DockerSoftDialog::refreshInfo);
    layout->addLayout(toolbar);
    m_message = new QLabel(this);
    m_message->setObjectName(QStringLiteral("catalogMessage"));
    m_message->setWordWrap(true);
    m_message->setAlignment(Qt::AlignCenter);
    theme::setTone(m_message, theme::Tone::Muted);
    layout->addWidget(m_message);
    m_scroll = new QScrollArea(this);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *content = new QWidget;
    m_cards = new FlowLayout(content, 12, 200, 240);
    content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_scroll->setWidget(content);
    layout->addWidget(m_scroll, 1);
    connect(m_search, &QLineEdit::textChanged, this, &DockerSoftDialog::applyFilter);
    connect(m_category, &QComboBox::currentIndexChanged, this, &DockerSoftDialog::applyFilter);
    connect(m_manager, &DockerManager::commonContainersReady,
            this, &DockerSoftDialog::onCommonContainersReady, Qt::QueuedConnection);
    i18n::bind(this, [this] { applyFilter(); });
}
int DockerSoftDialog::category(const QString &key)
{
    static const QStringList databases = {"redis", "postgresql", "mysql", "dmdb", "kingbase", "opengauss", "oceanbase", "clickhouse", "mongodb", "elasticsearch"};
    static const QStringList queues = {"kafka", "rmqnamesrv", "rmqbroker", "rmq", "rabbitmq"};
    static const QStringList gateways = {"nginx", "grafana", "kibana", "logstash", "consul", "etcd", "nacos", "zookeeper"};
    const QString lower = key.toLower();
    return databases.contains(lower) ? 1 : queues.contains(lower) ? 2 : gateways.contains(lower) ? 3 : 4;
}
QString DockerSoftDialog::categoryText(int value)
{
    switch (value) {
    case 1: return tr("数据库");
    case 2: return tr("消息队列");
    case 3: return tr("网关监控");
    default: return tr("其他服务");
    }
}
void DockerSoftDialog::refreshInfo()
{
    if (m_loading)
        return;
    m_loading = true;
    applyFilter();
    m_manager->checkCommonContainers(ComposeYaml::defaultComposeFullPath());
}
void DockerSoftDialog::onCommonContainersReady(const QList<CommonServiceInfo> &services, bool hasDocker)
{
    m_loading = false;
    m_hasDocker = hasDocker;
    while (auto *item = m_cards->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    for (const auto &service : services)
        m_cards->addWidget(createCard(service));
    applyFilter();
}
QWidget *DockerSoftDialog::createCard(const CommonServiceInfo &service)
{
    auto *card = new QFrame;
    card->setObjectName(QStringLiteral("serviceCard"));
    card->setProperty("serviceKey", service.key);
    card->setProperty("searchText", service.key + QLatin1Char(' ') + service.description);
    card->setProperty("category", category(service.key));
    card->setToolTip(service.description);
    card->setMinimumWidth(200);
    card->setMaximumWidth(240);
    theme::bindStyle(card, [](const theme::Tokens &t) {
        return QStringLiteral("QFrame#serviceCard { background: %1; border: 1px solid %2; border-radius: 8px; }")
            .arg(theme::css(t.surface), theme::css(t.border));
    });
    auto *layout = new QVBoxLayout(card);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(12);
    auto *heading = new QHBoxLayout;
    auto *iconLabel = new QLabel(card);
    QIcon icon = service.key == QLatin1String("nginx") ? uiicon::brandIcon(uiicon::Brand::Nginx)
        : QIcon(QStringLiteral(":/%1_128.svg").arg(service.key));
    if (icon.isNull())
        icon = uiicon::brandIcon(uiicon::Brand::Docker);
    iconLabel->setPixmap(icon.pixmap(40, 40));
    iconLabel->setFixedSize(40, 40);
    heading->addWidget(iconLabel);
    auto *name = new QLabel(service.key, card);
    name->setTextFormat(Qt::PlainText);
    name->setWordWrap(true);
    auto font = name->font();
    font.setBold(true);
    name->setFont(font);
    heading->addWidget(name, 1);
    layout->addLayout(heading);
    auto *description = new QLabel(card);
    description->setWordWrap(true);
    theme::setTone(description, theme::Tone::Muted);
    i18n::bind(description, [description, value = category(service.key)] { description->setText(categoryText(value)); });
    layout->addWidget(description);
    auto *status = new QLabel(card);
    i18n::bind(status, [status, installed = service.has] { status->setText(installed ? tr("已安装") : tr("未安装")); });
    theme::bindStyle(status, [installed = service.has](const theme::Tokens &t) {
        const auto color = installed ? t.success : t.muted;
        return QStringLiteral("QLabel { border-radius: 9px; padding: 3px 8px; background: %1; color: %2; }")
            .arg(theme::css(theme::mix(t.surface, color, 0.12)), theme::css(color));
    });
    layout->addWidget(status, 0, Qt::AlignLeft);
    auto *action = new QPushButton(card);
    action->setObjectName(QStringLiteral("serviceAction"));
    action->setAutoDefault(false);
    i18n::bind(action, [action, installed = service.has] { action->setText(installed ? tr("配置") : tr("安装")); });
    theme::setVariant(action, service.has ? theme::Variant::Default : theme::Variant::Primary);
    action->setEnabled(m_hasDocker);
    connect(action, &QPushButton::clicked, this, [this, key = service.key] {
        auto *editor = new DockerComposeEditor(m_manager, this);
        editor->setWindowFlag(Qt::Window);
        editor->setAttribute(Qt::WA_DeleteOnClose);
        editor->openService(key);
        editor->show();
    });
    layout->addWidget(action);
    return card;
}
void DockerSoftDialog::applyFilter()
{
    int visible = 0;
    for (int i = 0; i < m_cards->count(); ++i) {
        auto *card = m_cards->itemAt(i)->widget();
        const bool match = (!m_category->currentIndex() || card->property("category").toInt() == m_category->currentData().toInt())
            && card->property("searchText").toString().contains(m_search->text().trimmed(), Qt::CaseInsensitive);
        card->setVisible(match);
        visible += match;
    }
    m_scroll->setVisible(!m_loading && visible > 0);
    m_message->setText(m_loading ? tr("正在加载常用容器信息...")
        : !m_hasDocker ? tr("服务器还没有安装docker容器") : tr("没有匹配的服务"));
    m_message->setVisible(m_loading || !m_hasDocker || !visible);
    m_cards->invalidate();
    m_scroll->widget()->updateGeometry();
}
}
