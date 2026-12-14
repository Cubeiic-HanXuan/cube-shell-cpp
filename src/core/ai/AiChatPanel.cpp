// AiChatPanel.cpp — 面板交互、模式选择及自适应输入区布局。
// 会话记录与任务调度均在面板外，切换会话只重新绑定模型，不搬运或重建业务状态。

#include "AiChatPanel.h"
#include "AiConversationView.h"
#include "AiPreferences.h"
#include "util/DesignTokens.h"
#include "widgets/ConversationWidgets.h"
#ifdef CUBESHELL_WITH_VOICE
#include "VoiceInput.h"
#endif

#include <QAbstractTextDocumentLayout>
#include <utility>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListView>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextLayout>
#include <QToolButton>
#include <QVBoxLayout>

namespace cubeshell {
namespace {
// 自绘模式弹出项，为当前项保留勾选标记和完整文本宽度，避免原生样式压缩中文标签。
class ChatModeDelegate final : public QStyledItemDelegate {
public:
    explicit ChatModeDelegate(QComboBox *combo) : QStyledItemDelegate(combo->view()), m_combo(combo) {}
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        auto opt = option; initStyleOption(&opt, index);
        return QSize(opt.fontMetrics.horizontalAdvance(opt.text) + 44, qMax(36, opt.fontMetrics.height() + 16));
    }
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        auto opt = option; initStyleOption(&opt, index);
        const bool current = index.row() == m_combo->currentIndex();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->fillRect(opt.rect, opt.palette.brush(QPalette::Base));
        if (current || (opt.state & (QStyle::State_Selected | QStyle::State_MouseOver))) {
            painter->setPen(Qt::NoPen); painter->setBrush(opt.palette.brush(QPalette::Highlight));
            painter->drawRoundedRect(opt.rect, 5, 5);
        }
        painter->setFont(opt.font); painter->setPen(opt.palette.color(QPalette::Text));
        painter->drawText(opt.rect.adjusted(10, 0, -30, 0), Qt::AlignLeft | Qt::AlignVCenter, opt.text);
        if (current)
            sessionui::icon(sessionui::Glyph::Check, opt.palette.color(QPalette::Link)).paint(painter,
                QRect(opt.rect.right() - 23, opt.rect.center().y() - 7, 14, 14));
        painter->restore();
    }
private:
    QComboBox *m_combo;
};
} // namespace

