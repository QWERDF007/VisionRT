import QtQuick
import QtQuick.Controls

WorkbenchMenu {
    id: root
    objectName: "flowCanvasMenu"
    property bool workspaceEnabled: false
    property bool canPaste: false
    property bool contextOnNode: false
    property int selectionCount: 0

    signal copyRequested
    signal pasteRequested
    signal deleteRequested
    signal renameRequested
    signal runNodeRequested

    WorkbenchMenuItem {
        objectName: "flowMenuCopy"
        text: "复制"
        shortcutText: "Ctrl+C"
        enabled: root.workspaceEnabled && root.contextOnNode && root.selectionCount > 0
        onTriggered: root.copyRequested()
    }
    WorkbenchMenuItem {
        objectName: "flowMenuPaste"
        text: "粘贴"
        shortcutText: "Ctrl+V"
        enabled: root.workspaceEnabled && root.canPaste
        onTriggered: root.pasteRequested()
    }
    WorkbenchMenuItem {
        objectName: "flowMenuDelete"
        text: "删除"
        shortcutText: "Del"
        enabled: root.workspaceEnabled && root.contextOnNode && root.selectionCount > 0
        onTriggered: root.deleteRequested()
    }
    WorkbenchMenuItem {
        objectName: "flowMenuRename"
        text: "重命名"
        shortcutText: "F2"
        enabled: root.workspaceEnabled && root.contextOnNode && root.selectionCount === 1
        onTriggered: root.renameRequested()
    }
    MenuSeparator {
    }
    WorkbenchMenuItem {
        objectName: "flowMenuRunNode"
        text: "单节点执行"
        shortcutText: "双击"
        enabled: root.workspaceEnabled && root.contextOnNode && root.selectionCount === 1
        onTriggered: root.runNodeRequested()
    }
}
