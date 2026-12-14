import QtQuick
import QtQuick.Shapes
import quickui
import VisionRT.Ui 1.0

Item {
    id: root
    property var preview: null
    property real viewScale: 1
    property int cellWidth: VisionRTSize.NodeWidth + 40
    property int cellHeight: VisionRTSize.NodeHeight + 40

    readonly property bool active: root.preview !== null && root.preview.active === true
    readonly property bool warning: root.preview !== null && root.preview.warning === true
    readonly property color accentColor: root.warning ? VisionRTColor.NodeRed : QuiColor.Highlight
    readonly property var ghostNodes: root.active && root.preview.ghostNodes ? root.preview.ghostNodes : []
    readonly property var insertCue: root.active && root.preview.insertCue ? root.preview.insertCue : null

    visible: root.active
    enabled: false

    Repeater {
        model: root.insertCue === null ? root.ghostNodes : []
        DashedBorder {
            required property var modelData
            required property int index
            objectName: "flowDragTargetBox_" + index
            x: modelData.x * root.cellWidth
            y: modelData.y * root.cellHeight
            width: VisionRTSize.NodeWidth
            height: VisionRTSize.NodeHeight
            radius: 2
            borderColor: root.accentColor
            borderWidth: 2.0
            dashLength: 6.0
            gapLength: 4.0
            viewScale: root.viewScale
        }
    }

    Item {
        id: insertCueItem
        objectName: "flowDragInsertCue"
        visible: root.insertCue !== null
        readonly property string side: root.insertCue ? root.insertCue.side : ""
        readonly property color cueColor: root.accentColor
        readonly property real nodeW: VisionRTSize.NodeWidth
        readonly property real nodeH: VisionRTSize.NodeHeight
        readonly property real lineStroke: Math.max(1.5, 2.0 / Math.max(0.15, root.viewScale))
        x: root.insertCue ? root.insertCue.x * root.cellWidth : 0
        y: root.insertCue ? root.insertCue.y * root.cellHeight : 0
        width: nodeW
        height: nodeH

        Shape {
            anchors.fill: parent
            preferredRendererType: Shape.CurveRenderer
            opacity: 0.32
            ShapePath {
                strokeColor: "transparent"
                fillColor: root.accentColor
                startX: {
                    if (insertCueItem.side === "right")
                        return insertCueItem.nodeW * 0.45;
                    if (insertCueItem.side === "left")
                        return insertCueItem.nodeW * 0.55;
                    return insertCueItem.nodeW * 0.5;
                }
                startY: {
                    if (insertCueItem.side === "bottom")
                        return insertCueItem.nodeH * 0.4;
                    if (insertCueItem.side === "top")
                        return insertCueItem.nodeH * 0.6;
                    return insertCueItem.nodeH * 0.5;
                }
                PathLine {
                    x: {
                        if (insertCueItem.side === "right")
                            return insertCueItem.nodeW;
                        if (insertCueItem.side === "left")
                            return 0;
                        return 2;
                    }
                    y: {
                        if (insertCueItem.side === "bottom")
                            return insertCueItem.nodeH;
                        if (insertCueItem.side === "top")
                            return 0;
                        return 2;
                    }
                }
                PathLine {
                    x: {
                        if (insertCueItem.side === "right")
                            return insertCueItem.nodeW;
                        if (insertCueItem.side === "left")
                            return 0;
                        return insertCueItem.nodeW - 2;
                    }
                    y: {
                        if (insertCueItem.side === "bottom")
                            return insertCueItem.nodeH;
                        if (insertCueItem.side === "top")
                            return 0;
                        return insertCueItem.nodeH - 2;
                    }
                }
                PathLine {
                    x: {
                        if (insertCueItem.side === "right")
                            return insertCueItem.nodeW * 0.45;
                        if (insertCueItem.side === "left")
                            return insertCueItem.nodeW * 0.55;
                        return insertCueItem.nodeW * 0.5;
                    }
                    y: {
                        if (insertCueItem.side === "bottom")
                            return insertCueItem.nodeH * 0.4;
                        if (insertCueItem.side === "top")
                            return insertCueItem.nodeH * 0.6;
                        return insertCueItem.nodeH * 0.5;
                    }
                }
            }
        }

        Shape {
            anchors.fill: parent
            preferredRendererType: Shape.CurveRenderer
            ShapePath {
                strokeColor: root.accentColor
                strokeWidth: insertCueItem.lineStroke
                strokeStyle: ShapePath.DashLine
                dashPattern: [5, 4]
                fillColor: "transparent"
                capStyle: ShapePath.RoundCap
                startX: {
                    if (insertCueItem.side === "right")
                        return insertCueItem.nodeW + 5;
                    if (insertCueItem.side === "left")
                        return -5;
                    return 0;
                }
                startY: {
                    if (insertCueItem.side === "bottom")
                        return insertCueItem.nodeH + 5;
                    if (insertCueItem.side === "top")
                        return -5;
                    return 0;
                }
                PathLine {
                    x: {
                        if (insertCueItem.side === "right")
                            return insertCueItem.nodeW + 5;
                        if (insertCueItem.side === "left")
                            return -5;
                        return insertCueItem.nodeW;
                    }
                    y: {
                        if (insertCueItem.side === "bottom")
                            return insertCueItem.nodeH + 5;
                        if (insertCueItem.side === "top")
                            return -5;
                        return insertCueItem.nodeH;
                    }
                }
            }
        }
    }
}