AiChatPanel::AiChatPanel(QWidget *parent) : QWidget(parent)
{
    setMinimumWidth(300);
    auto *layout = new QVBoxLayout(this); layout->setContentsMargins(0, 0, 0, 0); layout->setSpacing(0);
    auto *header = new QWidget(this);
    auto *headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(theme::spacing::md, 10, theme::spacing::md, 10);
    headerLayout->setSpacing(3);
    m_statusLabel = new QLabel(header); m_statusLabel->setTextFormat(Qt::PlainText);
    auto headingFont = m_statusLabel->font(); headingFont.setBold(true); m_statusLabel->setFont(headingFont);
    headerLayout->addWidget(m_statusLabel);
    m_modelLabel = new sessionui::ElidedLabel({}, header); headerLayout->addWidget(m_modelLabel);
    layout->addWidget(header);
    m_notice = new QLabel(this); m_notice->setTextFormat(Qt::PlainText); m_notice->setWordWrap(true);
    m_notice->setMargin(10); m_notice->hide(); layout->addWidget(m_notice);
    m_view = new AiConversationView(this); layout->addWidget(m_view, 1);

    auto *composer = new QWidget(this);
    auto *composerLayout = new QVBoxLayout(composer);
    composerLayout->setContentsMargins(theme::spacing::md, theme::spacing::xs,
                                       theme::spacing::md, theme::spacing::md);
    auto *inputFrame = m_inputFrame = new QFrame(composer);
    inputFrame->setObjectName(QStringLiteral("aiInputFrame"));
    inputFrame->setProperty("inputFocused", false);
    inputFrame->installEventFilter(this);
    auto *inputLayout = new QVBoxLayout(inputFrame);
    inputLayout->setContentsMargins(14, 12, 12, 6); inputLayout->setSpacing(4);
    m_inputEdit = new QPlainTextEdit(inputFrame);
    m_inputEdit->setObjectName(QStringLiteral("aiInput"));
    m_inputEdit->setFrameShape(QFrame::NoFrame);
    m_inputEdit->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    m_inputEdit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_inputEdit->document()->setDocumentMargin(2);
    m_inputEdit->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_inputEdit->setFixedHeight(70);
    m_inputEdit->installEventFilter(this); inputLayout->addWidget(m_inputEdit);
    auto *toolbar = new QHBoxLayout; toolbar->setSpacing(8);
    m_modeCombo = new QComboBox(inputFrame); m_modeCombo->setObjectName(QStringLiteral("aiChatMode"));
    m_modeCombo->addItem(QString(), int(ChatMode::SshAgent));
    m_modeCombo->addItem(QString(), int(ChatMode::PlainChat));
    m_modeCombo->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_modeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_modeCombo->setCursor(Qt::PointingHandCursor);
    auto *modeView = new QListView;
    modeView->setObjectName(QStringLiteral("aiChatModePopup"));
    modeView->setSpacing(2);
    modeView->setTextElideMode(Qt::ElideNone);
    modeView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_modeCombo->setView(modeView);
    m_modeCombo->setItemDelegate(new ChatModeDelegate(m_modeCombo));
    connect(m_modeCombo, &QComboBox::currentIndexChanged, this, [this] { refreshModelLabel(); emit chatModeChanged(chatMode()); });
    const auto colors = sessionui::colors(palette());
    m_clearBtn = sessionui::iconButton(sessionui::Glyph::Refresh, QString(), colors, inputFrame);
    m_clearBtn->setObjectName(QStringLiteral("aiClear")); toolbar->addWidget(m_clearBtn);
    connect(m_clearBtn, &QToolButton::clicked, this, &AiChatPanel::clearRequested);
    toolbar->addStretch(1);
    toolbar->addWidget(m_modeCombo);
#ifdef CUBESHELL_WITH_VOICE
    m_micBtn = sessionui::iconButton(sessionui::Glyph::Microphone, QString(), colors, inputFrame);
    m_micBtn->setObjectName(QStringLiteral("aiMic")); m_micBtn->setCheckable(true);
    toolbar->addWidget(m_micBtn);
    m_voiceInput = new VoiceInput(this);
    connect(m_micBtn, &QToolButton::clicked, m_voiceInput, &VoiceInput::toggleRecording);
    connect(m_voiceInput, &VoiceInput::stateChanged, this, [this](VoiceInput::State state) {
        m_micBtn->setChecked(state == VoiceInput::State::Recording);
        m_micBtn->setEnabled(state == VoiceInput::State::Idle || state == VoiceInput::State::Recording);
        updateInputPlaceholder();
    });
    const auto insertVoice = [this](const QString &text) {
        if (text.trimmed().isEmpty()) return;
        m_inputEdit->setPlainText(text); auto cursor = m_inputEdit->textCursor(); cursor.movePosition(QTextCursor::End); m_inputEdit->setTextCursor(cursor);
    };
    connect(m_voiceInput, &VoiceInput::partialTextRecognized, this, insertVoice);
    connect(m_voiceInput, &VoiceInput::textRecognized, this, [this, insertVoice](const QString &text) {
        insertVoice(text); m_inputEdit->setFocus();
    });
    connect(m_voiceInput, &VoiceInput::errorOccurred, this, [this](const QString &message) {
        // 权限/配置预检可能在 Idle 状态直接失败，不一定触发 stateChanged，需主动复位按钮。
        m_micBtn->setChecked(false);
        showNotice([message] { return message; });
    });
#endif
    m_sendBtn = new QPushButton(inputFrame); m_sendBtn->setObjectName(QStringLiteral("aiSend"));
    m_sendBtn->setCursor(Qt::PointingHandCursor); m_sendBtn->setAutoDefault(false);
    toolbar->addWidget(m_sendBtn);
    connect(m_sendBtn, &QPushButton::clicked, this, &AiChatPanel::onSend);
    m_stopBtn = new QPushButton(inputFrame); m_stopBtn->setObjectName(QStringLiteral("aiStop"));
    m_stopBtn->setCursor(Qt::PointingHandCursor); m_stopBtn->setAutoDefault(false);
    m_stopBtn->hide(); toolbar->addWidget(m_stopBtn);
    connect(m_stopBtn, &QPushButton::clicked, this, &AiChatPanel::stopRequested);
    inputLayout->addLayout(toolbar); composerLayout->addWidget(inputFrame); layout->addWidget(composer);

    // 文本变化与文档折行可能连续触发布局信号；延迟到下一轮统一测量，避免递归调整高度。
    m_composerTimer.setSingleShot(true);
    connect(&m_composerTimer, &QTimer::timeout, this, &AiChatPanel::updateComposerMetrics);
    connect(m_inputEdit, &QPlainTextEdit::textChanged, this, [this] {
        updateSendButton(); m_composerTimer.start(0);
    });
    connect(m_inputEdit->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
            this, [this] { m_composerTimer.start(0); });
#ifdef CUBESHELL_WITH_VOICE
    connect(m_micBtn, &QToolButton::toggled, this, &AiChatPanel::applyTheme);
#endif
    retranslate(); applyTheme(); updateSendButton();
    theme::onThemeChanged(this, [this]() { applyTheme(); });
    m_composerTimer.start(0);
}

