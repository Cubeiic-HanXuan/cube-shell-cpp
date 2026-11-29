#pragma once

// AiSettingsDialog.h — AI 设置（非敏感偏好写 ai.json，API Key 走系统钥匙串）。
// 对应Python: core/ai/ui.py::AISettingsDialog（行 27-214）
//
// 表单本体是 AiSettingsWidget：既嵌在统一的「设置」窗口里当一页
//（SettingsDialog 的 AI 页），也被下面的 AiSettingsDialog 包成独立对话框。
// 本文件刻意只依赖 Qt6::Widgets + AiPreferences —— ai_settings_ui_test 是把
// 这两个源文件单独拎出来、配测试用的配置/钥匙串替身编译的，不能引入 cube_core。

#include <QDialog>

#include "ai/AiPreferences.h"

class QCheckBox;
class QComboBox;
class QLineEdit;

namespace cubeshell {

class AiSettingsWidget : public QWidget {
    Q_OBJECT
public:
    explicit AiSettingsWidget(QWidget *parent = nullptr);

    // 校验并保存（ai.json + 钥匙串）。失败时自己弹出原因并返回 false，
    // 调用方应让窗口留在原地给用户改。
    // 对应Python: core/ai/ui.py:183 _save
    bool save();

private slots:
    // 对应Python: core/ai/ui.py:145 _on_provider_changed
    void onProviderChanged(int index);

private:
    // 对应Python: core/ai/ui.py:130 _init_provider_selection
    void initProviderSelection();

    AiPreferences m_prefs;                        // 对应Python: self._prefs

    QComboBox *m_providerCombo = nullptr;
    QComboBox *m_modelCombo = nullptr;
    QLineEdit *m_baseUrlEdit = nullptr;
    QLineEdit *m_maxTokensEdit = nullptr;
    QLineEdit *m_temperatureEdit = nullptr;
    QCheckBox *m_thinkingCheck = nullptr;
    QCheckBox *m_streamCheck = nullptr;
    QLineEdit *m_systemPromptEdit = nullptr;
    QLineEdit *m_keyEdit = nullptr;
    QLineEdit *m_voiceUrlEdit = nullptr;
    QLineEdit *m_voiceModelEdit = nullptr;
    QLineEdit *m_voiceKeyEdit = nullptr;
};

// 独立对话框形态：表单 + 保存/取消。
class AiSettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit AiSettingsDialog(QWidget *parent = nullptr);

private slots:
    // 保存成功才关闭（accept）；失败留在原地。
    void save();

private:
    AiSettingsWidget *m_form = nullptr;
};

} // namespace cubeshell
