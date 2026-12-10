#pragma once
#include <QPointer>
#include <QWidget>

class QDialog;
class QLabel;
class QToolButton;

namespace cubeshell {
// 管理工具的对话框嵌在此页内。主窗口把同一页移入标签栏或弹出成独立窗口，
// 因此切换显示方式时可保留对话框里的输入、选择和来源会话。
class ManagerPage : public QWidget {
    Q_OBJECT
public:
    // 页内的滚动区接管 dialog，页面销毁时一并释放对话框。
    explicit ManagerPage(QDialog *dialog, QWidget *parent = nullptr);
    QDialog *dialog() const { return m_dialog; }
    QWidget *source() const { return m_source; }
    // 记录打开工具时的来源及显示名。从首页打开本机工具时，来源控件可以为空。
    void setSource(QWidget *source, const QString &name);
    // SSH 断开时来源标签页可能仍在，主窗口在断线和重连时分别停用、启用工具。
    void setSourceAvailable(bool available);
    // 主窗口完成重新挂载后调用，更新按钮上显示的切换动作。
    void setDetached(bool detached);
    bool isDetached() const { return m_detached; }
    void reveal();
signals:
    // 页头按钮和关闭操作都交给主窗口处理，由主窗口管理标签与独立窗口。
    void presentationChangeRequested();
    void closeRequested();
protected:
    void closeEvent(QCloseEvent *event) override;
private:
    QDialog *m_dialog;
    QPointer<QWidget> m_source;
    QMetaObject::Connection m_sourceDestroyed;
    QLabel *m_context;
    QToolButton *m_toggle;
    QString m_sourceName;
    bool m_available = true;
    bool m_detached = false;
    void updateText();
};
}
