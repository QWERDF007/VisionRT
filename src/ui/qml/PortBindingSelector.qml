import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import quickui
import VisionRT.Ui 1.0

Control {
    id: root
    objectName: "parameterUpstream"
    implicitHeight: VisionRTSize.ContentSize
    leftPadding: 10
    rightPadding: 6
    topPadding: 0
    bottomPadding: 0
    hoverEnabled: true
    focusPolicy: Qt.TabFocus

    property string savedValue: ""
    property string displayText: ""
    property bool hasBinding: false
    property var groups: []
    property string searchPlaceholder: "搜索工具或输出..."
    property bool itemEnabled: true
    property alias popup: bindingMenu

    signal aboutToOpen
    signal noneSelected
    signal portSelected(var group, var item)

    function openMenu() {
        if (!root.enabled)
            return;
        if (bindingMenu.visible) {
            bindingMenu.close();
            return;
        }
        root.aboutToOpen();
        if (!root.hasBinding && (!root.groups || root.groups.length === 0))
            return;
        bindingMenu.popup(root, 0, root.height);
    }

    background: Rectangle {
        color: !root.enabled ? "transparent" : (root.hovered || bindingMenu.visible ? QuiColor.ItemHover : "transparent")
    }

    contentItem: RowLayout {
        spacing: 4
        QuiText {
            Layout.fillWidth: true
            Layout.fillHeight: true
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            font: QuiFont.Body
            color: root.enabled ? QuiColor.FontPrimary : QuiColor.FontDark
            text: root.displayText
        }
        QuiTextIcon {
            Layout.alignment: Qt.AlignVCenter
            Layout.preferredWidth: 20
            iconSource: QuiFontIcon.ChevronDown
            iconColor: QuiColor.FontPrimary
            iconSize: VisionRTSize.IconSize
            opacity: root.enabled ? 1 : 0.3
        }
    }

    MouseArea {
        anchors.fill: parent
        z: 1
        enabled: root.enabled
        cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: {
            root.forceActiveFocus();
            root.openMenu();
        }
    }

    Keys.onSpacePressed: function (event) {
        root.openMenu();
        event.accepted = true;
    }
    Keys.onReturnPressed: function (event) {
        root.openMenu();
        event.accepted = true;
    }
    Keys.onEnterPressed: function (event) {
        root.openMenu();
        event.accepted = true;
    }
    Keys.onDownPressed: function (event) {
        root.openMenu();
        event.accepted = true;
    }

    QuiToolTip {
        visible: root.hovered && !bindingMenu.visible && root.displayText.length > 0
        text: root.displayText
        delay: 500
    }

    PortBindingMenu {
        id: bindingMenu
        showNoneOption: true
        searchPlaceholder: root.searchPlaceholder
        minMenuWidth: root.width
        itemEnabled: root.itemEnabled
        groups: root.groups
        onNoneTriggered: root.noneSelected()
        onItemTriggered: function (group, item) {
            root.portSelected(group, item);
        }
    }
}