AiChatPanel::ChatMode AiChatPanel::chatMode() const { return static_cast<ChatMode>(m_modeCombo->currentData().toInt()); }

// 先切断旧模型对面板的通知；各会话的数据仍由其自身持有，滚动恢复交给视图处理。
// 新模型销毁时只复位面板忙碌态，QPointer 自动清空，避免保留悬空会话引用。
void AiChatPanel::setConversationModel(AiConversationModel *model)
{
    if (m_model == model) return;
    if (m_model) disconnect(m_model, nullptr, this, nullptr);
    m_model = model; m_view->setModel(model);
    if (model) {
        connect(model, &AiConversationModel::changed, this, [this] { setBusy(m_model && m_model->isBusy()); });
        connect(model, &QObject::destroyed, this, [this] { setBusy(false); });
    }
    setBusy(model && model->isBusy());
    m_notice->hide();
}

void AiChatPanel::setBusy(bool busy)
{
    m_busy = busy;
    m_sendBtn->setVisible(!busy);
    m_stopBtn->setVisible(busy); m_clearBtn->setEnabled(!busy);
    updateSendButton();
    // 忙碌期间仍可编辑下一条问题；实际提交由 onSend 的忙碌检查阻止。
}

void AiChatPanel::showNotice(std::function<QString()> text)
{
    m_noticeText = std::move(text);
    m_notice->setText(m_noticeText());
    m_notice->setVisible(!m_notice->text().isEmpty());
}

void AiChatPanel::setStatus(bool connected, const QString &host, const QString &osInfo)
{
    m_connected = connected;
    m_host = host;
    m_statusLabel->setText(chatMode() == ChatMode::PlainChat ? tr("普通聊天")
        : connected ? tr("已连接 · %1").arg(host) : tr("未连接 SSH"));
    m_statusLabel->setToolTip(osInfo);
}

void AiChatPanel::refreshModelLabel()
{
    const auto prefs = AiPreferences::load();
    const QString text = tr("%1 · %2").arg(prefs.model, chatMode() == ChatMode::SshAgent ? tr("SSH 代理") : tr("普通聊天"));
    m_modelLabel->setText(text); m_modelLabel->setToolTip(text);
}

void AiChatPanel::onSend()
{
    if (m_busy) return;
    const auto text = m_inputEdit->toPlainText().trimmed();
    if (text.isEmpty()) return;
    m_notice->hide(); m_inputEdit->clear(); emit userMessageSent(text);
}

