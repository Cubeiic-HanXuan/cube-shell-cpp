#pragma once

#include <QList>
#include <QWidget>

class QHBoxLayout;
class QLineEdit;
class QMenu;
class QStackedWidget;
class QToolButton;

namespace cubeshell {

// 本地和 SFTP 文件浏览器共用的路径栏。用户输入或选择目录时发出导航请求，
// 由文件面板确认当前目录后调用 setPath()，使面包屑与文件树保持同步。
class FileBrowserPathBar : public QWidget {
    Q_OBJECT
public:
    // 本地路径支持盘符和 UNC 共享根目录，远程路径始终按正斜杠分段。
    enum class PathKind { Local, Remote };
    explicit FileBrowserPathBar(PathKind kind, QWidget *parent = nullptr);
    // 面板回填路径时结束当前编辑，并显示该路径的面包屑。
    void setPath(const QString &path);
    QLineEdit *editor() const { return m_edit; }
    bool showsHiddenFiles() const;
    // 根据文件面板的可用状态启用或禁用“新建文件夹”和“显示隐藏文件”。
    void setFileActionsEnabled(bool enabled);
    // 进入编辑时选中完整路径，其中也包含面包屑上已折叠的目录。
    void startEditing();

signals:
    // 回车提交路径、点击祖先目录或选择折叠菜单项时触发。
    void pathRequested(const QString &path);
    void upRequested();
    void refreshRequested();
    void newFolderRequested();
    void hiddenFilesToggled(bool show);

protected:
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    void finishEditing();
    void rebuildBreadcrumbs();
    // 宽度变化时复用现有目录按钮，重新决定哪些祖先进入折叠菜单。
    void fitBreadcrumbs();
    PathKind m_kind;
    QString m_path; // 文件面板最后确认的路径，取消编辑时恢复到此值。
    QLineEdit *m_edit;
    QStackedWidget *m_stack;
    QWidget *m_crumbs;
    QHBoxLayout *m_crumbLayout;
    QToolButton *m_up, *m_newFolder, *m_hidden, *m_overflow;
    QMenu *m_ancestorMenu;
    QList<QToolButton *> m_segments; // 从根到当前目录的所有路径段，包括暂时折叠的按钮。
};

} // namespace cubeshell
