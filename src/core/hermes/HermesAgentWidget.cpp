// HermesAgentWidget.cpp — see HermesAgentWidget.h for the port map.
// 对应Python: core/hermes/agent_widget.py + core/hermes/config_highlighter.py

#include "widgets/LiveUiText.h"
#include "hermes/HermesAgentWidget.h"

#include "hermes/HermesBackend.h"
#include "hermes/HermesConfigWidget.h"
#include "hermes/HermesHighlighters.h"
#include "util/DesignTokens.h"
#include "util/UiIcons.h"
#include "hermes/HermesStatusWidget.h"
#include "widgets/FlowLayout.h"

#include <QAction>
#include <QMenu>
#include <QResizeEvent>
#include <QScrollArea>
#include <QShortcut>
#include <QToolButton>

#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QStyle>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <initializer_list>
#include <yaml-cpp/yaml.h>

namespace cubeshell {

namespace {

// Profile QVariantMap 的键名。对应Python: profile dict 的字段
const QString kKeyName = QStringLiteral("name");
const QString kKeyLabel = QStringLiteral("label");
const QString kKeyActive = QStringLiteral("active");
const QString kKeyModel = QStringLiteral("model");
const QString kKeyGateway = QStringLiteral("gateway");
const QString kKeyAlias = QStringLiteral("alias");
const QString kKeyDistribution = QStringLiteral("distribution");

// 空值占位符。对应Python: "—"
const QString kEmptyMark = QStringLiteral("—");

// 一次保存请求中待写入的文件。对应Python: ProfileConfigSaver 的 writes 三元组
struct PendingWrite {
    QString path;
    QString content;
    QString label;
};

bool isGatewayRunning(const QVariantMap &profile)
{
    return profile.value(kKeyGateway).toString().compare(
               QLatin1String("running"), Qt::CaseInsensitive) == 0;
}

QString gatewayLabel(const QVariantMap &profile)
{
    return isGatewayRunning(profile) ? HermesStatusWidget::tr("运行中")
                                     : HermesStatusWidget::tr("已停止");
}

} // namespace

// ---------------------------------------------------------------------------
// ProfileItemDelegate
// ---------------------------------------------------------------------------

ProfileItemDelegate::ProfileItemDelegate(QObject *parent)
    : QStyledItemDelegate(parent)
{
}

// 对应Python: ProfileItemDelegate.sizeHint
QSize ProfileItemDelegate::sizeHint(const QStyleOptionViewItem &option,
                                   const QModelIndex &index) const
{
    Q_UNUSED(index);
    return QSize(option.rect.width(), kItemHeight);
}

// 对应Python: ProfileItemDelegate.paint
void ProfileItemDelegate::paint(QPainter *painter,
                                const QStyleOptionViewItem &option,
                                const QModelIndex &index) const
{
    const QVariantMap profile = index.data(kProfileRole).toMap();
    if (profile.isEmpty()) {
        QStyledItemDelegate::paint(painter, option, index);
        return;
    }

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QRect rect = option.rect;
    const bool isActive = profile.value(kKeyActive).toBool();
    const bool isSelected = option.state & QStyle::State_Selected;
    const bool isHovered = option.state & QStyle::State_MouseOver;

    // 每次绘制现取当前主题的色值,不缓存——切主题后重绘即生效
    const theme::Tokens t = theme::tokens();

    // ─── 背景绘制 ───
    QColor bgColor = t.surface;
    if (isSelected)
        bgColor = t.accentSoft;
    else if (isHovered)
        bgColor = t.raised;
    painter->fillRect(rect, bgColor);

    // ─── 活跃标识:左侧主色竖条 ───
    if (isActive) {
        const QRect barRect(rect.left(), rect.top() + 4,
                            kActiveBarWidth, rect.height() - 8);
        painter->fillRect(barRect, t.accent);
    }

    const int x = rect.left() + kPaddingLeft;
    const int y = rect.top() + kPaddingTop + 14;
    const int width = qMax(0, rect.width() - kPaddingLeft - kPaddingRight);
    QFont caption = option.font;
    caption.setPixelSize(theme::fontPx::caption);
    painter->setFont(caption);
    const QColor statusColor = isGatewayRunning(profile) ? t.success : t.muted;
    const auto fm = painter->fontMetrics();
    const QString status = fm.elidedText(gatewayLabel(profile), Qt::ElideRight, width / 3);
    const int dotX = x + width - fm.horizontalAdvance(status) - 12;
    painter->setPen(Qt::NoPen);
    painter->setBrush(statusColor);
    painter->drawEllipse(dotX, y - fm.ascent() / 2 - kStatusDotRadius,
                         kStatusDotRadius * 2, kStatusDotRadius * 2);
    painter->setPen(statusColor);
    painter->drawText(dotX + 12, y, status);

    QFont name = option.font;
    name.setPixelSize(14);
    name.setBold(true);
    painter->setFont(name);
    painter->setPen(t.text);
    painter->drawText(x, y, painter->fontMetrics().elidedText(
        index.data().toString(), Qt::ElideMiddle, qMax(0, dotX - x - 6)));
    caption.setPixelSize(12);
    painter->setFont(caption);
    painter->setPen(t.muted);
    painter->drawText(x, y + 19, painter->fontMetrics().elidedText(
        profile.value(kKeyModel).toString(), Qt::ElideMiddle, width));

    // ─── 底部分隔线 ───
    painter->setPen(QPen(t.border, 0.5));
    painter->drawLine(rect.left() + 8, rect.bottom(),
                      rect.right() - 8, rect.bottom());

    painter->restore();
}

// ---------------------------------------------------------------------------
// ProfileConfigDialog
// ---------------------------------------------------------------------------

ProfileConfigDialog::ProfileConfigDialog(HermesBackend *backend,
                                         const QString &profileName,
                                         const QString &configPath,
                                         const QString &envPath,
                                         QWidget *parent)
    : QDialog(parent)
    , m_backend(backend)
    , m_profileName(profileName)
    , m_configPath(configPath)
    , m_envPath(envPath)
{
    buildUi();
    load();
}

ProfileConfigDialog::~ProfileConfigDialog()
{
    // 后台读写还在跑时不能先析构:等它结束(投递到本对象的排队调用会随
    // QObject 析构一并被丢弃)。
    m_task.waitForFinished();
}

// 对应Python: ProfileConfigDialog._init_ui
void ProfileConfigDialog::buildUi()
{
    setWindowTitle(tr("编辑配置 - %1").arg(m_profileName));
    resize(720, 620);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto *pathLabel = new QLabel(m_configPath, this);
    theme::setTone(pathLabel, theme::Tone::Muted);
    pathLabel->setWordWrap(true);
    pathLabel->setTextFormat(Qt::PlainText);
    pathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(pathLabel);

    const QFont mono = monoFont();

    m_tabs = new QTabWidget(this);
    connect(m_tabs, &QTabWidget::currentChanged, this, [this, pathLabel](int index) {
        pathLabel->setText(index ? m_envPath : m_configPath);
    });

    // config.yaml
    m_yamlEdit = new QPlainTextEdit(m_tabs);
    m_yamlEdit->setFont(mono);
    m_yamlEdit->setTabStopDistance(
        m_yamlEdit->fontMetrics().horizontalAdvance(QLatin1Char(' ')) * 2);
    // 高亮器父对象为 document,随文档一同析构
    new YamlHighlighter(m_yamlEdit->document());
    m_tabs->addTab(m_yamlEdit, QStringLiteral("config.yaml"));

    // .env
    m_envEdit = new QPlainTextEdit(m_tabs);
    m_envEdit->setFont(mono);
    new DotenvHighlighter(m_envEdit->document());
    m_tabs->addTab(m_envEdit, QStringLiteral(".env"));

    root->addWidget(m_tabs);

    m_statusLabel = new QLabel(tr("加载中..."), this);
    theme::setTone(m_statusLabel, theme::Tone::Muted);
    root->addWidget(m_statusLabel);

    // 按钮:保存 / 重新加载 / 关闭
    auto *buttonBox = new QDialogButtonBox(this);
    m_saveBtn = i18n::text(buttonBox->addButton(QString(), QDialogButtonBox::AcceptRole), [] { return tr("保存"); });
    theme::setVariant(m_saveBtn, theme::Variant::Primary);
    m_reloadBtn = i18n::text(buttonBox->addButton(QString(), QDialogButtonBox::ResetRole), [] { return tr("重新加载"); });
    m_closeBtn = i18n::text(buttonBox->addButton(QString(), QDialogButtonBox::RejectRole), [] { return tr("关闭"); });
    for (QPushButton *b : {m_saveBtn, m_reloadBtn, m_closeBtn})
        b->setCursor(Qt::PointingHandCursor);
    connect(m_saveBtn, &QPushButton::clicked,
            this, &ProfileConfigDialog::onSaveClicked);
    connect(m_reloadBtn, &QPushButton::clicked, this, [this] {
        if ((m_yamlEdit->document()->isModified() || m_envEdit->document()->isModified())
            && QMessageBox::question(this, windowTitle(),
                HermesConfigWidget::tr("当前有未保存的修改，重新载入会丢弃它们。继续?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        load();
    });
    connect(m_closeBtn, &QPushButton::clicked, this, &QDialog::reject);
    root->addWidget(buttonBox);
}

void ProfileConfigDialog::reject()
{
    if ((m_yamlEdit->document()->isModified() || m_envEdit->document()->isModified())
        && QMessageBox::question(this, windowTitle(), tr("有未保存的内容，确定关闭吗？"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    QDialog::reject();
}

// 对应Python: _set_editing_enabled
void ProfileConfigDialog::setEditingEnabled(bool enabled)
{
    m_yamlEdit->setReadOnly(!enabled);
    m_envEdit->setReadOnly(!enabled);
    m_saveBtn->setEnabled(enabled);
    m_reloadBtn->setEnabled(enabled);
}

// 使用系统等宽字体，跨平台/高分屏自适应，不再硬编码 15pt 与手动字体族。
QFont ProfileConfigDialog::monoFont()
{
    return QFontDatabase::systemFont(QFontDatabase::FixedFont);
}

// 对应Python: ProfileConfigDialog._load + ProfileConfigLoader.run
void ProfileConfigDialog::load()
{
    if (!m_backend) {
        m_statusLabel->setText(tr("未连接后端"));
        return;
    }
    if (m_busy)
        return;
    m_busy = true;
    setEditingEnabled(false);
    m_statusLabel->setText(tr("加载中..."));

    HermesBackend *backend = m_backend;
    const QString configPath = m_configPath;
    const QString envPath = m_envPath;
    QPointer<ProfileConfigDialog> guard(this);
    m_task = QtConcurrent::run([guard, backend, configPath, envPath]() {
        // 阻塞读取必须在线程池线程上跑(远程模式走 SSH)
        const QString configText = backend->readFile(configPath);
        QString envText;
        // .env 可能不存在,读取失败不应中断整体加载
        if (backend->fileExists(envPath))
            envText = backend->readFile(envPath);
        if (!guard)
            return;
        QMetaObject::invokeMethod(guard, [guard, configText, envText]() {
            if (guard)
                guard->onLoaded(configText, envText);
        }, Qt::QueuedConnection);
    });
}

// 对应Python: _on_loaded
void ProfileConfigDialog::onLoaded(const QString &configText,
                                   const QString &envText)
{
    m_busy = false;
    m_loadedConfig = configText;
    m_loadedEnv = envText;
    m_envExisted = !envText.isEmpty();
    m_yamlEdit->setPlainText(configText);
    m_envEdit->setPlainText(envText);
    setEditingEnabled(true);
    m_statusLabel->setText(configText.isEmpty()
                               ? tr("未找到 config.yaml，保存后将新建")
                               : tr("就绪"));
}

// 对应Python: ProfileConfigDialog._on_save + ProfileConfigSaver.run
void ProfileConfigDialog::onSaveClicked()
{
    if (!m_backend) {
        QMessageBox::warning(this, tr("警告"), tr("未连接后端"));
        return;
    }
    if (m_busy)
        return;

    const QString configText = m_yamlEdit->toPlainText();
    const QString envText = m_envEdit->toPlainText();

    // 收集有改动的文件
    QVector<PendingWrite> writes;
    if (configText != m_loadedConfig) {
        // YAML 语法校验:解析失败拒绝写入,避免写坏配置
        QString yamlError;
        if (!validateYaml(configText, &yamlError)) {
            m_tabs->setCurrentIndex(0);
            QMessageBox::critical(
                this, tr("YAML 语法错误"),
                tr("config.yaml 无法保存，请修正后重试：\n%1").arg(yamlError));
            return;
        }
        writes.append({m_configPath, configText, QStringLiteral("config.yaml")});
    }
    // .env:原本存在或用户填了内容才写,避免为一个空文件平白创建 .env
    if (envText != m_loadedEnv && (!envText.trimmed().isEmpty() || m_envExisted))
        writes.append({m_envPath, envText, QStringLiteral(".env")});

    if (writes.isEmpty()) {
        QMessageBox::information(this, tr("提示"), tr("没有需要保存的改动"));
        return;
    }

    m_busy = true;
    setEditingEnabled(false);
    m_statusLabel->setText(tr("保存中..."));

    HermesBackend *backend = m_backend;
    QPointer<ProfileConfigDialog> guard(this);
    m_task = QtConcurrent::run([guard, backend, writes]() {
        QStringList saved;
        QString error;
        for (const PendingWrite &w : writes) {
            if (!backend->writeFile(w.path, w.content)) {
                error = QObject::tr("写入 %1 失败").arg(w.path);
                break;
            }
            saved.append(w.label);
        }
        if (!guard)
            return;
        QMetaObject::invokeMethod(guard, [guard, saved, error]() {
            if (guard)
                guard->onSaved(saved, error);
        }, Qt::QueuedConnection);
    });
}

// 对应Python: _on_saved / _on_save_error
void ProfileConfigDialog::onSaved(const QStringList &savedLabels,
                                  const QString &error)
{
    m_busy = false;
    setEditingEnabled(true);
    if (!error.isEmpty()) {
        m_statusLabel->setText(tr("保存失败: %1").arg(error));
        QMessageBox::critical(this, tr("错误"), tr("保存失败: %1").arg(error));
        return;
    }
    // 更新基准值,避免重复写入
    m_loadedConfig = m_yamlEdit->toPlainText();
    m_loadedEnv = m_envEdit->toPlainText();
    m_yamlEdit->document()->setModified(false);
    m_envEdit->document()->setModified(false);
    if (!m_loadedEnv.trimmed().isEmpty())
        m_envExisted = true;
    const QString labels = savedLabels.join(QStringLiteral("、"));
    m_statusLabel->setText(tr("已保存: %1").arg(labels));

}

// 对应Python: yaml.safe_load 的语法校验用法
bool ProfileConfigDialog::validateYaml(const QString &text, QString *errorOut)
{
    try {
        YAML::Load(text.toStdString());
    } catch (const YAML::Exception &e) {
        if (errorOut)
            *errorOut = QString::fromUtf8(e.what());
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// HermesAgentWidget
// ---------------------------------------------------------------------------

HermesAgentWidget::HermesAgentWidget(QWidget *parent)
    : QWidget(parent)
{
    buildUi();
}

HermesAgentWidget::~HermesAgentWidget()
{
    for (QFuture<void> &f : m_futures)
        f.waitForFinished();
}

// 对应Python: AgentWidget.set_backend
void HermesAgentWidget::resetScope()
{
    m_profiles.clear();
    m_loadError.clear();
    m_searchInput->clear();
    renderProfileList();
}

void HermesAgentWidget::selectProfile(const QString &name)
{
    if (currentProfileName() == name)
        return;
    const QSignalBlocker block(m_searchInput);
    m_searchInput->clear();
    m_preferredName = name;
    renderProfileList();
}

void HermesAgentWidget::setBackend(HermesBackend *backend)
{
    m_backend = backend;
}

// 线程池投递,顺带回收已完成的 future。
// 对应Python: self._workers.append(worker) + finished 时移除
void HermesAgentWidget::schedule(std::function<void()> job)
{
    for (int i = m_futures.size() - 1; i >= 0; --i) {
        if (m_futures.at(i).isFinished())
            m_futures.removeAt(i);
    }
    m_futures.append(m_backend->run(std::move(job)));
}

// ---------------------------------------------------------------------------
// UI construction
// ---------------------------------------------------------------------------

// 对应Python: AgentWidget._init_ui
void HermesAgentWidget::buildUi()
{
    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(8, 8, 8, 8);
    mainLayout->setSpacing(6);

    m_split = new QSplitter(this);
    m_split->setChildrenCollapsible(false);
    theme::bindStyle(m_split, [](const theme::Tokens &t) {
        return QStringLiteral(
            "QSplitter::handle { margin: 2px; width: 1px; height: 1px; }"
            "QFrame#hermesProfileBrowser, QFrame#hermesProfilePane {"
            " background: %1; border: 1px solid %2; border-radius: 6px; }"
            "QFrame#hermesProfileDetail { background: transparent; border: none; }"
            "QListWidget#hermesProfiles { background: %1; border: none; border-top: 1px solid %2;"
            " border-bottom-left-radius: 6px; border-bottom-right-radius: 6px; padding: 0; margin: 0; }"
            "QListWidget#hermesProfiles::item { border: none; padding: 0; }"
            "QScrollArea { border: none; margin: 0; padding: 0; }"
            "QFrame#hermesProfileRule { background: %2; border: none; }"
            "QLabel#hermesProfileActive { background: %3; border-radius: 4px; padding: 2px 6px; }"
            "QLabel#hermesProfileActive[tone=\"accent\"] { background: %4; }")
            .arg(theme::css(t.surface), theme::css(t.border), theme::css(t.raised), theme::css(t.accentSoft));
    });
    mainLayout->addWidget(m_split);
    auto *left = new QFrame(m_split);
    left->setObjectName("hermesProfileBrowser");
    auto *listLayout = new QVBoxLayout(left);
    listLayout->setContentsMargins(0, 0, 0, 0);
    listLayout->setSpacing(theme::spacing::sm);
    auto *heading = new QHBoxLayout;
    heading->setContentsMargins(12, 8, 12, 0);
    m_count = new QLabel(QStringLiteral("Profiles"), left);
    auto bold = font();
    bold.setBold(true);
    m_count->setFont(bold);
    heading->addWidget(m_count, 1);
    m_btnCreate = i18n::text(new QPushButton(left), [] { return tr("新建 Profile"); });
    m_btnCreate->setIcon(uiicon::icon(uiicon::Icon::Plus, uiicon::Role::Accent));
    connect(m_btnCreate, &QPushButton::clicked, this, &HermesAgentWidget::onCreateClicked);
    heading->addWidget(m_btnCreate);
    listLayout->addLayout(heading);

    auto *searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(12, 0, 12, 2);
    m_searchInput = new QLineEdit(left);
    m_searchInput->setObjectName("hermesProfileSearch");
    m_searchInput->setClearButtonEnabled(true);
    m_searchInput->addAction(uiicon::icon(uiicon::Icon::Search), QLineEdit::LeadingPosition);
    m_btnRefresh = new QPushButton(uiicon::icon(uiicon::Icon::Refresh), {}, left);
    m_btnRefresh->setObjectName("hermesProfileRefresh");
    i18n::bind(m_searchInput, [this] {
        m_searchInput->setPlaceholderText(tr("搜索 Profile..."));
        m_btnRefresh->setToolTip(tr("刷新"));
        m_btnRefresh->setAccessibleName(tr("刷新"));
    });
    connect(m_searchInput, &QLineEdit::textChanged, this, &HermesAgentWidget::onFilterTextChanged);
    connect(m_searchInput, &QLineEdit::returnPressed, this, &HermesAgentWidget::onOpenTerminalClicked);
    connect(m_btnRefresh, &QPushButton::clicked, this, &HermesAgentWidget::refresh);
    searchRow->addWidget(m_searchInput, 1);
    searchRow->addWidget(m_btnRefresh);
    listLayout->addLayout(searchRow);

    m_profileList = new QListWidget(left);
    m_profileList->setObjectName("hermesProfiles");
    m_profileList->setMouseTracking(true);
    m_profileList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_profileList->setItemDelegate(new ProfileItemDelegate(m_profileList));
    connect(m_profileList, &QListWidget::currentItemChanged, this, &HermesAgentWidget::onCurrentItemChanged);
    connect(m_profileList, &QListWidget::itemActivated, this, &HermesAgentWidget::onOpenTerminalClicked);
    listLayout->addWidget(m_profileList, 1);

    auto *scroll = new QScrollArea(m_split);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *right = new QFrame;
    right->setObjectName("hermesProfilePane");
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);

    auto *state = new QVBoxLayout;
    rightLayout->addLayout(state);
    rightLayout->setAlignment(state, Qt::AlignVCenter);
    m_listStateLabel = new QLabel(right);
    m_listStateLabel->setObjectName("hermesAgentStateHint");
    m_listStateLabel->setTextFormat(Qt::PlainText);
    m_listStateLabel->setAlignment(Qt::AlignCenter);
    m_listStateLabel->setWordWrap(true);
    m_listStateLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_listStateLabel->setContentsMargins(4, 6, 4, 6);
    state->addWidget(m_listStateLabel);
    m_deployment = i18n::text(new QPushButton(right), [] {
        return QCoreApplication::translate("HermesPanel", "部署状态");
    });
    connect(m_deployment, &QPushButton::clicked, this, &HermesAgentWidget::deploymentRequested);
    state->addWidget(m_deployment, 0, Qt::AlignHCenter);

    m_detail = new QFrame(right);
    m_detail->setObjectName("hermesProfileDetail");
    auto *detail = new QVBoxLayout(m_detail);
    detail->setContentsMargins(12, 8, 12, 8);
    detail->setSpacing(theme::spacing::sm);
    auto *titleRow = new QHBoxLayout;
    m_lblName = new QLabel(m_detail);
    m_lblName->setObjectName("hermesProfileTitle");
    auto titleFont = bold;
    titleFont.setPixelSize(19);
    m_lblName->setFont(titleFont);
    titleRow->addWidget(m_lblName, 1);
    m_more = new QToolButton(m_detail);
    m_more->setObjectName("hermesProfileMore");
    m_more->setPopupMode(QToolButton::InstantPopup);
    m_more->setToolButtonStyle(Qt::ToolButtonTextOnly);
    auto *menu = new QMenu(m_more);
    m_btnRename = menu->addAction(uiicon::icon(uiicon::Icon::Rename), QString());
    auto *raw = menu->addAction(uiicon::icon(uiicon::Icon::Edit), QString());
    connect(raw, &QAction::triggered, this, &HermesAgentWidget::onEditConfigClicked);
    menu->addSeparator();
    m_btnDelete = menu->addAction(uiicon::icon(uiicon::Icon::Trash, uiicon::Role::Danger), QString());
    connect(m_btnRename, &QAction::triggered, this, &HermesAgentWidget::onRenameClicked);
    connect(m_btnDelete, &QAction::triggered, this, &HermesAgentWidget::onDeleteClicked);
    m_more->setMenu(menu);
    i18n::bind(m_more, [this, raw] {
        raw->setText(HermesConfigWidget::tr("原始配置"));
        m_more->setText(tr("更多操作"));
        m_btnRename->setText(tr("重命名"));
        m_btnDelete->setText(tr("删除"));
    });
    titleRow->addWidget(m_more);
    detail->addLayout(titleRow);
    auto *actions = new FlowLayout(nullptr, 8);
    m_btnOpenTerminal = i18n::text(new QPushButton(m_detail), [] { return tr("在终端中打开"); });
    m_btnOpenTerminal->setObjectName("hermesOpenTerminal");
    theme::setVariant(m_btnOpenTerminal, theme::Variant::Primary);
    m_btnOpenTerminal->setIcon(uiicon::fixedIcon(uiicon::Icon::ExternalLink, Qt::white));
    connect(m_btnOpenTerminal, &QPushButton::clicked, this, &HermesAgentWidget::onOpenTerminalClicked);
    actions->addWidget(m_btnOpenTerminal);
    m_btnEditConfig = i18n::text(new QPushButton(m_detail), [] { return tr("编辑配置"); });
    m_btnEditConfig->setObjectName("hermesEditConfig");
    m_btnEditConfig->setIcon(uiicon::icon(uiicon::Icon::Edit));
    connect(m_btnEditConfig, &QPushButton::clicked, this, &HermesAgentWidget::configurationRequested);
    actions->addWidget(m_btnEditConfig);
    detail->addLayout(actions);

    m_btnSetDefault = i18n::text(new QPushButton(m_detail), [] { return tr("设为默认"); });
    m_btnSetDefault->setObjectName("hermesSetDefault");
    connect(m_btnSetDefault, &QPushButton::clicked, this, &HermesAgentWidget::onSetDefaultClicked);
    m_btnStartGateway = i18n::text(new QPushButton(m_detail), [] { return tr("启动网关"); });
    m_btnStartGateway->setObjectName("hermesStartGateway");
    m_btnStartGateway->setIcon(uiicon::icon(uiicon::Icon::Play, uiicon::Role::Success));
    connect(m_btnStartGateway, &QPushButton::clicked, this, &HermesAgentWidget::onStartGatewayClicked);
    m_btnStopGateway = i18n::text(new QPushButton(m_detail), [] { return tr("停止网关"); });
    m_btnStopGateway->setObjectName("hermesStopGateway");
    m_btnStopGateway->setIcon(uiicon::icon(uiicon::Icon::Stop, uiicon::Role::Danger));
    connect(m_btnStopGateway, &QPushButton::clicked, this, &HermesAgentWidget::onStopGatewayClicked);

    // 标题和常用操作保留自然高度，剩余空间由各信息行均分。
    auto *fields = new QGridLayout;
    fields->setHorizontalSpacing(theme::spacing::sm);
    fields->setVerticalSpacing(1);
    fields->setColumnStretch(1, 1);
    int row = 0;
    auto field = [this, fields, &row](auto translate, std::initializer_list<QPushButton *> buttons = {}) {
        auto *rule = new QFrame(m_detail);
        rule->setObjectName("hermesProfileRule");
        rule->setFixedHeight(1);
        fields->addWidget(rule, row++, 0, 1, 3);
        auto *caption = i18n::text(new QLabel(m_detail), translate);
        theme::setTone(caption, theme::Tone::Muted);
        caption->setWordWrap(true);
        fields->addWidget(caption, row, 0);
        auto *value = new QLabel(m_detail);
        fields->addWidget(value, row, 1, 1, buttons.size() ? 1 : 2);
        for (auto *button : buttons)
            fields->addWidget(button, row, 2, Qt::AlignVCenter);
        // Keep metadata rows at their natural content height. The remaining
        // room belongs to the detail panel's bottom breathing space rather
        // than being distributed across every field.
        ++row;
        return value;
    };
    m_lblModel = field([] { return tr("模型："); });
    m_lblAlias = field([] { return tr("Alias："); });
    m_lblDistribution = field([] { return tr("Distribution："); });
    m_lblActive = field([] { return tr("状态："); }, {m_btnSetDefault});
    m_lblActive->setObjectName("hermesProfileActive");
    m_lblActive->setWordWrap(true);
    fields->setAlignment(m_lblActive, Qt::AlignLeading | Qt::AlignVCenter);
    m_lblGateway = field([] { return tr("网关状态："); }, {m_btnStartGateway, m_btnStopGateway});
    for (auto *label : {m_lblName, m_lblModel, m_lblGateway, m_lblAlias, m_lblDistribution}) {
        label->setTextFormat(Qt::PlainText);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setWordWrap(true);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }
    detail->addLayout(fields);
    detail->addStretch(1);
    rightLayout->addWidget(m_detail, 1);
    scroll->setWidget(right);
    m_split->setSizes({290, 560});
    m_split->setStretchFactor(0, 1);
    m_split->setStretchFactor(1, 1);
    for (auto *b : findChildren<QAbstractButton *>())
        b->setCursor(Qt::PointingHandCursor);
    i18n::bind(this, [this] {
        onCurrentItemChanged(m_profileList->currentItem(), nullptr);
        updateListStateHint();
        m_profileList->viewport()->update();
    });
}

void HermesAgentWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // 并排时为两侧操作按钮和较长的译文留出空间。
    const auto orientation = width() < 720 ? Qt::Vertical : Qt::Horizontal;
    if (m_split->orientation() != orientation) {
        m_split->setOrientation(orientation);
        m_split->setSizes(orientation == Qt::Vertical ? QList<int>{190, 225} : QList<int>{290, 560});
    }
}

// ---------------------------------------------------------------------------
// profile list
// ---------------------------------------------------------------------------

// 对应Python: ProfileWorker._parse_profile_list
QList<QVariantMap> HermesAgentWidget::parseProfileList(const QString &output)
{
    QList<QVariantMap> profiles;
    const QString trimmedOutput = output.trimmed();
    if (trimmedOutput.isEmpty())
        return profiles;

    // v1 可在 ID 前显示包含空格的昵称。命令与路径只使用规范 ID。
    static const QRegularExpression row(
        QStringLiteral(R"(^(◆)?\s*(?:(.+) \(([a-z0-9][a-z0-9_-]{0,63})\)|([a-z0-9][a-z0-9_-]{0,63}))\s+(.+?)\s+(running|stopped)(?:\s+(\S+))?(?:\s+(.+))?$)"));
    static const QRegularExpression ansi(QStringLiteral("\\x1b\\[[0-9;]*m"));
    for (QString line : trimmedOutput.split(QLatin1Char('\n'))) {
        const auto match = row.match(line.remove(ansi).trimmed());
        if (!match.hasMatch())
            continue;
        const QString id = match.captured(3).isEmpty() ? match.captured(4) : match.captured(3);
        const QString label = match.captured(2).isEmpty() ? id
            : QStringLiteral("%1 (%2)").arg(match.captured(2), id);
        profiles.append({{kKeyName, id}, {kKeyLabel, label},
                         {kKeyActive, !match.captured(1).isEmpty()},
                         {kKeyModel, match.captured(5).trimmed()}, {kKeyGateway, match.captured(6)},
                         {kKeyAlias, match.captured(7).isEmpty() ? kEmptyMark : match.captured(7)},
                         {kKeyDistribution, match.captured(8).isEmpty() ? kEmptyMark : match.captured(8)}});
    }
    return profiles;
}

void HermesAgentWidget::setBusy(bool busy, const QString &hint)
{
    m_loading = busy;
    m_btnRefresh->setEnabled(!busy);
    m_btnCreate->setEnabled(!busy);
    updateActionButtons(currentProfile());
    if (busy) {
        m_deployment->hide();
        theme::setTone(m_listStateLabel, theme::Tone::Muted);
        m_listStateLabel->setText(hint.isEmpty() ? tr("加载中...") : hint);
        if (m_profileList->currentItem())
            m_count->setText(m_listStateLabel->text());
    } else {
        updateListStateHint();
    }
}

void HermesAgentWidget::updateListStateHint()
{
    if (m_loading)
        return;
    const int visible = m_profileList->count();
    m_count->setText(QStringLiteral("Profiles  %1").arg(visible));
    m_deployment->setVisible(m_profiles.isEmpty());
    m_listStateLabel->setToolTip(m_loadError);
    theme::setTone(m_listStateLabel, m_loadError.isEmpty() ? theme::Tone::Muted : theme::Tone::Danger);
    m_listStateLabel->setText(!m_loadError.isEmpty() ? m_loadError.section('\n', 0, 0).left(120)
        : m_profiles.isEmpty() ? tr("暂无 Profile") : tr("无匹配结果"));
}

// 对应Python: AgentWidget.refresh + ProfileWorker(parse_profiles=True)
void HermesAgentWidget::refresh()
{
    if (!m_backend || m_loading)
        return;
    setBusy(true, tr("加载中..."));

    HermesBackend *backend = m_backend;
    QPointer<HermesAgentWidget> guard(this);
    schedule([guard, backend]() {
        const HermesBackend::CliResult res = backend->execCliDetailed(
            {QStringLiteral("profile"), QStringLiteral("list")});
        const QList<QVariantMap> profiles = parseProfileList(res.stdoutText);
        if (backend->isRemote() && !profiles.isEmpty())
            backend->hermesHome(); // Resolve the SSH home off the UI thread for the raw editor.
        if (!guard)
            return;
        QMetaObject::invokeMethod(guard, [guard, profiles, res]() {
            if (!guard)
                return;
            guard->m_profiles = res.ok ? profiles : QList<QVariantMap>();
            guard->m_loadError.clear();
            if (!res.ok) {
                guard->m_loadError = res.stderrText.trimmed().isEmpty()
                    ? res.stdoutText.trimmed() : res.stderrText.trimmed();
                if (guard->m_loadError.isEmpty())
                    guard->m_loadError = tr("命令执行失败（退出码 %1）").arg(res.exitCode);
            }
            guard->renderProfileList();
            guard->setBusy(false);
            QStringList names;
            QString active;
            for (const auto &p : std::as_const(guard->m_profiles)) {
                names << p.value(kKeyName).toString();
                if (p.value(kKeyActive).toBool())
                    active = names.last();
            }
            emit guard->profilesLoaded(names, active);
        }, Qt::QueuedConnection);
    });
}

// 对应Python: _render_profile_list
void HermesAgentWidget::renderProfileList()
{
    // 记住当前选中项,刷新后尽量保持选中,避免跳回第一项
    const QString selectedName = m_preferredName.isEmpty() ? currentProfileName() : m_preferredName;
    m_preferredName.clear();
    const QString filter = m_searchInput->text().trimmed();
    m_profileList->clear();
    int target = -1, active = -1;
    for (const auto &profile : std::as_const(m_profiles)) {
        const auto name = profile.value(kKeyName).toString();
        const auto label = profile.value(kKeyLabel).toString();
        const auto model = profile.value(kKeyModel).toString();
        const auto alias = profile.value(kKeyAlias).toString();
        if (!QStringList{label, model, alias}.join(' ').contains(filter, Qt::CaseInsensitive))
            continue;
        auto *item = new QListWidgetItem(label, m_profileList);
        item->setToolTip(Qt::convertFromPlainText(label + "\n" + model));
        item->setData(Qt::UserRole, name);
        item->setData(ProfileItemDelegate::kProfileRole, profile);
        if (name == selectedName)
            target = m_profileList->count() - 1;
        if (profile.value(kKeyActive).toBool())
            active = m_profileList->count() - 1;
    }
    if (m_profileList->count())
        m_profileList->setCurrentRow(target >= 0 ? target : qMax(0, active));
    else
        clearDetail();
    updateListStateHint();
}

// 对应Python: _filter_profiles
void HermesAgentWidget::onFilterTextChanged()
{
    renderProfileList();
}

QVariantMap HermesAgentWidget::currentProfile() const
{
    const QListWidgetItem *item = m_profileList->currentItem();
    if (!item)
        return QVariantMap();
    return item->data(ProfileItemDelegate::kProfileRole).toMap();
}

QString HermesAgentWidget::currentProfileName() const
{
    const QListWidgetItem *item = m_profileList->currentItem();
    if (!item)
        return QString();
    return item->data(Qt::UserRole).toString();
}

// ---------------------------------------------------------------------------
// detail panel
// ---------------------------------------------------------------------------

// 对应Python: _show_profile_detail
void HermesAgentWidget::onCurrentItemChanged(QListWidgetItem *current,
                                             QListWidgetItem *previous)
{
    Q_UNUSED(previous);
    if (!current) {
        clearDetail();
        return;
    }
    const QVariantMap profile =
        current->data(ProfileItemDelegate::kProfileRole).toMap();
    if (profile.isEmpty()) {
        clearDetail();
        return;
    }
    m_lblName->setText(profile.value(kKeyLabel).toString());
    m_lblModel->setText(profile.value(kKeyModel).toString());
    m_lblGateway->setText(gatewayLabel(profile));
    theme::setTone(m_lblGateway, isGatewayRunning(profile) ? theme::Tone::Success : theme::Tone::Muted);
    theme::setTone(m_lblActive, profile.value(kKeyActive).toBool() ? theme::Tone::Accent : theme::Tone::Muted);
    m_lblAlias->setText(profile.value(kKeyAlias, kEmptyMark).toString());
    m_lblDistribution->setText(
        profile.value(kKeyDistribution, kEmptyMark).toString());
    m_lblActive->setText(profile.value(kKeyActive).toBool() ? tr("当前活跃")
                                                            : tr("非活跃"));
    updateActionButtons(profile);
}

// 对应Python: _clear_detail
void HermesAgentWidget::clearDetail()
{
    m_lblName->setText(kEmptyMark);
    m_lblModel->setText(kEmptyMark);
    m_lblGateway->setText(kEmptyMark);
    m_lblAlias->setText(kEmptyMark);
    m_lblDistribution->setText(kEmptyMark);
    m_lblActive->setText(kEmptyMark);
    updateActionButtons(QVariantMap());
}

void HermesAgentWidget::updateActionButtons(const QVariantMap &profile)
{
    const bool selected = !profile.isEmpty();
    const bool ready = selected && !m_loading;
    const bool running = isGatewayRunning(profile);
    const bool active = profile.value(kKeyActive).toBool();
    m_listStateLabel->setVisible(!selected);
    m_detail->setVisible(selected);
    m_more->setEnabled(ready);
    m_btnRename->setEnabled(ready);
    m_btnDelete->setEnabled(ready && !active && !running && profile.value(kKeyName) != "default");
    // CLI chat 独立于消息网关。
#ifdef CUBESHELL_WITH_LOCALPTY
    m_btnOpenTerminal->setEnabled(ready);
#else
    m_btnOpenTerminal->setEnabled(ready && m_backend && m_backend->isRemote());
#endif
    m_btnEditConfig->setEnabled(ready);
    m_btnSetDefault->setVisible(!active);
    m_btnSetDefault->setEnabled(ready && !active);
    m_btnStartGateway->setVisible(!running);
    m_btnStartGateway->setEnabled(ready && !running);
    m_btnStopGateway->setVisible(running);
    m_btnStopGateway->setEnabled(ready && running);
}

// ---------------------------------------------------------------------------
// actions
// ---------------------------------------------------------------------------

// 对应Python: _run_command(命令完成后统一刷新列表)
void HermesAgentWidget::runCommand(const QStringList &args)
{
    if (!m_backend || m_loading)
        return;
    setBusy(true, tr("执行中..."));
    HermesBackend *backend = m_backend;
    QPointer<HermesAgentWidget> guard(this);
    schedule([guard, backend, args]() {
        const HermesBackend::CliResult res = backend->execCliDetailed(args);
        if (!guard)
            return;
        QMetaObject::invokeMethod(guard, [guard, res, args]() {
            if (!guard)
                return;
            guard->setBusy(false);
            if (!res.ok) {
                const QString err = !res.stderrText.trimmed().isEmpty()
                                        ? res.stderrText.trimmed()
                                        : (!res.stdoutText.trimmed().isEmpty()
                                               ? res.stdoutText.trimmed()
                                               : tr("命令执行失败（退出码 %1）").arg(res.exitCode));
                guard->showError(err);
            } else if (args.value(0) == "profile" && (args.value(1) == "create" || args.value(1) == "rename")) {
                const QSignalBlocker blocker(guard->m_searchInput);
                guard->m_searchInput->clear();
                guard->m_preferredName = args.value(1) == "create" ? args.value(2).toLower()
                    : args.value(2) == "default" ? args.value(2) : args.value(3).toLower();
            }
            guard->refresh();
        }, Qt::QueuedConnection);
    });
}

// 对应Python: _on_error
void HermesAgentWidget::showError(const QString &message)
{
    QMessageBox::warning(this, tr("错误"), message);
}

// 对应Python: _open_in_terminal
void HermesAgentWidget::onOpenTerminalClicked()
{
    const QString profileName = currentProfileName();
    if (profileName.isEmpty())
        return;
    if (m_btnOpenTerminal->isEnabled())
        emit openTerminalRequested(profileName);
}

// 对应Python: _set_as_default
void HermesAgentWidget::onSetDefaultClicked()
{
    const QString profileName = currentProfileName();
    if (profileName.isEmpty())
        return;
    runCommand({QStringLiteral("profile"), QStringLiteral("use"), profileName});
}

// 对应Python: _create_profile(克隆当前 Profile)
void HermesAgentWidget::onCreateClicked()
{
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, tr("新建 Profile"), tr("输入 Profile 名称:"),
        QLineEdit::Normal, QString(), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    const auto source = currentProfileName();
    QStringList args{"profile", "create", name};
    if (source.isEmpty())
        args << "--clone";
    else
        args << "--clone-from" << source;
    runCommand(args);
}

// 对应Python: _delete_profile
void HermesAgentWidget::onDeleteClicked()
{
    const QString profileName = currentProfileName();
    if (profileName.isEmpty())
        return;
    const QVariantMap profile = currentProfile();

    // 默认(活跃)Profile 不允许删除,避免删掉当前正在使用的配置
    if (profile.value(kKeyActive).toBool()) {
        QMessageBox::warning(
            this, tr("无法删除"),
            tr("「%1」是当前默认 Profile，请先切换到其他 Profile 再删除。")
                .arg(profileName));
        return;
    }
    // 网关运行中先停止再删,避免残留进程
    if (isGatewayRunning(profile)) {
        QMessageBox::warning(
            this, tr("无法删除"),
            tr("「%1」的网关正在运行，请先停止网关再删除。").arg(profileName));
        return;
    }
    if (QMessageBox::question(
            this, tr("确认删除"),
            tr("确定要删除 Profile「%1」吗？此操作不可撤销。").arg(profileName),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
        != QMessageBox::Yes)
        return;
    runCommand({QStringLiteral("profile"), QStringLiteral("delete"),
                profileName, QStringLiteral("-y")});
}

// 对应Python: _rename_profile
void HermesAgentWidget::onRenameClicked()
{
    const QString oldName = currentProfileName();
    if (oldName.isEmpty())
        return;
    bool ok = false;
    const QString newName = QInputDialog::getText(
        this, tr("重命名 Profile"), tr("新名称:"),
        QLineEdit::Normal, oldName, &ok).trimmed();
    if (!ok || newName.isEmpty() || newName == oldName)
        return;
    runCommand({QStringLiteral("profile"), QStringLiteral("rename"), oldName,
                newName});
}

// 对应Python: _edit_config(关闭对话框后刷新,配置可能改变模型等展示字段)
void HermesAgentWidget::onEditConfigClicked()
{
    const QString profileName = currentProfileName();
    if (profileName.isEmpty() || !m_backend)
        return;
    const QString hermesHome = m_backend->hermesHome();
    if (hermesHome.isEmpty()) {
        showError(tr("无法定位 Hermes 主目录"));
        return;
    }
    const QString profileDir = HermesBackend::profileDirectory(hermesHome, profileName);
    ProfileConfigDialog dialog(m_backend, profileName,
                               profileDir + QStringLiteral("/config.yaml"),
                               profileDir + QStringLiteral("/.env"), this);
    dialog.exec();
    refresh();
}

// 对应Python: _start_gateway
void HermesAgentWidget::onStartGatewayClicked()
{
    const QString profileName = currentProfileName();
    if (profileName.isEmpty())
        return;
    runCommand({QStringLiteral("-p"), profileName, QStringLiteral("gateway"),
                QStringLiteral("start")});
}

// 对应Python: _stop_gateway
void HermesAgentWidget::onStopGatewayClicked()
{
    const QString profileName = currentProfileName();
    if (profileName.isEmpty())
        return;
    runCommand({QStringLiteral("-p"), profileName, QStringLiteral("gateway"),
                QStringLiteral("stop")});
}

} // namespace cubeshell

