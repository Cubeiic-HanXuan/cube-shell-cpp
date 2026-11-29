#pragma once

// DeviceListWidget.h — device/connection list panel (vertical slice).
//
// Shows the saved devices grouped by GroupManager (root nodes = groups,
// children = devices), mirroring cube-shell.py's treeWidget + treeRight()
// context menu. Emits activated() when the user double-clicks a device:
//   device list -> double-click -> SSH connect -> terminal tab.
// Also hosts the follow_folder / remote_monitoring checkboxes shown at the
// bottom of the left panel in the Python UI.

#include <QElapsedTimer>
#include <QSet>
#include <QStringList>
#include <QWidget>

#include "config/DeviceConfigStore.h"
#include "config/GroupManager.h"

class QTreeWidget;
class QTreeWidgetItem;
class QLabel;
class QCheckBox;
class QLineEdit;

namespace cubeshell {

class DeviceListWidget : public QWidget {
    Q_OBJECT
public:
    explicit DeviceListWidget(QWidget *parent = nullptr);

    // Replace the shown devices (rebuilds the grouped tree).
    void setDevices(const QList<DeviceEntry> &devices);
    // Status line shown under the list (e.g. "3 devices · loaded from ...").
    void setStatus(const QString &text);
    // Currently selected device name (empty if none or a group is selected).
    QString selectedName() const;
    // 全部选中的设备名（树是 ExtendedSelection，右键菜单要按整个选区操作）。
    // 分组节点被过滤掉；选区里没有设备时返回空列表。
    QStringList selectedDeviceNames() const;

    // 对应Python: ui.follow_folder / ui.remote_monitoring 复选框状态
    bool followFolderEnabled() const;
    bool remoteMonitoringEnabled() const;
    // 无连接时两个复选框隐藏，与 Python 侧一致。
    // 对应Python: cube-shell.py 里 follow_folder.hide() / remote_monitoring.hide()
    void setSessionActive(bool active);
    // 浏览器模式：连接后文件浏览器替换设备列表，本控件仅保留底部复选框。
    // 对应Python: 连接后 treeWidget 改展示远程文件树，复选框行固定在底部
    void setBrowserMode(bool on);

    // 设置设备列表字号（分组/设备节点），即时重设已有节点字体，不重建树。
    void setFontSize(int pointSize);

    // 把键盘焦点交给搜索框并全选已有关键字（“快速连接”入口：输入几个字 + 回车
    // 就连上第一台命中的设备，见 eventFilter 里搜索框的回车分支）。
    void focusSearch();

signals:
    // User double-clicked a device; the main window opens an SSH tab.
    void activated(const cubeshell::DeviceEntry &device);
    // User clicked the "local terminal" button.
    void localTerminalRequested();
    // CRUD requests (handled by the main window, which owns the store).
    void addRequested();
    void editRequested(const QString &name);
    // 批量：删除作用于整个选区，单选时就是一个元素的列表。
    void removeRequested(const QStringList &names);
    // Persist the current store (Save button) -> main window writes JSON.
    void saveRequested();
    // 对应Python: _on_follow_folder_changed / _on_remote_monitoring_changed
    void followFolderToggled(bool enabled);
    void remoteMonitoringToggled(bool enabled);

protected:
    // 设备树与搜索框的键盘操作（回车连接、Delete 删除、F2 编辑、上下键换焦点）。
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onItemActivated(QTreeWidgetItem *item, int column);
    void onContextMenu(const QPoint &pos);

private:
    // Rebuild the tree from m_devices + GroupManager::groupedDevices().
    void rebuildTree();
    // 按当前 m_fontSize 重设已有节点的字体（不重建树，保留展开状态）。
    void applyFonts();
    // 让树图标尺寸随 m_fontSize 走（鸿蒙高密度屏默认样式图标偏小的修复）。
    void updateIconSize();
    // 按搜索框内容显隐节点；无关键字时恢复用户自己的折叠状态。
    void applyFilter();
    // 空列表 / 无匹配时的引导文案。
    void updateEmptyHint();
    // 对应Python: _create_new_group / _rename_group / _delete_group
    void createGroup();
    void renameGroup(const QString &oldName);
    void deleteGroup(const QString &name);

    QLineEdit *m_search = nullptr;
    QTreeWidget *m_tree = nullptr;
    QLabel *m_emptyHint = nullptr;
    QLabel *m_status = nullptr;
    QCheckBox *m_followFolder = nullptr;
    QCheckBox *m_remoteMonitoring = nullptr;

    GroupManager m_groups;              // groups.json（与 Python 侧共用格式）
    QList<DeviceEntry> m_devices;       // cache for rebuildTree()
    // 用户手动折叠的分组。重建树（增删改设备、移动分组）后按它恢复，
    // 不再无条件 expandAll。搜索期间的临时展开不记入。
    QSet<QString> m_collapsedGroups;
    bool m_syncingExpansion = false;    // 程序自己在展开/折叠，别当成用户操作记下来
    bool m_browserMode = false;
    int m_fontSize = 0;                 // 设备列表字号（构造时从 GlobalState 读）

    // 防抖：抑制双击时 itemActivated + itemDoubleClicked 双触发。
    // 对应Python: cd() 中 is_connecting_lock + _last_connect_attempt_ts 节流
    QElapsedTimer m_activateTimer;
    static constexpr int kActivateDebounceMs = 500;
};

} // namespace cubeshell
