// DockerDaemonConfigDialog.cpp — see DockerDaemonConfigDialog.h.
// 对应Python: core/docker/docker_compose_editor.py:530-589 (DockerDaemonConfigDialog)

#include "DockerDaemonConfigDialog.h"
#include "CodeEditor.h"

#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "docker/DockerManager.h"
#include "util/DesignTokens.h"

namespace cubeshell {

DockerDaemonConfigDialog::DockerDaemonConfigDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Docker守护进程配置"));
    setMinimumWidth(600);
    setMinimumHeight(400);

    auto *layout = new QVBoxLayout(this);

    m_editor = new CodeEditor(this);
    m_editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_editor->setPlaceholderText(tr("请输入daemon.json的配置内容..."));
    m_editor->setPlainText(DockerManager::defaultDaemonJson());

    m_errorLabel = new QLabel(this);
    m_errorLabel->setObjectName(QStringLiteral("daemonConfigStatus"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setVisible(false);

    connect(m_editor, &QPlainTextEdit::textChanged, this, [this]() {
        if (m_errorLabel->isVisible())
            m_errorLabel->setVisible(false);
    });

    auto *buttonBox = new QDialogButtonBox(this);
    auto *validateButton = buttonBox->addButton(tr("验证配置"), QDialogButtonBox::ActionRole);
    auto *applyButton = buttonBox->addButton(tr("应用配置"), QDialogButtonBox::AcceptRole);
    buttonBox->addButton(tr("取消"), QDialogButtonBox::RejectRole);
    theme::setVariant(applyButton, theme::Variant::Primary);

    connect(validateButton, &QPushButton::clicked,
            this, &DockerDaemonConfigDialog::validateConfig);
    connect(buttonBox, &QDialogButtonBox::accepted, this, &DockerDaemonConfigDialog::accept);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &DockerDaemonConfigDialog::reject);

    layout->addWidget(new QLabel(tr("Docker守护进程配置 (daemon.json):"), this));
    layout->addWidget(m_editor, 1);
    layout->addWidget(m_errorLabel);
    layout->addWidget(buttonBox);
}

void DockerDaemonConfigDialog::accept()
{
    // 关闭前先校验 JSON：非法时原地保留全部用户输入并给出行内提示，避免关闭后丢失编辑。
    QString error;
    if (!DockerManager::validateDaemonJson(m_editor->toPlainText(), &error)) {
        theme::setTone(m_errorLabel, theme::Tone::Danger);
        m_errorLabel->setText(tr("配置格式错误：%1").arg(error));
        m_errorLabel->setVisible(true);
        m_editor->setFocus();
        return;
    }
    QDialog::accept();
}

void DockerDaemonConfigDialog::validateConfig()
{
    QString error;
    if (DockerManager::validateDaemonJson(m_editor->toPlainText(), &error)) {
        theme::setTone(m_errorLabel, theme::Tone::Success);
        m_errorLabel->setText(tr("配置格式正确！"));
        m_errorLabel->setVisible(true);
    } else {
        theme::setTone(m_errorLabel, theme::Tone::Danger);
        m_errorLabel->setText(tr("配置格式错误：%1").arg(error));
        m_errorLabel->setVisible(true);
        m_editor->setFocus();
    }
}

QString DockerDaemonConfigDialog::configText() const
{
    return m_editor->toPlainText();
}

} // namespace cubeshell
