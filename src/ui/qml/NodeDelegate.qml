import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import quickui
import VisionRT.Ui 1.0

Rectangle {
    id: root
    required property string nodeId
    required property string nodeToolName
    required property string nodeTitle
    required property string nodeVersion
    required property int nodeStatus
    required property int nodeDisplayStatus
    required property bool nodeMissing
    required property string nodeTimingText
    property bool selected: false
    property bool focused: false
    property bool dragging: false
    property real viewScale: 1
    signal pointerPressed(var mouse, var item)
    signal pointerMoved(var mouse, var item)
    signal pointerReleased(var mouse, var item)
    signal pointerCanceled
    signal executeRequested
    signal hoverEntered(point position)
    signal hoverExited
    width: VisionRTSize.NodeWidth
    height: VisionRTSize.NodeHeight
    radius: 2
    antialiasing: true
    opacity: root.dragging ? 0.45 : 1.0
    color: root.isMissing ? QuiColor.Background : (root.selected && root.focused ? VisionRTColor.NodeFocusedFill : QuiColor.Primary)
    objectName: "flowNode_" + nodeId

    readonly property int nodeState: root.nodeDisplayStatus
    readonly property bool isMissing: root.nodeMissing === true
    readonly property bool isError: !root.isMissing && root.nodeState === NodeState.Failed
    readonly property bool runningNow: !root.isMissing && root.nodeState === NodeState.Running
    readonly property bool dashedBorder: root.selected
    readonly property color headerBg: {
        if (root.isMissing)
            return VisionRTColor.NodeMissing;
        if (root.runningNow)
            return VisionRTColor.NodeGreen;
        if (root.isError)
            return VisionRTColor.NodeRed;
        return VisionRTColor.NodeGrey;
    }
    readonly property color headerText: root.runningNow || root.isError ? QuiColor.White : QuiColor.FontPrimary

    border.color: root.isMissing ? VisionRTColor.NodeMissing : (root.runningNow ? VisionRTColor.NodeGreen : (root.isError ? VisionRTColor.NodeRed : QuiColor.Border))
    border.width: root.dashedBorder ? 0 : (root.runningNow ? 2 : 1)

    // Tool identity stays independent of the editable node title.
    Rectangle {
        id: nodeHeader
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 1
        height: 20
        radius: 1
        color: root.headerBg
        Rectangle {
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            height: 2
            color: parent.color
        }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 6
            anchors.rightMargin: 6
            spacing: 4
            QuiText {
                objectName: "nodeToolName_" + root.nodeId
                text: root.nodeToolName
                Layout.fillWidth: true
                elide: Text.ElideRight
                renderType: Text.QtRendering
                font: QuiFont.Caption
                color: root.headerText
            }
            QuiText {
                text: root.nodeVersion ? ("v" + String(root.nodeVersion).replace(/^v/i, "")) : "v1.0"
                renderType: Text.QtRendering
                font: QuiFont.Caption
                color: root.headerText
            }
        }
    }

    // Body content: Title centered between header and bottom timing
    QuiText {
        id: nodeTitle
        objectName: "nodeTitle_" + root.nodeId
        anchors.top: nodeHeader.bottom
        anchors.bottom: nodeTiming.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        text: root.nodeTitle
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        renderType: Text.QtRendering
        font: QuiFont.Body
        color: root.isMissing ? QuiColor.FontDark : QuiColor.FontPrimary
    }

    QuiText {
        id: nodeTiming
        objectName: "nodeTiming_" + root.nodeId
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        height: 20
        text: root.nodeTimingText
        horizontalAlignment: Text.AlignRight
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        renderType: Text.QtRendering
        font: QuiFont.Caption
        color: QuiColor.FontCaption
    }

    Loader {
        id: nodeBorderLoader
        objectName: "nodeDashedBorderLoader_" + root.nodeId
        anchors.fill: parent
        active: root.dashedBorder
        sourceComponent: DashedBorder {
            objectName: "nodeDashedBorder_" + root.nodeId
            borderColor: QuiColor.Highlight
            borderWidth: 2.0
            radius: root.radius
            dashLength: 6.0
            gapLength: 4.0
            viewScale: root.viewScale
        }
    }

    MouseArea {
        id: pointer
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
        onPressed: function (mouse) {
            root.pointerPressed(mouse, root);
        }
        onPositionChanged: function (mouse) {
            if (pressed)
                root.pointerMoved(mouse, root);
            else
                root.hoverEntered(Qt.point(mouse.x, mouse.y));
        }
        onReleased: function (mouse) {
            root.pointerReleased(mouse, root);
        }
        onCanceled: root.pointerCanceled()
        onDoubleClicked: function (mouse) {
            if (mouse.button === Qt.LeftButton && app.workspaceEnabled)
                root.executeRequested();
        }
        onEntered: root.hoverEntered(Qt.point(mouseX, mouseY))
        onExited: root.hoverExited()
    }
}