bool AiChatPanel::eventFilter(QObject *object, QEvent *event)
{
    // 样式表依赖动态属性，改变焦点属性后需重新 polish，边框颜色才能立即更新。
    if (object == m_inputEdit && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)) {
        m_inputFrame->setProperty("inputFocused", event->type() == QEvent::FocusIn);
        m_inputFrame->style()->unpolish(m_inputFrame);
        m_inputFrame->style()->polish(m_inputFrame);
        m_inputFrame->update();
    }
    if (object == m_inputFrame && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest))
        m_composerTimer.start(0);
    if (object == m_inputFrame && event->type() == QEvent::MouseButtonPress)
        m_inputEdit->setFocus(Qt::MouseFocusReason);
    if (object == m_inputEdit && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && !(key->modifiers() & Qt::ShiftModifier)) {
            onSend(); return true;
        }
    }
    return QWidget::eventFilter(object, event);
}

void AiChatPanel::applyTheme()
{
    const theme::Tokens t = theme::tokens(palette());
    const auto c = sessionui::colors(palette());
    using theme::css;
    const QColor sendFill = t.dark ? theme::mix(t.accent, QColor(0, 0, 0), 0.28) : t.accent;
    const QColor sendHover = t.dark ? theme::mix(t.accent, QColor(0, 0, 0), 0.18)
                                    : theme::mix(t.accent, QColor(255, 255, 255), 0.12);
    const QColor sendPressed = theme::mix(t.accent, QColor(0, 0, 0), t.dark ? 0.38 : 0.20);

    theme::setTone(m_modelLabel, theme::Tone::Muted);
    m_notice->setStyleSheet(QStringLiteral("color:%1; background:%2;").arg(css(t.danger), css(t.raised)));
    m_inputFrame->setStyleSheet(QStringLiteral(
        "QFrame#aiInputFrame { background:%1; border:1px solid %2; border-radius:%3px; }"
        "QFrame#aiInputFrame[inputFocused=\"true\"] { border-color:%4; }")
        .arg(css(t.raised), css(t.border)).arg(theme::radius::lg).arg(css(t.accent)));
    m_inputEdit->setStyleSheet(QStringLiteral(
        "QPlainTextEdit#aiInput { border:0; padding:0; background:transparent; color:%1; selection-background-color:%2; }")
        .arg(css(t.text), css(t.accent)));
    auto inputPalette = m_inputEdit->palette();
    inputPalette.setColor(QPalette::PlaceholderText, t.muted);
    m_inputEdit->setPalette(inputPalette);
    m_modeCombo->setStyleSheet(QStringLiteral(
        "QComboBox#aiChatMode { background:%1; color:%2; border:1px solid %3; border-radius:%4px;"
        " min-width:0; min-height:0; padding:2px 10px; combobox-popup:0; }"
        "QComboBox#aiChatMode:hover { background:%5; border-color:%6; }"
        "QComboBox#aiChatMode:focus, QComboBox#aiChatMode:on { border-color:%7; }"
        "QComboBox#aiChatMode:on { background:%5; }"
        "QComboBox#aiChatMode::drop-down { subcontrol-origin:padding; subcontrol-position:top right;"
        " border:0; margin:0; width:24px; }"
        "QComboBox#aiChatMode::down-arrow { width:14px; height:14px; }")
        .arg(css(t.surface), css(t.text), css(t.border)).arg(theme::radius::md)
        .arg(css(t.accentSoft), css(t.muted), css(t.accent)));
    m_modeCombo->view()->setStyleSheet(QStringLiteral(
        "QListView { background:%1; color:%2; border:1px solid %3; border-radius:%4px;"
        " padding:4px; outline:0; }")
        .arg(css(t.surface), css(t.text), css(t.border)).arg(theme::radius::md));
    auto popupPalette = m_modeCombo->view()->palette();
    popupPalette.setColor(QPalette::Base, t.surface);
    popupPalette.setColor(QPalette::Text, t.text);
    popupPalette.setColor(QPalette::Highlight, t.accentSoft);
    popupPalette.setColor(QPalette::HighlightedText, t.text);
    m_modeCombo->view()->setPalette(popupPalette);
    sessionui::styleIconButton(m_clearBtn, c);
#ifdef CUBESHELL_WITH_VOICE
    sessionui::styleIconButton(m_micBtn, c);
    m_micBtn->setIcon(sessionui::icon(sessionui::Glyph::Microphone, m_micBtn->isChecked() ? t.danger : t.muted));
#endif
    // 发送按钮：启用态走主色实心，禁用态降为柔和表面底+淡描边，明确区分可发送/不可发送态。
    m_sendBtn->setStyleSheet(QStringLiteral(
        "QPushButton { background:%1; border:1px solid %1; border-radius:%2px; padding:0; min-width:0; min-height:0; }"
        "QPushButton:hover { background:%3; border-color:%3; }"
        "QPushButton:pressed { background:%4; border-color:%4; }"
        "QPushButton:focus { border-color:%5; }"
        "QPushButton:disabled { background:%6; border-color:%7; }")
        .arg(css(sendFill)).arg(theme::radius::md)
        .arg(css(sendHover), css(sendPressed), css(t.accent), css(t.surface), css(t.border)));
    m_stopBtn->setStyleSheet(QStringLiteral(
        "QPushButton { background:%1; border:1px solid %2; border-radius:%3px; padding:0; min-width:0; min-height:0; }"
        "QPushButton:hover { border-color:%4; }"
        "QPushButton:pressed { background:%5; }"
        "QPushButton:focus { border-color:%4; }")
        .arg(css(theme::mix(t.surface, t.danger, 0.14)), css(theme::mix(t.border, t.danger, 0.45)))
        .arg(theme::radius::md)
        .arg(css(t.danger), css(t.raised)));
    m_sendBtn->setIcon(sessionui::icon(sessionui::Glyph::Send, m_sendBtn->isEnabled() ? t.onFill : t.disabled));
    m_stopBtn->setIcon(sessionui::icon(sessionui::Glyph::Stop, t.danger));
    m_composerTimer.start(0);
}

