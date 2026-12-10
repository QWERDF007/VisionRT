import QtQuick
import quickui
import VisionRT.Ui 1.0

Item {
    id: root
    property var preview: null
    property real viewScale: 1
    property int cellWidth: VisionRTSize.NodeWidth + 40
    property int cellHeight: VisionRTSize.NodeHeight + 40

    readonly property bool active: root.preview !== null && root.preview.active === true && root.preview.valid === true
    readonly property bool warning: root.preview !== null && root.preview.warning === true
    readonly property color accentColor: root.warning ? VisionRTColor.WireDragWarning : VisionRTColor.WireDragValid
    readonly property color ghostFill: root.warning ? VisionRTColor.NodeGhostWarningFill : VisionRTColor.NodeGhostValidFill
    readonly property real strokePx: Math.max(1.5, 2.0 / Math.max(0.15, root.viewScale))
    readonly property real indicatorThickness: Math.max(2.5, 3.0 / Math.max(0.15, root.viewScale))
    readonly property real dotSize: Math.max(6.0, 8.0 / Math.max(0.15, root.viewScale))
    readonly property var ghostNodes: root.active && root.preview.ghostNodes ? root.preview.ghostNodes : []
    readonly property var bounds: {
        const list = root.ghostNodes;
        if (!list.length)
            return { minX: 0, maxX: 0, minY: 0, maxY: 0 };
        let minX = list[0].x, maxX = list[0].x, minY = list[0].y, maxY = list[0].y;
        for (let i = 1; i < list.length; ++i) {
            minX = Math.min(minX, list[i].x);
            maxX = Math.max(maxX, list[i].x);
            minY = Math.min(minY, list[i].y);
            maxY = Math.max(maxY, list[i].y);
        }
        return { minX: minX, maxX: maxX, minY: minY, maxY: maxY };
    }

    visible: root.active
    enabled: false

    Repeater {
        model: root.ghostNodes
        Rectangle {
            required property var modelData
            x: modelData.x * root.cellWidth
            y: modelData.y * root.cellHeight
            width: VisionRTSize.NodeWidth
            height: VisionRTSize.NodeHeight
            radius: 2
            opacity: 0.72
            color: root.ghostFill
            border.color: root.accentColor
            border.width: root.strokePx

            QuiText {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.topMargin: 4
                anchors.leftMargin: 6
                anchors.rightMargin: 6
                text: modelData.toolName || ""
                elide: Text.ElideRight
                font: QuiFont.Caption
                color: QuiColor.FontCaption
            }
            QuiText {
                anchors.verticalCenter: parent.verticalCenter
                anchors.verticalCenterOffset: 6
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                horizontalAlignment: Text.AlignHCenter
                text: modelData.title || ""
                elide: Text.ElideRight
                font: QuiFont.Body
                color: QuiColor.FontPrimary
            }
        }
    }

    Item {
        id: indicator
        objectName: "flowDragIndicator"
        readonly property int mode: root.preview ? root.preview.mode : GridPlacementMode.Translate
        readonly property int insertIndex: root.preview ? root.preview.insertIndex : 0
        readonly property bool horizontal: mode === GridPlacementMode.InsertRow
        readonly property real gapWidth: root.cellWidth - VisionRTSize.NodeWidth
        readonly property real gapHeight: root.cellHeight - VisionRTSize.NodeHeight

        x: {
            if (mode === GridPlacementMode.InsertColumn)
                return insertIndex * root.cellWidth - gapWidth / 2 - root.indicatorThickness / 2;
            if (mode === GridPlacementMode.InsertRow)
                return root.bounds.minX * root.cellWidth - 10;
            return root.bounds.minX * root.cellWidth - 8 - root.indicatorThickness / 2;
        }
        y: {
            if (mode === GridPlacementMode.InsertRow)
                return insertIndex * root.cellHeight - gapHeight / 2 - root.indicatorThickness / 2;
            if (mode === GridPlacementMode.InsertColumn)
                return root.bounds.minY * root.cellHeight - 10;
            return root.bounds.minY * root.cellHeight - 4;
        }
        width: horizontal
            ? (root.bounds.maxX - root.bounds.minX) * root.cellWidth + VisionRTSize.NodeWidth + 20
            : root.indicatorThickness
        height: horizontal
            ? root.indicatorThickness
            : (root.bounds.maxY - root.bounds.minY) * root.cellHeight + VisionRTSize.NodeHeight + (mode === GridPlacementMode.InsertColumn ? 20 : 8)

        Rectangle {
            anchors.fill: parent
            radius: Math.min(width, height) / 2
            color: root.accentColor
        }
        Rectangle {
            width: root.dotSize
            height: root.dotSize
            radius: width / 2
            color: root.accentColor
            x: indicator.horizontal ? -width / 2 : (indicator.width - width) / 2
            y: indicator.horizontal ? (indicator.height - height) / 2 : -height / 2
        }
        Rectangle {
            width: root.dotSize
            height: root.dotSize
            radius: width / 2
            color: root.accentColor
            x: indicator.horizontal ? indicator.width - width / 2 : (indicator.width - width) / 2
            y: indicator.horizontal ? (indicator.height - height) / 2 : indicator.height - height / 2
        }
    }
}