void AiChatPanel::updateSendButton()
{
    const bool enabled = !m_busy && !m_inputEdit->toPlainText().trimmed().isEmpty();
    m_sendBtn->setEnabled(enabled);
    const theme::Tokens t = theme::tokens(palette());
    m_sendBtn->setIcon(sessionui::icon(sessionui::Glyph::Send, enabled ? t.onFill : t.disabled));
}

void AiChatPanel::updateComposerMetrics()
{
    const int lineHeight = m_inputEdit->fontMetrics().lineSpacing();
    const int actionSide = qMax(32, fontMetrics().height() + 8);
    const int toolSide = qMax(26, fontMetrics().height() + 6);
    const int iconSide = qBound(16, fontMetrics().height(), 22);
    m_sendBtn->setFixedSize(actionSide, actionSide);
    m_stopBtn->setFixedSize(actionSide, actionSide);
    m_sendBtn->setIconSize(QSize(iconSide, iconSide)); m_stopBtn->setIconSize(QSize(iconSide, iconSide));
    m_clearBtn->setFixedSize(toolSide, toolSide); m_clearBtn->setIconSize(QSize(iconSide, iconSide));
#ifdef CUBESHELL_WITH_VOICE
    m_micBtn->setFixedSize(toolSide, toolSide); m_micBtn->setIconSize(QSize(iconSide, iconSide));
#endif
    // 弹出列表可能保留主题切换前的字体，需与模式按钮同步更新后再读取 sizeHint。
    m_modeCombo->setFont(font());
    m_modeCombo->view()->setFont(font());
    // 让当前样式计算内边距和下拉箭头占位，不用固定宽度挤压模式名称。
    m_modeCombo->setFixedSize(m_modeCombo->sizeHint().expandedTo(QSize(0, toolSide)));
    m_modeCombo->view()->setMinimumWidth(qMax(160, m_modeCombo->sizeHint().width()));
    const auto composerMargins = m_inputFrame->parentWidget()->layout()->contentsMargins();
    setMinimumWidth(qMax(300, m_inputFrame->minimumSizeHint().width() + composerMargins.left() + composerMargins.right()));

    // 空闲输入区保持紧凑，只因折行/粘贴内容增长，不因父布局有剩余空间而撑高。
    // 上限同时考虑七行文字与面板高度占比，超长输入在编辑器内部滚动。
    const int minimum = 2 * lineHeight + 4;
    const int maximum = qMax(minimum, qMin(7 * lineHeight + 4, int(height() * .36) - actionSide - 48));
    int preferred = qBound(minimum, m_inputFrame->width() / 5, 4 * lineHeight + 4);
    const int placeholderHeight = m_inputEdit->fontMetrics().boundingRect(
        QRect(0, 0, qMax(40, m_inputEdit->viewport()->width() - 4), 10000),
        Qt::TextWordWrap, m_inputEdit->placeholderText()).height() + 4;
    preferred = qMin(maximum, qMax(preferred, placeholderHeight));
    // QTextBlock 是逻辑段落，实际显示行数需读取 layout；超过八行后无需继续遍历长输入。
    int lines = 0;
    for (auto block = m_inputEdit->document()->begin(); block.isValid() && lines < 8; block = block.next())
        lines += qMax(1, block.layout() ? block.layout()->lineCount() : 1);
    const int desired = qBound(preferred, lines * lineHeight + 4, maximum);
    if (m_inputEdit->height() != desired) m_inputEdit->setFixedHeight(desired);
}

void AiChatPanel::updateInputPlaceholder()
{
#ifdef CUBESHELL_WITH_VOICE
    switch (m_voiceInput->state()) {
    case VoiceInput::State::RequestingPermission: m_inputEdit->setPlaceholderText(tr("正在请求麦克风权限…")); break;
    case VoiceInput::State::Recording: m_inputEdit->setPlaceholderText(tr("正在听…")); break;
    case VoiceInput::State::Processing: m_inputEdit->setPlaceholderText(tr("正在识别语音…")); break;
    case VoiceInput::State::Idle: m_inputEdit->setPlaceholderText(tr("描述你的运维需求…\nEnter 发送，Shift+Enter 换行")); break;
    }
#else
    m_inputEdit->setPlaceholderText(tr("描述你的运维需求…\nEnter 发送，Shift+Enter 换行"));
#endif
}

void AiChatPanel::retranslate()
{
    if (m_noticeText && !m_notice->isHidden())
        m_notice->setText(m_noticeText());
    m_modeCombo->setItemText(0, tr("SSH 代理"));
    m_modeCombo->setItemText(1, tr("普通聊天"));
    m_inputEdit->setToolTip(tr("Enter 发送 · Shift+Enter 换行"));
    m_modeCombo->setToolTip(tr("对话模式"));
    m_modeCombo->setAccessibleName(tr("对话模式"));
    m_sendBtn->setToolTip(tr("发送 (Enter)"));
    m_sendBtn->setAccessibleName(tr("发送"));
    m_stopBtn->setToolTip(tr("停止当前任务"));
    m_stopBtn->setAccessibleName(tr("停止当前任务"));
    m_clearBtn->setToolTip(tr("清空当前对话"));
    m_clearBtn->setAccessibleName(m_clearBtn->toolTip());
#ifdef CUBESHELL_WITH_VOICE
    m_micBtn->setToolTip(tr("开始或停止语音输入；配置入口：设置 → AI 设置 → 语音识别"));
    m_micBtn->setAccessibleName(m_micBtn->toolTip());
#endif
    updateInputPlaceholder();
    setStatus(m_connected, m_host, m_statusLabel->toolTip());
    refreshModelLabel();
    m_composerTimer.start(0);
}

void AiChatPanel::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::LanguageChange) retranslate();
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange) applyTheme();
    if (event->type() == QEvent::FontChange || event->type() == QEvent::ApplicationFontChange)
        m_composerTimer.start(0);
}

void AiChatPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    m_composerTimer.start(0);
}
} // namespace cubeshell
